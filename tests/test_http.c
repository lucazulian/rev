// Tests of net/http: addresses, the response parser, server-sent events, what is sent, and one
// exchange through curl against the stand-in for GitHub.
#include "prop.h"
#include "test.h"

#include "base/arena.h"
#include "net/hosting.h"
#include "net/http.h"
#include "platform/channel.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdlib.h>
#include <string.h>

// --- addresses --------------------------------------------------------------------------------

TEST(http_url_parts) {
    HttpUrl u;
    CHECK(http_parse_url(S("https://api.github.com/user?x=1"), &u));
    CHECK(u.https);
    CHECK_STR(str_from_cstr(u.host), S("api.github.com"));
    CHECK_EQ(u.port, 443);
    CHECK_STR(str_from_cstr(u.path), S("/user?x=1"));
    CHECK(http_parse_url(S("http://127.0.0.1:8765"), &u));
    CHECK(!u.https);
    CHECK_EQ(u.port, 8765);
    CHECK_STR(str_from_cstr(u.path), S("/"));
    CHECK(http_parse_url(S("http://localhost?q"), &u));
    CHECK_STR(str_from_cstr(u.path), S("/?q"));
    CHECK(http_parse_url(S("https://[::1]:8443/a"), &u));
    CHECK_STR(str_from_cstr(u.host), S("::1"));
    CHECK_EQ(u.port, 8443);
    CHECK(http_parse_url(S("https://my_host-1.example/a"), &u));
    // Brackets and braces of a path are part of it.
    CHECK(http_parse_url(S("https://e.com/a{b,c}.png?ids[]=1"), &u));
    CHECK_STR(str_from_cstr(u.path), S("/a{b,c}.png?ids[]=1"));

    CHECK(!http_parse_url(S("ftp://e.com/"), &u));
    CHECK(!http_parse_url(S("https://"), &u));
    CHECK(!http_parse_url(S("https://user@e.com/"), &u));
    CHECK(!http_parse_url(S("https://e.com:0/"), &u));
    CHECK(!http_parse_url(S("https://e.com:65536/"), &u));
    CHECK(!http_parse_url(S("https://e.com:/"), &u));
    CHECK(!http_parse_url(S("https://e.com/a b"), &u));
    CHECK(!http_parse_url(S("https://e.com/a\"b"), &u));
    CHECK(!http_parse_url(S("https://[::1/a"), &u));
    CHECK(!http_parse_url(S("https://[::1]x/a"), &u));
}

TEST(http_url_host_is_only_what_a_host_is_made_of) {
    HttpUrl u;
    // What follows a '#' is not sent and names no host, as curl reads it.
    CHECK(http_parse_url(S("https://good.com#.evil.com/x"), &u));
    CHECK_STR(str_from_cstr(u.host), S("good.com"));
    CHECK_STR(str_from_cstr(u.path), S("/"));
    CHECK(http_parse_url(S("https://e.com/a.png#gh-dark-mode-only"), &u));
    CHECK_STR(str_from_cstr(u.path), S("/a.png"));
    CHECK(http_parse_url(S("https://e.com/a?b=1#c?d/e"), &u));
    CHECK_STR(str_from_cstr(u.path), S("/a?b=1"));
    CHECK(!http_parse_url(S("https://#e.com/"), &u));
    static const char *const bad[] = {
        "https://e.com{a,b}/",   "https://e[1-3].com/",  "https://e.com;x/",
        "https://e%2ecom/",      "https://e.com,f.com/", "https://e.com&x/",
        "https://e!com/",        "https://e.com|x/",     "https://[::1%25en0]/",
        "https://[e.com{a,b}]/", "https://e.com*/",      "https://\xc3\xa8.com/",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) CHECK(!http_parse_url(str_from_cstr(bad[i]), &u));
}

static bool host_char(char c) {
    return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '.' || c == '-' ||
           c == '_' || c == ':';
}

PROP(http_prop_an_accepted_address_has_a_plain_host, 600) {
    static const char *const starts[] = {"https://", "http://", "https://e.com", "http://[", ""};
    Str url =
        str_concat(prop_arena(p), prop_one_of(p, starts, ARRAY_LEN(starts)),
                   prop_bool(p) ? prop_bytes(p, 60) : prop_from(p, S("ab.:/?#[]{}@-_1%"), 60));
    HttpUrl u;
    memset(&u, 0xa5, sizeof u);
    if (!http_parse_url(url, &u)) return;
    prop_note(p, "url \"%.*s\"", STR_ARG(url));
    PROP_CHECK(memchr(u.host, 0, sizeof u.host) != NULL);
    PROP_CHECK(memchr(u.path, 0, sizeof u.path) != NULL);
    if (prop_failed(p)) return;
    PROP_CHECK(u.host[0] != 0);
    for (const char *c = u.host; *c; c++) PROP_CHECK(host_char(*c));
    PROP_CHECK(u.path[0] == '/');
    PROP_CHECK(!strchr(u.path, '#'));
    PROP_CHECK(u.port != 0);
}

// --- the response -----------------------------------------------------------------------------

typedef struct Got {
    ByteBuf body;
} Got;

static void got_body(void *user, Str bytes) {
    Got *g = user;
    array_append(&g->body, (const u8 *)bytes.ptr, bytes.len);
}

// The whole response fed at once, then the end of the stream. True when it arrived whole.
static bool parse_all(Str response, u64 limit, Got *got, int *status, const char **error) {
    HttpParser p;
    http_parser_init(&p, limit, got_body, got);
    bool ok = http_parser_feed(&p, response) && http_parser_finish(&p);
    if (status) *status = p.status;
    if (error) *error = p.error;
    http_parser_free(&p);
    return ok;
}

#define BODY(g) ((Str){(const char *)(g).body.items, (g).body.len})

// n times the same letter.
static Str filled(Arena *a, char c, usize n) {
    char *text = arena_alloc_n(a, char, n + 1);
    memset(text, c, n);
    return (Str){text, n};
}

TEST(http_parser_reads_a_body_with_a_length) {
    Got g = {0};
    int status = 0;
    CHECK(parse_all(S("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX-A: b\r\n\r\nhello"), 0, &g,
                    &status, NULL));
    CHECK_EQ(status, 200);
    CHECK_STR(BODY(g), S("hello"));
    array_clear(&g.body);
    // Bare line feeds, and the same length said twice.
    CHECK(parse_all(S("HTTP/1.0 404 Not Found\ncontent-length: 2\nContent-Length: 2\n\nno"), 0, &g,
                    &status, NULL));
    CHECK_EQ(status, 404);
    CHECK_STR(BODY(g), S("no"));
    array_clear(&g.body);
    // No body at all.
    CHECK(parse_all(S("HTTP/1.1 204 No Content\r\n\r\n"), 0, &g, &status, NULL));
    CHECK_EQ(status, 204);
    CHECK(parse_all(S("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"), 0, &g, &status, NULL));
    CHECK_EQ(g.body.len, 0);
    // Without a length the body is what comes until the stream ends.
    CHECK(parse_all(S("HTTP/1.1 200 OK\r\n\r\nall of it"), 0, &g, &status, NULL));
    CHECK_STR(BODY(g), S("all of it"));
    array_free(&g.body);
}

TEST(http_parser_reads_chunks) {
    Got g = {0};
    int status = 0;
    CHECK(parse_all(S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                      "5\r\nhello\r\n6;ext=1\r\n world\r\n0\r\nX-Trailer: 1\r\n\r\n"),
                    0, &g, &status, NULL));
    CHECK_EQ(status, 200);
    CHECK_STR(BODY(g), S("hello world"));
    array_clear(&g.body);
    CHECK(parse_all(
        S("HTTP/1.1 200 OK\r\nTransfer-Encoding: CHUNKED\r\n\r\nA\r\n0123456789\r\n0\r\n\r\n"), 0,
        &g, &status, NULL));
    CHECK_STR(BODY(g), S("0123456789"));
    array_free(&g.body);
}

TEST(http_parser_skips_what_comes_before_the_response) {
    Got g = {0};
    int status = 0;
    CHECK(parse_all(S("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\n"
                      "HTTP/1.1 201 Created\r\nContent-Length: 2\r\n\r\nok"),
                    0, &g, &status, NULL));
    CHECK_EQ(status, 201);
    CHECK_STR(BODY(g), S("ok"));
    array_free(&g.body);
}

TEST(http_parser_headers_by_name) {
    HttpParser p;
    http_parser_init(&p, 0, NULL, NULL);
    Str value = S("");
    CHECK(!http_parser_header(&p, "location", &value));
    CHECK(http_parser_feed(
        &p, S("HTTP/1.1 302 Found\r\nLocation:  /there \r\nContent-Length: 0\r\n\r\n")));
    CHECK(http_parser_header(&p, "LOCATION", &value));
    CHECK_STR(value, S("/there"));
    CHECK(!http_parser_header(&p, "etag", &value));
    CHECK(http_parser_finish(&p));
    http_parser_free(&p);
}

TEST(http_parser_refuses_what_is_malformed) {
    static const struct {
        const char *response, *error;
    } k_cases[] = {
        {"\n", "not an HTTP response"},
        {"HELLO\r\n\r\n", "not an HTTP response"},
        {"HTTP/2 200 OK\r\n\r\n", "not an HTTP response"},
        {"HTTP/1.1 20 OK\r\n\r\n", "not an HTTP response"},
        {"HTTP/1.1 099 No\r\n\r\n", "not an HTTP response"},
        {"HTTP/1.1 2000 OK\r\n\r\n", "not an HTTP response"},
        {"HTTP/1.1 200 OK\r\nno colon here\r\n\r\n", "malformed header"},
        {"HTTP/1.1 200 OK\r\n: empty name\r\n\r\n", "malformed header"},
        {"HTTP/1.1 200 OK\r\nA: b\r\n folded\r\n\r\n", "malformed header"},
        {"HTTP/1.1 200 OK\r\nA: b\x01\r\n\r\n", "malformed header"},
        // Two lengths that differ would let two readers disagree on where the body ends.
        {"HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\nab",
         "malformed Content-Length"},
        {"HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n", "malformed Content-Length"},
        {"HTTP/1.1 200 OK\r\nContent-Length: 1 2\r\n\r\n", "malformed Content-Length"},
        {"HTTP/1.1 200 OK\r\nContent-Length:\r\n\r\n", "malformed Content-Length"},
        {"HTTP/1.1 200 OK\r\nContent-Length: 0x10\r\n\r\n", "malformed Content-Length"},
        {"HTTP/1.1 200 OK\r\nContent-Length: 1000000000000000000\r\n\r\n",
         "malformed Content-Length"},
        {"HTTP/1.1 200 OK\r\nContent-Length: 999999999999999999\r\n\r\n",
         "the response is too large"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n", "unsupported transfer encoding"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: gzip\r\n\r\n",
         "unsupported transfer encoding"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", "malformed chunk"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n\r\n", "malformed chunk"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5 x\r\n", "malformed chunk"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n-5\r\n", "malformed chunk"},
        // Sixteen digits: a size that would not fit.
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nffffffffffffffff\r\n",
         "malformed chunk"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nabXX", "malformed chunk"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nfffffffffffffff\r\n",
         "the response was cut short"},
        // Cut short.
        {"", "no response"},
        {"HTTP/1.1 200 OK\r\nContent-Le", "the response was cut short"},
        {"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhel", "the response was cut short"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhel",
         "the response was cut short"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n",
         "the response was cut short"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n",
         "the response was cut short"},
        {"HTTP/1.1 100 Continue\r\n\r\n", "no response"},
    };
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++) {
        Got g = {0};
        const char *error = NULL;
        bool ok = parse_all(str_from_cstr(k_cases[i].response), 0, &g, NULL, &error);
        if (ok || !error || strcmp(error, k_cases[i].error) != 0)
            test_fail(__FILE__, __LINE__, "case %zu: %s, said \"%s\", wanted \"%s\"", i,
                      ok ? "accepted" : "refused", error ? error : "", k_cases[i].error);
        array_free(&g.body);
    }
}

TEST(http_parser_holds_its_limits) {
    Arena *a = arena_new(MB(1));
    Got g = {0};
    const char *error = NULL;
    // A body over the caller's limit: with a length, in chunks, and until the stream ends.
    CHECK(!parse_all(S("HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\nhello world"), 10, &g, NULL,
                     &error));
    CHECK_STR(str_from_cstr(error), S("the response is too large"));
    CHECK_EQ(g.body.len, 0);
    CHECK(!parse_all(S("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n6\r\nhello \r\n"
                       "5\r\nworld\r\n0\r\n\r\n"),
                     10, &g, NULL, &error));
    CHECK_STR(str_from_cstr(error), S("the response is too large"));
    CHECK(g.body.len <= 10);
    array_clear(&g.body);
    CHECK(!parse_all(S("HTTP/1.1 200 OK\r\n\r\nhello world"), 10, &g, NULL, &error));
    CHECK(g.body.len <= 10);
    array_clear(&g.body);
    CHECK(parse_all(S("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhelloworld"), 10, &g, NULL,
                    &error));
    array_clear(&g.body);

    // The head.
    Str pad = filled(a, 'a', HTTP_MAX_HEAD);
    Str big = str_fmt(a, "HTTP/1.1 200 OK\r\nX: %.*s\r\n\r\n", STR_ARG(pad));
    CHECK(!parse_all(big, 0, &g, NULL, &error));
    CHECK_STR(str_from_cstr(error), S("the headers are too large"));
    // The line of a chunk's size, and the trailers.
    Str ext = filled(a, 'e', HTTP_MAX_CHUNK_LINE);
    Str chunk = str_fmt(a, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1;%.*s\r\na\r\n",
                        STR_ARG(ext));
    CHECK(!parse_all(chunk, 0, &g, NULL, &error));
    CHECK_STR(str_from_cstr(error), S("malformed chunk"));
    Str trail = filled(a, 't', HTTP_MAX_TRAILERS);
    Str trailers =
        str_fmt(a, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nT: %.*s\r\n\r\n",
                STR_ARG(trail));
    CHECK(!parse_all(trailers, 0, &g, NULL, &error));
    CHECK_STR(str_from_cstr(error), S("the trailers are too large"));

    // Once failed, it stays failed.
    HttpParser p;
    http_parser_init(&p, 0, NULL, NULL);
    CHECK(!http_parser_feed(&p, S("nonsense\r\n\r\n")));
    CHECK(!http_parser_feed(&p, S("HTTP/1.1 200 OK\r\n\r\n")));
    CHECK(!http_parser_finish(&p));
    http_parser_free(&p);
    array_free(&g.body);
    arena_free(a);
}

// Pieces a response is made of, right and wrong, so that generated input gets past the head.
static Str gen_response(Prop *p) {
    static const char *const k_parts[] = {
        "HTTP/1.1 200 OK\r\n",
        "\r\n",
        "Content-Length: 5\r\n",
        "Transfer-Encoding: chunked\r\n",
        "HTTP/1.1 100 Continue\r\n\r\n",
        "5\r\nhello\r\n",
        "0\r\n\r\n",
        "hello",
        "Content-Length: 99999999999999999999\r\n",
        "Content-Length: 3\r\n",
        "ffffffffffffffff\r\n",
        "X-A: b\r\n",
        "HTTP/1.0 304 \n",
        "\n",
        "1;x\r\na\r\n",
        "Transfer-Encoding: gzip\r\n",
        "T: 1\r\n",
    };
    ByteBuf out = {0};
    u32 count = 0;
    while (prop_more(p, &count, 8, 24)) {
        Str part =
            prop_chance(p, 20) ? prop_bytes(p, 12) : prop_one_of(p, k_parts, ARRAY_LEN(k_parts));
        array_append(&out, (const u8 *)part.ptr, part.len);
    }
    Str s = str_dup(prop_arena(p), (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

typedef struct Outcome {
    bool fed, finished;
    int status;
    HttpState state;
    ByteBuf body;
} Outcome;

static void outcome_body(void *user, Str bytes) {
    Outcome *o = user;
    array_append(&o->body, (const u8 *)bytes.ptr, bytes.len);
}

// Feeds the response in pieces of at most `piece` bytes.
static Outcome run_parser(Str response, u64 limit, usize piece) {
    Outcome o = {.fed = true};
    HttpParser p;
    http_parser_init(&p, limit, outcome_body, &o);
    for (usize at = 0; at < response.len && o.fed; at += piece)
        o.fed = http_parser_feed(&p, str_sub(response, at, MIN(at + piece, response.len)));
    o.finished = http_parser_finish(&p);
    o.status = p.status;
    o.state = p.state;
    http_parser_free(&p);
    return o;
}

// Whatever arrives, and however it is cut into reads: the same outcome, a body within the
// limit, and nothing read or written out of bounds (the sanitizers watch).
PROP(http_prop_parser_takes_any_bytes_however_they_are_cut, 800) {
    Str response = gen_response(p);
    u64 limit = prop_bool(p) ? 0 : 1 + prop_u32(p, 12);
    usize piece = 1 + prop_u32(p, 9);
    prop_note(p, "limit %llu, piece %zu, %zu bytes", (unsigned long long)limit, piece,
              response.len);
    Outcome whole = run_parser(response, limit, response.len + 1);
    Outcome cut = run_parser(response, limit, piece);
    PROP_CHECK_EQ(whole.finished, cut.finished);
    PROP_CHECK_EQ(whole.status, cut.status);
    PROP_CHECK_EQ(whole.state, cut.state);
    PROP_CHECK(whole.body.len <= (limit ? limit : HTTP_DEFAULT_BODY));
    PROP_CHECK(cut.body.len <= (limit ? limit : HTTP_DEFAULT_BODY));
    // What a response that arrived whole gave is the same; one that failed may have given a
    // part of its body before it did.
    if (whole.finished) PROP_CHECK_STR(BODY(whole), BODY(cut));
    PROP_CHECK(!whole.finished || whole.state == HTTP_DONE);
    PROP_CHECK(whole.finished || whole.state == HTTP_FAILED);
    array_free(&whole.body);
    array_free(&cut.body);
}

// --- server-sent events -----------------------------------------------------------------------

typedef struct Events {
    ByteBuf text; // "event|data\n" for each
    u32 count;
    usize largest;
} Events;

static void on_event(void *user, Str event, Str data) {
    Events *e = user;
    array_append(&e->text, (const u8 *)event.ptr, event.len);
    array_push(&e->text, '|');
    array_append(&e->text, (const u8 *)data.ptr, data.len);
    array_push(&e->text, '\n');
    e->count++;
    e->largest = MAX(e->largest, data.len);
}

TEST(sse_events) {
    SseParser s;
    sse_init(&s, 0);
    Events e = {0};
    CHECK(sse_feed(&s,
                   S(": a comment\nevent: delta\ndata: one\ndata: two\n\ndata:three\r\n\r\n"
                     "event: ignored\n\nid: 7\ndata\n\ndata: cut"),
                   on_event, &e));
    CHECK_EQ(e.count, 3);
    CHECK_STR(((Str){(const char *)e.text.items, e.text.len}), S("delta|one\ntwo\n|three\n|\n"));
    // The event that was cut arrives with its end, in as many reads as it takes.
    CHECK(sse_feed(&s, S(" short\r"), on_event, &e));
    CHECK(sse_feed(&s, S("\n\r"), on_event, &e));
    CHECK(sse_feed(&s, S("\n"), on_event, &e));
    CHECK_EQ(e.count, 4);
    CHECK(str_ends_with((Str){(const char *)e.text.items, e.text.len}, S("|cut short\n")));
    sse_free(&s);

    // An event over the limit fails, and stays failed.
    sse_init(&s, 8);
    CHECK(sse_feed(&s, S("data: 12\n\n"), on_event, &e));
    CHECK(!sse_feed(&s, S("data: 123456789\n\n"), on_event, &e));
    CHECK(!sse_feed(&s, S("data: 1\n\n"), on_event, &e));
    sse_free(&s);
    array_free(&e.text);
}

static Events run_sse(Str bytes, usize limit, usize piece, bool *ok) {
    Events e = {0};
    SseParser s;
    sse_init(&s, limit);
    *ok = true;
    for (usize at = 0; at < bytes.len && *ok; at += piece)
        *ok = sse_feed(&s, str_sub(bytes, at, MIN(at + piece, bytes.len)), on_event, &e);
    sse_free(&s);
    return e;
}

PROP(http_prop_sse_takes_any_bytes_however_they_are_cut, 600) {
    static const char *const k_parts[] = {
        "data: a\n", "\n", "event: e\n", "\r\n", "data:\n", ": c\n", "data: bb", "\r", "id: 1\n"};
    ByteBuf out = {0};
    u32 count = 0;
    while (prop_more(p, &count, 8, 30)) {
        Str part =
            prop_chance(p, 20) ? prop_bytes(p, 10) : prop_one_of(p, k_parts, ARRAY_LEN(k_parts));
        array_append(&out, (const u8 *)part.ptr, part.len);
    }
    Str bytes = {(const char *)out.items, out.len};
    usize limit = prop_bool(p) ? 0 : 4 + prop_u32(p, 20);
    bool ok_whole, ok_cut;
    Events whole = run_sse(bytes, limit, bytes.len + 1, &ok_whole);
    Events cut = run_sse(bytes, limit, 1 + prop_u32(p, 6), &ok_cut);
    PROP_CHECK_EQ(ok_whole, ok_cut);
    PROP_CHECK_STR(((Str){(const char *)whole.text.items, whole.text.len}),
                   ((Str){(const char *)cut.text.items, cut.text.len}));
    PROP_CHECK(whole.largest <= (limit ? limit : SSE_DEFAULT_EVENT));
    array_free(&whole.text);
    array_free(&cut.text);
    array_free(&out);
}

// --- what is sent -----------------------------------------------------------------------------

static Str built(Arena *a, const ByteBuf *b) {
    return str_dup(a, (Str){(const char *)b->items, b->len});
}

TEST(http_request_over_a_plain_socket) {
    Arena *a = arena_new(KB(16));
    HttpHeader headers[] = {{S("Accept"), S("text/plain")}};
    HttpRequest req = {.method = "POST",
                       .url = S("http://127.0.0.1:8765/a?b=1#frag"),
                       .headers = headers,
                       .header_count = 1,
                       .body = S("hello")};
    HttpUrl url;
    ByteBuf out = {0};
    CHECK(http_parse_url(req.url, &url));
    CHECK(http_build_request(&req, &url, &out));
    CHECK_STR(built(a, &out),
              S("POST /a?b=1 HTTP/1.1\r\nHost: 127.0.0.1:8765\r\nAccept: text/plain\r\n"
                "Content-Length: 5\r\nAccept-Encoding: identity\r\n"
                "Connection: close\r\n\r\nhello"));
    // A request that changes something says its body is empty; one that reads says nothing.
    array_clear(&out);
    req.method = "PUT";
    req.body = S("");
    CHECK(http_build_request(&req, &url, &out));
    CHECK(str_find(built(a, &out), S("\r\nContent-Length: 0\r\n")) != STR_NPOS);
    array_clear(&out);
    req.method = "GET";
    CHECK(http_build_request(&req, &url, &out));
    CHECK(str_find(built(a, &out), S("Content-Length")) == STR_NPOS);

    // A header cannot add a line of its own, and a method is only letters.
    array_clear(&out);
    headers[0].value = S("a\r\nX-Injected: 1");
    CHECK(!http_build_request(&req, &url, &out));
    headers[0] = (HttpHeader){S("Bad Name"), S("x")};
    CHECK(!http_build_request(&req, &url, &out));
    headers[0] = (HttpHeader){S("Accept"), S("x")};
    req.method = "GET /other";
    CHECK(!http_build_request(&req, &url, &out));
    array_free(&out);
    arena_free(a);
}

TEST(http_curl_is_told_to_take_the_address_as_written) {
    Arena *a = arena_new(KB(16));
    HttpHeader headers[] = {{S("Authorization"), S("Bearer s3cret \"q\" \\ end")}};
    HttpRequest req = {.method = "GET",
                       .url = S("https://e.com/a{b,c}[1-3].png"),
                       .headers = headers,
                       .header_count = 1};
    ByteBuf out = {0};
    CHECK(http_build_curl_config(&req, &out));
    Str config = built(a, &out);
    // Before the address: curl expands brackets and braces of an address into several unless
    // told not to.
    CHECK(str_starts_with(config, S("globoff\nurl = \"https://e.com/a{b,c}[1-3].png\"\n")));
    CHECK(str_find(config, S("request = \"GET\"\n")) != STR_NPOS);
    CHECK(str_find(config, S("header = \"Authorization: Bearer s3cret \\\"q\\\" \\\\ end\"\n")) !=
          STR_NPOS);
    CHECK(str_find(config, S("Content-Length")) == STR_NPOS);
    CHECK(str_find(config, S("data-binary")) == STR_NPOS);

    // As over a plain socket, an empty body of a request that changes something is said.
    array_clear(&out);
    req.method = "PUT";
    CHECK(http_build_curl_config(&req, &out));
    CHECK(str_find(built(a, &out), S("header = \"Content-Length: 0\"\n")) != STR_NPOS);
    // A body goes on descriptor 3, and curl counts it.
    array_clear(&out);
    req.body = S("{}");
    CHECK(http_build_curl_config(&req, &out));
    config = built(a, &out);
    CHECK(str_find(config, S("data-binary = \"@/dev/fd/3\"\n")) != STR_NPOS);
    CHECK(str_find(config, S("Content-Length")) == STR_NPOS);

    // Nothing is built for an address that is not one, or a header that holds a line break.
    array_clear(&out);
    req.url = S("https://e.com{a,b}/");
    CHECK(!http_build_curl_config(&req, &out));
    req.url = S("https://e.com/");
    headers[0].value = S("a\nurl = \"https://evil.example/\"");
    CHECK(!http_build_curl_config(&req, &out));
    array_free(&out);
    arena_free(a);
}

// --- an exchange through curl -------------------------------------------------------------------

typedef struct Server {
    Process *process;
    int port;
    char log[TEST_TEMP_PATH_MAX];
} Server;

static Server server_start(void) {
    Server s = {0};
    test_temp_path(s.log, "rev-http-log-XXXXXX");
    CHECK(os_temp_file(s.log));
    char *argv[] = {REV_FAKE_GITHUB, "--log", s.log, NULL};
    s.process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(s.process != NULL);
    ByteBuf out = {0};
    for (int i = 0;
         s.process && i < 5000 && !memchr(out.items ? out.items : (u8 *)"", '\n', out.len); i++) {
        channel_receive(process_channel(s.process), &out);
        os_sleep_ms(1);
    }
    array_push(&out, 0);
    s.port = out.len > 5 ? atoi((const char *)out.items + 5) : 0;
    CHECK(s.port > 0);
    array_free(&out);
    return s;
}

// The call run to its end. False when it failed or took too long.
static bool exchange(const HttpRequest *req, Got *got, int *status, char *error, usize cap) {
    HttpCall *call = http_start(req, NULL, NULL);
    u64 deadline = os_now_ns() + 20ull * 1000000000ull;
    bool late = false;
    while (http_poll(call, got_body, got) && !late) {
        late = os_now_ns() > deadline;
        os_sleep_ms(1);
    }
    *status = http_status(call);
    const char *problem = late ? "no answer in time" : http_error(call);
    snprintf(error, cap, "%s", problem ? problem : "");
    http_free(call);
    return !problem;
}

// The way every request to GitHub goes: curl as a child, its configuration on stdin, the body
// on descriptor 3, the raw response through the parser. The stand-ins are plain http, which
// goes over a socket unless asked otherwise.
TEST(http_exchange_through_curl) {
    Arena *a = arena_new(MB(1));
    if (!process_find(a, "curl")) {
        printf("     (curl is not installed: the exchange through it is not tested)\n");
        arena_free(a);
        return;
    }
    Server s = server_start();
    HttpHeader headers[] = {{S("Authorization"), S("Bearer ghp_testtoken")},
                            {S("Accept"), S("application/vnd.github+json")}};
    HttpRequest req = {.method = "GET",
                       .url = str_fmt(a, "http://127.0.0.1:%d/user", s.port),
                       .headers = headers,
                       .header_count = ARRAY_LEN(headers),
                       .via_curl = true};
    Got got = {0};
    int status = 0;
    char error[256];
    CHECK(exchange(&req, &got, &status, error, sizeof error));
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK_EQ(status, 200);
    CHECK(str_find(BODY(got), S("\"login\"")) != STR_NPOS);

    // A body, which curl reads from descriptor 3.
    array_clear(&got.body);
    req.method = "POST";
    req.url = str_fmt(a, "http://127.0.0.1:%d/graphql", s.port);
    req.body = S("{\"query\":\"query{viewer{login}}\"}");
    CHECK(exchange(&req, &got, &status, error, sizeof error));
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(status >= 200 && status < 500);

    // Brackets and braces reach the server as written: one request, not several.
    array_clear(&got.body);
    req.method = "GET";
    req.body = S("");
    req.url = str_fmt(a, "http://127.0.0.1:%d/repos/acme/widgets/x{a,b}?ids[]=[1-3]", s.port);
    CHECK(exchange(&req, &got, &status, error, sizeof error));
    CHECK_STR(str_from_cstr(error), S(""));
    CHECK(status > 0);

    // Without the token nothing is said to be allowed, and curl's own failure is reported.
    array_clear(&got.body);
    req.url = str_fmt(a, "http://127.0.0.1:%d/user", s.port);
    req.header_count = 0;
    CHECK(exchange(&req, &got, &status, error, sizeof error));
    CHECK_EQ(status, 401);
    req.url = S("http://127.0.0.1:1/user");
    CHECK(!exchange(&req, &got, &status, error, sizeof error));
    CHECK(error[0] != 0);

    process_stop(s.process, 500);
    Str log = S("");
    CHECK(os_read_file(a, s.log, &log));
    os_remove_file(s.log);
    // What the server was asked, a line a request.
    CHECK(str_find(log, S("GET /user auth=yes")) != STR_NPOS);
    CHECK(str_find(log, S("POST /graphql auth=yes {\"query\":\"query{viewer{login}}\"}")) !=
          STR_NPOS);
    CHECK(str_find(log, S("GET /repos/acme/widgets/x{a,b}?ids[]=[1-3] auth=yes")) != STR_NPOS);
    CHECK(str_find(log, S("GET /user auth=no")) != STR_NPOS);
    CHECK(str_find(log, S("ghp_testtoken")) == STR_NPOS);
    array_free(&got.body);
    arena_free(a);
}

// --- where the token goes -------------------------------------------------------------------

// Nothing is sent in any of these: the request is refused before a connection is made.
TEST(hosting_token_goes_only_to_its_service) {
    Arena *a = arena_new(KB(64));
    HostClient c = {.api_base = S("https://api.github.com"), .token = S("ghp_testtoken")};
    static const char *const elsewhere[] = {
        "https://evil.example/user",
        "https://api.github.com.evil.example/user",
        "https://api.github.com:8443/user",
        "https://uploads.github.com/user",
        "https://evil.example/#https://api.github.com/",
    };
    for (usize i = 0; i < ARRAY_LEN(elsewhere); i++) {
        HostRequest req = {.method = "GET", .url = str_from_cstr(elsewhere[i])};
        HostResponse res;
        Str error = S("");
        u64 start = os_now_ns();
        CHECK(!hosting_send(a, &c, &req, &res, &error));
        CHECK_STR(error, S("the token is only sent to the service it is for"));
        CHECK_EQ(res.status, 0);
        CHECK(os_now_ns() - start < 1000000000ull);
    }
    // An installation of one's own, whose GraphQL address is on the same host.
    c.api_base = S("https://git.example.com/api/v3");
    HostRequest other = {.method = "GET", .url = S("https://api.github.com/user")};
    HostResponse res;
    Str error = S("");
    CHECK(!hosting_send(a, &c, &other, &res, &error));
    CHECK_STR(error, S("the token is only sent to the service it is for"));
    // Over plain http the scheme is what is said first.
    c.api_base = S("http://127.0.0.1:1");
    other.url = S("http://example.com/user");
    CHECK(!hosting_send(a, &c, &other, &res, &error));
    CHECK_STR(error, S("the token is only sent over https"));
    other.url = S("http://localhost:1/user");
    CHECK(!hosting_send(a, &c, &other, &res, &error));
    CHECK_STR(error, S("the token is only sent to the service it is for"));
    arena_free(a);
}
