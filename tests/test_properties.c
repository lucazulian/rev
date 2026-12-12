// Properties of the layers under the application, checked on generated input (see prop.h).
// Each name starts with its area, so `rev_tests json` runs JSON's examples and properties
// together, and `rev_tests _prop_` runs every property.
#include "prop.h"

#include "base/array.h"
#include "base/base64.h"
#include "base/json.h"
#include "base/utf8.h"
#include "net/hosting.h"
#include "platform/os.h"
#include "text/diff.h"
#include "workspace/git.h"
#include "workspace/review.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// --- UTF-8 ----------------------------------------------------------------------------------

PROP(utf8_prop_sanitize_gives_valid_text, 300) {
    Str s = prop_chance(p, 50) ? prop_bytes(p, 40) : prop_utf8(p, 40);
    bool valid = utf8_valid(s);
    prop_label(p, valid ? "valid input" : "invalid input");
    usize prefix = utf8_valid_prefix(s);
    PROP_CHECK(prefix <= s.len);
    PROP_CHECK(utf8_valid(str_sub(s, 0, prefix)));
    PROP_CHECK_EQ(valid, prefix == s.len);
    Str clean = utf8_sanitize(prop_arena(p), s);
    PROP_CHECK(utf8_valid(clean));
    if (valid) PROP_CHECK_STR(clean, s);
}

PROP(utf8_prop_decode_walks_the_whole_text, 300) {
    Str s = prop_chance(p, 70) ? prop_utf8(p, 60) : prop_bytes(p, 60);
    usize at = 0, points = 0, units = 0;
    bool all_valid = true;
    while (at < s.len) {
        u32 cp;
        bool ok;
        u32 n = utf8_decode((const u8 *)s.ptr + at, s.len - at, &cp, &ok);
        PROP_CHECK(n >= 1 && n <= 4 && at + n <= s.len);
        if (n == 0) break;
        PROP_CHECK(cp <= 0x10FFFF);
        if (ok) {
            u8 enc[4];
            PROP_CHECK_EQ(utf8_encode(cp, enc), n); // shortest form only
            PROP_CHECK(memcmp(enc, s.ptr + at, n) == 0);
        } else {
            PROP_CHECK_EQ(cp, UTF8_REPLACEMENT);
            PROP_CHECK_EQ(n, 1);
        }
        all_valid &= ok;
        points++;
        units += cp > 0xFFFF ? 2 : 1;
        at += n;
    }
    PROP_CHECK_EQ(all_valid, utf8_valid(s));
    if (all_valid) {
        PROP_CHECK_EQ(utf8_count(s), points);
        PROP_CHECK_EQ(utf8_utf16_len(s), units);
    }
}

// --- Base64 ---------------------------------------------------------------------------------

PROP(base64_prop_roundtrip, 300) {
    Str data = prop_bytes(p, 64);
    Str enc = base64_encode(prop_arena(p), data);
    PROP_CHECK_EQ(enc.len, (data.len + 2) / 3 * 4);
    Str dec = {0};
    PROP_CHECK(base64_decode(prop_arena(p), enc, &dec));
    PROP_CHECK_STR(dec, data);
    // A length that is not a multiple of four is never canonical.
    Str longer = str_concat(prop_arena(p), enc, prop_chance(p, 50) ? S("A") : S("AAA"));
    PROP_CHECK(!base64_decode(prop_arena(p), longer, &dec));
}

PROP(base64_prop_decode_accepts_only_what_encode_makes, 300) {
    Str text = prop_from(p, S("AQgw+/=Zz09"), 16);
    Str dec = {0};
    if (!base64_decode(prop_arena(p), text, &dec)) return;
    prop_label(p, "decoded");
    PROP_CHECK_STR(base64_encode(prop_arena(p), dec), text);
}

// --- Strings --------------------------------------------------------------------------------

static usize naive_find(Str h, Str n) {
    if (n.len == 0) return 0;
    for (usize i = 0; i + n.len <= h.len; i++)
        if (memcmp(h.ptr + i, n.ptr, n.len) == 0) return i;
    return STR_NPOS;
}

PROP(str_prop_find_matches_naive_search, 400) {
    Str h = prop_from(p, S("ab"), 30), n = prop_from(p, S("ab"), 4);
    usize want = naive_find(h, n);
    prop_label(p, want != STR_NPOS ? "found" : "not found");
    PROP_CHECK_EQ(str_find(h, n), want);
}

// --- JSON -----------------------------------------------------------------------------------

static void gen_json(Prop *p, JsonWriter *w, u32 depth) {
    u32 kind = prop_weighted(p, (const u32[]){5, 5, 15, 15, depth ? 6 : 0, depth ? 6 : 0}, 6);
    switch (kind) {
    case 0:
        json_write_null(w);
        break;
    case 1:
        json_write_bool(w, prop_bool(p));
        break;
    case 2:
        if (prop_bool(p))
            json_write_int(w, prop_i64(p, INT64_MIN / 2, INT64_MAX / 2));
        else
            json_write_num(w, prop_f64(p));
        break;
    case 3:
        json_write_str(w, prop_chance(p, 80) ? prop_utf8(p, 20) : prop_bytes(p, 10));
        break;
    case 4: {
        json_begin_array(w);
        u32 n = 0;
        while (prop_more(p, &n, 3, 8)) gen_json(p, w, depth - 1);
        json_end_array(w);
        break;
    }
    default: {
        json_begin_object(w);
        u32 n = 0;
        while (prop_more(p, &n, 3, 8)) {
            json_key(w, str_cstr(prop_arena(p), prop_utf8(p, 8)));
            gen_json(p, w, depth - 1);
        }
        json_end_object(w);
        break;
    }
    }
}

static bool json_same(const JsonValue *a, const JsonValue *b) {
    if (a->type != b->type) return false;
    switch (a->type) {
    case JSON_NULL:
        return true;
    case JSON_BOOL:
        return a->boolean == b->boolean;
    case JSON_NUMBER:
        return a->number == b->number;
    case JSON_STRING:
        return str_eq(a->string, b->string);
    case JSON_ARRAY:
        if (a->item_count != b->item_count) return false;
        for (u32 i = 0; i < a->item_count; i++)
            if (!json_same(a->items[i], b->items[i])) return false;
        return true;
    case JSON_OBJECT:
        if (a->member_count != b->member_count) return false;
        for (u32 i = 0; i < a->member_count; i++)
            if (!str_eq(a->members[i].key, b->members[i].key) ||
                !json_same(a->members[i].value, b->members[i].value))
                return false;
        return true;
    }
    return false;
}

// The same value written for people and for programs reads back the same, and the pretty
// text is the compact one with blanks between the tokens.
PROP(json_prop_pretty_reads_like_compact, 300) {
    u32 indent = prop_u32(p, 8) + 1;
    ByteBuf compact = {0}, pretty = {0};
    JsonWriter w = json_writer(&compact);
    gen_json(p, &w, 4);
    Str text = {(const char *)compact.items, compact.len};
    prop_note(p, "json %.*s, indent %u", STR_ARG(text), indent);
    JsonValue *v = json_parse(prop_arena(p), text, NULL);
    PROP_CHECK(v != NULL);
    if (v) {
        JsonWriter wp = json_writer_pretty(&pretty, indent);
        json_write_value(&wp, v);
        PROP_CHECK_EQ(wp.depth, 0);
        Str again = {(const char *)pretty.items, pretty.len};
        JsonValue *v2 = json_parse(prop_arena(p), again, NULL);
        PROP_CHECK(v2 != NULL && json_same(v, v2));
        // Written again compactly, the pretty value gives the compact text of the first.
        ByteBuf back = {0}, first = {0};
        JsonWriter wb = json_writer(&back), wf = json_writer(&first);
        if (v2) json_write_value(&wb, v2);
        json_write_value(&wf, v);
        PROP_CHECK_STR(((Str){(const char *)back.items, back.len}),
                       ((Str){(const char *)first.items, first.len}));
        array_free(&back);
        array_free(&first);
    }
    array_free(&compact);
    array_free(&pretty);
}

PROP(json_prop_written_values_parse_back, 300) {
    ByteBuf first = {0}, second = {0};
    JsonWriter w = json_writer(&first);
    gen_json(p, &w, 4);
    Str text = {(const char *)first.items, first.len};
    prop_note(p, "json %.*s", STR_ARG(text));
    Str error = {0};
    JsonValue *v = json_parse(prop_arena(p), text, &error);
    PROP_CHECK(v != NULL);
    if (v) {
        prop_label(p, v->type == JSON_OBJECT || v->type == JSON_ARRAY ? "container" : "scalar");
        JsonWriter w2 = json_writer(&second);
        json_write_value(&w2, v);
        Str again = {(const char *)second.items, second.len};
        JsonValue *v2 = json_parse(prop_arena(p), again, NULL);
        PROP_CHECK(v2 != NULL && json_same(v, v2));
        // The text may change once (an integer from json_write_int can come back in the form
        // json_write_num gives it), but writing what was read is then a fixed point.
        if (v2) {
            ByteBuf third = {0};
            JsonWriter w3 = json_writer(&third);
            json_write_value(&w3, v2);
            PROP_CHECK_STR(((Str){(const char *)third.items, third.len}), again);
            array_free(&third);
        }
    }
    array_free(&first);
    array_free(&second);
}

PROP(json_prop_damaged_text_parses_or_fails_cleanly, 300) {
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    gen_json(p, &w, 3);
    u32 damage = 0;
    while (buf.len && prop_more(p, &damage, 2, 4)) {
        u32 at = prop_u32(p, (u32)buf.len - 1);
        buf.items[at] = (u8)prop_from(p, S("{}[]\",:01e-.ntf\\ /*"), 1).ptr[0];
    }
    Str text = {(const char *)buf.items, buf.len};
    Str error = {0};
    JsonValue *v = json_parse(prop_arena(p), text, &error);
    prop_label(p, v ? "still parses" : "rejected");
    if (v) {
        PROP_CHECK(error.len == 0);
        ByteBuf again = {0};
        JsonWriter w2 = json_writer(&again);
        json_write_value(&w2, v);
        JsonValue *v2 =
            json_parse(prop_arena(p), (Str){(const char *)again.items, again.len}, NULL);
        PROP_CHECK(v2 != NULL && json_same(v, v2));
        array_free(&again);
    } else {
        PROP_CHECK(error.len > 0);
    }
    array_free(&buf);
}

// --- Diff -----------------------------------------------------------------------------------

typedef Array(Str) Lines;

static void split_lines(Str text, Lines *out) {
    usize start = 0;
    for (usize i = 0; i < text.len; i++) {
        if (text.ptr[i] != '\n') continue;
        array_push(out, str_sub(text, start, i));
        start = i + 1;
    }
    if (start < text.len) array_push(out, str_sub(text, start, text.len));
}

static usize lcs_len(const Lines *a, const Lines *b) {
    usize *row = calloc(b->len + 1, sizeof *row);
    for (usize i = 0; i < a->len; i++) {
        usize diag = 0;
        for (usize j = 0; j < b->len; j++) {
            usize up = row[j + 1];
            row[j + 1] = str_eq(a->items[i], b->items[j]) ? diag + 1 : MAX(up, row[j]);
            diag = up;
        }
    }
    usize len = row[b->len];
    free(row);
    return len;
}

// A text and a variation of it: some of its lines removed, changed or added.
static Str vary(Prop *p, Str text) {
    if (prop_chance(p, 20)) return prop_lines(p, 12, 6);
    Lines lines = {0};
    split_lines(text, &lines);
    ByteBuf out = {0};
    for (usize i = 0; i <= lines.len; i++) {
        while (prop_chance(p, 15)) {
            Str extra = prop_lines(p, 1, 6);
            array_append(&out, extra.ptr, extra.len);
            if (!extra.len || extra.ptr[extra.len - 1] != '\n') array_push(&out, '\n');
        }
        if (i == lines.len) break;
        u32 what = prop_weighted(p, (const u32[]){80, 10, 10}, 3);
        if (what == 1) continue; // removed
        Str line = what == 2 ? prop_one_of(p, (const char *const[]){"changed", "x;", ""}, 3)
                             : lines.items[i];
        array_append(&out, line.ptr, line.len);
        array_push(&out, '\n');
    }
    array_free(&lines);
    Str s = str_dup(prop_arena(p), (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

PROP(diff_prop_hunks_rebuild_the_new_text, 300) {
    Str a = prop_lines(p, 14, 6), b = vary(p, a);
    prop_note(p, "old \"%.*s\"", STR_ARG(a));
    prop_note(p, "new \"%.*s\"", STR_ARG(b));
    DiffHunks hunks = {0};
    diff_lines(a, b, &hunks);
    Lines la = {0}, lb = {0};
    split_lines(a, &la);
    split_lines(b, &lb);
    usize i = 0, j = 0, edits = 0;
    for (usize h = 0; h < hunks.len && !prop_failed(p); h++) {
        DiffHunk k = hunks.items[h];
        PROP_CHECK(k.old_count + k.new_count > 0);
        PROP_CHECK(k.old_start >= i && k.new_start >= j);
        PROP_CHECK(h == 0 || k.old_start > i); // maximal: hunks never touch
        PROP_CHECK(k.old_start + k.old_count <= la.len && k.new_start + k.new_count <= lb.len);
        PROP_CHECK_EQ(k.old_start - i, k.new_start - j);
        if (prop_failed(p)) break;
        for (; i < k.old_start; i++, j++) PROP_CHECK_STR(la.items[i], lb.items[j]);
        i += k.old_count;
        j += k.new_count;
        edits += k.old_count + k.new_count;
    }
    if (!prop_failed(p)) {
        PROP_CHECK_EQ(la.len - i, lb.len - j);
        for (; i < la.len && j < lb.len; i++, j++) PROP_CHECK_STR(la.items[i], lb.items[j]);
        // Small inputs are far below the coarse-hunk limit, so the script is the shortest.
        PROP_CHECK_EQ(edits, la.len + lb.len - 2 * lcs_len(&la, &lb));
    }
    prop_label(p, hunks.len == 0 ? "no change" : hunks.len == 1 ? "one hunk" : "several hunks");
    array_free(&la);
    array_free(&lb);
    array_free(&hunks);
}

PROP(diff_prop_words_are_ordered_ranges, 300) {
    Str alphabet = S("abc xyz_();=\t");
    Str a = prop_from(p, alphabet, 40);
    Str b = prop_chance(p, 50) ? prop_from(p, alphabet, 40) : a;
    if (b.len && prop_chance(p, 70)) { // a small change of a
        ByteBuf m = {0};
        u32 at = prop_u32(p, (u32)a.len);
        Str ins = prop_from(p, S("xy _(;"), 5);
        array_append(&m, a.ptr, at);
        array_append(&m, ins.ptr, ins.len);
        array_append(&m, a.ptr + at, a.len - at);
        b = str_dup(prop_arena(p), (Str){(const char *)m.items, m.len});
        array_free(&m);
    }
    DiffSpans sa = {0}, sb = {0};
    if (diff_words(a, b, &sa, &sb)) {
        prop_label(p, "compared word by word");
        const DiffSpans *spans[2] = {&sa, &sb};
        const usize lens[2] = {a.len, b.len};
        for (u32 side = 0; side < 2; side++) {
            u32 prev = 0;
            for (usize i = 0; i < spans[side]->len; i++) {
                DiffSpan s = spans[side]->items[i];
                PROP_CHECK(s.start < s.end && s.end <= lens[side]);
                PROP_CHECK(i == 0 || s.start > prev); // apart
                prev = s.end;
            }
        }
        if (str_eq(a, b)) PROP_CHECK(sa.len == 0 && sb.len == 0);
    } else {
        PROP_CHECK(sa.len == 0 && sb.len == 0);
    }
    array_free(&sa);
    array_free(&sb);
}

// --- Git branches and stashes ---------------------------------------------------------------

static void put_fields(ByteBuf *out, const Str *fields, u32 n) {
    for (u32 i = 0; i < n; i++) {
        if (i) array_push(out, 0);
        array_append(out, (const u8 *)fields[i].ptr, fields[i].len);
    }
    array_push(out, '\n');
}

// A cell of the blame column is valid UTF-8 and exactly as many characters as the column is
// wide, whoever the author is and whenever the line was written.
PROP(git_prop_blame_label_fills_its_column, 300) {
    GitBlameLine b = {.author = prop_bool(p) ? prop_utf8(p, 30) : prop_bytes(p, 30),
                      .time = (i64)prop_u32(p, 2000000000)};
    i64 now = (i64)prop_u32(p, 2000000000);
    char out[GIT_BLAME_BYTES];
    git_blame_label(&b, now, out, sizeof out);
    Str s = str_from_cstr(out);
    PROP_CHECK(utf8_valid(s));
    u32 columns = 0;
    for (usize i = 0; i < s.len; i++) columns += ((u8)s.ptr[i] & 0xC0) != 0x80;
    PROP_CHECK_EQ(columns, GIT_BLAME_COLUMNS);
    for (usize i = 0; i < s.len; i++) PROP_CHECK((u8)s.ptr[i] >= 0x20 && s.ptr[i] != 0x7f);
}

// A model's answer cleaned into a commit message is something git takes as written: no blank
// line at either end, no space at the end of a line, one blank line after the subject and
// never two in a row. Nothing but white space, a fence or a pair of quotes is lost.
PROP(git_prop_message_clean_is_tidy, 400) {
    Arena *a = prop_arena(p);
    Str answer = prop_from(p, S("ab `\"'\n\n\t\r"), 40);
    Str got = git_message_clean(answer, a);
    PROP_CHECK(!got.len || (got.ptr[0] != '\n' && got.ptr[got.len - 1] != '\n'));
    PROP_CHECK(str_find(got, S("\n\n\n")) == STR_NPOS);
    PROP_CHECK(str_find(got, S(" \n")) == STR_NPOS && str_find(got, S("\t\n")) == STR_NPOS);
    PROP_CHECK(str_find_char(got, '\r') == STR_NPOS || str_find(got, S("\r\n")) == STR_NPOS);
    usize eol = str_find_char(got, '\n');
    if (eol != STR_NPOS) PROP_CHECK(got.ptr[eol + 1] == '\n');
    u32 letters_in = 0, letters_out = 0;
    for (usize i = 0; i < answer.len; i++)
        letters_in += answer.ptr[i] == 'a' || answer.ptr[i] == 'b';
    for (usize i = 0; i < got.len; i++) letters_out += got.ptr[i] == 'a' || got.ptr[i] == 'b';
    PROP_CHECK_EQ(letters_out, letters_in);
    // The prompt holds the diff whole when it fits, and never more of it than the budget.
    Str diff = prop_from(p, S("+-x\n"), 30);
    u32 budget = prop_u32(p, 40);
    Str system, user;
    git_message_prompt(diff, S(""), budget, a, &system, &user);
    Str open = S("```diff\n");
    usize at = str_find(user, open);
    PROP_CHECK(at != STR_NPOS);
    if (at != STR_NPOS) {
        Str rest = str_sub(user, at + open.len, user.len);
        bool whole = diff.len <= budget;
        PROP_CHECK(whole == (str_find(user, S("not shown")) == STR_NPOS));
        if (whole) PROP_CHECK(str_starts_with(rest, diff));
        usize shown = str_find(rest, S("```"));
        PROP_CHECK(shown != STR_NPOS && shown <= (usize)budget + 1);
    }
}

// What git writes for a list of branches, with lines of the wrong shape among them, parses
// back to the same branches, in the same order.
PROP(git_prop_branches_written_parse_back, 300) {
    Arena *a = prop_arena(p);
    Str chars = S("ab /-_'*.:{}@ \t");
    GitBranch want[16];
    u32 lines = 0, count = 0;
    ByteBuf text = {0};
    while (prop_more(p, &lines, 6, ARRAY_LEN(want))) {
        if (prop_chance(p, 20)) {
            // A line with another number of fields than five.
            Str junk[8];
            u32 n = prop_u32(p, 7);
            if (n >= 5) n++;
            for (u32 i = 0; i < n; i++) junk[i] = prop_from(p, chars, 4);
            put_fields(&text, junk, n);
            continue;
        }
        GitBranch *b = &want[count++];
        b->head = prop_bool(p);
        b->name = str_concat(a, S("b"), prop_from(p, chars, 8));
        b->author = prop_from(p, chars, 8);
        b->when = prop_from(p, chars, 8);
        b->subject = prop_from(p, chars, 12);
        Str fields[5] = {b->head ? S("*") : S(" "), b->name, b->author, b->when, b->subject};
        put_fields(&text, fields, 5);
    }
    if (text.len && prop_bool(p)) text.len--; // the last newline is optional
    GitBranch *got;
    u32 n = git_parse_branches((Str){(const char *)text.items, text.len}, a, &got);
    PROP_CHECK_EQ(n, count);
    for (u32 i = 0; i < MIN(n, count); i++) {
        PROP_CHECK_STR(got[i].name, want[i].name);
        PROP_CHECK_STR(got[i].author, want[i].author);
        PROP_CHECK_STR(got[i].when, want[i].when);
        PROP_CHECK_STR(got[i].subject, want[i].subject);
        PROP_CHECK(got[i].head == want[i].head);
    }
    array_free(&text);
}

// A hash git could write: 40 hexadecimal digits, the first few drawn.
static Str prop_hash(Prop *p, Arena *a) {
    Str head = prop_from(p, S("0123456789abcdef"), 6);
    return str_fmt(a, "%.*s%.*s", STR_ARG(head), (int)(40 - head.len),
                   "0000000000000000000000000000000000000000");
}

// What git log writes for a list of commits, with lines of the wrong shape among them, parses
// back to the same commits, in the same order.
PROP(git_prop_log_written_parse_back, 300) {
    Arena *a = prop_arena(p);
    Str chars = S("ab /-_'*.:{}@>,\t");
    GitCommit want[12];
    Str parents[12][3];
    u32 lines = 0, count = 0;
    ByteBuf text = {0};
    while (prop_more(p, &lines, 5, ARRAY_LEN(want))) {
        if (prop_chance(p, 20)) {
            // Six fields, one of them broken: a short hash, a letter in the time.
            Str junk[6] = {prop_hash(p, a), S(""), S("x"), S("1"), S(""), S("s")};
            static const u32 field[] = {0, 1, 3};
            static const char *const bad[] = {"abc", "xyz", "1x"};
            u32 broken = prop_u32(p, 2);
            junk[field[broken]] = str_from_cstr(bad[broken]);
            put_fields(&text, junk, 6);
            continue;
        }
        GitCommit *c = &want[count];
        c->hash = prop_hash(p, a);
        c->parents = parents[count];
        c->parent_count = prop_u32(p, 3);
        Str list = S("");
        for (u32 i = 0; i < c->parent_count; i++) {
            c->parents[i] = prop_hash(p, a);
            list = str_fmt(a, "%.*s%s%.*s", STR_ARG(list), i ? " " : "", STR_ARG(c->parents[i]));
        }
        c->author = prop_from(p, chars, 8);
        c->time = prop_u32(p, 2000000000);
        c->refs = prop_from(p, chars, 12);
        c->subject = prop_from(p, chars, 12);
        Str fields[6] = {c->hash, list,      c->author, str_fmt(a, "%lld", (long long)c->time),
                         c->refs, c->subject};
        put_fields(&text, fields, 6);
        count++;
    }
    if (text.len && prop_bool(p)) text.len--; // the last newline is optional
    GitCommit *got;
    u32 n = git_parse_log((Str){(const char *)text.items, text.len}, a, &got);
    PROP_CHECK_EQ(n, count);
    for (u32 i = 0; i < MIN(n, count); i++) {
        PROP_CHECK_STR(got[i].hash, want[i].hash);
        PROP_CHECK_EQ(got[i].parent_count, want[i].parent_count);
        for (u32 k = 0; k < MIN(got[i].parent_count, want[i].parent_count); k++)
            PROP_CHECK_STR(got[i].parents[k], want[i].parents[k]);
        PROP_CHECK_STR(got[i].author, want[i].author);
        PROP_CHECK_EQ(got[i].time, want[i].time);
        PROP_CHECK_STR(got[i].refs, want[i].refs);
        PROP_CHECK_STR(got[i].subject, want[i].subject);
    }
    array_free(&text);
}

// The graph of any history, newest first, is drawn with lines that meet: a line going down
// from a cell goes on in the cell below, a line going right in the cell on the right. Every row
// has its commit, and the last commit of the history ends every lane.
PROP(git_prop_graph_lines_meet, 300) {
    Arena *a = prop_arena(p);
    GitCommit c[24];
    Str parents[24][3];
    u32 n = 0;
    while (prop_more(p, &n, 10, ARRAY_LEN(c))) {
    }
    if (!n) return;
    for (u32 i = 0; i < n; i++)
        c[i] = (GitCommit){.hash = str_fmt(a, "%u", i), .parents = parents[i]};
    // Parents come later in the list; the last commit has none.
    for (u32 i = 0; i + 1 < n; i++) {
        c[i].parent_count = 1 + (prop_chance(p, 25) ? prop_u32(p, 2) : 0);
        for (u32 k = 0; k < c[i].parent_count; k++) {
            u32 to = prop_range_u32(p, i + 1, n - 1);
            parents[i][k] = c[to].hash;
            prop_note(p, "%u -> %u", i, to);
        }
    }
    GitGraphRow rows[24];
    git_log_graph(c, n, a, rows);
    for (u32 r = 0; r < n; r++) {
        const GitGraphRow *row = &rows[r];
        PROP_CHECK(row->column < row->width);
        u32 nodes = 0;
        for (u32 i = 0; i < row->width; i++) {
            u8 cell = row->cells[i];
            nodes += (cell & GRAPH_NODE) != 0;
            u8 right = i + 1 < row->width ? row->cells[i + 1] : 0;
            PROP_CHECK(((cell & GRAPH_RIGHT) != 0) == ((right & GRAPH_LEFT) != 0));
            const GitGraphRow *below = r + 1 < n ? &rows[r + 1] : NULL;
            u8 under = below && i < below->width ? below->cells[i] : 0;
            PROP_CHECK(((cell & GRAPH_DOWN) != 0) == ((under & GRAPH_UP) != 0));
        }
        if (row->column < row->width) PROP_CHECK(row->cells[row->column] & GRAPH_NODE);
        PROP_CHECK_EQ(nodes, 1);
        PROP_CHECK(git_graph_text(row, a).len >= row->width);
    }
}

// Staging lines: none leaves the index as it is, all of them make it the text, and so do the
// lines up to any row followed by the rest.
PROP(git_prop_stage_lines_in_two_parts, 300) {
    Arena *a = prop_arena(p);
    Str alphabet = S("ab\n\n");
    Str index = prop_from(p, alphabet, 24), text = prop_from(p, alphabet, 24);
    u32 rows = 1;
    for (usize i = 0; i < text.len; i++) rows += text.ptr[i] == '\n';
    PROP_CHECK_STR(git_stage_lines(a, index, text, 1, 0), index);
    PROP_CHECK_STR(git_stage_lines(a, index, text, 0, rows), text);
    u32 cut = prop_u32(p, rows);
    prop_note(p, "index \"%.*s\", text \"%.*s\", first part: rows 0 to %u", STR_ARG(index),
              STR_ARG(text), cut);
    Str half = git_stage_lines(a, index, text, 0, cut);
    PROP_CHECK_STR(git_stage_lines(a, half, text, cut + 1, rows), text);
}

// --- Review bases ---------------------------------------------------------------------------

// A base taken apart into its two sides and put together again is the same base, whenever it
// has two sides a person can name: every kind but one commit alone.
PROP(review_prop_sides_and_compose_round_trip, 300) {
    static const char *const refs[] = {"main", "topic", "origin/main", "v1.0", "HEAD~2", "a-b"};
    Arena *a = prop_arena(p);
    Str x = prop_one_of(p, refs, ARRAY_LEN(refs)), y = prop_one_of(p, refs, ARRAY_LEN(refs));
    Str spec;
    switch (prop_pick(p, 5)) {
    case 0:
        spec = S("head");
        break;
    case 1:
        spec = S("index");
        break;
    case 2:
        spec = x;
        break;
    case 3:
        spec = str_fmt(a, "%.*s..%.*s", STR_ARG(x), STR_ARG(y));
        break;
    default:
        spec = str_fmt(a, "%.*s...%.*s", STR_ARG(x), STR_ARG(y));
        break;
    }
    prop_note(p, "spec %.*s", STR_ARG(spec));
    ReviewBase b, back;
    PROP_CHECK(review_base_parse(spec, &b));
    char newer[200], older[200], s1[256], s2[256];
    review_base_sides(&b, newer, sizeof newer, older, sizeof older);
    bool two_dots = b.kind == REVIEW_RANGE && !b.symmetric;
    bool ok = review_base_compose(str_from_cstr(newer), str_from_cstr(older), two_dots, &back);
    // A range of a ref with itself is the one base compose refuses.
    if (b.kind == REVIEW_RANGE && str_eq(x, y)) {
        PROP_CHECK(!ok);
        return;
    }
    PROP_CHECK(ok);
    review_base_spec(&b, s1, sizeof s1);
    review_base_spec(&back, s2, sizeof s2);
    PROP_CHECK_STR(str_from_cstr(s2), str_from_cstr(s1));
}

// Whatever the two sides are, a base that compose accepts is one that parse reads back from
// its spec, and never holds what git would take for an option.
PROP(review_prop_compose_gives_a_base_that_parses, 300) {
    Str alphabet = S("abm/.-^!: ~H");
    Str newer = prop_from(p, alphabet, 8), older = prop_from(p, alphabet, 8);
    prop_note(p, "newer \"%.*s\" older \"%.*s\"", STR_ARG(newer), STR_ARG(older));
    ReviewBase b, back;
    if (!review_base_compose(newer, older, prop_bool(p), &b)) return;
    char spec[256], again[256];
    review_base_spec(&b, spec, sizeof spec);
    PROP_CHECK(spec[0] != '-');
    PROP_CHECK(review_base_parse(str_from_cstr(spec), &back));
    review_base_spec(&back, again, sizeof again);
    PROP_CHECK_STR(str_from_cstr(again), str_from_cstr(spec));
    PROP_CHECK_EQ(back.kind, b.kind);
    if (b.kind == REVIEW_RANGE) PROP_CHECK(b.a[0] != '-' && b.b[0] != '-');
}

// Comparing versions is an order: each equals itself, swapping the two turns the answer
// around, and it is transitive.
// --- the hosting service ---------------------------------------------------------------

static Str hosting_name(Prop *p, u32 max) {
    Arena *a = prop_arena(p);
    return str_concat(a, prop_one_of(p, (const char *const[]){"a", "Z", "0", "r9"}, 4),
                      prop_from(p, S("abcXYZ019._-"), max));
}

// A remote written in any of the forms git knows, with the decorations it allows, reads back
// as the same host, owner and repository.
PROP(hosting_prop_remote_written_is_parsed_back, 500) {
    Arena *a = prop_arena(p);
    Str host = str_concat(a, prop_from(p, S("abc019"), 6), S("x"));
    u32 labels = 0;
    while (prop_more(p, &labels, 1, 3))
        host = str_fmt(a, "%.*s.%.*sy", STR_ARG(host), STR_ARG(prop_from(p, S("abc019-"), 5)));
    HostRemote r = {host, hosting_name(p, 12), hosting_name(p, 12)};
    HostRemoteForm form = (HostRemoteForm)prop_pick(p, 3);
    Str url = hosting_remote_url(a, &r, form);
    if (prop_bool(p)) url = str_sub(url, 0, url.len - 4); // without ".git"
    if (prop_bool(p)) url = str_concat(a, url, S("/"));
    if (form != HOST_REMOTE_SCP && prop_bool(p)) {
        // A port after the host.
        usize at = str_find(url, host) + host.len;
        url = str_fmt(a, "%.*s:%u%.*s", STR_ARG(str_sub(url, 0, at)), prop_range_u32(p, 1, 65535),
                      STR_ARG(str_sub(url, at, url.len)));
    }
    if (prop_bool(p)) url = str_fmt(a, " %.*s\n", STR_ARG(url));
    prop_note(p, "url %.*s", STR_ARG(url));
    HostRemote back;
    PROP_CHECK(hosting_remote_parse(a, url, &back));
    PROP_CHECK_STR(back.host, host);
    PROP_CHECK_STR(back.owner, r.owner);
    PROP_CHECK_STR(back.repo, r.repo);
    // One byte changed gives a remote all the same, or a refusal that leaves nothing.
    char *damaged = str_cstr(a, url);
    damaged[prop_u32(p, (u32)url.len - 1)] = prop_from(p, S("/:@.?# %\\x"), 1).ptr[0];
    HostRemote other;
    if (hosting_remote_parse(a, (Str){damaged, url.len}, &other)) {
        PROP_CHECK(other.host.len && other.owner.len && other.repo.len);
        PROP_CHECK(str_find_char(other.owner, '/') == STR_NPOS);
        PROP_CHECK(str_find_char(other.repo, '/') == STR_NPOS);
        Str again = hosting_remote_url(a, &other, form);
        HostRemote twice;
        PROP_CHECK(hosting_remote_parse(a, again, &twice));
        PROP_CHECK_STR(twice.repo, other.repo);
    } else {
        PROP_CHECK_EQ(other.host.len + other.owner.len + other.repo.len, 0);
    }
}

// References found in any text are inside it, in order, apart, and each is its path followed
// by its line and column as written.
// Cleaning never adds, leaves no escape or control character, keeps a text that has none of
// what it drops, and cleaning again changes nothing unless a time was uncovered.
PROP(hosting_prop_log_clean_only_drops, 500) {
    Arena *a = prop_arena(p);
    static const char *const k_pieces[] = {"2026-01-31T12:00:00.123Z ",
                                           "\x1b[31m",
                                           "\x1b[0m",
                                           "\x1b]0;t\x07",
                                           "\n",
                                           "\r",
                                           "##[group]",
                                           "##[endgroup]",
                                           "make",
                                           " ",
                                           "a.c:3",
                                           "\t",
                                           "\x1b",
                                           "[",
                                           "Z",
                                           "\xc3\xa9"};
    Str text = S("");
    u32 n = 0;
    bool plain = true;
    while (prop_more(p, &n, 8, 40)) {
        u32 k = prop_u32(p, ARRAY_LEN(k_pieces) + 1);
        Str piece = k < ARRAY_LEN(k_pieces) ? str_from_cstr(k_pieces[k]) : prop_bytes(p, 3);
        plain = plain && k >= 8 && k < ARRAY_LEN(k_pieces) && k != 12;
        text = str_concat(a, text, piece);
    }
    Str clean = hosting_log_clean(a, text);
    prop_label(p, plain ? "plain" : "with something to drop");
    PROP_CHECK(clean.len <= text.len);
    for (usize i = 0; i < clean.len; i++) {
        u8 c = (u8)clean.ptr[i];
        PROP_CHECK(c >= 0x20 ? c != 0x7f : c == '\t' || c == '\n');
    }
    if (plain) PROP_CHECK_STR(clean, text);
    // What is kept is in the order it was in: a subsequence of the text.
    usize at = 0;
    for (usize i = 0; i < clean.len; i++) {
        while (at < text.len && text.ptr[at] != clean.ptr[i]) at++;
        PROP_CHECK(at < text.len);
        if (at >= text.len) break;
        at++;
    }
}

PROP(hosting_prop_log_refs_stay_inside_the_text, 500) {
    Arena *a = prop_arena(p);
    static const char *const k_pieces[] = {
        "src/a.c",       "a.c", ":",         "12", " ", "\n",      "./", "https://", "10:15:02",
        "1.2.3",         "/",   ".",         "x",  "@", "-",       "0",  "~",        "+",
        "tests/t.c:214", "_",   "b/c.h:3:9", "::", "(", "\xc3\xa9"};
    Str text = S("");
    u32 n = 0;
    while (prop_more(p, &n, 8, 40))
        text = str_concat(a, text,
                          prop_bool(p) ? prop_one_of(p, k_pieces, ARRAY_LEN(k_pieces))
                                       : prop_bytes(p, 3));
    HostLogRef *refs;
    u32 count = hosting_log_refs(a, text, &refs);
    prop_label(p, count ? "has references" : "none");
    PROP_CHECK(count <= HOST_MAX_LOG_REFS);
    for (u32 i = 0; i < count; i++) {
        const HostLogRef *r = &refs[i];
        PROP_CHECK(r->start < r->end && r->end <= text.len);
        if (r->start >= r->end || r->end > text.len) break;
        if (i) PROP_CHECK(r->start >= refs[i - 1].end);
        PROP_CHECK(r->line >= 1 && r->path.len >= 1);
        Str tail = r->col ? str_fmt(a, "%.*s:%u:%u", STR_ARG(r->path), r->line, r->col)
                          : str_fmt(a, "%.*s:%u", STR_ARG(r->path), r->line);
        Str whole = str_sub(text, r->start, r->end);
        // Numbers may be written with zeros in front; the path is where the reference starts,
        // after any "./".
        Str front = str_sub(whole, 0, (usize)(r->path.ptr - whole.ptr));
        PROP_CHECK(r->path.ptr >= whole.ptr && r->path.ptr + r->path.len < whole.ptr + whole.len);
        PROP_CHECK(front.len % 2 == 0);
        for (usize k = 0; k + 1 < front.len; k += 2)
            PROP_CHECK(front.ptr[k] == '.' && front.ptr[k + 1] == '/');
        PROP_CHECK(whole.ptr[front.len + r->path.len] == ':');
        if (str_find(whole, S(":0")) == STR_NPOS) PROP_CHECK(str_ends_with(whole, tail));
        // Not what follows a ":", as the rest of a URL or of a time does.
        if (r->start) PROP_CHECK(text.ptr[r->start - 1] != ':');
        PROP_CHECK(str_find(r->path, S("//")) == STR_NPOS);
    }
}

// References planted among words that are none are found, each of them and nothing else.
PROP(hosting_prop_planted_refs_are_the_ones_found, 500) {
    Arena *a = prop_arena(p);
    static const char *const k_not_refs[] = {"error:",
                                             "10:15:02",
                                             "2026-12-10T10:15:02.123Z",
                                             "v1.2.3:4",
                                             "localhost:8080",
                                             "CHECK",
                                             "failed",
                                             "https://example.com/a/b.c:12",
                                             "17.0.6",
                                             "node:18",
                                             "(clang)",
                                             "==",
                                             "a.c",
                                             "x:y",
                                             "12:30"};
    static const char *const k_dirs[] = {"", "src/", "tests/app/", "./", "/abs/", "../up/"};
    static const char *const k_exts[] = {".c", ".h", ".test.js", ".rs", ".py"};
    Str text = S("");
    Str paths[24];
    u32 lines[24], cols[24], planted = 0, n = 0;
    while (prop_more(p, &n, 8, 24)) {
        if (prop_bool(p)) {
            text = str_fmt(a, "%.*s%s ", STR_ARG(text),
                           prop_one_of(p, k_not_refs, ARRAY_LEN(k_not_refs)).ptr);
            continue;
        }
        Str dir = prop_one_of(p, k_dirs, ARRAY_LEN(k_dirs));
        Str path = str_fmt(a, "%.*sf%.*s%.*s", STR_ARG(dir), STR_ARG(prop_from(p, S("ab_1-"), 6)),
                           STR_ARG(prop_one_of(p, k_exts, ARRAY_LEN(k_exts))));
        lines[planted] = prop_range_u32(p, 1, 9999999);
        cols[planted] = prop_bool(p) ? prop_range_u32(p, 1, 500) : 0;
        text = cols[planted]
                   ? str_fmt(a, "%.*s%.*s:%u:%u: ", STR_ARG(text), STR_ARG(path), lines[planted],
                             cols[planted])
                   : str_fmt(a, "%.*s%.*s:%u ", STR_ARG(text), STR_ARG(path), lines[planted]);
        paths[planted++] = str_starts_with(path, S("./")) ? str_sub(path, 2, path.len) : path;
    }
    prop_note(p, "text %.*s", STR_ARG(text));
    HostLogRef *refs;
    u32 count = hosting_log_refs(a, text, &refs);
    PROP_CHECK_EQ(count, planted);
    for (u32 i = 0; i < MIN(count, planted); i++) {
        PROP_CHECK_STR(refs[i].path, paths[i]);
        PROP_CHECK_EQ(refs[i].line, lines[i]);
        PROP_CHECK_EQ(refs[i].col, cols[i]);
    }
}

// The seconds of a time are those counted day by day.
PROP(hosting_prop_time_agrees_with_counting_days, 500) {
    Arena *a = prop_arena(p);
    static const u32 k_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    u32 year = prop_range_u32(p, 1970, 2400), month = prop_range_u32(p, 1, 12);
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    u32 in_month = k_days[month - 1] + (month == 2 && leap);
    u32 day = prop_range_u32(p, 1, in_month);
    u32 hour = prop_u32(p, 23), minute = prop_u32(p, 59), second = prop_u32(p, 59);
    i64 days = 0;
    for (u32 y = 1970; y < year; y++) days += 365 + (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
    for (u32 m = 1; m < month; m++) days += k_days[m - 1] + (m == 2 && leap);
    i64 want = (days + day - 1) * 86400 + hour * 3600 + minute * 60 + second;
    Str text = str_fmt(a, "%04u-%02u-%02uT%02u:%02u:%02u", year, month, day, hour, minute, second);
    if (prop_bool(p)) text = str_fmt(a, "%.*s.%u", STR_ARG(text), prop_u32(p, 9999999));
    if (prop_bool(p)) {
        text = str_concat(a, text, S("Z"));
    } else {
        u32 oh = prop_u32(p, 23), om = prop_u32(p, 59);
        bool east = prop_bool(p);
        text = str_fmt(a, "%.*s%c%02u:%02u", STR_ARG(text), east ? '+' : '-', oh, om);
        want += (east ? -1 : 1) * (i64)(oh * 3600 + om * 60);
    }
    prop_note(p, "time %.*s", STR_ARG(text));
    i64 got = -1;
    PROP_CHECK(hosting_time_parse(text, &got));
    PROP_CHECK_EQ(got, want);
    // The day after the last of a month is not a day.
    Str beyond = str_fmt(a, "%04u-%02u-%02uT00:00:00Z", year, month, in_month + 1);
    PROP_CHECK(!hosting_time_parse(beyond, &got));
    PROP_CHECK_EQ(got, 0);
}

// Every comment is in exactly one thread, in the order it came; a reply whose parent came
// before it is in its parent's thread, and any other comment starts one.
PROP(hosting_prop_threads_hold_every_comment_once, 500) {
    Arena *a = prop_arena(p);
    HostComment comments[40];
    memset(comments, 0, sizeof comments);
    u32 count = 0;
    while (prop_more(p, &count, 8, ARRAY_LEN(comments))) {
        comments[count - 1].id = prop_range_u32(p, 1, 12);
        comments[count - 1].in_reply_to = prop_bool(p) ? prop_u32(p, 12) : 0;
    }
    HostThread *threads;
    u32 n = hosting_threads(a, comments, count, &threads);
    PROP_CHECK(n <= count);
    u32 thread_of[ARRAY_LEN(comments)], seen = 0;
    for (u32 i = 0; i < count; i++) thread_of[i] = UINT32_MAX;
    for (u32 t = 0; t < n; t++) {
        PROP_CHECK(threads[t].count >= 1);
        for (u32 k = 0; k < threads[t].count; k++) {
            usize at = (usize)(threads[t].comments[k] - comments);
            PROP_CHECK(at < count);
            if (at >= count) continue;
            PROP_CHECK_EQ(thread_of[at], UINT32_MAX);
            thread_of[at] = t;
            seen++;
            if (k) PROP_CHECK(threads[t].comments[k] > threads[t].comments[k - 1]);
        }
        // Threads come in the order of their first comments.
        if (t) PROP_CHECK(threads[t].comments[0] > threads[t - 1].comments[0]);
    }
    PROP_CHECK_EQ(seen, count);
    for (u32 i = 0; i < count; i++) {
        u32 parent = UINT32_MAX;
        for (u32 k = 0; k < i && parent == UINT32_MAX; k++)
            if (comments[i].in_reply_to && comments[k].id == comments[i].in_reply_to) parent = k;
        if (thread_of[i] == UINT32_MAX) continue;
        if (parent != UINT32_MAX)
            PROP_CHECK_EQ(thread_of[i], thread_of[parent]);
        else
            PROP_CHECK(threads[thread_of[i]].comments[0] == &comments[i]);
    }
}

// A review's request is JSON that says what the review says.
PROP(hosting_prop_review_request_reads_back, 300) {
    Arena *a = prop_arena(p);
    HostClient c = {.api_base = S("https://api.example.com"), .owner = S("o"), .repo = S("r")};
    HostDraftComment drafts[8];
    u32 count = 0;
    while (prop_more(p, &count, 3, ARRAY_LEN(drafts))) {
        HostDraftComment *d = &drafts[count - 1];
        d->path = str_concat(a, S("p"), prop_utf8(p, 12));
        d->body = str_concat(a, S("b"), prop_utf8(p, 30));
        d->line = prop_range_u32(p, 1, 100000);
        d->start_line = prop_bool(p) ? prop_u32(p, d->line - 1) : 0;
        d->side = prop_bool(p) ? HOST_SIDE_LEFT : HOST_SIDE_RIGHT;
    }
    HostReview review = {.commit_id = S("0123456789abcdef"),
                         .body = prop_utf8(p, 40),
                         .event = (HostReviewEvent)prop_pick(p, 3),
                         .comments = drafts,
                         .comment_count = count};
    HostRequest req;
    Str error = S("");
    bool says = review.event == HOST_REVIEW_APPROVE || review.body.len || count;
    PROP_CHECK_EQ(hosting_req_review(a, &c, 7, &review, &req, &error), says);
    if (!says) {
        PROP_CHECK(error.len > 0 && !req.url.len && !req.body.len);
        return;
    }
    PROP_CHECK_STR(req.url, S("https://api.example.com/repos/o/r/pulls/7/reviews"));
    const JsonValue *v = json_parse(a, req.body, NULL);
    PROP_CHECK(v != NULL);
    static const char *const k_events[] = {"COMMENT", "APPROVE", "REQUEST_CHANGES"};
    PROP_CHECK_STR(json_str(json_get(v, "event"), S("")), str_from_cstr(k_events[review.event]));
    PROP_CHECK_STR(json_str(json_get(v, "body"), S("?")), review.body);
    PROP_CHECK_STR(json_str(json_get(v, "commit_id"), S("")), review.commit_id);
    const JsonValue *list = json_get(v, "comments");
    PROP_CHECK(list && list->type == JSON_ARRAY && list->item_count == count);
    for (u32 i = 0; list && i < MIN(count, list->item_count); i++) {
        const JsonValue *d = list->items[i];
        const char *side = drafts[i].side == HOST_SIDE_LEFT ? "LEFT" : "RIGHT";
        PROP_CHECK_STR(json_str(json_get(d, "path"), S("")), drafts[i].path);
        PROP_CHECK_STR(json_str(json_get(d, "body"), S("")), drafts[i].body);
        PROP_CHECK_EQ(json_int(json_get(d, "line"), 0), drafts[i].line);
        PROP_CHECK_EQ(json_int(json_get(d, "start_line"), 0), drafts[i].start_line);
        PROP_CHECK_STR(json_str(json_get(d, "side"), S("")), str_from_cstr(side));
        PROP_CHECK_STR(json_str(json_get(d, "start_side"), S("")),
                       drafts[i].start_line ? str_from_cstr(side) : S(""));
    }
}

// Comments written as the service writes them are read back field by field.
PROP(hosting_prop_comments_written_are_read_back, 300) {
    Arena *a = prop_arena(p);
    HostComment want[12];
    memset(want, 0, sizeof want);
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    u32 count = 0;
    json_begin_array(&w);
    while (prop_more(p, &count, 4, ARRAY_LEN(want))) {
        HostComment *c = &want[count - 1];
        c->id = prop_u64(p, 9007199254740991ull) + 1;
        c->in_reply_to = prop_bool(p) ? prop_u64(p, 1000000) : 0;
        c->path = str_concat(a, S("p"), prop_from(p, S("abc/._- "), 20));
        c->body = prop_utf8(p, 60);
        c->author = prop_from(p, S("abc-019"), 10);
        c->line = prop_bool(p) ? prop_range_u32(p, 1, 100000000) : 0;
        c->start_line = prop_bool(p) ? prop_range_u32(p, 1, 100000000) : 0;
        c->side = prop_bool(p) ? HOST_SIDE_LEFT : HOST_SIDE_RIGHT;
        c->commit_id = prop_from(p, S("0123456789abcdef"), 40);
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_num(&w, (f64)c->id);
        json_key(&w, "path");
        json_write_str(&w, c->path);
        json_key(&w, "body");
        json_write_str(&w, c->body);
        json_key(&w, "user");
        json_begin_object(&w);
        json_key(&w, "login");
        json_write_str(&w, c->author);
        json_end_object(&w);
        json_key(&w, "line");
        if (c->line)
            json_write_int(&w, c->line);
        else
            json_write_null(&w);
        if (c->start_line) {
            json_key(&w, "start_line");
            json_write_int(&w, c->start_line);
        }
        if (c->in_reply_to) {
            json_key(&w, "in_reply_to_id");
            json_write_num(&w, (f64)c->in_reply_to);
        }
        json_key(&w, "side");
        json_write_str(&w, c->side == HOST_SIDE_LEFT ? S("LEFT") : S("RIGHT"));
        json_key(&w, "commit_id");
        json_write_str(&w, c->commit_id);
        json_end_object(&w);
    }
    json_end_array(&w);
    HostComment *got;
    u32 n;
    Str error = S("");
    PROP_CHECK(
        hosting_parse_comments(a, (Str){(const char *)buf.items, buf.len}, &got, &n, &error));
    PROP_CHECK_EQ(n, count);
    for (u32 i = 0; i < MIN(n, count); i++) {
        PROP_CHECK_EQ(got[i].id, want[i].id);
        PROP_CHECK_EQ(got[i].in_reply_to, want[i].in_reply_to);
        PROP_CHECK_STR(got[i].path, want[i].path);
        PROP_CHECK_STR(got[i].body, want[i].body);
        PROP_CHECK_STR(got[i].author, want[i].author);
        PROP_CHECK_EQ(got[i].line, want[i].line);
        PROP_CHECK_EQ(got[i].start_line, want[i].start_line);
        PROP_CHECK_EQ(got[i].side, want[i].side);
        PROP_CHECK_STR(got[i].commit_id, want[i].commit_id);
    }
    array_free(&buf);
}

static void hosting_one_line(Prop *p, Str s) {
    PROP_CHECK(s.len <= HOST_MAX_NAME);
    for (usize i = 0; i < s.len; i++) PROP_CHECK((u8)s.ptr[i] >= ' ' && s.ptr[i] != 0x7f);
}

// Any JSON, whole or damaged, is read or refused by every parser: counts inside their
// bounds, names of one line, and a refusal that leaves nothing behind.
PROP(hosting_prop_parsers_bound_any_json, 400) {
    Arena *a = prop_arena(p);
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    // Sometimes under the keys the answers use, so that the parsers go further in.
    static const char *const k_keys[] = {
        "check_runs",    "data",   "repository", "pullRequest", "files", "nodes",
        "reviewThreads", "errors", "number",     "head",        "id",    "path",
        "message",       "login",  "ref",        "sha"};
    bool objects[5];
    u32 wraps = 0;
    while (prop_more(p, &wraps, 2, ARRAY_LEN(objects))) {
        objects[wraps - 1] = prop_bool(p);
        if (objects[wraps - 1]) {
            json_begin_object(&w);
            json_key(&w, prop_one_of(p, k_keys, ARRAY_LEN(k_keys)).ptr);
        } else {
            json_begin_array(&w);
        }
    }
    gen_json(p, &w, 3);
    while (wraps--) {
        if (objects[wraps])
            json_end_object(&w);
        else
            json_end_array(&w);
    }
    u32 damage = 0;
    while (buf.len && prop_chance(p, 30) && prop_more(p, &damage, 1, 3))
        buf.items[prop_u32(p, (u32)buf.len - 1)] = (u8)prop_from(p, S("{}[]\",:01\\n"), 1).ptr[0];
    Str text = {(const char *)buf.items, buf.len};
    prop_note(p, "json %.*s", STR_ARG(text));
    Str error = S("");

    HostPull *pulls, pull;
    u32 count, total;
    if (hosting_parse_pulls(a, text, &pulls, &count, &error)) {
        PROP_CHECK(count <= HOST_MAX_PULLS);
        for (u32 i = 0; i < count; i++) {
            PROP_CHECK(pulls[i].number && pulls[i].head_ref.len);
            hosting_one_line(p, pulls[i].title);
            PROP_CHECK(pulls[i].reviewer_count <= HOST_MAX_REVIEWERS);
        }
    } else {
        PROP_CHECK(!count && !pulls && error.len);
    }
    if (!hosting_parse_pull(a, text, &pull, &error)) PROP_CHECK(!pull.number && !pull.title.len);
    HostCheck *checks;
    if (hosting_parse_checks(a, text, &checks, &count, &total, &error)) {
        PROP_CHECK(count <= HOST_MAX_CHECKS && total >= count);
        for (u32 i = 0; i < count; i++) hosting_one_line(p, checks[i].name);
    } else {
        PROP_CHECK(!count && !total && !checks);
    }
    HostComment *comments;
    if (hosting_parse_comments(a, text, &comments, &count, &error)) {
        PROP_CHECK(count <= HOST_MAX_COMMENTS);
        for (u32 i = 0; i < count; i++) {
            PROP_CHECK(comments[i].id && comments[i].path.len);
            hosting_one_line(p, comments[i].path);
        }
    } else {
        PROP_CHECK(!count && !comments);
    }
    HostThreadState *states;
    Str next, node;
    if (hosting_parse_thread_states(a, text, &states, &count, &next, &error)) {
        PROP_CHECK(count <= HOST_MAX_COMMENTS);
        for (u32 i = 0; i < count; i++) PROP_CHECK(states[i].node_id.len);
    } else {
        PROP_CHECK(!count && !next.len && !states);
    }
    HostFileView *files;
    if (hosting_parse_viewed(a, text, &files, &count, &node, &next, &error)) {
        PROP_CHECK(count <= HOST_MAX_FILES);
        for (u32 i = 0; i < count; i++) hosting_one_line(p, files[i].path);
    } else {
        PROP_CHECK(!count && !next.len && !node.len && !files);
    }
    Str login;
    PROP_CHECK_EQ(hosting_parse_user(a, text, &login, &error), login.len != 0);
    u64 id;
    PROP_CHECK_EQ(hosting_parse_review(a, text, &id, &error), id != 0);
    Str message = hosting_error_message(a, 418, text, S("secret"));
    PROP_CHECK(message.len && message.len <= 220);
    PROP_CHECK(str_find(message, S("secret")) == STR_NPOS);
    hosting_one_line(p, message);
    array_free(&buf);
}
