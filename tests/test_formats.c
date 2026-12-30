// Tests of the readers of what comes from outside and had none: the PNG decoder of base/png,
// the Markdown of text/markdown, and the SHA-256 a download is checked with.
#include "prop.h"
#include "test.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/png.h"
#include "base/sha256.h"
#include "text/markdown.h"

#include <stdlib.h>
#include <string.h>

// --- a PNG made by hand ------------------------------------------------------------------------

static u32 crc32_of(const u8 *data, usize len) {
    u32 c = 0xffffffffu;
    for (usize i = 0; i < len; i++) {
        c ^= data[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}

static void put_u32(ByteBuf *b, u32 v) {
    u8 be[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
    array_append(b, be, 4);
}

static void put_chunk(ByteBuf *b, const char *type, const u8 *data, u32 len) {
    put_u32(b, len);
    usize start = b->len;
    array_append(b, (const u8 *)type, 4);
    if (len) array_append(b, data, len);
    put_u32(b, crc32_of(b->items + start, b->len - start));
}

// An RGBA image of 8 bits a channel whose rows are stored, not compressed. `claimed_w` and
// `claimed_h` go in the header; the rows are those of `w` by `h`.
static ByteBuf png_make(u32 claimed_w, u32 claimed_h, u32 w, u32 h, const u8 *rgba) {
    ByteBuf b = {0};
    array_append(&b, (const u8 *)"\x89PNG\r\n\x1a\n", 8);
    ByteBuf head = {0};
    put_u32(&head, claimed_w);
    put_u32(&head, claimed_h);
    const u8 rest[5] = {8, 6, 0, 0, 0};
    array_append(&head, rest, 5);
    put_chunk(&b, "IHDR", head.items, (u32)head.len);
    array_free(&head);

    ByteBuf rows = {0};
    for (u32 y = 0; y < h; y++) {
        array_push(&rows, 0); // no filter
        array_append(&rows, rgba + (usize)y * w * 4, (usize)w * 4);
    }
    u32 a = 1, s = 0;
    for (usize i = 0; i < rows.len; i++) {
        a = (a + rows.items[i]) % 65521;
        s = (s + a) % 65521;
    }
    ByteBuf z = {0};
    const u8 zhead[2] = {0x78, 0x01};
    array_append(&z, zhead, 2);
    u16 n = (u16)rows.len;
    const u8 stored[5] = {1, (u8)n, (u8)(n >> 8), (u8)~n, (u8)(~n >> 8)};
    array_append(&z, stored, 5);
    array_append(&z, rows.items, rows.len);
    put_u32(&z, (s << 16) | a);
    put_chunk(&b, "IDAT", z.items, (u32)z.len);
    array_free(&z);
    array_free(&rows);
    put_chunk(&b, "IEND", NULL, 0);
    return b;
}

static const u8 k_four[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 9, 8, 7, 255};

TEST(png_decodes_an_image_made_by_hand) {
    ByteBuf b = png_make(2, 2, 2, 2, k_four);
    Str data = {(char *)b.items, b.len};
    CHECK(png_is(data));
    int w = 0, h = 0;
    u8 *px = png_decode(data, &w, &h);
    CHECK(px != NULL);
    CHECK_EQ(w, 2);
    CHECK_EQ(h, 2);
    if (px) CHECK(memcmp(px, k_four, sizeof k_four) == 0);
    free(px);
    // Cut before its rows it is not an image; cut anywhere, nothing is read past the cut.
    for (usize cut = 0; cut < b.len; cut++) {
        px = png_decode((Str){(char *)b.items, cut}, &w, &h);
        if (cut <= 8 + 25) CHECK(px == NULL);
        free(px);
    }
    array_free(&b);
    CHECK(!png_is(S("")));
    CHECK(!png_is(S("GIF89a")));
}

// A small file that says it is enormous is refused by what its header claims, before memory
// is asked for it.
TEST(png_refuses_a_size_it_would_not_hold) {
    int w = 0, h = 0;
    ByteBuf b = png_make(PNG_MAX_SIDE, PNG_MAX_SIDE, 2, 2, k_four);
    CHECK((u64)PNG_MAX_SIDE * PNG_MAX_SIDE > PNG_MAX_PIXELS);
    CHECK(png_decode((Str){(char *)b.items, b.len}, &w, &h) == NULL);
    array_free(&b);
    b = png_make(PNG_MAX_SIDE + 1, 1, 2, 2, k_four);
    CHECK(png_decode((Str){(char *)b.items, b.len}, &w, &h) == NULL);
    array_free(&b);
    b = png_make(0, 2, 2, 2, k_four);
    CHECK(png_decode((Str){(char *)b.items, b.len}, &w, &h) == NULL);
    array_free(&b);
    // Within the limits but with rows for far less: not a complete image.
    b = png_make(4000, 4000, 2, 2, k_four);
    CHECK(png_decode((Str){(char *)b.items, b.len}, &w, &h) == NULL);
    array_free(&b);
}

// Any bytes, and a true image with some of its bytes changed: an image within the limits or
// nothing, and nothing read or written out of bounds (the sanitizers watch).
PROP(png_prop_decode_takes_any_bytes, 600) {
    ByteBuf b = {0};
    if (prop_bool(p)) {
        Str any = prop_bytes(p, 300);
        if (prop_bool(p)) array_append(&b, (const u8 *)"\x89PNG\r\n\x1a\n", 8);
        array_append(&b, (const u8 *)any.ptr, any.len);
    } else {
        b = png_make(1 + prop_u32(p, 3), 1 + prop_u32(p, 3), 2, 2, k_four);
        u32 changes = 1 + prop_u32(p, 5);
        for (u32 i = 0; i < changes; i++)
            b.items[prop_u32(p, (u32)b.len - 1)] = (u8)prop_u32(p, 255);
    }
    int w = 0, h = 0;
    u8 *px = png_decode((Str){(char *)b.items, b.len}, &w, &h);
    if (px) {
        PROP_CHECK(w > 0 && h > 0 && w <= PNG_MAX_SIDE && h <= PNG_MAX_SIDE);
        PROP_CHECK((u64)w * (u64)h <= PNG_MAX_PIXELS);
        // Every pixel given can be read.
        u32 sum = 0;
        for (usize i = 0; i < (usize)w * (usize)h * 4; i++) sum += px[i];
        (void)sum;
    }
    free(px);
    array_free(&b);
}

// --- SHA-256 -----------------------------------------------------------------------------------

static void sha_hex(const char *text, usize len, u32 times, char hex[65]) {
    Sha256 s;
    sha256_init(&s);
    for (u32 i = 0; i < times; i++) sha256_update(&s, text, len);
    sha256_finish(&s, hex);
}

// The vectors of the standard (FIPS 180-4, and the long one of its examples).
TEST(sha256_known_answers) {
    char hex[65];
    sha_hex("", 0, 1, hex);
    CHECK_STR(str_from_cstr(hex),
              S("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    sha_hex("abc", 3, 1, hex);
    CHECK_STR(str_from_cstr(hex),
              S("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sha_hex(two, strlen(two), 1, hex);
    CHECK_STR(str_from_cstr(hex),
              S("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    sha_hex("aaaaaaaaaa", 10, 100000, hex);
    CHECK_STR(str_from_cstr(hex),
              S("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
    // Given in pieces of any size, the digest is the same.
    Sha256 s;
    sha256_init(&s);
    for (usize at = 0, step = 1; at < strlen(two); at += step, step++)
        sha256_update(&s, two + at, MIN(step, strlen(two) - at));
    sha256_finish(&s, hex);
    CHECK_STR(str_from_cstr(hex),
              S("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
}

// --- Markdown ----------------------------------------------------------------------------------

// Any text, with what Markdown is made of in plenty: blocks whose fields hold together, and
// nothing read out of bounds (the sanitizers watch).
PROP(markdown_prop_parse_takes_any_text, 500) {
    Str text = prop_bool(p) ? prop_bytes(p, 400)
                            : prop_from(p, S("*_`~[]()!<>#|-+>:\\ \n\t1.ax&;\"=/"), 600);
    Arena *a = prop_arena(p);
    MdBlocks blocks = {0};
    markdown_parse(a, text, &blocks);
    for (usize i = 0; i < blocks.len; i++) {
        const MdBlock *b = &blocks.items[i];
        PROP_CHECK(b->kind <= MD_TABLE);
        PROP_CHECK(b->kind != MD_HEADING || (b->level >= 1 && b->level <= 6));
        PROP_CHECK(b->task >= -1 && b->task <= 1);
        PROP_CHECK(b->text.count == 0 || b->text.items != NULL);
        for (u32 s = 0; s < b->text.count; s++) {
            const MdSpan *sp = &b->text.items[s];
            PROP_CHECK(sp->flags <= (MD_BOLD | MD_ITALIC | MD_CODE | MD_STRIKE));
            // An image's description is kept as written, line feeds included.
            PROP_CHECK(sp->image || str_find_char(sp->text, '\n') == STR_NPOS);
        }
        if (b->kind == MD_TABLE) {
            PROP_CHECK(b->columns >= 1 && b->rows >= 1);
            PROP_CHECK(b->cells != NULL && b->aligns != NULL);
            for (u32 c = 0; c < b->rows * b->columns; c++)
                PROP_CHECK(b->cells[c].count == 0 || b->cells[c].items != NULL);
        }
    }
    array_free(&blocks);
}

TEST(markdown_blocks_of_a_small_text) {
    Arena *a = arena_new(KB(64));
    MdBlocks blocks = {0};
    markdown_parse(a, S("# Title\n\nSome **bold** text.\n\n```c\nint x;\n```\n\n---\n"), &blocks);
    CHECK_EQ(blocks.len, 4);
    if (blocks.len == 4) {
        CHECK_EQ(blocks.items[0].kind, MD_HEADING);
        CHECK_EQ(blocks.items[0].level, 1);
        CHECK_EQ(blocks.items[1].kind, MD_PARAGRAPH);
        CHECK_EQ(blocks.items[2].kind, MD_CODE_BLOCK);
        CHECK_STR(blocks.items[2].language, S("c"));
        CHECK_STR(str_trim(blocks.items[2].code), S("int x;"));
        CHECK_EQ(blocks.items[3].kind, MD_RULE);
    }
    array_free(&blocks);
    arena_free(a);
}
