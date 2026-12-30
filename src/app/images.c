// app/images: pictures from the network, the images of Markdown and people's avatars.
//
// A picture is asked for by its address in a pass; the first time, a job reads it from the
// folder `images` of the data folder or downloads it, decodes it and makes it smaller when it
// is large, and its completion makes a texture. Until then, and when it cannot be had, the
// caller draws what it drew before (the link, the initial). Textures are kept up to a budget,
// the least recently used freed first; a picture freed is read again from the disk.
#include "app/app.h"

#include "base/png.h"
#include "net/http.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IMAGE_SLOTS 512
#define IMAGE_BUDGET MB(256)   // of textures
#define IMAGE_MAX_BYTES MB(20) // of one file
#define IMAGE_MAX_SIDE 2048    // a larger picture is made smaller before it becomes a texture
// A file claiming more is not decoded: the decoders refuse it before taking memory for it.
#define IMAGE_MAX_PIXELS PNG_MAX_PIXELS
#define IMAGE_TIMEOUT_MS 30000
#define IMAGE_REDIRECTS 4
#define AVATAR_PIXELS 96

typedef enum ImageState { IMG_EMPTY, IMG_LOADING, IMG_READY, IMG_FAILED } ImageState;

typedef struct ImageSlot {
    u64 key;
    ImageState state;
    Image image;
    u64 used;  // os_now_ns of the last pass that asked
    u64 fetch; // hash of the address it was downloaded from, which may change (signed ones)
} ImageSlot;

// Signed addresses of attached pictures, by the hash of the picture's id. Copies, malloc'd.
typedef struct SignedUrl {
    u64 id;
    char *url;
} SignedUrl;
#define SIGNED_SLOTS 1024
static SignedUrl g_signed[SIGNED_SLOTS];
static u32 g_signed_next;

static ImageSlot g_slots[IMAGE_SLOTS];
static u64 g_bytes; // of the textures
static u32 g_loading;
static atomic_bool g_quit;

typedef struct ImageJob {
    u64 key;
    char url[2048];
    char path[1024]; // where the file is kept
    char dir[1024];
    bool round;
    int max_side;
    // the result
    u8 *rgba;
    int w, h, natural_w, natural_h;
} ImageJob;

// --- what needs no window ---------------------------------------------------------------------

// https, from anywhere. Plain http only from this machine and only when the service itself
// is there, which is the stand-in of the tests: a picture written in a comment must not make
// Rev ask something of a program that listens on the person's machine.
bool image_url_allowed(Str url) {
    if (!url.len || url.len >= sizeof((ImageJob){0}.url)) return false;
    HttpUrl u; // which refuses spaces and control characters
    if (!http_parse_url(url, &u)) return false;
    if (u.https) return true;
    return str_starts_with(CS(g.api_base), S("http://")) && hosting_token_allowed(url) &&
           hosting_token_allowed(CS(g.api_base));
}

Str image_redirect(Arena *arena, Str from, Str location) {
    if (str_starts_with(location, S("https://")) || str_starts_with(location, S("http://")))
        return location;
    if (!str_starts_with(location, S("/")) || str_starts_with(location, S("//"))) return S("");
    usize scheme = str_find(from, S("://"));
    if (scheme == STR_NPOS) return S("");
    usize end = scheme + 3;
    while (end < from.len && from.ptr[end] != '/' && from.ptr[end] != '?') end++;
    return str_concat(arena, str_sub(from, 0, end), location);
}

// Where the pages of the service are, from where its API answers: github.com for
// api.github.com; HOST for an installation of one's own at HOST/api/v3; the stand-in of the
// tests serves both at the same address. No final "/".
static Str web_base(Str api_base) {
    while (api_base.len && api_base.ptr[api_base.len - 1] == '/')
        api_base = str_sub(api_base, 0, api_base.len - 1);
    if (str_eq(api_base, S("https://api.github.com"))) return S("https://github.com");
    if (str_ends_with(api_base, S("/api/v3"))) api_base = str_sub(api_base, 0, api_base.len - 7);
    return api_base;
}

Str avatar_url(Arena *arena, Str api_base, Str login, u32 pixels) {
    if (str_ends_with(login, S("[bot]"))) login = str_sub(login, 0, login.len - 5);
    if (!login.len || login.len > 100) return S("");
    for (usize i = 0; i < login.len; i++) {
        char c = login.ptr[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '_' || c == '.';
        if (!ok) return S("");
    }
    Str web = web_base(api_base);
    if (str_eq(web, S("https://github.com")))
        return str_fmt(arena, "https://avatars.githubusercontent.com/%.*s?s=%u", STR_ARG(login),
                       pixels);
    // "/login.png" of the pages leads to the avatar.
    if (!web.len) return S("");
    return str_fmt(arena, "%.*s/%.*s.png?size=%u", STR_ARG(web), STR_ARG(login), pixels);
}

static bool is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

Str image_asset_id(Str url) {
    usize q = str_find_char(url, '?');
    if (q != STR_NPOS) url = str_sub(url, 0, q);
    // 8-4-4-4-12 hexadecimal digits, not inside a longer run of them. A signed address puts a
    // number and a "-" before it.
    static const u8 groups[] = {8, 4, 4, 4, 12};
    for (usize i = 0; i + 36 <= url.len; i++) {
        if (i && is_hex(url.ptr[i - 1])) continue;
        usize p = i;
        bool ok = true;
        for (u32 gi = 0; gi < ARRAY_LEN(groups) && ok; gi++) {
            if (gi) ok = url.ptr[p++] == '-';
            for (u32 k = 0; k < groups[gi] && ok; k++) ok = is_hex(url.ptr[p++]);
        }
        if (ok && (p == url.len || (!is_hex(url.ptr[p]) && url.ptr[p] != '-')))
            return str_sub(url, i, p);
    }
    return S("");
}

static u64 id_hash(Str id) {
    // The same id in either case.
    char low[36];
    for (usize i = 0; i < 36 && i < id.len; i++)
        low[i] = (char)(id.ptr[i] >= 'A' && id.ptr[i] <= 'F' ? id.ptr[i] + 32 : id.ptr[i]);
    return str_hash((Str){low, MIN(id.len, 36)}) | 1;
}

void images_learn(const Str *urls, u32 count) {
    for (u32 i = 0; i < count; i++) {
        Str id = image_asset_id(urls[i]);
        if (!id.len || !image_url_allowed(urls[i])) continue;
        u64 h = id_hash(id);
        SignedUrl *s = NULL;
        for (u32 k = 0; k < SIGNED_SLOTS && !s; k++)
            if (g_signed[k].id == h) s = &g_signed[k];
        if (!s) s = &g_signed[g_signed_next++ % SIGNED_SLOTS];
        free(s->url);
        s->id = h;
        s->url = malloc(urls[i].len + 1);
        ASSERT(s->url);
        memcpy(s->url, urls[i].ptr, urls[i].len);
        s->url[urls[i].len] = 0;
    }
}

// Where to download the picture at url: a signed address when it is an attachment of the
// service's pages and one is known, else url itself.
static Str image_source(Str url) {
    Str web = web_base(CS(g.api_base));
    if (!web.len || url.len <= web.len || !str_starts_with(url, web) || url.ptr[web.len] != '/')
        return url;
    Str id = image_asset_id(url);
    if (!id.len) return url;
    u64 h = id_hash(id);
    for (u32 k = 0; k < SIGNED_SLOTS; k++)
        if (g_signed[k].id == h && g_signed[k].url) return CS(g_signed[k].url);
    return url;
}

// Premultiplied pixels made smaller by averaging boxes of them, to at most max_side on a side.
// Returns the new pixels (malloc'd) and frees the old, or returns them when they fit.
u8 *image_shrink(u8 *rgba, int *w, int *h, int max_side) {
    if (*w <= max_side && *h <= max_side) return rgba;
    f64 k = (f64)MAX(*w, *h) / (f64)max_side;
    int nw = MAX(1, (int)lround((f64)*w / k)), nh = MAX(1, (int)lround((f64)*h / k));
    u8 *out = malloc((usize)nw * (usize)nh * 4);
    ASSERT(out);
    for (int y = 0; y < nh; y++) {
        int y0 = (int)((f64)y * *h / nh), y1 = MAX(y0 + 1, (int)((f64)(y + 1) * *h / nh));
        for (int x = 0; x < nw; x++) {
            int x0 = (int)((f64)x * *w / nw), x1 = MAX(x0 + 1, (int)((f64)(x + 1) * *w / nw));
            u64 sum[4] = {0};
            for (int sy = y0; sy < y1; sy++)
                for (int sx = x0; sx < x1; sx++) {
                    const u8 *p = rgba + ((usize)sy * (usize)*w + (usize)sx) * 4;
                    for (int c = 0; c < 4; c++) sum[c] += p[c];
                }
            u64 n = (u64)(y1 - y0) * (u64)(x1 - x0);
            u8 *o = out + ((usize)y * (usize)nw + (usize)x) * 4;
            for (int c = 0; c < 4; c++) o[c] = (u8)((sum[c] + n / 2) / n);
        }
    }
    free(rgba);
    *w = nw;
    *h = nh;
    return out;
}

// Premultiplied pixels cut to the largest circle inside them, its edge smoothed.
void image_round(u8 *rgba, int w, int h) {
    f32 cx = (f32)w / 2, cy = (f32)h / 2, r = (f32)MIN(w, h) / 2;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            f32 dx = (f32)x + 0.5f - cx, dy = (f32)y + 0.5f - cy;
            f32 cover = CLAMP(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f);
            u8 *p = rgba + ((usize)y * (usize)w + (usize)x) * 4;
            for (int c = 0; c < 4; c++) p[c] = (u8)((f32)p[c] * cover + 0.5f);
        }
}

// --- the job ------------------------------------------------------------------------------------

typedef struct Body {
    ByteBuf buf;
    bool over;
} Body;

static void body_add(void *user, Str bytes) {
    Body *b = user;
    if (b->over) return;
    if (b->buf.len + bytes.len > IMAGE_MAX_BYTES) {
        b->over = true;
        return;
    }
    array_append(&b->buf, (const u8 *)bytes.ptr, bytes.len);
}

// The file at url, following a few redirects. False when it cannot be had whole.
static bool download(Arena *arena, Str url, Body *body) {
    for (int hop = 0; hop <= IMAGE_REDIRECTS; hop++) {
        if (!image_url_allowed(url)) return false;
        HttpHeader headers[] = {{S("User-Agent"), S("rev")},
                                {S("Accept"), S("image/*, */*;q=0.5")}};
        HttpRequest req = {.method = "GET",
                           .url = url,
                           .headers = headers,
                           .header_count = ARRAY_LEN(headers),
                           .body_limit = IMAGE_MAX_BYTES + 1,
                           .idle_timeout_ms = IMAGE_TIMEOUT_MS + 1000};
        array_clear(&body->buf);
        body->over = false;
        u64 deadline = os_now_ns() + (u64)IMAGE_TIMEOUT_MS * 1000000ull;
        HttpCall *call = http_start(&req, NULL, NULL);
        bool stopped = false;
        while (http_poll(call, body_add, body)) {
            if (os_now_ns() > deadline || atomic_load(&g_quit)) {
                stopped = true;
                break;
            }
            os_sleep_ms(2);
        }
        int status = http_status(call);
        bool whole = !stopped && !http_error(call) && !body->over;
        Str location = S("");
        if (whole && status >= 300 && status < 400 && http_header(call, "location", &location))
            location = image_redirect(arena, url, location);
        http_free(call);
        if (!whole) return false;
        if (status == 200) return body->buf.len > 0;
        if (!location.len) return false;
        url = location;
    }
    return false;
}

static void load_done(void *arg);

bool image_is_svg(Str data) {
    Str head = str_sub(data, 0, MIN(data.len, 512));
    while (head.len && (u8)head.ptr[0] <= ' ') head = str_sub(head, 1, head.len);
    return str_starts_with(head, S("<svg")) ||
           (str_starts_with(head, S("<?xml")) && str_find(head, S("<svg")) != STR_NPOS);
}

static void load_run(void *arg) {
    ImageJob *j = arg;
    if (!atomic_load(&g_quit)) {
        Arena *a = arena_new(KB(16));
        Str data = S("");
        Body body = {0};
        bool from_disk = os_read_file(a, j->path, &data) && data.len;
        if (!from_disk && download(a, str_from_cstr(j->url), &body))
            data = (Str){(const char *)body.buf.items, body.buf.len};
        int w = 0, h = 0;
        u8 *rgba = data.len ? platform_decode_image(data, &w, &h) : NULL;
        if (rgba && (w <= 0 || h <= 0 || (i64)w * h > IMAGE_MAX_PIXELS)) {
            free(rgba);
            rgba = NULL;
        }
        if (rgba) {
            // Kept only once it is known to be a picture.
            if (!from_disk && os_make_dir(j->dir)) os_write_file(j->path, data);
            j->natural_w = w;
            j->natural_h = h;
            // An SVG is drawn at twice its size, to stay sharp: its own size is half of that.
            if (image_is_svg(data)) j->natural_w = MAX(w / 2, 1), j->natural_h = MAX(h / 2, 1);
            rgba = image_shrink(rgba, &w, &h, j->max_side);
            if (j->round) image_round(rgba, w, h);
            j->rgba = rgba;
            j->w = w;
            j->h = h;
        } else if (from_disk) {
            os_remove_file(j->path); // not a picture: asked for again next time
        }
        array_free(&body.buf);
        arena_free(a);
    }
    pool_post_main(g.pool, load_done, j);
}

static ImageSlot *slot_of(u64 key) {
    for (u32 i = 0; i < IMAGE_SLOTS; i++)
        if (g_slots[i].state != IMG_EMPTY && g_slots[i].key == key) return &g_slots[i];
    return NULL;
}

static void slot_clear(ImageSlot *s) {
    if (s->state == IMG_READY) {
        gfx_texture_free(g.r, s->image.texture);
        g_bytes -= (u64)s->image.pixels_w * (u64)s->image.pixels_h * 4;
    }
    *s = (ImageSlot){0};
}

// The least recently used slot that is not loading, other than keep.
static ImageSlot *slot_oldest(const ImageSlot *keep, bool ready_only) {
    ImageSlot *best = NULL;
    for (u32 i = 0; i < IMAGE_SLOTS; i++) {
        ImageSlot *s = &g_slots[i];
        if (s == keep || s->state == IMG_LOADING || s->state == IMG_EMPTY) continue;
        if (ready_only && s->state != IMG_READY) continue;
        if (!best || s->used < best->used) best = s;
    }
    return best;
}

static void load_done(void *arg) {
    ImageJob *j = arg;
    g_loading--;
    ImageSlot *s = slot_of(j->key);
    if (s && s->state == IMG_LOADING) {
        if (j->rgba) {
            s->state = IMG_READY;
            s->image = (Image){.texture = gfx_texture_new(g.r, j->rgba, j->w, j->h),
                               .width = j->natural_w,
                               .height = j->natural_h,
                               .pixels_w = j->w,
                               .pixels_h = j->h};
            g_bytes += (u64)j->w * (u64)j->h * 4;
            while (g_bytes > IMAGE_BUDGET) {
                ImageSlot *old = slot_oldest(s, true);
                if (!old) break;
                slot_clear(old);
            }
            // What is laid out around it changes: heights kept for Markdown are stale.
            md_cache_clear();
        } else {
            s->state = IMG_FAILED;
        }
    }
    free(j->rgba);
    free(j);
    g.dirty = true;
}

// The picture known by url (which names its file on disk), downloaded from `from`. One that
// failed is tried again when the address to download it from has changed: a signed address
// that had expired, renewed.
static const Image *image_get(Str url, Str from, bool round, int max_side) {
    if (!url.len) return NULL;
    u64 key = str_hash(url) ^ (round ? 0x5bd1e9955bd1e995ull : 0);
    key |= 1;
    u64 fetch = str_hash(from);
    ImageSlot *s = slot_of(key);
    u64 now = os_now_ns();
    if (s) {
        s->used = now;
        if (s->state != IMG_FAILED || s->fetch == fetch) {
            return s->state == IMG_READY ? &s->image : NULL;
        }
    }
    // Downloads wait on the network in the pool's threads: a few at a time, so that git and
    // the diffs still find threads free. The others are asked for again in a later pass.
    u32 most = CLAMP(pool_thread_count(g.pool) / 2, 1, 4);
    if (g_loading >= most || atomic_load(&g_quit)) return NULL;
    ImageSlot *free_slot = s;
    for (u32 i = 0; i < IMAGE_SLOTS && !free_slot; i++)
        if (g_slots[i].state == IMG_EMPTY) free_slot = &g_slots[i];
    if (!free_slot) {
        free_slot = slot_oldest(NULL, false);
        if (!free_slot) return NULL;
        slot_clear(free_slot);
    }
    *free_slot = (ImageSlot){.key = key, .state = IMG_LOADING, .used = now, .fetch = fetch};
    if (!image_url_allowed(from)) {
        free_slot->state = IMG_FAILED;
        return NULL;
    }
    ImageJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->key = key;
    j->round = round;
    j->max_side = max_side;
    copy_str(j->url, sizeof j->url, from);
    snprintf(j->dir, sizeof j->dir, "%s/images", g.data_dir);
    snprintf(j->path, sizeof j->path, "%s/%016llx", j->dir, (unsigned long long)key);
    g_loading++;
    pool_submit_named(g.pool, "Images", load_run, j);
    return NULL;
}

// --- for the views ------------------------------------------------------------------------------

const Image *image_find(Str url) {
    return image_get(url, image_source(url), false, IMAGE_MAX_SIDE);
}

void image_draw(const Image *im, RectF r) {
    if (!g.painting || !im) return;
    gfx_image(g.r, im->texture, (RectF){roundf(r.x), roundf(r.y), roundf(r.w), roundf(r.h)});
}

f32 avatar_draw(Str login, f32 x, f32 y, f32 size) {
    Str url = avatar_url(g.frame, CS(g.api_base), login, AVATAR_PIXELS);
    const Image *im = url.len ? image_get(url, url, true, AVATAR_PIXELS) : NULL;
    if (!g.painting) return size;
    RectF r = {roundf(x), roundf(y), roundf(size), roundf(size)};
    if (im) {
        image_draw(im, r);
    } else {
        // Until it arrives, or when there is none: a circle with the first letter.
        draw_box(r, T.raised, r.w / 2, MAX(1, px(1)), T.border);
        Str first = login.len ? str_sub(login, 0, 1) : S("?");
        f32 tw = text_w(F_SMALL, first);
        draw_text(F_SMALL, first, r.x + (r.w - tw) / 2, r.y + (r.h - fm(F_SMALL).line_height) / 2,
                  T.dim);
    }
    return size;
}

void images_shutdown(void) {
    atomic_store(&g_quit, true);
}
