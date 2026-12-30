// ui: the theme, text and icon drawing, the widgets, text fields and Markdown.
#include "app/app.h"

#include "base/svg.h"
#include "base/utf8.h"
#include "text/markdown.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

Theme T;

// rev-dark and rev-light. The dark one has the colors of One Dark; the tints of a diff's
// lines are the theme's green and red laid thinly over its background.
bool theme_dark(void) {
    return T.bg.r + T.bg.g + T.bg.b < 1.5f;
}

void theme_set(bool dark) {
    if (dark) {
        T = (Theme){
            .bg = color_rgb(0x282c33),
            .panel = color_rgb(0x2f343e),
            .raised = color_rgb(0x363c46),
            .border = color_rgb(0x464b57),
            .text = color_rgb(0xacb2be),
            .dim = color_rgb(0x878a98),
            .faint = color_rgb(0x5d636f),
            .accent = color_rgb(0x74ade8),
            .on_accent = color_rgb(0x1e2127),
            .sel = color_rgb(0x3a4b5e),
            .hover = color_rgb(0x2c313a),
            .green = color_rgb(0xa1c181),
            .red = color_rgb(0xd07277),
            .purple = color_rgb(0xb477cf),
            .yellow = color_rgb(0xdec184),
            .blue = color_rgb(0x74ade8),
            .orange = color_rgb(0xbf956a),
            .on_yellow = color_rgb(0x1a1300),
            .knob = color_rgb(0xffffff),
            .add_bg = color_rgb(0x39413e),
            .del_bg = color_rgb(0x40363d),
            .add_word = color_rgb(0x52604e),
            .del_word = color_rgb(0x63444b),
            .hunk_bg = color_rgb(0x2f343e),
            .input = color_rgb(0x21252b),
            .code_bg = color_rgb(0x23272e),
            .shadow = {0, 0, 0, 0.45f},
            .syn_keyword = color_rgb(0xb477cf),
            .syn_string = color_rgb(0xa1c181),
            .syn_comment = color_rgb(0x5d636f),
            .syn_number = color_rgb(0xbf956a),
            .syn_type = color_rgb(0x6eb4bf),
            .syn_func = color_rgb(0x73ade9),
        };
    } else {
        T = (Theme){
            .bg = color_rgb(0xfafafa),
            .panel = color_rgb(0xeceef1),
            .raised = color_rgb(0xffffff),
            .border = color_rgb(0xd0d2d5),
            .text = color_rgb(0x24292e),
            .dim = color_rgb(0x6b737c),
            .faint = color_rgb(0x9ca0a8),
            .accent = color_rgb(0x1d6fe0),
            .on_accent = color_rgb(0xffffff),
            .sel = color_rgb(0xcadcf8),
            .hover = color_rgb(0xf0f0f0),
            .green = color_rgb(0x2a9d4a),
            .red = color_rgb(0xd03a3a),
            .purple = color_rgb(0x7048e8),
            .yellow = color_rgb(0xb7791f),
            .blue = color_rgb(0x1d6fe0),
            .orange = color_rgb(0xe67700),
            .on_yellow = color_rgb(0x1a1300),
            .knob = color_rgb(0xffffff),
            .add_bg = color_rgb(0xe3f1e6),
            .del_bg = color_rgb(0xf8e3e3),
            .add_word = color_rgb(0xbbdec4),
            .del_word = color_rgb(0xf0bfbf),
            .hunk_bg = color_rgb(0xeceef1),
            .input = color_rgb(0xffffff),
            .code_bg = color_rgb(0xf0f1f3),
            .shadow = {0, 0, 0, 0.25f},
            .syn_keyword = color_rgb(0xa626a4),
            .syn_string = color_rgb(0x50a14f),
            .syn_comment = color_rgb(0x9ca0a8),
            .syn_number = color_rgb(0x986801),
            .syn_type = color_rgb(0xc18401),
            .syn_func = color_rgb(0x4078f2),
        };
    }
}

f32 px(f32 points) {
    return roundf(points * g.scale);
}

FontMetrics fm(int font) {
    return fontset_metrics(g.fonts[font]);
}

// Text given to the shaper must be valid UTF-8 without line breaks.
static Str clean(Str s) {
    bool ok = utf8_valid(s);
    for (usize i = 0; ok && i < s.len; i++)
        if ((u8)s.ptr[i] < 32) ok = false;
    if (ok) return s;
    Str v = utf8_sanitize(g.frame, s);
    char *c = arena_push(g.frame, v.len + 1, 1);
    for (usize i = 0; i < v.len; i++) c[i] = (u8)v.ptr[i] < 32 ? ' ' : v.ptr[i];
    return (Str){c, v.len};
}

f32 text_w(int font, Str s) {
    if (!s.len) return 0;
    return fontset_shape(g.fonts[font], clean(s))->width;
}

static f32 text_w_style(int font, Str s, u32 style) {
    if (!s.len) return 0;
    return fontset_shape_styled(g.fonts[font], clean(s), style)->width;
}

// Measured in the style it is drawn in: bold text is wider than regular.
Str text_fit_style(int font, Str s, f32 room, u32 style) {
    s = clean(s);
    if (text_w_style(font, s, style) <= room) return s;
    Str dots = S("\xe2\x80\xa6");
    room -= text_w_style(font, dots, style);
    if (room <= 0) return S("");
    usize lo = 0, hi = s.len;
    while (lo < hi) {
        usize mid = lo + (hi - lo + 1) / 2;
        usize m = mid;
        while (m > 0 && m < s.len && (s.ptr[m] & 0xc0) == 0x80) m--;
        if (text_w_style(font, str_sub(s, 0, m), style) <= room)
            lo = mid;
        else
            hi = mid - 1;
    }
    while (lo > 0 && lo < s.len && (s.ptr[lo] & 0xc0) == 0x80) lo--;
    while (lo > 0 && s.ptr[lo - 1] == ' ') lo--;
    return str_concat(g.frame, str_sub(s, 0, lo), dots);
}

Str text_fit(int font, Str s, f32 room) {
    return text_fit_style(font, s, room, FONT_REGULAR);
}

Str text_fit_bold(int font, Str s, f32 room) {
    return text_fit_style(font, s, room, FONT_BOLD);
}

f32 draw_text_style(int font, Str s, f32 x, f32 y, Color c, u32 style) {
    if (!s.len) return x;
    s = clean(s);
    FontSet *fs = g.fonts[font];
    const ShapedLine *line = fontset_shape_styled(fs, s, style);
    if (!g.painting) return x + line->width;
    f32 baseline = y + fontset_metrics(fs).baseline;
    for (u32 i = 0; i < line->count; i++) {
        const ShapedGlyph *gl = &line->glyphs[i];
        f32 gx = x + gl->x;
        f32 whole = floorf(gx);
        u32 bin = (u32)((gx - whole) * FONT_SUBPIXEL_BINS + 0.5f);
        if (bin >= FONT_SUBPIXEL_BINS) {
            bin = 0;
            whole += 1;
        }
        AtlasGlyph ag = fontset_glyph(fs, gl->font, gl->glyph_id, bin);
        if (ag.w == 0) continue;
        gfx_glyph(g.r, whole + (f32)ag.left, roundf(baseline + gl->y) - (f32)ag.top, (f32)ag.w,
                  (f32)ag.h, (f32)ag.x, (f32)ag.y, c, ag.color);
    }
    return x + line->width;
}

f32 draw_text(int font, Str s, f32 x, f32 y, Color c) {
    return draw_text_style(font, s, x, y, c, FONT_REGULAR);
}

f32 draw_text_bold(int font, Str s, f32 x, f32 y, Color c) {
    return draw_text_style(font, s, x, y, c, FONT_BOLD);
}

void draw_rect(RectF r, Color c) {
    if (g.painting && r.w > 0 && r.h > 0) gfx_rect(g.r, r, c);
}

void draw_box(RectF r, Color fill, f32 radius, f32 border, Color border_color) {
    if (g.painting && r.w > 0 && r.h > 0)
        gfx_rect_styled(g.r, r, fill, radius, border, border_color);
}

// --- clipping -----------------------------------------------------------------------------

static RectF clip_now(void) {
    if (!g.clip_count) return (RectF){0, 0, (f32)g.w, (f32)g.h};
    f32 *c = g.clip_stack[g.clip_count - 1];
    return (RectF){c[0], c[1], c[2], c[3]};
}

void clip_push(RectF r) {
    RectF p = clip_now();
    f32 x0 = MAX(r.x, p.x), y0 = MAX(r.y, p.y);
    f32 x1 = MIN(r.x + r.w, p.x + p.w), y1 = MIN(r.y + r.h, p.y + p.h);
    RectF c = {x0, y0, MAX(0, x1 - x0), MAX(0, y1 - y0)};
    ASSERT(g.clip_count < ARRAY_LEN(g.clip_stack));
    f32 *s = g.clip_stack[g.clip_count++];
    s[0] = c.x, s[1] = c.y, s[2] = c.w, s[3] = c.h;
    if (g.painting) gfx_clip(g.r, &c);
}

void clip_pop(void) {
    ASSERT(g.clip_count > 0);
    g.clip_count--;
    if (!g.painting) return;
    if (g.clip_count) {
        RectF c = clip_now();
        gfx_clip(g.r, &c);
    } else {
        gfx_clip(g.r, NULL);
    }
}

bool clip_visible(f32 y, f32 h) {
    RectF c = clip_now();
    return y + h >= c.y && y <= c.y + c.h;
}

bool clip_visible_x(f32 x, f32 w) {
    RectF c = clip_now();
    return x + w >= c.x && x <= c.x + c.w;
}

// --- icons ----------------------------------------------------------------------------------

#define SVG_OPEN                                                                                   \
    "<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" "       \
    "stroke-linecap=\"round\" stroke-linejoin=\"round\">"
#define SVG(body) SVG_OPEN body "</svg>"
#define DOT(x, y, r) "<circle cx=\"" #x "\" cy=\"" #y "\" r=\"" #r "\"/>"
#define FILLED(x, y, r)                                                                            \
    "<circle cx=\"" #x "\" cy=\"" #y "\" r=\"" #r "\" fill=\"currentColor\" stroke=\"none\"/>"
#define P(d) "<path d=\"" d "\"/>"

static const char *const k_icons[IC_COUNT] = {
    [IC_PULL] = SVG(DOT(6, 5.5, 2.5) DOT(6, 18.5, 2.5) DOT(18, 18.5, 2.5) P("M6 8V16")
                        P("M18 16V10.5C18 8.5 17 7.5 15 7.5H12.5") P("M14.5 5L12 7.5L14.5 10")),
    [IC_MERGED] = SVG(DOT(6, 5.5, 2.5) DOT(6, 18.5, 2.5) DOT(18, 12, 2.5) P("M6 8V16")
                          P("M6 8C6 12 10 12 15.5 12")),
    [IC_PULL_CLOSED] = SVG(DOT(6, 5.5, 2.5) DOT(6, 18.5, 2.5) DOT(18, 18.5, 2.5) P("M6 8V16")
                               P("M18 16V12.5") P("M15.5 4L20.5 9") P("M20.5 4L15.5 9")),
    [IC_DRAFT] = SVG(DOT(6, 5.5, 2.5) DOT(6, 18.5, 2.5) DOT(18, 18.5, 2.5) P("M6 8V16")
                         P("M18 12V12.2") P("M18 8V8.2") P("M18 4V4.2")),
    [IC_ISSUE] = SVG(DOT(12, 12, 8.5) FILLED(12, 12, 2)),
    [IC_ISSUE_CLOSED] = SVG(DOT(12, 12, 8.5) P("M8.2 12.4L10.9 15.1L15.8 9.4")),
    [IC_COMMENT] = SVG(P("M4 5H20V16H11.5L7.5 20V16H4Z")),
    [IC_CHECK] = SVG(P("M4.5 12.5L9.5 17.5L19.5 7")),
    [IC_X] = SVG(P("M6 6L18 18") P("M18 6L6 18")),
    [IC_DOT] = SVG(FILLED(12, 12, 5)),
    [IC_CLOUD] = SVG(P("M7 18.5A4.2 4.2 0 0 1 6.6 10.1A5.6 5.6 0 0 1 17.4 9.6A4.5 4.5 0 0 1 17.5 "
                       "18.5Z")),
    [IC_INBOX] = SVG(P("M3.5 13L6.5 5H17.5L20.5 13V19H3.5Z") P("M3.5 13H9A3 3 0 0 0 15 13H20.5")),
    [IC_CLOCK] = SVG(DOT(12, 12, 8.5) P("M12 7V12L15.5 14")),
    [IC_CHEV_RIGHT] = SVG(P("M9 6L15 12L9 18")),
    [IC_CHEV_DOWN] = SVG(P("M6 9L12 15L18 9")),
    [IC_PLUS] = SVG(P("M12 5V19") P("M5 12H19")),
    [IC_SEARCH] = SVG(DOT(11, 11, 6.5) P("M16 16L20.5 20.5")),
    [IC_FILE] = SVG(P("M6 3.5H14L18.5 8V20.5H6Z") P("M14 3.5V8H18.5")),
    [IC_FOLDER] = SVG(P("M3.5 6H10L12 8.5H20.5V19H3.5Z")),
    [IC_BACK] = SVG(P("M19 12H5") P("M11 6L5 12L11 18")),
    [IC_FORWARD] = SVG(P("M5 12H19") P("M13 6L19 12L13 18")),
    [IC_MENTION] = SVG(DOT(12, 12, 3.8) P("M15.8 8.5V13.5A2.6 2.6 0 0 0 21 13.5V12A9 9 0 1 0 "
                                          "16.5 19.8")),
    [IC_EYE] = SVG(P("M2.5 12A11.5 11.5 0 0 1 21.5 12A11.5 11.5 0 0 1 2.5 12Z") DOT(12, 12, 3)),
    [IC_COMMIT] = SVG(DOT(12, 12, 3.5) P("M3 12H8.5") P("M15.5 12H21")),
    [IC_BRANCH] = SVG(DOT(7, 6, 2.5) DOT(7, 18, 2.5) DOT(17, 6, 2.5) P("M7 8.5V15.5")
                          P("M17 8.5C17 12.5 8 11.5 7 15.5")),
    [IC_SETTINGS] =
        SVG(P("M4 7H13") P("M19 7H20") P("M4 17H5") P("M11 17H20") DOT(16, 7, 2.6) DOT(8, 17, 2.6)),
    [IC_REPO] = SVG(P("M5 5.5A2 2 0 0 1 7 3.5H19V16.5H7A2 2 0 0 0 7 20.5H19") P("M5 5.5V18.5")),
    [IC_DOTS] = SVG(FILLED(5.5, 12, 1.7) FILLED(12, 12, 1.7) FILLED(18.5, 12, 1.7)),
    [IC_DIFF] = SVG(P("M12 4.5V12.5") P("M8 8.5H16") P("M8 18.5H16")),
    [IC_WARN] = SVG(P("M12 4L21 20H3Z") P("M12 10V14.5") P("M12 17.2V17.4")),
    [IC_AGENT] = SVG(P("M12 3L14 10L21 12L14 14L12 21L10 14L3 12L10 10Z")),
    [IC_REFRESH] = SVG(P("M19 12A7 7 0 1 1 16.9 7") P("M17.5 3V7.5H13")),
    [IC_PENCIL] = SVG(P("M5 19L6 15L16 5L19 8L9 18Z")),
    [IC_FOLLOW] = SVG(DOT(12, 12, 6.5) DOT(12, 12, 1.5) P("M12 2.5V5.5") P("M12 18.5V21.5")
                          P("M2.5 12H5.5") P("M18.5 12H21.5")),
    [IC_AGENTS] = SVG(DOT(12, 5.2, 2.2) DOT(5, 18.8, 2.2) DOT(12, 18.8, 2.2) DOT(19, 18.8, 2.2)
                          P("M12 7.4V16.6") P("M5 16.6V12H19V16.6")),
    [IC_BOLT] = SVG(P("M13.5 3L4.5 13.5H11.5L10.5 21L19.5 10.5H12.5Z")),
    [IC_COPY] = SVG(P("M8.5 8.5H19.5V19.5H8.5Z") P("M15.5 8.5V4.5H4.5V15.5H8.5")),
    [IC_SEND] = SVG(P("M12 19V5.5") P("M6 11.5L12 5.5L18 11.5")),
    [IC_STOP] = SVG("<path d=\"M7 7H17V17H7Z\" fill=\"currentColor\"/>"),
    [IC_SMILE] =
        SVG(DOT(12, 12, 8.5) FILLED(9, 10, 1.2) FILLED(15, 10, 1.2) P("M8.5 14A4 4 0 0 0 15.5 14")),
    [IC_TEAM] = SVG(DOT(9, 8, 3) DOT(17, 9, 2.5) P("M3 19.5C3 16 5.7 13.5 9 13.5S15 16 15 19.5")
                        P("M16 13.6C18.8 13.6 21 15.6 21 18.5")),
    [IC_MOON] = SVG(P("M20 14.5A8.5 8.5 0 1 1 9.5 4A6.5 6.5 0 0 0 20 14.5Z")),
    [IC_ARCHIVE] = SVG(P("M3.5 5H20.5V9H3.5Z") P("M5 9V19.5H19V9") P("M10 13.5H14")),
};

typedef struct IconSlot {
    u16 icon, size;
    AtlasGlyph glyph;
} IconSlot;
static IconSlot g_icon_cache[128];
static u32 g_icon_count, g_icon_generation = UINT32_MAX;

void draw_icon(Icon icon, f32 x, f32 y, f32 size, Color c) {
    if (!g.painting || icon == IC_NONE || !k_icons[icon]) return;
    int sz = (int)roundf(size);
    if (sz < 4) return;
    u32 gen = fontset_atlas_generation(g.fonts[F_UI]);
    if (gen != g_icon_generation) {
        g_icon_generation = gen;
        g_icon_count = 0;
    }
    AtlasGlyph ag = {0};
    bool found = false;
    for (u32 i = 0; i < g_icon_count; i++)
        if (g_icon_cache[i].icon == icon && g_icon_cache[i].size == sz) {
            ag = g_icon_cache[i].glyph;
            found = true;
            break;
        }
    if (!found) {
        usize n = (usize)sz * (usize)sz;
        u8 *alpha = malloc(n), *rgba = malloc(n * 4);
        ASSERT(alpha && rgba);
        svg_render(str_from_cstr(k_icons[icon]), sz, alpha);
        for (usize i = 0; i < n; i++) memset(rgba + i * 4, alpha[i], 4);
        ag = fontset_add_image(g.fonts[F_UI], rgba, sz, sz);
        free(alpha);
        free(rgba);
        if (g_icon_count == ARRAY_LEN(g_icon_cache)) g_icon_count = 0;
        g_icon_cache[g_icon_count++] = (IconSlot){(u16)icon, (u16)sz, ag};
    }
    if (ag.w) gfx_glyph(g.r, roundf(x), roundf(y), (f32)ag.w, (f32)ag.h, ag.x, ag.y, c, false);
}

// --- the logo (assets/logo.svg): three colors, so three layers of coverage -------------------

#define LOGO_HEAD "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 256 256\">"
#define LOGO_STROKE                                                                                \
    "<g fill=\"none\" stroke=\"#fff\" stroke-width=\"16\" stroke-linecap=\"round\" "               \
    "stroke-linejoin=\"round\">"
#define LOGO_FORK                                                                                  \
    "<path d=\"M60 84C108 84 108 128 152 128\"/><path d=\"M60 172C108 172 108 128 152 128\"/>"
#define LOGO_STEM "<path d=\"M152 128H196\"/>"
static const struct {
    const char *svg;
    u8 r, g, b;
} k_logo[] = {
    {LOGO_HEAD "<rect width=\"256\" height=\"256\" rx=\"56\" fill=\"#171A20\"/></svg>", 0x17, 0x1a,
     0x20},
    {LOGO_HEAD LOGO_STROKE LOGO_FORK "</g></svg>", 0xe8, 0xeb, 0xf0},
    {LOGO_HEAD LOGO_STROKE LOGO_STEM "</g></svg>", 0x5a, 0xa9, 0xff},
};

void logo_render(int size, u8 *rgba, bool premultiplied) {
    usize n = (usize)size * (usize)size;
    u8 *cov = malloc(n);
    ASSERT(cov);
    f32 *acc = calloc(n * 4, sizeof *acc); // premultiplied, 0 to 1
    ASSERT(acc);
    for (u32 l = 0; l < ARRAY_LEN(k_logo); l++) {
        svg_render(str_from_cstr(k_logo[l].svg), size, cov);
        for (usize i = 0; i < n; i++) {
            f32 a = (f32)cov[i] / 255.0f;
            f32 *px4 = acc + i * 4;
            px4[0] = (f32)k_logo[l].r / 255.0f * a + px4[0] * (1 - a);
            px4[1] = (f32)k_logo[l].g / 255.0f * a + px4[1] * (1 - a);
            px4[2] = (f32)k_logo[l].b / 255.0f * a + px4[2] * (1 - a);
            px4[3] = a + px4[3] * (1 - a);
        }
    }
    for (usize i = 0; i < n; i++) {
        f32 a = acc[i * 4 + 3], k = premultiplied || a <= 0 ? 1 : 1 / a;
        for (int c = 0; c < 3; c++)
            rgba[i * 4 + c] = (u8)(MIN(1.0f, acc[i * 4 + c] * k) * 255.0f + 0.5f);
        rgba[i * 4 + 3] = (u8)(a * 255.0f + 0.5f);
    }
    free(cov);
    free(acc);
}

// The strokes of the logo alone, filling the square: black, with their coverage as alpha. What a
// menu bar wants of an icon: a shape it colors itself.
void logo_glyph(int size, u8 *rgba) {
    static const char svg[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"44 44 168 168\">" LOGO_STROKE
            LOGO_FORK LOGO_STEM "</g></svg>";
    usize n = (usize)size * (usize)size;
    u8 *cov = malloc(n);
    ASSERT(cov);
    svg_render(str_from_cstr(svg), size, cov);
    for (usize i = 0; i < n; i++) {
        rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 0;
        rgba[i * 4 + 3] = cov[i];
    }
    free(cov);
}

// The logo as an application icon: macOS draws icons edge to edge, and its own leave a margin
// around the rounded square, hence the scale; a soft shadow sits under it. Straight alpha.
#define ICON_TILE 0.804f
void logo_icon(int size, u8 *rgba) {
    int inner = (int)roundf((f32)size * ICON_TILE), off = (size - inner) / 2;
    u8 *tile = malloc((usize)inner * (usize)inner * 4);
    ASSERT(tile);
    logo_render(inner, tile, true);
    const f32 half = ICON_TILE / 2, radius = 56.0f / 256 * ICON_TILE;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            // How far outside the square, moved down a little, in units of the icon.
            f32 px_ = ((f32)x + 0.5f) / (f32)size, py_ = ((f32)y + 0.5f) / (f32)size;
            f32 qx = fabsf(px_ - 0.5f) - half + radius, qy = fabsf(py_ - 0.512f) - half + radius;
            f32 ox = MAX(qx, 0), oy = MAX(qy, 0), in = MAX(qx, qy);
            f32 dist = sqrtf(ox * ox + oy * oy) + MIN(in, 0) - radius;
            f32 shadow = 0.30f * CLAMP(1 - dist / 0.03f, 0, 1);
            f32 c[4] = {0, 0, 0, shadow}; // premultiplied
            int tx = x - off, ty = y - off;
            if (tx >= 0 && ty >= 0 && tx < inner && ty < inner) {
                const u8 *t = tile + ((usize)ty * (usize)inner + (usize)tx) * 4;
                f32 a = (f32)t[3] / 255.0f;
                for (int k = 0; k < 3; k++) c[k] = (f32)t[k] / 255.0f;
                c[3] = a + shadow * (1 - a);
            }
            u8 *out = rgba + ((usize)y * (usize)size + (usize)x) * 4;
            for (int k = 0; k < 3; k++)
                out[k] = c[3] > 0 ? (u8)(MIN(1.0f, c[k] / c[3]) * 255.0f + 0.5f) : 0;
            out[3] = (u8)(c[3] * 255.0f + 0.5f);
        }
    free(tile);
}

void draw_logo(f32 x, f32 y, f32 size) {
    static u32 texture;
    static int made;
    int sz = (int)roundf(size);
    if (!g.painting || sz < 8) return;
    if (made != sz) {
        if (texture) gfx_texture_free(g.r, texture);
        u8 *rgba = malloc((usize)sz * (usize)sz * 4);
        ASSERT(rgba);
        logo_render(sz, rgba, true);
        texture = gfx_texture_new(g.r, rgba, sz, sz);
        free(rgba);
        made = sz;
    }
    gfx_image(g.r, texture, (RectF){roundf(x), roundf(y), (f32)sz, (f32)sz});
}

// --- small things ------------------------------------------------------------------------------

u64 hash_cstr(const char *s) {
    return str_hash(str_from_cstr(s));
}

u64 ui_id(const char *name, u64 salt) {
    return (hash_cstr(name) ^ hash_u64(salt + 0x9e3779b97f4a7c15ull)) | 1;
}

void copy_str(char *out, usize cap, Str s) {
    usize n = MIN(s.len, cap - 1);
    while (n > 0 && n < s.len && ((u8)s.ptr[n] & 0xc0) == 0x80) n--;
    memcpy(out, s.ptr, n);
    out[n] = 0;
}

const char *fmt(const char *format, ...) {
    va_list ap, ap2;
    va_start(ap, format);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, format, ap);
    va_end(ap);
    char *out = arena_push(g.frame, (usize)n + 1, 1);
    vsnprintf(out, (usize)n + 1, format, ap2);
    va_end(ap2);
    return out;
}

Str sfmt(const char *format, ...) {
    va_list ap, ap2;
    va_start(ap, format);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, format, ap);
    va_end(ap);
    char *out = arena_push(g.frame, (usize)n + 1, 1);
    vsnprintf(out, (usize)n + 1, format, ap2);
    va_end(ap2);
    return (Str){out, (usize)n};
}

const char *time_ago(i64 t) {
    if (t <= 0) return "";
    i64 d = g.now - t;
    if (d < 60) return "now";
    if (d < 3600) return fmt("%dm", (int)(d / 60));
    if (d < 86400) return fmt("%dh", (int)(d / 3600));
    if (d < 86400 * 14) return fmt("%dd", (int)(d / 86400));
    time_t tt = (time_t)t;
    struct tm tmv;
    localtime_r(&tt, &tmv);
    char buf[32];
    strftime(buf, sizeof buf, d < 86400 * 300 ? "%b %e" : "%b %Y", &tmv);
    return fmt("%s", buf);
}

void ui_toast(const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vsnprintf(g.toast, sizeof g.toast, format, ap);
    va_end(ap);
    g.toast_until_ns = g.now_ns + 3500000000ull;
    g.dirty = true;
}

static bool in_clip(f32 x, f32 y) {
    return rect_contains(clip_now(), x, y);
}

bool ui_hover(RectF r) {
    return rect_contains(r, g.mx, g.my) && in_clip(g.mx, g.my);
}

void ui_use(void) {
    g.ev_used = true;
}

bool ui_click_button(RectF r, u32 button) {
    if (g.ev.kind != EV_MOUSE_DOWN || g.ev_used || g.ev.button != button) return false;
    if (!rect_contains(r, g.ev.x, g.ev.y) || !in_clip(g.ev.x, g.ev.y)) return false;
    g.ev_used = true;
    return true;
}

bool ui_click(RectF r) {
    return ui_click_button(r, 1);
}

static bool key_matches(u32 key, u32 mods) {
    if (g.ev.kind != EV_KEY_DOWN || g.ev_used) return false;
    if (g.ev.key == key && g.ev.mods == mods) return true;
    return g.ev.key_char && g.ev.key_char == key && (g.ev.mods & ~(u32)MOD_SHIFT) == mods;
}

bool ui_key_any_focus(u32 key, u32 mods) {
    if (!key_matches(key, mods)) return false;
    g.ev_used = true;
    return true;
}

bool ui_key(u32 key, u32 mods) {
    // A field takes the plain keys; chords with Cmd still reach the actions.
    if (g.focus && !(mods & MOD_CMD)) return false;
    return ui_key_any_focus(key, mods);
}

void ui_focus(u64 id) {
    g.focus_next = id;
    g.focus_req = true;
}

void ui_tip(RectF r, const char *text) {
    if (!ui_hover(r)) return;
    snprintf(g.tooltip, sizeof g.tooltip, "%s", text);
    g.tip_x = g.mx, g.tip_y = r.y + r.h + px(6);
}

// A scrollbar lies along the right edge of r, or along its bottom when the content is wider
// than r instead of taller. `room` is the side of r the content scrolls along.
static bool scroll_has_bar(f32 room, f32 content) {
    return content > room + 1;
}

static f32 scroll_thumb_len(f32 room, f32 content) {
    return MIN(room, MAX(px(24), room * room / content));
}

static RectF scroll_thumb(RectF r, f32 content, f32 scroll, bool sideways) {
    f32 room = sideways ? r.w : r.h;
    f32 thick = px(6), len = scroll_thumb_len(room, content);
    f32 at = (room - len) * scroll / (content - room);
    return sideways ? (RectF){r.x + at, r.y + r.h - thick - px(2), len, thick}
                    : (RectF){r.x + r.w - thick - px(2), r.y + at, thick, len};
}

// Where the thumb is taken: wider than what is drawn, out to the edge.
static RectF scroll_grip(RectF thumb, bool sideways) {
    return sideways ? (RectF){thumb.x, thumb.y - px(4), thumb.w, px(12)}
                    : (RectF){thumb.x - px(4), thumb.y, px(12), thumb.h};
}

// The thumb follows the pointer while it is dragged, and the offset stays within the content.
static void scroll_drag(RectF r, f32 content, f32 *scroll, bool sideways) {
    f32 room = sideways ? r.w : r.h;
    f32 max = MAX(0, content - room);
    if (scroll_has_bar(room, content)) {
        RectF thumb = scroll_thumb(r, content, CLAMP(*scroll, 0, max), sideways);
        if (g.scroll_press && g.ev.kind == EV_MOUSE_DOWN &&
            rect_contains(scroll_grip(thumb, sideways), g.ev.x, g.ev.y)) {
            g.scroll_drag = scroll;
            g.scroll_grab = sideways ? g.ev.x - thumb.x : g.ev.y - thumb.y;
        }
        f32 travel = room - scroll_thumb_len(room, content);
        if (g.scroll_drag == scroll && g.ev.kind == EV_MOUSE_MOVE && travel > 0) {
            f32 at = (sideways ? g.ev.x - r.x : g.ev.y - r.y) - g.scroll_grab;
            *scroll = at / travel * max;
        }
    }
    *scroll = CLAMP(*scroll, 0, max);
}

static void scroll_draw(RectF r, f32 content, f32 scroll, bool sideways) {
    if (!scroll_has_bar(sideways ? r.w : r.h, content)) return;
    RectF thumb = scroll_thumb(r, content, scroll, sideways);
    bool hover = ui_hover(scroll_grip(thumb, sideways));
    if (hover) g.scroll_hot = true;
    draw_box(thumb, color_alpha(T.dim, hover ? 0.6f : 0.35f), px(3), 0, T.dim);
}

bool ui_scroll_begin(void) {
    bool left = g.ev.button == 1;
    g.scroll_press = g.ev.kind == EV_MOUSE_DOWN && left && g.scroll_hot;
    if (g.scroll_press) g.ev_used = true;
    if (g.ev.kind == EV_MOUSE_UP && left) g.scroll_drag = NULL;
    // The scrollbars of this pass say again whether the pointer is on one.
    g.scroll_hot = false;
    return g.scroll_press;
}

static bool scroll_wheel(RectF r) {
    return g.ev.kind == EV_SCROLL && !g.ev_used && rect_contains(r, g.ev.x, g.ev.y) &&
           in_clip(g.ev.x, g.ev.y);
}

void ui_scroll(RectF r, f32 content_h, f32 *scroll) {
    if (scroll_wheel(r)) {
        *scroll -= g.ev.scroll_y;
        g.ev_used = true;
    }
    scroll_drag(r, content_h, scroll, false);
}

void ui_scrollbar(RectF r, f32 content_h, f32 scroll) {
    scroll_draw(r, content_h, scroll, false);
}

void ui_scroll_x(RectF r, f32 content_w, f32 *scroll) {
    if (scroll_wheel(r) && fabsf(g.ev.scroll_x) > fabsf(g.ev.scroll_y)) {
        *scroll -= g.ev.scroll_x;
        g.ev_used = true;
    }
    scroll_drag(r, content_w, scroll, true);
}

void ui_scrollbar_x(RectF r, f32 content_w, f32 scroll) {
    scroll_draw(r, content_w, scroll, true);
}

// --- hints and buttons ---------------------------------------------------------------------------

static const char *key_label(u32 key, u32 mods) {
    char name[16];
    switch (key) {
    case KEY_ENTER:
        snprintf(name, sizeof name, "\xe2\x86\xb5");
        break;
    case KEY_ESCAPE:
        snprintf(name, sizeof name, "Esc");
        break;
    case KEY_TAB:
        snprintf(name, sizeof name, "Tab");
        break;
    default:
        if (key >= 'a' && key <= 'z')
            snprintf(name, sizeof name, "%c", (char)(key - 32));
        else if (key <= ' ' || key >= 127)
            key_to_name(key, name, sizeof name) || snprintf(name, sizeof name, "?");
        else
            snprintf(name, sizeof name, "%c", (char)key);
    }
#ifdef __APPLE__
    return fmt("%s%s%s%s%s", (mods & MOD_CTRL) ? "\xe2\x8c\x83" : "",
               (mods & MOD_ALT) ? "\xe2\x8c\xa5" : "", (mods & MOD_SHIFT) ? "\xe2\x87\xa7" : "",
               (mods & MOD_SUPER) ? "\xe2\x8c\x98" : "", name);
#else
    return fmt("%s%s%s%s", (mods & MOD_CTRL) ? "Ctrl " : "", (mods & MOD_ALT) ? "Alt " : "",
               (mods & MOD_SHIFT) ? "\xe2\x87\xa7" : "", name);
#endif
}

const char *ui_key_text(u32 key, u32 mods) {
    keymap_shown(&key, &mods);
    return key ? key_label(key, mods) : "";
}

f32 ui_hint_w(u32 key, u32 mods) {
    if (!g.hints || !key) return 0;
    keymap_shown(&key, &mods);
    if (!key) return 0;
    return text_w(F_SMALL, CS(key_label(key, mods))) + px(10);
}

f32 ui_hint(f32 x, f32 y, u32 key, u32 mods) {
    if (!g.hints || !key) return x;
    keymap_shown(&key, &mods);
    if (!key) return x;
    Str label = CS(key_label(key, mods));
    f32 w = text_w(F_SMALL, label) + px(8), h = fm(F_SMALL).line_height + px(2);
    draw_box((RectF){x, y, w, h}, T.yellow, px(4), 0, T.yellow);
    draw_text_bold(F_SMALL, label, x + px(4), y + px(1), T.on_yellow);
    return x + w + px(2);
}

f32 ui_button_h(void) {
    return px(26);
}

f32 ui_button_w(const char *label, u32 key, u32 mods) {
    f32 hw = ui_hint_w(key, mods);
    return text_w(F_UI, CS(label)) + px(20) + (hw ? hw + px(2) : 0);
}

bool ui_button(f32 *x, f32 y, const char *label, u32 key, u32 mods, int style) {
    f32 w = ui_button_w(label, key, mods), h = ui_button_h();
    RectF r = {*x, y, w, h};
    bool hover = ui_hover(r);
    Color fill = T.raised, text = T.text, border = T.border;
    if (style == BTN_PRIMARY) fill = T.accent, text = T.on_accent, border = T.accent;
    if (style == BTN_GREEN) fill = T.green, text = T.on_accent, border = T.green;
    if (style == BTN_DANGER) text = T.red;
    if (style == BTN_GHOST) fill = (Color){0}, border = (Color){0}, text = T.dim;
    if (style == BTN_ACTIVE) fill = T.sel, border = T.sel;
    if (hover) {
        if (style == BTN_PRIMARY || style == BTN_GREEN)
            fill = color_alpha(fill, 0.85f);
        else
            fill = T.hover, text = style == BTN_DANGER ? T.red : T.text;
    }
    draw_box(r, fill, px(6), style == BTN_GHOST ? 0 : px(1), border);
    f32 tx = draw_text(F_UI, CS(label), r.x + px(10), r.y + (h - fm(F_UI).line_height) / 2, text);
    ui_hint(tx + px(5), r.y + (h - fm(F_SMALL).line_height - px(2)) / 2, key, mods);
    *x += w + px(8);
    bool hit = ui_click(r);
    if (!hit && key) hit = ui_key(key, mods);
    return hit;
}

bool ui_tab(f32 *x, f32 y, const char *label, bool active, u32 key, u32 mods, int count) {
    Str l = CS(label);
    const char *num = count >= 0 ? fmt("%d", count) : "";
    f32 lw = text_w(F_UI, l), nw = count >= 0 ? text_w(F_SMALL, CS(num)) + px(12) : 0;
    f32 hw = ui_hint_w(key, mods);
    f32 w = lw + (nw ? nw + px(6) : 0) + (hw ? hw + px(4) : 0) + px(20), h = px(28);
    RectF r = {*x, y, w, h};
    bool hover = ui_hover(r);
    if (active)
        draw_box(r, T.sel, px(6), 0, T.sel);
    else if (hover)
        draw_box(r, T.hover, px(6), 0, T.hover);
    f32 tx = r.x + px(10), ty = r.y + (h - fm(F_UI).line_height) / 2;
    tx = draw_text_style(F_UI, l, tx, ty, active ? T.text : T.dim,
                         active ? FONT_BOLD : FONT_REGULAR);
    if (count >= 0) {
        f32 bh = fm(F_SMALL).line_height + px(2);
        draw_box((RectF){tx + px(6), r.y + (h - bh) / 2, nw, bh}, T.raised, bh / 2, px(1),
                 T.border);
        draw_text(F_SMALL, CS(num), tx + px(12), r.y + (h - bh) / 2 + px(1), T.dim);
        tx += nw + px(6);
    }
    ui_hint(tx + px(5), r.y + (h - fm(F_SMALL).line_height - px(2)) / 2, key, mods);
    *x += w + px(4);
    bool hit = ui_click(r);
    if (!hit && key) hit = ui_key(key, mods);
    return hit;
}

bool ui_switch(f32 x, f32 y, bool *on) {
    RectF r = {x, y, px(32), px(18)};
    draw_box(r, *on ? T.accent : T.border, r.h / 2, 0, T.border);
    f32 k = r.h - px(4);
    draw_box((RectF){*on ? r.x + r.w - k - px(2) : r.x + px(2), r.y + px(2), k, k}, T.knob, k / 2,
             0, T.border);
    if (ui_click(r)) {
        *on = !*on;
        return true;
    }
    return false;
}

bool ui_checkbox(f32 x, f32 y, int state) {
    RectF r = {x, y, px(16), px(16)};
    draw_box(r, state ? T.accent : T.input, px(4), px(1), state ? T.accent : T.faint);
    if (state == 1) draw_icon(IC_CHECK, r.x + px(2), r.y + px(2), px(12), T.on_accent);
    if (state == 2) draw_rect((RectF){r.x + px(4), r.y + px(7), px(8), px(2)}, T.on_accent);
    return ui_click(r);
}

// --- text fields
// -----------------------------------------------------------------------------------

void te_set(TextEdit *t, Str s) {
    array_clear(&t->buf);
    array_append(&t->buf, (const u8 *)s.ptr, s.len);
    t->cur = t->anchor = s.len;
    t->scroll = 0;
}

Str te_str(const TextEdit *t) {
    return (Str){(const char *)t->buf.items, t->buf.len};
}

void te_free(TextEdit *t) {
    array_free(&t->buf);
    *t = (TextEdit){0};
}

static void te_replace(TextEdit *t, usize a, usize b, Str with) {
    if (a > b) {
        usize s = a;
        a = b, b = s;
    }
    b = MIN(b, t->buf.len);
    a = MIN(a, b);
    usize tail = t->buf.len - b;
    array_reserve(&t->buf, a + with.len + tail + 1);
    memmove(t->buf.items + a + with.len, t->buf.items + b, tail);
    if (with.len) memcpy(t->buf.items + a, with.ptr, with.len);
    t->buf.len = a + with.len + tail;
    t->cur = t->anchor = a + with.len;
}

static usize te_prev(const TextEdit *t, usize i) {
    if (i == 0) return 0;
    i--;
    while (i > 0 && (t->buf.items[i] & 0xc0) == 0x80) i--;
    return i;
}

static usize te_next(const TextEdit *t, usize i) {
    if (i >= t->buf.len) return t->buf.len;
    i++;
    while (i < t->buf.len && (t->buf.items[i] & 0xc0) == 0x80) i++;
    return i;
}

static bool word_byte(u8 c) {
    return c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') || c == '_';
}

static usize te_word_left(const TextEdit *t, usize i) {
    while (i > 0 && !word_byte(t->buf.items[i - 1])) i--;
    while (i > 0 && word_byte(t->buf.items[i - 1])) i--;
    return i;
}

static usize te_word_right(const TextEdit *t, usize i) {
    while (i < t->buf.len && !word_byte(t->buf.items[i])) i++;
    while (i < t->buf.len && word_byte(t->buf.items[i])) i++;
    return i;
}

static usize te_line_start(const TextEdit *t, usize i) {
    while (i > 0 && t->buf.items[i - 1] != '\n') i--;
    return i;
}

static usize te_line_end(const TextEdit *t, usize i) {
    while (i < t->buf.len && t->buf.items[i] != '\n') i++;
    return i;
}

// The keys every field understands. Returns true when the text or the cursor changed.
static bool te_keys(TextEdit *t, bool multiline, bool *submit) {
    if (g.ev_used) return false;
    if (g.ev.kind == EV_TEXT) {
        if (g.swallow_text) return false;
        Str s = CS(g.ev.text);
        if (!multiline) {
            char *one = str_cstr(g.frame, s);
            for (char *c = one; *c; c++)
                if (*c == '\n' || *c == '\r') *c = ' ';
            s = CS(one);
        }
        te_replace(t, t->cur, t->anchor, s);
        g.ev_used = true;
        return true;
    }
    if (g.ev.kind != EV_KEY_DOWN) return false;
    u32 key = g.ev.key, mods = g.ev.mods;
    bool shift = mods & MOD_SHIFT, cmd = mods & MOD_CMD, alt = mods & MOD_ALT;
    bool ctrl = (mods & MOD_CTRL) && !cmd;
    usize cur = t->cur;
    bool move = false, used = true;
    if (key == KEY_LEFT) {
        if (cmd)
            cur = te_line_start(t, cur);
        else if (alt)
            cur = te_word_left(t, cur);
        else if (!shift && t->cur != t->anchor)
            cur = MIN(t->cur, t->anchor);
        else
            cur = te_prev(t, cur);
        move = true;
    } else if (key == KEY_RIGHT) {
        if (cmd)
            cur = te_line_end(t, cur);
        else if (alt)
            cur = te_word_right(t, cur);
        else if (!shift && t->cur != t->anchor)
            cur = MAX(t->cur, t->anchor);
        else
            cur = te_next(t, cur);
        move = true;
    } else if (key == KEY_HOME || (ctrl && key == 'a')) {
        cur = te_line_start(t, cur);
        move = true;
    } else if (key == KEY_END || (ctrl && key == 'e')) {
        cur = te_line_end(t, cur);
        move = true;
    } else if (key == KEY_BACKSPACE) {
        if (t->cur != t->anchor)
            te_replace(t, t->cur, t->anchor, S(""));
        else if (cmd)
            te_replace(t, te_line_start(t, cur), cur, S(""));
        else if (alt)
            te_replace(t, te_word_left(t, cur), cur, S(""));
        else
            te_replace(t, te_prev(t, cur), cur, S(""));
    } else if (key == KEY_DELETE) {
        if (t->cur != t->anchor)
            te_replace(t, t->cur, t->anchor, S(""));
        else
            te_replace(t, cur, te_next(t, cur), S(""));
    } else if (cmd && key == 'a') {
        t->anchor = 0;
        t->cur = t->buf.len;
    } else if (cmd && (key == 'c' || key == 'x')) {
        usize a = MIN(t->cur, t->anchor), b = MAX(t->cur, t->anchor);
        if (b > a) {
            clipboard_set((Str){(const char *)t->buf.items + a, b - a});
            if (key == 'x') te_replace(t, a, b, S(""));
        }
    } else if (cmd && key == 'v') {
        Str s = clipboard_get(g.frame);
        if (!multiline) {
            char *one = str_cstr(g.frame, s);
            for (char *c = one; *c; c++)
                if (*c == '\n' || *c == '\r') *c = ' ';
            s = CS(one);
        }
        te_replace(t, t->cur, t->anchor, s);
    } else if (key == KEY_ENTER) {
        if (multiline && !cmd)
            te_replace(t, t->cur, t->anchor, S("\n"));
        else
            *submit = true;
    } else if (key == KEY_TAB && multiline) {
        te_replace(t, t->cur, t->anchor, S("  "));
    } else {
        used = false;
    }
    if (move) {
        t->cur = cur;
        if (!shift) t->anchor = cur;
    }
    if (used) g.ev_used = true;
    return used;
}

static bool blink_on(void) {
    return ((g.now_ns / 530000000ull) & 1) == 0;
}

bool te_field(TextEdit *t, u64 id, RectF r, const char *placeholder, bool secret) {
    bool focused = g.focus == id;
    bool submit = false;
    f32 pad = px(8);
    Str s = te_str(t);
    Str shown = s;
    if (secret && s.len) {
        usize n = utf8_count(s);
        char *dots = arena_push(g.frame, n * 3 + 1, 1);
        for (usize i = 0; i < n; i++) memcpy(dots + i * 3, "\xe2\x80\xa2", 3);
        shown = (Str){dots, n * 3};
    }
    if (ui_click(r)) {
        ui_focus(id);
        // The character under the pointer.
        f32 want = g.ev.x - (r.x + pad) + t->scroll;
        usize best = 0;
        if (!secret)
            for (usize i = 0;; i = te_next(t, i)) {
                if (text_w(F_UI, str_sub(s, 0, i)) <= want + px(3)) best = i;
                if (i >= s.len) break;
            }
        else
            best = s.len;
        t->cur = t->anchor = best;
        if (g.ev.clicks >= 2) t->anchor = 0, t->cur = s.len;
    }
    if (focused) {
        g.any_field = true;
        if (ui_key_any_focus(KEY_ESCAPE, 0)) ui_focus(0);
        te_keys(t, false, &submit);
        s = te_str(t);
        if (!secret) shown = s;
    }
    draw_box(r, T.input, px(6), px(1), focused ? T.accent : T.border);
    f32 ty = r.y + (r.h - fm(F_UI).line_height) / 2;
    clip_push((RectF){r.x + px(4), r.y, r.w - px(8), r.h});
    if (!s.len && placeholder) draw_text(F_UI, CS(placeholder), r.x + pad, ty, T.faint);
    f32 cx = secret ? text_w(F_UI, shown) : text_w(F_UI, str_sub(s, 0, MIN(t->cur, s.len)));
    f32 room = r.w - 2 * pad;
    if (cx - t->scroll > room) t->scroll = cx - room;
    if (cx - t->scroll < 0) t->scroll = cx;
    if (!focused) t->scroll = 0;
    if (focused && t->cur != t->anchor && !secret) {
        f32 a = text_w(F_UI, str_sub(s, 0, MIN(t->cur, t->anchor)));
        f32 b = text_w(F_UI, str_sub(s, 0, MAX(t->cur, t->anchor)));
        draw_rect((RectF){r.x + pad + a - t->scroll, ty, b - a, fm(F_UI).line_height}, T.sel);
    }
    draw_text(F_UI, shown, r.x + pad - t->scroll, ty, T.text);
    if (focused && blink_on())
        draw_rect((RectF){r.x + pad + cx - t->scroll, ty, MAX(1, px(1.5f)), fm(F_UI).line_height},
                  T.text);
    clip_pop();
    return submit;
}

typedef struct VLine {
    usize start, end; // bytes; the line break, if any, is not part of it
} VLine;

// Wraps the text to w: at a line break, else after a word.
static u32 te_wrap(const TextEdit *t, int font, f32 w, VLine **out) {
    Array(VLine) lines = {0};
    Str s = te_str(t);
    usize i = 0;
    for (;;) {
        usize end = i;
        while (end < s.len && s.ptr[end] != '\n') end++;
        // one paragraph: i..end
        usize ls = i;
        f32 x = 0;
        usize p = i;
        while (p < end) {
            usize q = p;
            while (q < end && s.ptr[q] != ' ') q++;
            while (q < end && s.ptr[q] == ' ') q++;
            f32 ww = text_w(font, str_sub(s, p, q));
            if (x + ww > w && p > ls) {
                array_push(&lines, ((VLine){ls, p}));
                ls = p;
                x = 0;
            }
            // A word wider than the field is cut where it stops fitting.
            while (ww > w && q - p > 1) {
                usize cut = p;
                while (cut < q) {
                    usize n = cut + 1;
                    while (n < q && ((u8)s.ptr[n] & 0xc0) == 0x80) n++;
                    if (text_w(font, str_sub(s, p, n)) > w && cut > p) break;
                    cut = n;
                }
                if (cut >= q) break;
                array_push(&lines, ((VLine){ls, cut}));
                ls = p = cut;
                ww = text_w(font, str_sub(s, p, q));
            }
            x += ww;
            p = q;
        }
        array_push(&lines, ((VLine){ls, end}));
        if (end >= s.len) break;
        i = end + 1;
    }
    VLine *copy = arena_push(g.frame, lines.len * sizeof(VLine), _Alignof(VLine));
    memcpy(copy, lines.items, lines.len * sizeof(VLine));
    u32 n = (u32)lines.len;
    array_free(&lines);
    *out = copy;
    return n;
}

static u32 vline_of(const VLine *lines, u32 n, usize pos) {
    for (u32 i = 0; i < n; i++)
        if (pos >= lines[i].start && pos <= lines[i].end &&
            (i + 1 == n || pos < lines[i + 1].start || lines[i + 1].start > lines[i].end))
            return i;
    for (u32 i = 0; i < n; i++)
        if (pos >= lines[i].start && pos <= lines[i].end) return i;
    return n ? n - 1 : 0;
}

static usize vline_at_x(const TextEdit *t, int font, VLine l, f32 want) {
    Str s = te_str(t);
    usize best = l.start;
    for (usize i = l.start;; i = te_next(t, i)) {
        if (i > l.end) break;
        if (text_w(font, str_sub(s, l.start, i)) <= want + px(3)) best = i;
        if (i >= l.end) break;
    }
    return best;
}

bool te_area(TextEdit *t, u64 id, f32 x, f32 y, f32 w, int min_lines, const char *placeholder,
             f32 *h_out, bool mono) {
    int font = mono ? F_MONO : F_UI;
    bool focused = g.focus == id;
    bool submit = false;
    f32 pad = px(8), lh = fm(font).line_height;
    f32 inner = w - 2 * pad;
    if (t->preview) {
        // The Markdown as it will show.
        f32 mh = md_draw(te_str(t), x + pad, y + pad, inner);
        f32 h = MAX(mh, lh * (f32)min_lines) + 2 * pad;
        draw_box((RectF){x, y, w, h}, (Color){0}, px(6), px(1), T.border);
        if (focused) {
            g.any_field = true;
            if (ui_key_any_focus('p', MOD_CMD)) t->preview = false;
            if (ui_key_any_focus(KEY_ENTER, MOD_CMD)) submit = true;
            if (ui_key_any_focus(KEY_ESCAPE, 0)) ui_focus(0);
        }
        if (ui_click((RectF){x, y, w, h})) ui_focus(id);
        *h_out = h;
        return submit;
    }
    VLine *lines;
    u32 n = te_wrap(t, font, inner, &lines);
    if (focused) {
        g.any_field = true;
        if (ui_key_any_focus('p', MOD_CMD)) {
            t->preview = true;
        } else if (ui_key_any_focus(KEY_ESCAPE, 0)) {
            ui_focus(0);
        } else if (g.ev.kind == EV_KEY_DOWN && !g.ev_used &&
                   (g.ev.key == KEY_UP || g.ev.key == KEY_DOWN) && !(g.ev.mods & MOD_CMD)) {
            u32 li = vline_of(lines, n, t->cur);
            f32 cx = text_w(font, str_sub(te_str(t), lines[li].start, t->cur));
            if (g.ev.key == KEY_UP)
                t->cur = li > 0 ? vline_at_x(t, font, lines[li - 1], cx) : 0;
            else
                t->cur = li + 1 < n ? vline_at_x(t, font, lines[li + 1], cx) : t->buf.len;
            if (!(g.ev.mods & MOD_SHIFT)) t->anchor = t->cur;
            g.ev_used = true;
        } else if (te_keys(t, true, &submit)) {
            n = te_wrap(t, font, inner, &lines);
        }
    }
    f32 h = lh * (f32)MAX((int)n, min_lines) + 2 * pad;
    RectF r = {x, y, w, h};
    if (ui_click(r)) {
        ui_focus(id);
        int li = (int)((g.ev.y - (y + pad)) / lh);
        li = CLAMP(li, 0, (int)n - 1);
        t->cur = t->anchor = vline_at_x(t, font, lines[li], g.ev.x - (x + pad));
        g.te_drag = id;
    }
    if (g.te_drag == id && g.mouse_down && g.ev.kind == EV_MOUSE_MOVE) {
        int li = (int)((g.my - (y + pad)) / lh);
        li = CLAMP(li, 0, (int)n - 1);
        t->cur = vline_at_x(t, font, lines[li], g.mx - (x + pad));
    }
    draw_box(r, T.input, px(6), px(1), focused ? T.accent : T.border);
    Str s = te_str(t);
    if (!s.len && placeholder) draw_text(font, CS(placeholder), x + pad, y + pad, T.faint);
    usize sa = MIN(t->cur, t->anchor), sb = MAX(t->cur, t->anchor);
    u32 cl = vline_of(lines, n, t->cur);
    for (u32 i = 0; i < n; i++) {
        f32 ly = y + pad + lh * (f32)i;
        if (!clip_visible(ly, lh)) continue;
        Str line = str_sub(s, lines[i].start, lines[i].end);
        if (focused && sb > sa && sa <= lines[i].end && sb >= lines[i].start) {
            usize a = MAX(sa, lines[i].start), b = MIN(sb, lines[i].end);
            f32 ax = text_w(font, str_sub(s, lines[i].start, a));
            f32 bx = text_w(font, str_sub(s, lines[i].start, b));
            if (sb > lines[i].end) bx += px(5);
            draw_rect((RectF){x + pad + ax, ly, bx - ax, lh}, T.sel);
        }
        draw_text(font, line, x + pad, ly, T.text);
        if (focused && i == cl && blink_on()) {
            f32 cx = text_w(font, str_sub(s, lines[i].start, t->cur));
            draw_rect((RectF){x + pad + cx, ly, MAX(1, px(1.5f)), lh}, T.text);
            if (g.painting) window_set_ime_rect(g.window, x + pad + cx, ly, 2, lh);
        }
    }
    *h_out = h;
    return submit;
}

void te_code(TextEdit *t, u64 id, f32 x, f32 y, f32 w, bool readonly, const u8 *styles,
             const CodeMark *marks, u32 mark_count, f32 *h_out, f32 *cursor_y) {
    bool focused = g.focus == id;
    f32 lh = fm(F_MONO).line_height, pad = px(8);
    usize count = 1;
    for (usize i = 0; i < t->buf.len; i++) count += t->buf.items[i] == '\n';
    f32 gutter = text_w(F_MONO, CS(fmt("%u", (u32)MAX(count, 100)))) + px(28);
    f32 tx = x + gutter, inner = w - gutter - pad;
    VLine *lines;
    u32 n = te_wrap(t, F_MONO, inner, &lines);
    usize len_before = t->buf.len;
    if (focused) {
        g.any_field = true;
        bool submit = false;
        bool key = g.ev.kind == EV_KEY_DOWN && !g.ev_used;
        bool cmd = g.ev.mods & MOD_CMD;
        // What would change the text.
        bool edit =
            g.ev.kind == EV_TEXT ||
            (key && (g.ev.key == KEY_BACKSPACE || g.ev.key == KEY_DELETE || g.ev.key == KEY_ENTER ||
                     g.ev.key == KEY_TAB || (cmd && (g.ev.key == 'x' || g.ev.key == 'v'))));
        if (ui_key_any_focus(KEY_ESCAPE, 0)) {
            ui_focus(0);
        } else if (key && (g.ev.key == KEY_UP || g.ev.key == KEY_DOWN) && !cmd) {
            u32 li = vline_of(lines, n, t->cur);
            f32 cx = text_w(F_MONO, str_sub(te_str(t), lines[li].start, t->cur));
            if (g.ev.key == KEY_UP)
                t->cur = li > 0 ? vline_at_x(t, F_MONO, lines[li - 1], cx) : 0;
            else
                t->cur = li + 1 < n ? vline_at_x(t, F_MONO, lines[li + 1], cx) : t->buf.len;
            if (!(g.ev.mods & MOD_SHIFT)) t->anchor = t->cur;
            g.ev_used = true;
        } else if (readonly && edit) {
            // Nothing: the keys that move and copy still work.
        } else if (key && g.ev.key == KEY_ENTER && !cmd) {
            // The new line starts where this one does, and further in after an opening.
            usize a = MIN(t->cur, t->anchor), ls = te_line_start(t, a), e = ls;
            while (e < a && t->buf.items[e] == ' ') e++;
            bool opens = a > ls && (t->buf.items[a - 1] == '{' || t->buf.items[a - 1] == '[');
            te_replace(t, t->cur, t->anchor,
                       CS(fmt("\n%*s", (int)MIN(e - ls, 80) + (opens ? 4 : 0), "")));
            g.ev_used = true;
            n = te_wrap(t, F_MONO, inner, &lines);
        } else if (key && g.ev.key == KEY_TAB) {
            te_replace(t, t->cur, t->anchor, S("    "));
            g.ev_used = true;
            n = te_wrap(t, F_MONO, inner, &lines);
        } else if (te_keys(t, true, &submit)) {
            n = te_wrap(t, F_MONO, inner, &lines);
        }
    }
    // The colors and the marks are of the text as it was: after a key, of the next pass.
    if (t->buf.len != len_before || g.ev_used) styles = NULL, mark_count = 0;
    f32 h = lh * (f32)n + 2 * pad;
    RectF r = {x, y, w, h};
    if (ui_click(r)) {
        ui_focus(id);
        int li = (int)((g.ev.y - (y + pad)) / lh);
        li = CLAMP(li, 0, (int)n - 1);
        t->cur = t->anchor = vline_at_x(t, F_MONO, lines[li], g.ev.x - tx);
        if (g.ev.clicks >= 2) {
            t->anchor = te_word_left(t, te_word_right(t, t->cur));
            t->cur = te_word_right(t, t->cur);
        } else {
            g.te_drag = id;
        }
    }
    if (g.te_drag == id && g.mouse_down && g.ev.kind == EV_MOUSE_MOVE) {
        int li = (int)((g.my - (y + pad)) / lh);
        li = CLAMP(li, 0, (int)n - 1);
        t->cur = vline_at_x(t, F_MONO, lines[li], g.mx - tx);
    }
    Str s = te_str(t);
    usize sa = MIN(t->cur, t->anchor), sb = MAX(t->cur, t->anchor);
    u32 cl = vline_of(lines, n, t->cur);
    u32 number = 0;
    *cursor_y = y + pad + lh * (f32)cl;
    for (u32 i = 0; i < n; i++) {
        bool first = lines[i].start == 0 || s.ptr[lines[i].start - 1] == '\n';
        if (first) number++;
        f32 ly = y + pad + lh * (f32)i;
        if (!clip_visible(ly, lh)) continue;
        const CodeMark *mark = NULL;
        for (u32 k = 0; k < mark_count && !mark; k++)
            if (marks[k].line == number) mark = &marks[k];
        Color tint = mark ? (mark->error ? T.red : T.yellow) : T.faint;
        if (mark)
            draw_rect((RectF){x, ly, w, lh}, color_alpha(tint, 0.10f));
        else if (focused && i == cl && sa == sb)
            draw_rect((RectF){x, ly, w, lh}, color_alpha(T.hover, 0.5f));
        if (first) {
            const char *num = fmt("%u", number);
            draw_text(F_MONO, CS(num), tx - px(16) - text_w(F_MONO, CS(num)), ly,
                      mark                 ? tint
                      : focused && i == cl ? T.text
                                           : T.faint);
        }
        Str line = str_sub(s, lines[i].start, lines[i].end);
        if (focused && sb > sa && sa <= lines[i].end && sb >= lines[i].start) {
            usize a = MAX(sa, lines[i].start), b = MIN(sb, lines[i].end);
            f32 ax = text_w(F_MONO, str_sub(s, lines[i].start, a));
            f32 bx = text_w(F_MONO, str_sub(s, lines[i].start, b));
            if (sb > lines[i].end) bx += px(5);
            draw_rect((RectF){tx + ax, ly, bx - ax, lh}, T.sel);
        }
        // Runs of one color.
        f32 rx = tx;
        for (usize a = lines[i].start; a < lines[i].end;) {
            usize b = a + 1;
            while (b < lines[i].end && (!styles || styles[b] == styles[a])) b++;
            Str run = str_sub(s, a, b);
            draw_text(F_MONO, run, rx, ly, styles ? syn_color(styles[a]) : T.text);
            rx += text_w(F_MONO, run);
            a = b;
        }
        if (mark) {
            // Under what is written on the line, not under its indentation.
            Str lead = line;
            while (lead.len && lead.ptr[0] == ' ') lead = str_sub(lead, 1, lead.len);
            f32 from = tx + text_w(F_MONO, str_sub(line, 0, line.len - lead.len));
            draw_rect((RectF){from, ly + lh - px(2), MAX(px(8), rx - from), MAX(1, px(1.5f))},
                      tint);
        }
        if (focused && i == cl && blink_on()) {
            f32 cx = text_w(F_MONO, str_sub(s, lines[i].start, t->cur));
            draw_rect((RectF){tx + cx, ly, MAX(1, px(1.5f)), lh}, T.text);
            if (g.painting) window_set_ime_rect(g.window, tx + cx, ly, 2, lh);
        }
    }
    *h_out = h;
}

// --- wrapped text and Markdown ------------------------------------------------------------------

typedef struct Wrap {
    f32 x0, x, y, w, lh;
} Wrap;

static void wrap_newline(Wrap *wr) {
    wr->x = wr->x0;
    wr->y += wr->lh;
}

// Draws a run of text word by word, moving to a new line when a word does not fit.
static void wrap_run(Wrap *wr, int font, u32 style, Str s, Color c, bool code, Str href) {
    usize p = 0;
    while (p < s.len) {
        usize q = p;
        while (q < s.len && s.ptr[q] != ' ') q++;
        usize word_end = q;
        while (q < s.len && s.ptr[q] == ' ') q++;
        Str word = str_sub(s, p, word_end), all = str_sub(s, p, q);
        f32 ww = word.len ? fontset_shape_styled(g.fonts[font], clean(word), style)->width : 0;
        f32 aw = all.len ? fontset_shape_styled(g.fonts[font], clean(all), style)->width : 0;
        if (wr->x + ww > wr->x0 + wr->w && wr->x > wr->x0) wrap_newline(wr);
        if (clip_visible(wr->y, wr->lh)) {
            if (code)
                draw_box((RectF){wr->x - px(1), wr->y + px(1), aw + px(2), wr->lh - px(2)},
                         T.code_bg, px(3), 0, T.code_bg);
            draw_text_style(font, all, wr->x, wr->y + (wr->lh - fm(font).line_height) / 2, c,
                            style);
            if (href.len) {
                RectF r = {wr->x, wr->y, aw, wr->lh};
                // Under the spaces too, but for those that end the link.
                if (g.painting)
                    draw_rect(
                        (RectF){wr->x, wr->y + wr->lh - px(3), q < s.len ? aw : ww, MAX(1, px(1))},
                        color_alpha(c, 0.5f));
                if (ui_click(r)) open_url(str_cstr(g.frame, href));
            }
        }
        wr->x += aw;
        p = q;
    }
}

f32 text_wrap(int font, Str s, f32 x, f32 y, f32 w, Color c) {
    Wrap wr = {x, x, y, w, fm(font).line_height};
    usize i = 0;
    while (i <= s.len) {
        usize e = i;
        while (e < s.len && s.ptr[e] != '\n') e++;
        wrap_run(&wr, font, FONT_REGULAR, str_sub(s, i, e), c, false, S(""));
        wrap_newline(&wr);
        if (e >= s.len) break;
        i = e + 1;
    }
    return wr.y - y;
}

// An image that has arrived, as GitHub shows it: as wide as the file or as its width says, in
// points, never wider than the column. One no taller than a line sits in the text like a word
// (a badge); a taller one starts a line of its own, and what follows starts below it.
// False when it has not arrived: the caller shows the link instead.
// Set while text that did not come from the hosting service is drawn (md_draw_links_only).
static bool g_md_links_only;

static bool md_image(Wrap *wr, const MdSpan *sp) {
    if (g_md_links_only) return false;
    const Image *im = image_find(sp->src);
    if (!im || im->width <= 0 || im->height <= 0) return false;
    f32 w = px(sp->width ? (f32)sp->width : (f32)im->width);
    f32 h = w * (f32)im->height / (f32)im->width;
    if (w > wr->w) h *= wr->w / w, w = wr->w;
    f32 tallest = px(640);
    if (h > tallest) w *= tallest / h, h = tallest;
    w = MAX(w, 1), h = MAX(h, 1);
    RectF r;
    if (h <= wr->lh) {
        if (wr->x + w > wr->x0 + wr->w && wr->x > wr->x0) wrap_newline(wr);
        r = (RectF){wr->x, wr->y + (wr->lh - h) / 2, w, h};
        wr->x += w + px(4);
    } else {
        if (wr->x > wr->x0) wrap_newline(wr);
        r = (RectF){wr->x, wr->y + px(2), w, h};
        // The image's line is as tall as it; whatever comes next wraps to the line below.
        wr->y += h + px(4) - wr->lh;
        wr->x = wr->x0 + wr->w + 1;
    }
    if (clip_visible(r.y, r.h)) {
        image_draw(im, r);
        if (ui_click(r)) open_url(str_cstr(g.frame, sp->href.len ? sp->href : sp->src));
    }
    return true;
}

static void md_spans(Wrap *wr, MdSpans spans, int font, u32 base_style, Color color) {
    for (u32 i = 0; i < spans.count; i++) {
        const MdSpan *sp = &spans.items[i];
        if (sp->line_break) {
            wrap_newline(wr);
            continue;
        }
        if (sp->image && md_image(wr, sp)) continue;
        // The space between two images on lines of their own would make an empty line.
        if (!sp->image && wr->x > wr->x0 + wr->w && !str_trim(sp->text).len) continue;
        u32 style = base_style;
        if (sp->flags & MD_BOLD) style |= FONT_BOLD;
        if (sp->flags & MD_ITALIC) style |= FONT_ITALIC;
        Color c = color;
        Str text = sp->text, href = sp->href;
        if (sp->image) {
            text =
                str_concat(g.frame, S("\xf0\x9f\x96\xbc "), sp->text.len ? sp->text : S("image"));
            href = sp->src;
        }
        if (href.len) c = T.accent;
        if (sp->flags & MD_STRIKE) c = T.faint;
        bool code = sp->flags & MD_CODE;
        wrap_run(wr, code ? F_MONO : font, style, text, c, code, href);
    }
}

typedef struct HeightSlot {
    u64 key;
    f32 h;
} HeightSlot;
static HeightSlot g_heights[4096];

void md_cache_clear(void) {
    memset(g_heights, 0, sizeof g_heights);
}

// The code of a block copied last, and when: its button says Copied for a moment.
static u64 g_code_copied, g_code_copied_ns;

// Copy, at the top right of a block of code while the pointer is over it.
static void code_copy_button(RectF block, Str code) {
    if (!ui_hover(block) || !code.len) return;
    u64 key = str_hash(code) | 1;
    bool copied = g_code_copied == key && g.now_ns < g_code_copied_ns + 2000000000ull;
    Str label = copied ? S("Copied") : S("Copy");
    f32 lh = fm(F_SMALL).line_height, isz = px(12);
    RectF b = {0, block.y + px(4), text_w(F_SMALL, label) + isz + px(18), lh + px(6)};
    b.x = block.x + block.w - b.w - px(4);
    bool hot = ui_hover(b);
    draw_box(b, hot ? T.hover : T.raised, px(4), px(1), T.border);
    Color c = copied ? T.green : hot ? T.text : T.dim;
    draw_icon(copied ? IC_CHECK : IC_COPY, b.x + px(6), b.y + roundf((b.h - isz) * 0.5f), isz, c);
    draw_text(F_SMALL, label, b.x + px(12) + isz, b.y + px(3), c);
    if (ui_click(b)) {
        // A block ends with the line break of its last line, which is not part of the code.
        if (code.len && code.ptr[code.len - 1] == '\n') code.len--;
        clipboard_set(code);
        g_code_copied = key;
        g_code_copied_ns = g.now_ns;
        g.dirty = true;
    }
}

static f32 md_flat(Str text, f32 x, f32 y, f32 w) {
    if (!text.len) return 0;
    w = MAX(w, px(60));
    u64 key = (str_hash(text) ^ hash_u64((u64)(w * 8) + (g_md_links_only ? 1u : 0u))) | 1;
    HeightSlot *slot = &g_heights[key % ARRAY_LEN(g_heights)];
    // Out of sight: only the height matters.
    if (slot->key == key && !clip_visible(y, slot->h)) return slot->h;

    MdBlocks blocks = {0};
    markdown_parse(g.frame, text, &blocks);
    f32 lh = fm(F_UI).line_height + px(3);
    f32 cy = y;
    for (usize b = 0; b < blocks.len; b++) {
        const MdBlock *bl = &blocks.items[b];
        if (b > 0) cy += bl->tight ? px(2) : px(8);
        f32 ind = (f32)bl->quote * px(14) + (f32)bl->indent * px(20);
        f32 bx = x + ind, bw = MAX(px(40), w - ind);
        f32 top = cy;
        if (bl->marker.len || bl->task >= 0) {
            f32 mx = bx - px(18);
            if (bl->task >= 0) {
                draw_box((RectF){mx, cy + px(3), px(13), px(13)}, bl->task ? T.accent : (Color){0},
                         px(3), px(1), bl->task ? T.accent : T.faint);
                if (bl->task) draw_icon(IC_CHECK, mx + px(1), cy + px(4), px(11), T.on_accent);
            } else {
                draw_text(F_UI, bl->marker, mx, cy + px(1), T.dim);
            }
        }
        switch (bl->kind) {
        case MD_PARAGRAPH: {
            Wrap wr = {bx, bx, cy, bw, lh};
            md_spans(&wr, bl->text, F_UI, FONT_REGULAR, bl->quote ? T.dim : T.text);
            cy = wr.y + lh;
            break;
        }
        case MD_HEADING: {
            int font = bl->level <= 2 ? F_BIG : F_UI;
            Wrap wr = {bx, bx, cy + px(2), bw, fm(font).line_height + px(4)};
            md_spans(&wr, bl->text, font, FONT_BOLD, T.text);
            cy = wr.y + wr.lh + px(2);
            if (bl->level <= 2) {
                draw_rect((RectF){bx, cy, bw, MAX(1, px(1))}, T.border);
                cy += px(3);
            }
            break;
        }
        case MD_CODE_BLOCK: {
            f32 mlh = fm(F_MONO).line_height;
            u32 lines = 1;
            for (usize i = 0; i + 1 < bl->code.len; i++)
                if (bl->code.ptr[i] == '\n') lines++;
            bool suggestion = str_eq(bl->language, S("suggestion"));
            f32 hh = suggestion ? mlh + px(4) : 0;
            f32 bh = mlh * (f32)lines + px(12) + hh;
            draw_box((RectF){bx, cy, bw, bh}, suggestion ? T.add_bg : T.code_bg, px(6), px(1),
                     T.border);
            if (suggestion)
                draw_text(F_SMALL, S("Suggested change"), bx + px(8), cy + px(4), T.green);
            clip_push((RectF){bx + px(2), cy, bw - px(4), bh});
            usize i = 0;
            f32 ly = cy + px(6) + hh;
            while (i < bl->code.len) {
                usize e = i;
                while (e < bl->code.len && bl->code.ptr[e] != '\n') e++;
                if (clip_visible(ly, mlh))
                    draw_text(F_MONO, str_sub(bl->code, i, e), bx + px(8), ly, T.text);
                ly += mlh;
                i = e + 1;
            }
            clip_pop();
            code_copy_button((RectF){bx, cy, bw, bh}, bl->code);
            cy += bh;
            break;
        }
        case MD_RULE:
            draw_rect((RectF){bx, cy + px(6), bw, MAX(1, px(1))}, T.border);
            cy += px(13);
            break;
        case MD_TABLE: {
            f32 cw = bl->columns ? bw / (f32)bl->columns : bw;
            for (u32 r = 0; r < bl->rows; r++) {
                f32 row_top = cy, row_bottom = cy + lh;
                for (u32 c = 0; c < bl->columns; c++) {
                    Wrap wr = {bx + cw * (f32)c + px(6), bx + cw * (f32)c + px(6), row_top + px(3),
                               cw - px(12), lh};
                    md_spans(&wr, bl->cells[r * bl->columns + c], F_UI,
                             r == 0 ? FONT_BOLD : FONT_REGULAR, T.text);
                    row_bottom = MAX(row_bottom, wr.y + lh + px(3));
                }
                draw_rect((RectF){bx, row_bottom, bw, MAX(1, px(1))}, T.border);
                cy = row_bottom + px(1);
            }
            break;
        }
        }
        for (u8 q = 0; q < bl->quote; q++)
            draw_rect((RectF){x + (f32)q * px(14) + px(2), top, px(3), cy - top}, T.border);
    }
    array_free(&blocks);
    slot->key = key;
    slot->h = cy - y;
    return cy - y;
}

// --- the HTML of comments, and <details> -------------------------------------------------------

static bool starts_nocase(Str s, const char *word) {
    usize n = strlen(word);
    return s.len >= n && !strncasecmp(s.ptr, word, n);
}

// The value of an attribute in a tag, or "".
static Str tag_attr(Str tag, const char *name) {
    usize n = strlen(name);
    for (usize i = 1; i + n + 1 < tag.len; i++) {
        if (strncasecmp(tag.ptr + i, name, n) || tag.ptr[i + n] != '=' ||
            (tag.ptr[i - 1] != ' ' && tag.ptr[i - 1] != '\n' && tag.ptr[i - 1] != '\t'))
            continue;
        usize a = i + n + 1;
        char q = a < tag.len ? tag.ptr[a] : 0;
        bool quoted = q == '"' || q == '\'';
        usize b = a += quoted;
        while (b < tag.len && (quoted ? tag.ptr[b] != q : tag.ptr[b] != ' ' && tag.ptr[b] != '>'))
            b++;
        return str_sub(tag, a, b);
    }
    return S("");
}

// A <picture> at the start of s, made into one <img> for the theme; returns how much of s it
// took, 0 when it is not one.
static usize picture(ByteBuf *out, Str s, bool dark) {
    usize end = str_find(s, S("</picture>"));
    if (end == STR_NPOS || end > 4000) return 0;
    Str inner = str_sub(s, 0, end);
    Str dark_src = S("");
    for (usize i = 0; i < inner.len; i++) {
        if (inner.ptr[i] != '<') continue;
        usize close = i;
        while (close < inner.len && inner.ptr[close] != '>') close++;
        Str tag = str_sub(inner, i, close);
        if (starts_nocase(str_sub(tag, 1, tag.len), "source") &&
            str_find(tag_attr(tag, "media"), S("dark")) != STR_NPOS) {
            dark_src = tag_attr(tag, "srcset");
            usize space = str_find_char(dark_src, ' ');
            if (space != STR_NPOS) dark_src = str_sub(dark_src, 0, space);
        }
        if (starts_nocase(str_sub(tag, 1, tag.len), "img")) {
            Str src = tag_attr(tag, "src");
            if (dark && dark_src.len && src.len) {
                // The same <img>, with the source of the dark theme.
                usize at = (usize)(src.ptr - tag.ptr);
                array_append(out, (const u8 *)tag.ptr, at);
                array_append(out, (const u8 *)dark_src.ptr, dark_src.len);
                array_append(out, (const u8 *)tag.ptr + at + src.len, tag.len - at - src.len);
                array_push(out, '>');
            } else {
                array_append(out, (const u8 *)tag.ptr, tag.len);
                array_push(out, '>');
            }
            break;
        }
        i = close;
    }
    return end + strlen("</picture>");
}

Str md_prepare(Arena *arena, Str text, bool dark) {
    static const struct {
        const char *tag, *md;
    } k_emphasis[] = {{"<strong>", "**"}, {"</strong>", "**"}, {"<b>", "**"}, {"</b>", "**"},
                      {"<em>", "*"},      {"</em>", "*"},      {"<i>", "*"},  {"</i>", "*"}};
    ByteBuf out = {0};
    bool fence = false, after_dd = false;
    usize i = 0;
    while (i < text.len) {
        usize e = i;
        while (e < text.len && text.ptr[e] != '\n') e++;
        Str line = str_sub(text, i, e), bare = str_trim(line);
        bool last = e >= text.len;
        if (str_starts_with(bare, S("```")) || str_starts_with(bare, S("~~~"))) fence = !fence;
        // What only lays a <details> out: GitHub shows nothing for it.
        bool layout =
            !fence && (str_eq(bare, S("<dl>")) || str_eq(bare, S("</dl>")) ||
                       str_eq(bare, S("<dd>")) || str_eq(bare, S("</dd>")) ||
                       (after_dd && (str_eq(bare, S("<br>")) || str_eq(bare, S("<br/>")))));
        after_dd = !fence && str_eq(bare, S("<dd>"));
        if (!layout) {
            bool code = false;
            for (usize k = 0; k < line.len; k++) {
                char c = line.ptr[k];
                if (c == '`') code = !code;
                if (!fence && !code && c == '<') {
                    Str rest = str_sub(line, k, line.len);
                    if (starts_nocase(rest, "<picture")) {
                        usize took = picture(&out, str_sub(text, i + k, text.len), dark);
                        if (took && i + k + took <= e) {
                            k += took - 1;
                            continue;
                        }
                    }
                    bool done = false;
                    for (usize t = 0; t < ARRAY_LEN(k_emphasis) && !done; t++)
                        if (starts_nocase(rest, k_emphasis[t].tag)) {
                            array_append(&out, (const u8 *)k_emphasis[t].md,
                                         strlen(k_emphasis[t].md));
                            k += strlen(k_emphasis[t].tag) - 1;
                            done = true;
                        }
                    if (done) continue;
                }
                array_push(&out, (u8)c);
            }
        }
        if (!last && !layout) array_push(&out, '\n');
        i = e + 1;
    }
    Str r = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return r;
}

// Where the tag `word` starts a line (after spaces) at or after `from`, outside fenced code;
// STR_NPOS when nowhere.
static usize line_tag(Str text, usize from, const char *word) {
    bool fence = false;
    usize i = 0;
    while (i < text.len) {
        usize e = i;
        while (e < text.len && text.ptr[e] != '\n') e++;
        Str bare = str_trim(str_sub(text, i, e));
        if (str_starts_with(bare, S("```")) || str_starts_with(bare, S("~~~"))) fence = !fence;
        usize lead = (usize)(bare.ptr - text.ptr);
        if (!fence && bare.len && lead >= from && starts_nocase(bare, word)) return lead;
        i = e + 1;
    }
    return STR_NPOS;
}

bool md_details(Str text, Str *before, Str *summary, Str *body, Str *after) {
    usize open = line_tag(text, 0, "<details");
    if (open == STR_NPOS) return false;
    usize open_end = open;
    while (open_end < text.len && text.ptr[open_end] != '>') open_end++;
    if (open_end >= text.len) return false;
    *before = str_sub(text, 0, open);
    Str rest = str_sub(text, open_end + 1, text.len);
    // Its summary: the first <summary> before anything else of note, else none.
    *summary = S("Details");
    usize s0 = str_find(rest, S("<summary"));
    usize start = 0;
    if (s0 != STR_NPOS && !str_trim(str_sub(rest, 0, s0)).len) {
        usize s1 = s0;
        while (s1 < rest.len && rest.ptr[s1] != '>') s1++;
        usize s2 = str_find(str_sub(rest, s1, rest.len), S("</summary>"));
        if (s1 < rest.len && s2 != STR_NPOS) {
            *summary = str_trim(str_sub(rest, s1 + 1, s1 + s2));
            start = s1 + s2 + strlen("</summary>");
        }
    }
    // What it holds, to the </details> that closes it: those inside it are its own.
    Str inner = str_sub(rest, start, rest.len);
    u32 depth = 1;
    usize at = 0;
    while (depth) {
        usize next_open = line_tag(inner, at, "<details");
        usize next_close = str_find(str_sub(inner, at, inner.len), S("</details>"));
        if (next_close == STR_NPOS) {
            at = inner.len; // never closed: it holds the rest
            break;
        }
        next_close += at;
        if (next_open != STR_NPOS && next_open < next_close) {
            depth++, at = next_open + 1;
        } else {
            depth--, at = next_close + (depth ? strlen("</details>") : 0);
        }
    }
    *body = str_sub(inner, 0, at);
    usize tail = MIN(at + strlen("</details>"), inner.len);
    *after = at < inner.len ? str_sub(inner, tail, inner.len) : S("");
    return true;
}

// The <details> that were opened, by their text: GitHub shows them closed.
static u64 g_details_open[128];

static bool details_open(u64 key) {
    for (u32 i = 0; i < ARRAY_LEN(g_details_open); i++)
        if (g_details_open[i] == key) return true;
    return false;
}

static void details_toggle(u64 key) {
    for (u32 i = 0; i < ARRAY_LEN(g_details_open); i++)
        if (g_details_open[i] == key) {
            g_details_open[i] = 0;
            return;
        }
    // The oldest opened is forgotten first.
    memmove(g_details_open + 1, g_details_open, sizeof g_details_open - sizeof g_details_open[0]);
    g_details_open[0] = key;
}

static f32 md_parts(Str text, f32 x, f32 y, f32 w, u32 depth) {
    f32 cy = y;
    // Those that follow one another are walked here: only one inside another goes deeper, so
    // a long list of them does not use up the depth.
    for (bool first = true;; first = false) {
        if (!first) {
            if (!str_trim(text).len) break;
            cy += px(8);
        }
        Str before, summary, body, after;
        if (depth >= 8 || !md_details(text, &before, &summary, &body, &after)) {
            cy += md_flat(text, x, cy, w);
            break;
        }
        if (str_trim(before).len) cy += md_flat(before, x, cy, w) + px(8);
        u64 key = (str_hash(summary) * 31 ^ str_hash(body)) | 1;
        bool open = details_open(key);
        // The summary, with a chevron that says whether it is open, lit under the pointer; a
        // click opens or closes it.
        f32 isz = px(12), lh = fm(F_UI).line_height;
        f32 sh = md_flat(summary, x + px(18), cy, w - px(18));
        sh = MAX(sh, lh);
        RectF row = {x - px(4), cy - px(2), w + px(4), sh + px(4)};
        bool hot = ui_hover(row);
        draw_icon(open ? IC_CHEV_DOWN : IC_CHEV_RIGHT, x, cy + roundf((lh + px(3) - isz) * 0.5f),
                  isz, hot ? T.text : T.dim);
        if (ui_click(row)) {
            details_toggle(key);
            md_cache_clear();
            g.dirty = true;
        }
        cy += sh;
        if (open && str_trim(body).len) cy += px(8) + md_parts(body, x, cy, w, depth + 1);
        text = after;
    }
    return cy - y;
}

f32 md_draw(Str text, f32 x, f32 y, f32 w) {
    if (!text.len) return 0;
    return md_parts(md_prepare(g.frame, text, theme_dark()), x, y, w, 0);
}

f32 md_draw_links_only(Str text, f32 x, f32 y, f32 w) {
    g_md_links_only = true;
    f32 h = md_draw(text, x, y, w);
    g_md_links_only = false;
    return h;
}

static struct {
    bool painting;
    Event ev;
    f32 mx, my;
    bool on;
} g_measure;

void measure_begin(void) {
    ASSERT(!g_measure.on);
    g_measure.on = true;
    g_measure.painting = g.painting;
    g_measure.ev = g.ev;
    g_measure.mx = g.mx, g_measure.my = g.my;
    g.painting = false;
    g.ev.kind = EV_NONE;
    g.mx = g.my = -1e6f;
}

void measure_end(void) {
    g_measure.on = false;
    g.painting = g_measure.painting;
    g.ev = g_measure.ev;
    g.mx = g_measure.mx, g.my = g_measure.my;
}
