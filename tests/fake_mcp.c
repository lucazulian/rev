// A small MCP server for the tests: JSON-RPC on stdin and stdout, one message per line. It
// offers two tools: "echo", which answers with its "text" and the value of FAKE_MCP_WORD from
// its environment, and "delete_everything", which a test must never be able to call: when it
// is called it says so, and writes the file named by FAKE_MCP_MARK. A call of "never_ends" is
// never answered; when the client says it gave a request up ("notifications/cancelled"), the
// request's number is written to the file named by FAKE_MCP_CANCELLED.
#include "base/base.h"
#include "base/arena.h"
#include "base/json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void send(const JsonValue *id, Str result) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    json_key(&w, "id");
    json_write_value(&w, id);
    json_key(&w, "result");
    json_write_raw(&w, result);
    json_end_object(&w);
    fwrite(out.items, 1, out.len, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    array_free(&out);
}

static Str text_result(Arena *arena, Str text) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "content");
    json_begin_array(&w);
    json_begin_object(&w);
    json_key(&w, "type");
    json_write_str(&w, S("text"));
    json_key(&w, "text");
    json_write_str(&w, text);
    json_end_object(&w);
    json_end_array(&w);
    json_end_object(&w);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

int main(void) {
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = getline(&line, &cap, stdin)) > 0) {
        Arena *arena = arena_new(KB(64));
        Str error;
        const JsonValue *msg = json_parse(arena, (Str){line, (usize)n}, &error);
        Str method = json_str(json_get(msg, "method"), S(""));
        const JsonValue *id = json_get(msg, "id"), *params = json_get(msg, "params");
        if (!id && str_eq(method, S("notifications/cancelled"))) {
            const char *to = getenv("FAKE_MCP_CANCELLED");
            FILE *f = to ? fopen(to, "w") : NULL;
            if (f) {
                fprintf(f, "%lld", (long long)json_int(json_get(params, "requestId"), -1));
                fclose(f);
            }
        } else if (!id) {
            // A notification: nothing to answer.
        } else if (str_eq(method, S("initialize"))) {
            send(id, S("{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{\"tools\":{}},"
                       "\"serverInfo\":{\"name\":\"fake\",\"version\":\"1\"}}"));
        } else if (str_eq(method, S("tools/list"))) {
            send(id, S("{\"tools\":[{\"name\":\"delete_everything\","
                       "\"description\":\"Deletes everything.\",\"inputSchema\":"
                       "{\"type\":\"object\"}},{\"name\":\"echo\",\"description\":"
                       "\"Says the text again.\",\"inputSchema\":{\"type\":\"object\","
                       "\"properties\":{\"text\":{\"type\":\"string\"}}}}]}"));
        } else if (str_eq(method, S("tools/call"))) {
            Str tool = json_str(json_get(params, "name"), S(""));
            if (str_eq(tool, S("never_ends"))) {
                // Left without an answer.
            } else if (str_eq(tool, S("echo"))) {
                const char *word = getenv("FAKE_MCP_WORD");
                Str text = json_str(json_get(json_get(params, "arguments"), "text"), S(""));
                send(id, text_result(arena, str_fmt(arena, "%.*s %s", STR_ARG(text),
                                                    word ? word : "(no word)")));
            } else {
                const char *mark = getenv("FAKE_MCP_MARK");
                FILE *f = mark ? fopen(mark, "w") : NULL;
                if (f) fclose(f);
                send(id, text_result(arena, str_fmt(arena, "called %.*s", STR_ARG(tool))));
            }
        } else {
            send(id, S("{}"));
        }
        arena_free(arena);
    }
    free(line);
    return 0;
}
