// pull: the page of a pull request or an issue: its discussion, its changes, its commits, the
// merge status, and the dialogs that submit a review or merge.
#include "app/app.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void overlay_close(void) {
    g.overlay = OV_NONE;
    g.focus = 0;
    g.dirty = true;
}

static bool is_me(Str login) {
    return login.len == strlen(g.login) && strncasecmp(login.ptr, g.login, login.len) == 0;
}

// Editing in place, below: used by the threads first.
static bool edit_is(const Item *it, u8 what, u8 kind, u64 id);
static void edit_begin(const Item *it, u8 what, u8 kind, u64 id, Str text);
static void edit_end(void);
static f32 edit_area(f32 x, f32 y, f32 w, int min_lines, bool *save, bool *cancel);
static f32 delete_confirm(Item *it, u8 kind, u64 id, f32 x, f32 y);
static bool edit_send_comment(Item *it, Str was);
static int head_links(f32 right, f32 y, bool can_delete);

// --- a thread of comments
// ---------------------------------------------------------------------------

static f32 label(f32 x, f32 y, const char *text, Color c) {
    f32 w = text_w(F_SMALL, CS(text)) + px(12), h = fm(F_SMALL).line_height + px(2);
    draw_box((RectF){x, y, w, h}, color_alpha(c, 0.16f), h / 2, px(1), color_alpha(c, 0.5f));
    draw_text(F_SMALL, CS(text), x + px(6), y + px(1), c);
    return x + w + px(6);
}

// The last lines of a hunk, as they were when the comment was made.
static f32 snippet_draw(Str hunk, f32 x, f32 y, f32 w, u32 max_lines) {
    Str lines[8];
    u32 n = 0;
    usize i = 0;
    while (i < hunk.len) {
        usize e = i;
        while (e < hunk.len && hunk.ptr[e] != '\n') e++;
        Str line = str_sub(hunk, i, e);
        if (!str_starts_with(line, S("@@"))) {
            if (n == max_lines) {
                memmove(lines, lines + 1, (max_lines - 1) * sizeof(Str));
                n--;
            }
            lines[n++] = line;
        }
        i = e + 1;
    }
    f32 lh = fm(F_MONO).line_height;
    f32 h = lh * (f32)n + px(6);
    if (!n) return 0;
    draw_box((RectF){x, y, w, h}, T.code_bg, px(6), px(1), T.border);
    clip_push((RectF){x + px(1), y, w - px(2), h});
    for (u32 k = 0; k < n; k++) {
        f32 ly = y + px(3) + lh * (f32)k;
        char kind = lines[k].len ? lines[k].ptr[0] : ' ';
        if (kind == '+') draw_rect((RectF){x + px(1), ly, w - px(2), lh}, T.add_bg);
        if (kind == '-') draw_rect((RectF){x + px(1), ly, w - px(2), lh}, T.del_bg);
        draw_text(F_MONO, lines[k], x + px(8), ly, T.text);
    }
    clip_pop();
    return h + px(6);
}

f32 thread_draw(const ThreadView *tv, f32 x, f32 y, f32 w, int *action) {
    *action = TA_NONE;
    f32 pad = px(12);
    f32 cy = y + px(8);
    f32 ix = x + pad, iw = w - 2 * pad;
    bool has_head = tv->show_path || tv->resolved || tv->draft || tv->detached ||
                    tv->code_changed || tv->stale || tv->proposal;
    if (has_head) {
        f32 lx = ix;
        if (tv->show_path) {
            const char *where = tv->line ? fmt("%.*s:%u", STR_ARG(tv->path), tv->line)
                                         : fmt("%.*s", STR_ARG(tv->path));
            Str ws = text_fit(F_MONO, CS(where), iw - px(220));
            RectF pr = {lx, cy, text_w(F_MONO, ws), fm(F_MONO).line_height};
            draw_text(F_MONO, ws, lx, cy, ui_hover(pr) ? T.accent : T.dim);
            if (ui_click(pr)) *action = TA_OPEN;
            lx += pr.w + px(10);
        }
        if (tv->proposal) lx = label(lx, cy, "Proposed by the agent", T.purple);
        if (tv->draft) lx = label(lx, cy, "Draft", T.yellow);
        if (tv->resolved) lx = label(lx, cy, "Resolved", T.purple);
        if (tv->stale) lx = label(lx, cy, "Detached", T.red);
        if (tv->detached && !tv->stale) lx = label(lx, cy, "Detached", T.orange);
        if (tv->code_changed) {
            lx = label(lx, cy, "Code changed", T.orange);
            Str so = tv->show_snippet ? S("Hide original") : S("Show original");
            RectF sr = {lx, cy, text_w(F_SMALL, so), fm(F_SMALL).line_height + px(2)};
            draw_text(F_SMALL, so, lx, cy + px(1), ui_hover(sr) ? T.accent : T.dim);
            if (ui_click(sr)) *action = TA_ORIGINAL;
        }
        cy += fm(F_MONO).line_height + px(6);
    }
    if (tv->show_snippet && tv->hunk.len) cy += snippet_draw(tv->hunk, ix, cy, iw, 4);
    bool first = true;
    for (u32 i = 0; i < tv->count; i++) {
        const TComment *c = &tv->comments[i];
        Str body = c->body;
        const char *tag = NULL;
        bool github = tv->item && c->id && !c->sending;
        if (github && !comment_shown(tv->item, CM_LINE, c->id, &body, &tag)) continue;
        if (!first) cy += px(8);
        first = false;
        f32 tx = ix;
        if (c->is_new) {
            draw_box((RectF){tx, cy + px(6), px(6), px(6)}, T.blue, px(3), 0, T.blue);
            tx += px(11);
        }
        if (c->github) tx += avatar_draw(c->author, tx, cy, fm(F_UI).line_height) + px(6);
        tx = draw_text_bold(F_UI, c->author, tx, cy, T.text);
        tx = draw_text(F_SMALL, CS(time_ago(c->time)), tx + px(8), cy + px(2), T.faint);
        if (c->sending) tag = "Sending\xe2\x80\xa6";
        if (tag) draw_text(F_SMALL, CS(tag), tx + px(8), cy + px(2), T.yellow);
        bool own = github && is_me(c->author) && !tv->draft && !tv->proposal;
        bool editing = own && edit_is(tv->item, ED_COMMENT, CM_LINE, c->id);
        bool deleting = own && edit_is(tv->item, ED_DELETE, CM_LINE, c->id);
        if (own && !editing && !deleting) {
            int hit = head_links(ix + iw, cy + px(2), true);
            if (hit == 1) edit_begin(tv->item, ED_COMMENT, CM_LINE, c->id, body);
            if (hit == 2) edit_begin(tv->item, ED_DELETE, CM_LINE, c->id, S(""));
        }
        cy += fm(F_UI).line_height + px(3);
        if (editing) {
            bool save, cancel;
            cy += edit_area(ix, cy, iw, 2, &save, &cancel);
            if (cancel || (save && edit_send_comment(tv->item, body))) edit_end();
            continue;
        }
        cy += md_draw(body, ix, cy, iw);
        if (deleting) cy += delete_confirm(tv->item, CM_LINE, c->id, ix, cy + px(4)) + px(4);
        if (tv->item && c->subject.len) {
            f32 rh = react_row(tv->item, c->subject, c->react, ix, cy + px(2), iw);
            if (rh > 0) cy += rh + px(4);
        }
    }
    cy += px(8);
    // What can be done to it.
    f32 bx = ix;
    if (tv->stale) {
        if (ui_button(&bx, cy, "Reposition", 0, 0, BTN_PLAIN)) *action = TA_REPOSITION;
    }
    if (tv->proposal) {
        if (ui_button(&bx, cy, "Accept", 0, 0, BTN_PRIMARY)) *action = TA_ACCEPT;
        if (ui_button(&bx, cy, "Edit", 0, 0, BTN_GHOST)) *action = TA_EDIT;
        if (ui_button(&bx, cy, "Discuss", tv->target ? 'c' : 0, MOD_SHIFT, BTN_GHOST))
            *action = TA_DISCUSS;
        if (ui_button(&bx, cy, "Dismiss", 0, 0, BTN_GHOST)) *action = TA_DISMISS;
    } else if (tv->draft) {
        if (ui_button(&bx, cy, "Edit", 0, 0, BTN_GHOST)) *action = TA_EDIT;
        if (ui_button(&bx, cy, "Delete", 0, 0, BTN_GHOST)) *action = TA_DELETE;
    } else {
        bool target = tv->target || ui_hover((RectF){x, y, w, cy - y + ui_button_h()});
        if (ui_button(&bx, cy, "Reply", target ? 'c' : 0, MOD_SHIFT, BTN_GHOST)) *action = TA_REPLY;
        if (tv->can_resolve && ui_button(&bx, cy, tv->resolved ? "Unresolve" : "Resolve",
                                         target ? 's' : 0, MOD_SHIFT, BTN_GHOST))
            *action = TA_RESOLVE;
    }
    cy += ui_button_h() + px(8);
    draw_box((RectF){x, y, w, cy - y}, (Color){0}, px(8), px(1),
             tv->target     ? T.accent
             : tv->proposal ? color_alpha(T.purple, 0.8f)
             : tv->draft    ? color_alpha(T.yellow, 0.6f)
                            : T.border);
    return cy - y + px(8);
}

// --- sending
// ----------------------------------------------------------------------------------------------

// The three below are false when the outbox did not take it (see outbox_push): the text the
// person wrote is then left where it is.
static bool send_comment(Item *it, Str body) {
    body = str_trim(body);
    if (!body.len) return true;
    OutEntry *e = outbox_add(OUT_COMMENT, it);
    free(e->body);
    e->body = strdup(str_cstr(g.frame, body));
    return outbox_push(e);
}

static bool send_reply(Item *it, u64 thread, Str body) {
    body = str_trim(body);
    if (!body.len) return true;
    OutEntry *e = outbox_add(OUT_REPLY, it);
    free(e->body);
    e->body = strdup(str_cstr(g.frame, body));
    e->target = thread;
    return outbox_push(e);
}

static bool send_simple(Item *it, OutKind kind, const char *body, Str node_id) {
    OutEntry *e = outbox_add(kind, it);
    free(e->body);
    e->body = strdup(body ? body : "");
    free(e->node_id);
    e->node_id = strdup(str_cstr(g.frame, node_id));
    return outbox_push(e);
}

void item_send_resolve(Item *it, const Thread *t) {
    if (!t->node_id.len) {
        ui_toast("This thread cannot be resolved from here");
        return;
    }
    if (send_simple(it, t->resolved ? OUT_UNRESOLVE : OUT_RESOLVE, "", t->node_id))
        ui_toast(t->resolved ? "Unresolving" : "Resolving");
}

bool item_send_reply(Item *it, u64 thread, Str body) {
    return send_reply(it, thread, body);
}

static bool out_pending(const Item *it, OutKind kind) {
    for (usize i = 0; i < g.outbox.len; i++) {
        const OutEntry *e = g.outbox.items[i];
        if (e->kind == kind && e->number == it->number && strcasecmp(e->owner, it->owner) == 0 &&
            strcasecmp(e->repo, it->repo) == 0)
            return true;
    }
    return false;
}

// --- what the person changed, shown before GitHub has it
// -----------------------------------------------------------------

// The last change of a kind that is to be shown: one that failed is not, the data says.
static const OutEntry *last_shown(const Item *it, OutKind kind) {
    const OutEntry *found = NULL, *e;
    usize i = 0;
    while ((e = out_next_shown(it, &i)))
        if (e->kind == kind && !e->failed) found = e;
    return found;
}

// "Saving…" while a change is in the outbox; nothing once GitHub took it.
static const char *saving_tag(const OutEntry *e) {
    return e && !e->until_ns ? "Saving\xe2\x80\xa6" : NULL;
}

Str item_title_shown(const Item *it) {
    const OutEntry *e = last_shown(it, OUT_EDIT_TITLE);
    if (e) return CS(e->body);
    return it->d ? it->d->title : CS(it->title);
}

Str item_body_shown(const Item *it) {
    const OutEntry *e = last_shown(it, OUT_EDIT_BODY);
    if (e) return CS(e->body);
    return it->d ? it->d->body : S("");
}

bool comment_shown(const Item *it, u8 kind, u64 id, Str *body, const char **tag) {
    *tag = NULL;
    const OutEntry *e;
    usize i = 0;
    while ((e = out_next_shown(it, &i))) {
        if (e->target != id || e->event != kind) continue;
        if (e->kind == OUT_EDIT_COMMENT) {
            if (e->failed) {
                *tag = "Not saved: see the outbox";
                continue;
            }
            *body = CS(e->body);
            *tag = saving_tag(e);
        } else if (e->kind == OUT_DELETE_COMMENT) {
            if (!e->failed) return false;
            *tag = "Not deleted: see the outbox";
        }
    }
    return true;
}

static bool name_eq(Str a, Str b) {
    return a.len == b.len && strncasecmp(a.ptr, b.ptr, a.len) == 0;
}

// Names of the data with those given and taken off since applied, in order.
static Str *names_shown(const Item *it, const Str *base, u32 n, OutKind on, OutKind off,
                        u32 *count) {
    u32 cap = n + 8, have = 0;
    const OutEntry *e;
    usize i = 0;
    while ((e = out_next_shown(it, &i)))
        if (e->kind == on) cap++;
    Str *out = arena_alloc_n(g.frame, Str, cap);
    for (u32 k = 0; k < n; k++) out[have++] = base[k];
    i = 0;
    while ((e = out_next_shown(it, &i))) {
        if ((e->kind != on && e->kind != off) || e->failed) continue;
        Str name = CS(e->body);
        u32 at = have;
        for (u32 k = 0; k < have; k++)
            if (name_eq(out[k], name)) at = k;
        if (e->kind == on && at == have && have < cap)
            out[have++] = name;
        else if (e->kind == off && at < have)
            memmove(out + at, out + at + 1, (have - at - 1) * sizeof(Str)), have--;
    }
    *count = have;
    return out;
}

Str *item_labels_shown(const Item *it, u32 *count) {
    return names_shown(it, it->d ? it->d->labels : NULL, it->d ? it->d->label_count : 0, OUT_LABEL,
                       OUT_UNLABEL, count);
}

Str *item_assignees_shown(const Item *it, u32 *count) {
    return names_shown(it, it->d ? it->d->assignees : NULL, it->d ? it->d->assignee_count : 0,
                       OUT_ASSIGN, OUT_UNASSIGN, count);
}

Str item_auto_merge_shown(const Item *it) {
    Str on = it->d ? it->d->auto_merge : S("");
    const OutEntry *e;
    usize i = 0;
    while ((e = out_next_shown(it, &i)))
        if (!e->failed && e->kind == OUT_AUTO_MERGE)
            on = CS(e->body);
        else if (!e->failed && e->kind == OUT_NO_AUTO_MERGE)
            on = S("");
    return on;
}

// A change the other way that waits and has not left: undone by dropping it, nothing is sent.
// value: NULL for any.
static bool out_cancel(const Item *it, OutKind kind, const Str *value) {
    for (usize i = g.outbox.len; i-- > 0;) {
        OutEntry *e = g.outbox.items[i];
        if (e->kind != kind || e->sending || e->failed || e->number != it->number ||
            strcasecmp(e->owner, it->owner) != 0 || strcasecmp(e->repo, it->repo) != 0 ||
            (value && !name_eq(CS(e->body), *value)))
            continue;
        outbox_discard(e);
        g.dirty = true;
        return true;
    }
    return false;
}

void item_toggle(Item *it, OutKind on_kind, OutKind off_kind, Str value, bool on) {
    if (!value.len) return;
    if (out_cancel(it, on ? off_kind : on_kind, &value)) return;
    send_simple(it, on ? on_kind : off_kind, str_cstr(g.frame, value), S(""));
}

// --- editing in place
// -----------------------------------------------------------------------------------------

static bool edit_is(const Item *it, u8 what, u8 kind, u64 id) {
    if (g.edit.what != what || g.edit.number != it->number || strcmp(g.edit.owner, it->owner) ||
        strcmp(g.edit.repo, it->repo))
        return false;
    return (what != ED_COMMENT && what != ED_DELETE) ||
           (g.edit.comment_kind == kind && g.edit.id == id);
}

static u64 edit_field_id(void) {
    return ui_id("edit", g.edit.id * 8 + g.edit.what * 4 + g.edit.comment_kind);
}

static void edit_begin(const Item *it, u8 what, u8 kind, u64 id, Str text) {
    g.edit.what = what;
    g.edit.comment_kind = kind;
    g.edit.id = id;
    snprintf(g.edit.owner, sizeof g.edit.owner, "%s", it->owner);
    snprintf(g.edit.repo, sizeof g.edit.repo, "%s", it->repo);
    g.edit.number = it->number;
    te_set(&g.edit.text, text);
    g.edit.text.preview = false;
    if (what != ED_DELETE) ui_focus(edit_field_id());
    g.dirty = true;
}

static void edit_end(void) {
    if (g.focus == edit_field_id()) ui_focus(0);
    g.edit.what = ED_NONE;
    g.dirty = true;
}

// The text being edited, with Save and Cancel under it. Returns its height.
static f32 edit_area(f32 x, f32 y, f32 w, int min_lines, bool *save, bool *cancel) {
    u64 id = edit_field_id();
    f32 ah;
    // Before the field, which would take Escape only to let go of the keys.
    *cancel = g.focus == id && ui_key_any_focus(KEY_ESCAPE, 0);
    *save = te_area(&g.edit.text, id, x, y, w, min_lines,
                    "Markdown; Cmd P previews, Cmd Enter saves.", &ah, false);
    f32 cy = y + ah + px(6), bx = x;
    if (ui_button(&bx, cy, "Save", g.focus == id ? KEY_ENTER : 0, MOD_CMD, BTN_PRIMARY))
        *save = true;
    if (ui_button(&bx, cy, "Cancel", 0, 0, BTN_GHOST)) *cancel = true;
    return cy + ui_button_h() + px(4) - y;
}

// Asks before a comment is deleted: it cannot be had back. Returns its height.
static f32 delete_confirm(Item *it, u8 kind, u64 id, f32 x, f32 y) {
    draw_text(F_UI, S("Delete this comment? It cannot be undone."), x, y + px(5), T.text);
    f32 bx = x + text_w(F_UI, S("Delete this comment? It cannot be undone.")) + px(12);
    if (ui_button(&bx, y, "Delete", 0, 0, BTN_DANGER)) {
        OutEntry *e = outbox_add(OUT_DELETE_COMMENT, it);
        e->target = id;
        e->event = kind;
        outbox_push(e);
        edit_end();
    } else if (ui_button(&bx, y, "Cancel", 0, 0, BTN_GHOST) || ui_key_any_focus(KEY_ESCAPE, 0)) {
        edit_end();
    }
    return ui_button_h() + px(6);
}

// Sends what was edited of a comment, when it changed. False when it cannot be sent: empty,
// or not taken by the outbox.
static bool edit_send_comment(Item *it, Str was) {
    Str text = str_trim(te_str(&g.edit.text));
    if (!text.len) {
        ui_toast("A comment cannot be empty: delete it instead");
        return false;
    }
    if (!str_eq(text, str_trim(was))) {
        OutEntry *e = outbox_add(OUT_EDIT_COMMENT, it);
        free(e->body);
        e->body = strdup(str_cstr(g.frame, text));
        e->target = g.edit.id;
        e->event = g.edit.comment_kind;
        return outbox_push(e);
    }
    return true;
}

// Links in the header of a comment, right-aligned at `right`: Edit, and Delete when it can be.
// Returns which was clicked: 1 Edit, 2 Delete.
static int head_links(f32 right, f32 y, bool can_delete) {
    int hit = 0;
    f32 lx = right;
    static const char *const names[] = {"Delete", "Edit"};
    for (int k = can_delete ? 0 : 1; k < 2; k++) {
        Str s = CS(names[k]);
        lx -= text_w(F_SMALL, s);
        RectF r = {lx, y, text_w(F_SMALL, s), fm(F_SMALL).line_height + px(2)};
        bool hover = ui_hover(r);
        draw_text(F_SMALL, s, lx, y, hover ? (k == 0 ? T.red : T.accent) : T.faint);
        if (ui_click(r)) hit = k == 0 ? 2 : 1;
        lx -= px(12);
    }
    return hit;
}

// --- reactions
// --------------------------------------------------------------------------------------------

static bool react_same_item(const Item *it, const char *owner, const char *repo, u32 number) {
    return number == it->number && strcasecmp(owner, it->owner) == 0 &&
           strcasecmp(repo, it->repo) == 0;
}

// Given twice it is given once: GitHub's data may already have what is applied over it.
static void react_apply(Reactions *r, u32 kind, bool on) {
    u8 bit = (u8)(1u << kind);
    if (on && !(r->mine & bit)) {
        r->mine |= bit;
        r->count[kind]++;
    } else if (!on && (r->mine & bit)) {
        r->mine &= (u8)~bit;
        if (r->count[kind]) r->count[kind]--;
    }
}

Reactions react_effective(const Item *it, Str subject, const Reactions *base) {
    Reactions r = base ? *base : (Reactions){0};
    if (!subject.len) return r;
    u64 now = os_now_ns();
    for (usize i = 0; i < g.reacted.len;) {
        const Reacted *x = &g.reacted.items[i];
        bool mine = react_same_item(it, x->owner, x->repo, x->number);
        if (now >= x->until_ns || (mine && it->generation >= x->until_generation)) {
            array_remove(&g.reacted, i);
            continue;
        }
        if (mine && str_eq(CS(x->subject), subject)) react_apply(&r, x->kind, x->on);
        i++;
    }
    for (usize i = 0; i < g.outbox.len; i++) {
        const OutEntry *e = g.outbox.items[i];
        if ((e->kind != OUT_REACT && e->kind != OUT_UNREACT) || e->failed ||
            !react_same_item(it, e->owner, e->repo, e->number) || !str_eq(CS(e->node_id), subject))
            continue;
        i32 k = react_from_name(CS(e->body));
        if (k >= 0) react_apply(&r, (u32)k, e->kind == OUT_REACT);
    }
    return r;
}

void react_set(Item *it, Str subject, u32 kind, bool on) {
    if (!subject.len || kind >= RE_COUNT) return;
    // Clicked again before it left: the two cancel out.
    for (usize i = g.outbox.len; i-- > 0;) {
        OutEntry *e = g.outbox.items[i];
        if (e->kind != (on ? OUT_UNREACT : OUT_REACT) || e->sending || e->failed ||
            !react_same_item(it, e->owner, e->repo, e->number) ||
            !str_eq(CS(e->node_id), subject) || strcmp(e->body, react_name(kind)) != 0)
            continue;
        outbox_discard(e);
        g.dirty = true;
        return;
    }
    send_simple(it, on ? OUT_REACT : OUT_UNREACT, react_name(kind), subject);
}

static const char *react_tip(u32 kind, u32 count, bool mine) {
    const char *what = react_words(kind);
    if (mine && count <= 1) return fmt("You reacted with %s", what);
    if (mine)
        return fmt("You and %u other%s reacted with %s", count - 1, count == 2 ? "" : "s", what);
    return fmt("%u %s reacted with %s", count, count == 1 ? "person" : "people", what);
}

f32 react_row(Item *it, Str subject, const Reactions *base, f32 x, f32 y, f32 w) {
    if (!it || !subject.len) return 0;
    Reactions r = react_effective(it, subject, base);
    u32 shown = 0;
    for (u32 k = 0; k < RE_COUNT; k++) shown += r.count[k] > 0;
    if (r.locked && !shown) return 0;
    f32 h = px(24), gap = px(6), top = y, bx = x;
    if (!r.locked) {
        RectF sr = {bx, y, h, h};
        bool hover = ui_hover(sr);
        draw_box(sr, hover ? T.hover : (Color){0}, h / 2, px(1), T.border);
        draw_icon(IC_SMILE, sr.x + px(4), sr.y + px(4), px(16), hover ? T.text : T.dim);
        ui_tip(sr, "Add a reaction");
        if (ui_click(sr)) {
            g.overlay = OV_REACT;
            g.menu_item = it;
            copy_str(g.react_subject, sizeof g.react_subject, subject);
            g.react_mine = r.mine;
            g.menu_x = sr.x;
            g.menu_y = sr.y + h + px(4);
            g.dirty = true;
        }
        bx += h + gap;
    }
    f32 lh = fm(F_SMALL).line_height;
    for (u32 k = 0; k < RE_COUNT; k++) {
        if (!r.count[k]) continue;
        bool mine = r.mine & (1u << k);
        Str text = CS(fmt("%s %u", react_emoji(k), r.count[k]));
        f32 pw = text_w(F_SMALL, text) + px(18);
        if (bx > x && bx + pw > x + w) {
            bx = x;
            y += h + px(4);
        }
        RectF pr = {bx, y, pw, h};
        bool hover = ui_hover(pr) && !r.locked;
        draw_box(pr,
                 mine    ? color_alpha(T.accent, hover ? 0.28f : 0.18f)
                 : hover ? T.hover
                         : (Color){0},
                 h / 2, px(1), mine ? T.accent : T.border);
        draw_text(F_SMALL, text, pr.x + px(9), pr.y + (h - lh) / 2, mine ? T.accent : T.dim);
        ui_tip(pr, react_tip(k, r.count[k], mine));
        if (!r.locked && ui_click(pr)) react_set(it, subject, k, !mine);
        bx += pw + gap;
    }
    return y + h - top;
}

// --- the discussion
// -----------------------------------------------------------------------------------------

static u64 g_expanded[64]; // resolved threads opened by the person
static u32 g_expanded_count;
static f32 g_review_scroll; // of the drafts in the review dialog

static bool expanded(u64 id) {
    for (u32 i = 0; i < g_expanded_count; i++)
        if (g_expanded[i] == id) return true;
    return false;
}

static void toggle_expanded(u64 id) {
    for (u32 i = 0; i < g_expanded_count; i++)
        if (g_expanded[i] == id) {
            g_expanded[i] = g_expanded[--g_expanded_count];
            return;
        }
    // When full, the thread opened longest ago closes again.
    if (g_expanded_count == ARRAY_LEN(g_expanded)) {
        memmove(g_expanded, g_expanded + 1, (ARRAY_LEN(g_expanded) - 1) * sizeof g_expanded[0]);
        g_expanded_count--;
    }
    g_expanded[g_expanded_count++] = id;
}

// A link beside the labels or the assignees; true when clicked.
static bool meta_link(f32 *x, f32 y, const char *text) {
    Str s = CS(text);
    RectF r = {*x, y, text_w(F_SMALL, s), fm(F_SMALL).line_height + px(2)};
    draw_text(F_SMALL, s, r.x, y + px(1), ui_hover(r) ? T.accent : T.faint);
    *x += r.w + px(12);
    return ui_click(r);
}

static void pick_open(Item *it, Overlay which, f32 x, f32 y) {
    g.overlay = which;
    g.menu_item = it;
    g.menu_x = x;
    g.menu_y = y;
    g.pick_scroll = 0;
    te_set(&g.pick_filter, S(""));
    ui_focus(ui_id("pick-filter", 0));
    g.dirty = true;
}

typedef struct Disc {
    Item *it;
    ItemData *d;
    Page *p;
    f32 x, w, y;
    u64 *reply_thread;
    TextEdit *reply;
    f32 new_y[128];
    u32 new_count;
    bool keys; // the item's own page, with the keys: where Merge and Update branch hear theirs
    bool left; // an action went to another section or page: nothing more is drawn
} Disc;

static void disc_new(Disc *dc, f32 y) {
    if (dc->new_count < ARRAY_LEN(dc->new_y)) dc->new_y[dc->new_count++] = y;
}

static void open_changes_at(Item *it, Page *p, Str path, u32 line) {
    if (p) {
        p->section = SEC_CHANGES;
        copy_str(p->goto_path, sizeof p->goto_path, path);
        p->goto_line = line;
        p->range_old[0] = p->range_new[0] = 0;
        if (p->dv) {
            dv_free(p->dv);
            p->dv = NULL;
        }
    } else {
        nav_item(it->owner, it->repo, it->number, it->kind, SEC_CHANGES, true);
        Page *np = page_cur();
        copy_str(np->goto_path, sizeof np->goto_path, path);
        np->goto_line = line;
    }
}

static void disc_thread(Disc *dc, const Thread *t) {
    Item *it = dc->it;
    if (t->resolved && !expanded(t->id)) {
        // Resolved: one line, opened on demand.
        RectF r = {dc->x, dc->y, dc->w, px(32)};
        if (clip_visible(r.y, r.h)) {
            draw_box(r, ui_hover(r) ? T.hover : (Color){0}, px(8), px(1), T.border);
            draw_icon(IC_CHECK, r.x + px(10), r.y + px(8), px(15), T.purple);
            const char *text = fmt("Resolved thread on %.*s \xc2\xb7 %u comment%s",
                                   STR_ARG(t->path), t->count, t->count == 1 ? "" : "s");
            draw_text(F_UI, text_fit(F_UI, CS(text), r.w - px(50)), r.x + px(32), r.y + px(7),
                      T.dim);
        }
        if (ui_click(r)) toggle_expanded(t->id);
        dc->y += r.h + px(8);
        return;
    }
    // Replies still in the outbox show at once.
    u32 extra = 0;
    for (usize i = 0; i < g.outbox.len; i++) {
        const OutEntry *e = g.outbox.items[i];
        if (e->kind == OUT_REPLY && e->target == t->id && e->number == it->number) extra++;
    }
    TComment *comments = arena_alloc_n(g.frame, TComment, t->count + extra + 1);
    u32 n = 0;
    bool any_new = false;
    for (u32 i = 0; i < t->count; i++) {
        comments[n++] = (TComment){.author = t->comments[i].author,
                                   .body = t->comments[i].body,
                                   .time = t->comments[i].time,
                                   .is_new = t->comments[i].is_new,
                                   .sending = false,
                                   .github = true,
                                   .subject = t->comments[i].subject,
                                   .react = &t->comments[i].react,
                                   .id = t->comments[i].id};
        if (t->comments[i].is_new) any_new = true;
    }
    for (usize i = 0; i < g.outbox.len; i++) {
        const OutEntry *e = g.outbox.items[i];
        if (e->kind == OUT_REPLY && e->target == t->id && e->number == it->number)
            comments[n++] = (TComment){.author = CS(e->login[0] ? e->login : g.login),
                                       .body = CS(e->body),
                                       .time = e->created,
                                       .is_new = false,
                                       .sending = true,
                                       .github = true};
    }
    if (any_new) disc_new(dc, dc->y);
    ThreadView tv = {.id = t->id,
                     .path = t->path,
                     .line = t->line ? t->line : t->orig_line,
                     .resolved = t->resolved,
                     .detached = t->outdated,
                     .show_path = true,
                     .show_snippet = true,
                     .can_resolve = true,
                     .hunk = t->hunk,
                     .comments = comments,
                     .count = n,
                     .item = it};
    int action;
    f32 h = thread_draw(&tv, dc->x, dc->y, dc->w, &action);
    if (t->resolved && ui_click((RectF){dc->x, dc->y, dc->w, px(24)})) toggle_expanded(t->id);
    dc->y += h;
    if (action == TA_REPLY) {
        *dc->reply_thread = t->id;
        te_set(dc->reply, S(""));
        ui_focus(ui_id("thread-reply", t->id));
    } else if (action == TA_RESOLVE) {
        item_send_resolve(it, t);
    } else if (action == TA_OPEN) {
        open_changes_at(it, dc->p, t->path, t->line ? t->line : t->orig_line);
        dc->left = true;
        return;
    }
    if (*dc->reply_thread == t->id) {
        f32 ah;
        u64 id = ui_id("thread-reply", t->id);
        if (ui_key_any_focus(KEY_ESCAPE, 0)) {
            *dc->reply_thread = 0;
            ui_focus(0);
            return;
        }
        bool send = te_area(dc->reply, id, dc->x + px(16), dc->y, dc->w - px(16), 2,
                            "Reply\xe2\x80\xa6", &ah, false);
        dc->y += ah + px(6);
        f32 bx = dc->x + px(16);
        if (ui_button(&bx, dc->y, "Reply", KEY_ENTER, MOD_CMD, BTN_PRIMARY) || send) {
            if (send_reply(it, t->id, te_str(dc->reply))) {
                *dc->reply_thread = 0;
                te_set(dc->reply, S(""));
                ui_focus(0);
            }
        }
        if (ui_button(&bx, dc->y, "Cancel", 0, 0, BTN_GHOST)) *dc->reply_thread = 0;
        dc->y += ui_button_h() + px(12);
    }
}

// e: the description, a comment or a review the card is of, which can be reacted to and, when
// it is the person's, edited; NULL for what still waits in the outbox.
static void disc_card(Disc *dc, Str author, const char *verb, Color verb_color, i64 time, Str body,
                      bool is_new, const char *tag, const Entry *e) {
    Item *it = dc->it;
    u8 what = ED_NONE, kind = CM_ISSUE;
    u64 id = 0;
    bool can_delete = false;
    if (e && e->kind == EN_BODY) {
        body = item_body_shown(it);
        if (!tag) tag = saving_tag(last_shown(it, OUT_EDIT_BODY));
        if (is_me(author) || dc->d->can_push) what = ED_BODY;
    } else if (e && (e->kind == EN_COMMENT || e->kind == EN_REVIEW) && e->id) {
        kind = e->kind == EN_COMMENT ? CM_ISSUE : CM_REVIEW;
        id = e->id;
        const char *shown_tag;
        if (!comment_shown(it, kind, id, &body, &shown_tag)) return;
        if (shown_tag) tag = shown_tag;
        if (is_me(author)) {
            what = ED_COMMENT;
            can_delete = kind == CM_ISSUE; // a review cannot be deleted
        }
    }
    bool editing = what != ED_NONE && edit_is(it, what, kind, id);
    bool deleting = can_delete && edit_is(it, ED_DELETE, kind, id);
    f32 top = dc->y;
    f32 pad = px(14);
    if (is_new) disc_new(dc, top);
    f32 tx = dc->x + pad, ty = top + px(10);
    if (is_new) {
        draw_box((RectF){tx, ty + px(6), px(6), px(6)}, T.blue, px(3), 0, T.blue);
        tx += px(12);
    }
    tx += avatar_draw(author, tx, ty, fm(F_UI).line_height) + px(6);
    tx = draw_text_bold(F_UI, author, tx, ty, T.text);
    tx = draw_text(F_UI, CS(verb), tx + px(6), ty, verb_color);
    tx = draw_text(F_SMALL, CS(time_ago(time)), tx + px(8), ty + px(2), T.faint);
    if (tag) draw_text(F_SMALL, CS(tag), tx + px(10), ty + px(2), T.yellow);
    if (what != ED_NONE && !editing && !deleting) {
        int hit = head_links(dc->x + dc->w - pad, ty + px(2), can_delete);
        if (hit == 1) edit_begin(it, what, kind, id, body);
        if (hit == 2) edit_begin(it, ED_DELETE, kind, id, S(""));
    }
    f32 cy = ty + fm(F_UI).line_height + px(8);
    if (editing) {
        bool save, cancel;
        cy += edit_area(dc->x + pad, cy, dc->w - 2 * pad, 4, &save, &cancel) + px(6);
        if (save && what == ED_BODY) {
            Str text = str_trim(te_str(&g.edit.text));
            if (str_eq(text, str_trim(body)) ||
                send_simple(it, OUT_EDIT_BODY, str_cstr(g.frame, text), S("")))
                edit_end();
        } else if (cancel || (save && edit_send_comment(it, body))) {
            edit_end();
        }
    } else {
        if (!body.len && e && e->kind == EN_BODY) body = S("_No description._");
        if (body.len)
            cy += md_draw(body, dc->x + pad, cy, dc->w - 2 * pad) + px(6);
        else
            cy -= px(2);
        if (deleting) cy += delete_confirm(it, kind, id, dc->x + pad, cy) + px(4);
    }
    if (e) {
        f32 rh = react_row(it, e->subject, &e->react, dc->x + pad, cy, dc->w - 2 * pad);
        if (rh > 0) cy += rh + px(8);
    }
    cy += px(6);
    draw_box((RectF){dc->x, top, dc->w, cy - top}, (Color){0}, px(8), px(1),
             is_new ? color_alpha(T.blue, 0.6f) : T.border);
    dc->y = cy + px(10);
}

static void disc_line(Disc *dc, Icon icon, Color ic, Str author, Str text, i64 time, bool is_new,
                      bool mono_prefix, Str prefix, bool *clicked) {
    f32 h = px(26);
    RectF r = {dc->x, dc->y, dc->w, h};
    if (clip_visible(r.y, h)) {
        f32 tx = dc->x + px(14);
        if (is_new)
            draw_box((RectF){dc->x + px(2), r.y + px(10), px(6), px(6)}, T.blue, px(3), 0, T.blue);
        draw_icon(icon, tx, r.y + px(5), px(15), ic);
        tx += px(24);
        if (mono_prefix) tx = draw_text(F_MONO, prefix, tx, r.y + px(3), T.accent) + px(8);
        if (author.len) tx = draw_text_bold(F_UI, author, tx, r.y + px(4), T.dim) + px(5);
        f32 ww = text_w(F_SMALL, CS(time_ago(time))) + px(12);
        Str fit = text_fit(F_UI, text, dc->x + dc->w - tx - ww);
        tx = draw_text(F_UI, fit, tx, r.y + px(4), T.dim);
        draw_text(F_SMALL, CS(time_ago(time)), tx + px(8), r.y + px(6), T.faint);
    }
    if (clicked) {
        *clicked = ui_click(r);
        if (ui_hover(r) && g.painting)
            draw_rect((RectF){r.x + px(38), r.y + h - px(4), px(52), MAX(1, px(1))}, T.accent);
    }
    dc->y += h;
}

static const char *check_summary(const Check *checks, u32 count, u32 *failed, u32 *pending) {
    u32 passed = 0, skipped = 0;
    *failed = *pending = 0;
    for (u32 i = 0; i < count; i++) {
        if (checks[i].state == CK_PASSED) passed++;
        if (checks[i].state == CK_FAILED) (*failed)++;
        if (checks[i].state == CK_PENDING) (*pending)++;
        if (checks[i].state == CK_SKIPPED) skipped++;
    }
    if (!count) return "No checks";
    const char *s = "";
    if (passed) s = fmt("%u passed", passed);
    if (*failed) s = fmt("%s%s%u failed", s, *s ? ", " : "", *failed);
    if (*pending) s = fmt("%s%s%u pending", s, *s ? ", " : "", *pending);
    if (skipped) s = fmt("%s%s%u skipped", s, *s ? ", " : "", skipped);
    return s;
}

static const char *method_label(u8 m) {
    return m == 0 ? "Squash and merge" : m == 1 ? "Create a merge commit" : "Rebase and merge";
}

static const char *method_name(u8 m) {
    return m == 0 ? "squash" : m == 1 ? "merge" : "rebase";
}

// A method by the name GitHub gives it ("squash"); squash for another.
static u8 method_of(Str name) {
    return str_eq(name, S("merge")) ? 1 : str_eq(name, S("rebase")) ? 2 : 0;
}

static bool method_allowed(const ItemData *d, u8 m) {
    return m == 0 ? d->allow_squash : m == 1 ? d->allow_merge : d->allow_rebase;
}

static void status_row(f32 x, f32 *y, f32 w, Icon icon, Color c, const char *title,
                       const char *detail) {
    draw_icon(icon, x, *y + px(2), px(16), c);
    draw_text(F_UI, CS(title), x + px(26), *y, T.text);
    if (detail && *detail) {
        f32 tw = text_w(F_UI, CS(title));
        draw_text(F_SMALL, text_fit(F_SMALL, CS(detail), w - tw - px(50)), x + px(36) + tw,
                  *y + px(2), T.dim);
    }
    *y += px(26);
}

static void merge_card(Disc *dc) {
    Item *it = dc->it;
    ItemData *d = dc->d;
    f32 top = dc->y, pad = px(14);
    f32 x = dc->x + pad, w = dc->w - 2 * pad;
    f32 y = top + pad;
    if (d->state == ST_MERGED) {
        status_row(x, &y, w, IC_MERGED, T.purple, "Merged", "");
    } else if (d->state == ST_CLOSED) {
        status_row(x, &y, w, IC_PULL_CLOSED, T.red, "Closed without merging", "");
    } else {
        u32 failed, pending, check_count;
        const Check *cks = item_checks(it, &check_count);
        const char *checks = check_summary(cks, check_count, &failed, &pending);
        RectF checks_row = {x, y - px(2), w, px(22)};
        if (check_count && ui_click(checks_row)) {
            checks_open(it, dc->p, 0);
            dc->left = true;
            return;
        }
        status_row(x, &y, w,
                   failed    ? IC_X
                   : pending ? IC_CLOCK
                             : IC_CHECK,
                   failed    ? T.red
                   : pending ? T.yellow
                             : T.green,
                   "Checks", checks);
        for (u32 i = 0; i < check_count; i++) {
            const Check *c = &cks[i];
            if (c->state != CK_FAILED) continue;
            RectF r = {x + px(26), y - px(2), w - px(26), px(22)};
            draw_icon(IC_X, r.x, r.y + px(4), px(13), T.red);
            draw_text(F_SMALL, text_fit(F_SMALL, c->name, r.w - px(30)), r.x + px(20), r.y + px(3),
                      ui_hover(r) ? T.accent : T.dim);
            if (ui_click(r)) {
                checks_open(it, dc->p, c->id);
                dc->left = true;
                return;
            }
            y += px(22);
        }
        u32 approved = 0, changes = 0, waiting = 0;
        for (u32 i = 0; i < d->reviewer_count; i++) {
            if (d->reviewers[i].state == RV_APPROVED) approved++;
            if (d->reviewers[i].state == RV_CHANGES) changes++;
            if (d->reviewers[i].state == RV_PENDING) waiting++;
        }
        const char *rs = !d->reviewer_count ? "No reviews yet" : "";
        if (approved) rs = fmt("%u approved", approved);
        if (changes) rs = fmt("%s%s%u requested changes", rs, *rs ? ", " : "", changes);
        if (waiting) rs = fmt("%s%s%u waiting", rs, *rs ? ", " : "", waiting);
        status_row(x, &y, w,
                   changes    ? IC_X
                   : approved ? IC_CHECK
                              : IC_EYE,
                   changes    ? T.red
                   : approved ? T.green
                              : T.dim,
                   "Reviews", rs);
        f32 rx = x + px(26);
        for (u32 i = 0; i < d->reviewer_count; i++) {
            const Reviewer *rv = &d->reviewers[i];
            Icon ic = rv->state == RV_APPROVED  ? IC_CHECK
                      : rv->state == RV_CHANGES ? IC_X
                      : rv->state == RV_PENDING ? IC_CLOCK
                                                : IC_COMMENT;
            Color c = rv->state == RV_APPROVED  ? T.green
                      : rv->state == RV_CHANGES ? T.red
                      : rv->state == RV_PENDING ? T.yellow
                                                : T.dim;
            f32 need = text_w(F_SMALL, rv->login) + px(34);
            if (rx + need > x + w) {
                rx = x + px(26);
                y += px(20);
            }
            draw_icon(ic, rx, y + px(1), px(13), c);
            draw_text(F_SMALL, rv->login, rx + px(17), y, T.dim);
            rx += need;
        }
        if (d->reviewer_count) y += px(24);
        u32 unresolved = 0;
        for (u32 i = 0; i < d->thread_count; i++)
            if (!d->threads[i].resolved) unresolved++;
        status_row(x, &y, w, unresolved ? IC_COMMENT : IC_CHECK, unresolved ? T.yellow : T.green,
                   "Comments",
                   unresolved
                       ? fmt("%u unresolved thread%s", unresolved, unresolved == 1 ? "" : "s")
                       : "Nothing unresolved");
        Str ms = d->mergeable_state;
        bool draft = d->state == ST_DRAFT;
        bool ready =
            str_eq(ms, S("clean")) || str_eq(ms, S("unstable")) || str_eq(ms, S("has_hooks"));
        const char *title = draft                       ? "This pull request is still a draft"
                            : str_eq(ms, S("clean"))    ? "Ready to merge"
                            : str_eq(ms, S("unstable")) ? "Can be merged, with checks failing"
                            : str_eq(ms, S("dirty"))    ? "This branch has conflicts with the base"
                            : str_eq(ms, S("behind"))   ? "This branch is out of date with the base"
                            : str_eq(ms, S("blocked"))  ? "Merging is blocked"
                                                        : "Checking whether this can be merged";
        const char *detail = str_eq(ms, S("blocked")) ? "a review, a check or a rule is missing"
                             : str_eq(ms, S("dirty")) ? "resolve them on the branch"
                                                      : "";
        status_row(x, &y, w,
                   draft   ? IC_DRAFT
                   : ready ? IC_CHECK
                           : IC_WARN,
                   draft   ? T.dim
                   : ready ? T.green
                           : T.yellow,
                   title, detail);
        Str auto_merge = item_auto_merge_shown(it);
        if (auto_merge.len && !draft) {
            const char *how = method_label(method_of(auto_merge));
            status_row(x, &y, w, IC_CLOCK, T.green, "Auto-merge is on",
                       fmt("%c%s once the requirements are met", tolower((u8)how[0]), how + 1));
        }
        y += px(6);
        f32 bx = x;
        if (draft) {
            if ((is_me(d->author) || d->can_push) && !out_pending(it, OUT_READY) &&
                ui_button(&bx, y, "Ready for review", 0, 0, BTN_PLAIN))
                send_simple(it, OUT_READY, "", d->node_id);
        } else if (out_pending(it, OUT_MERGE)) {
            draw_text(F_UI, S("Merging\xe2\x80\xa6 (in the outbox)"), bx, y + px(5), T.yellow);
        } else if (d->can_push) {
            if (str_eq(ms, S("behind")) && out_pending(it, OUT_UPDATE_BRANCH)) {
                bx =
                    draw_text(F_UI, S("Updating the branch\xe2\x80\xa6"), bx, y + px(5), T.yellow) +
                    px(12);
            } else if (str_eq(ms, S("behind")) &&
                       ui_button(&bx, y, "Update branch", dc->keys ? 'u' : 0,
                                 dc->keys ? MOD_SHIFT : 0, BTN_PLAIN)) {
                OutEntry *e = outbox_add(OUT_UPDATE_BRANCH, it);
                free(e->commit);
                e->commit = strdup(str_cstr(g.frame, d->head_sha));
                if (outbox_push(e)) ui_toast("Updating the branch in the background");
            }
            // An answer may allow no method at all: then there is nothing to press.
            bool any_method = d->allow_squash || d->allow_merge || d->allow_rebase;
            for (u32 i = 0; i < 3 && !method_allowed(d, g.merge_method); i++)
                g.merge_method = (g.merge_method + 1) % 3;
            if (!any_method) {
                bx = draw_text(F_UI, S("This repository allows no merge method."), bx, y + px(5),
                               T.dim) +
                     px(12);
            } else {
                if (ui_button(&bx, y, method_label(g.merge_method), dc->keys ? 'm' : 0,
                              dc->keys ? MOD_SHIFT : 0, ready ? BTN_GREEN : BTN_PLAIN)) {
                    if (send_simple(it, OUT_MERGE, method_name(g.merge_method), S("")))
                        ui_toast("Merging in the background");
                }
                bx -= px(4);
                f32 mx = bx;
                if (ui_button(&bx, y, "\xe2\x96\xbe", 0, 0, BTN_PLAIN)) {
                    g.overlay = OV_MERGE_MENU;
                    g.menu_item = it;
                    g.menu_x = mx;
                    g.menu_y = y + ui_button_h() + px(4);
                }
            }
            // GitHub merges a pull request that can already be merged at once, not by itself.
            if (any_method && d->allow_auto_merge && !str_eq(ms, S("clean"))) {
                bool on = auto_merge.len > 0;
                if (ui_button(&bx, y, on ? "Disable auto-merge" : "Enable auto-merge", 0, 0,
                              BTN_PLAIN)) {
                    if (out_cancel(it, on ? OUT_AUTO_MERGE : OUT_NO_AUTO_MERGE, NULL) ||
                        send_simple(it, on ? OUT_NO_AUTO_MERGE : OUT_AUTO_MERGE,
                                    on ? "" : method_name(g.merge_method), d->node_id))
                        ui_toast(on ? "Turning auto-merge off" : "Turning auto-merge on");
                }
            }
            if (!ready && any_method)
                draw_text(F_SMALL, S("GitHub may refuse the merge"), bx + px(4), y + px(6),
                          T.faint);
        } else {
            draw_text(F_SMALL, S("You cannot merge into this repository."), bx, y + px(5), T.faint);
        }
        y += ui_button_h() + px(4);
    }
    y += pad - px(4);
    draw_box((RectF){dc->x, top, dc->w, y - top}, (Color){0}, px(8), px(1), T.border);
    dc->y = y + px(12);
}

void discussion_view(Item *it, RectF r, f32 *scroll, f32 *content_h, TextEdit *comment, Page *p,
                     bool keys) {
    ItemData *d = it->d;
    if (!d) {
        const char *msg = it->error[0]                  ? fmt("Could not fetch this: %s", it->error)
                          : it->loading || !g.connected ? "Fetching\xe2\x80\xa6"
                                                        : "Not fetched yet";
        draw_text(F_UI, CS(msg), r.x + px(24), r.y + px(24), it->error[0] ? T.red : T.dim);
        if (it->error[0]) {
            f32 bx = r.x + px(24);
            if (ui_button(&bx, r.y + px(52), "Try again", 0, 0, BTN_PLAIN)) {
                it->error[0] = 0;
                sync_item(it);
            }
        }
        return;
    }
    clip_push(r);
    Disc dc = {.it = it, .d = d, .p = p, .keys = keys && p};
    dc.w = MIN(r.w - px(40), px(880));
    dc.x = r.x + px(20);
    dc.y = r.y + px(16) - *scroll;
    dc.reply_thread = p ? &p->reply_thread : &g.preview_thread;
    dc.reply = p ? &p->reply : &g.preview_thread_reply;
    f32 top = dc.y;

    // Labels and assignees, with what changes them for those who may.
    {
        u32 nl, na;
        Str *labels = item_labels_shown(it, &nl);
        Str *people = item_assignees_shown(it, &na);
        f32 lh = fm(F_SMALL).line_height + px(2);
        if (nl || d->can_triage) {
            f32 lx = dc.x;
            for (u32 i = 0; i < nl; i++) {
                f32 need = text_w(F_SMALL, labels[i]) + px(18);
                if (lx > dc.x && lx + need > dc.x + dc.w) {
                    lx = dc.x;
                    dc.y += lh + px(6);
                }
                lx = label(lx, dc.y, str_cstr(g.frame, labels[i]), T.accent);
            }
            if (d->can_triage && meta_link(&lx, dc.y, nl ? "Edit labels" : "Add labels"))
                pick_open(it, OV_LABELS, dc.x, dc.y + lh + px(4));
            dc.y += lh + px(10);
        }
        if (na || d->can_triage) {
            f32 ax = draw_text(F_SMALL, S("Assignees"), dc.x, dc.y + px(1), T.faint) + px(10);
            if (!na) ax = draw_text(F_SMALL, S("No one"), ax, dc.y + px(1), T.dim) + px(12);
            for (u32 i = 0; i < na; i++) {
                f32 need = text_w(F_SMALL, people[i]) + lh + px(18);
                if (ax > dc.x + px(80) && ax + need > dc.x + dc.w) {
                    ax = dc.x + px(80);
                    dc.y += lh + px(6);
                }
                ax += avatar_draw(people[i], ax, dc.y, lh) + px(4);
                ax = draw_text_bold(F_SMALL, people[i], ax, dc.y + px(1), T.dim) + px(12);
            }
            if (d->can_triage && meta_link(&ax, dc.y, "Edit"))
                pick_open(it, OV_ASSIGNEES, dc.x, dc.y + lh + px(4));
            dc.y += lh + px(12);
        }
    }
    bool *shown = arena_alloc_n(g.frame, bool, d->thread_count + 1);
    for (u32 i = 0; i < d->entry_count; i++) {
        const Entry *e = &d->entries[i];
        switch (e->kind) {
        case EN_BODY:
            disc_card(&dc, e->author,
                      it->kind == IT_PULL ? "opened this pull request" : "opened this issue", T.dim,
                      e->time, e->body, false, NULL, e);
            break;
        case EN_COMMENT:
            disc_card(&dc, e->author, "commented", T.dim, e->time, e->body, e->is_new, NULL, e);
            break;
        case EN_REVIEW: {
            const char *verb = e->review_state == RV_APPROVED    ? "approved"
                               : e->review_state == RV_CHANGES   ? "requested changes"
                               : e->review_state == RV_DISMISSED ? "reviewed (dismissed)"
                                                                 : "reviewed";
            Color vc = e->review_state == RV_APPROVED  ? T.green
                       : e->review_state == RV_CHANGES ? T.red
                                                       : T.dim;
            u32 threads = 0;
            for (u32 k = 0; k < d->thread_count; k++)
                if (d->threads[k].review_id == e->id) threads++;
            // A review that is only a reply to a thread says nothing of its own.
            if (!e->body.len && !threads && e->review_state == RV_COMMENTED) break;
            if (e->body.len)
                disc_card(&dc, e->author, verb, vc, e->time, e->body, e->is_new, NULL, e);
            else
                disc_line(&dc,
                          e->review_state == RV_APPROVED  ? IC_CHECK
                          : e->review_state == RV_CHANGES ? IC_X
                                                          : IC_EYE,
                          vc, e->author, CS(verb), e->time, e->is_new, false, S(""), NULL);
            for (u32 k = 0; k < d->thread_count; k++)
                if (d->threads[k].review_id == e->id) {
                    shown[k] = true;
                    disc_thread(&dc, &d->threads[k]);
                    if (dc.left) {
                        clip_pop();
                        return;
                    }
                }
            break;
        }
        case EN_EVENT:
            disc_line(&dc, IC_DOT, T.faint, e->author, e->text, e->time, e->is_new, false, S(""),
                      NULL);
            break;
        case EN_COMMIT: {
            bool clicked = false;
            disc_line(&dc, IC_COMMIT, T.dim, S(""), e->text, e->time, e->is_new && it->done_at,
                      true, str_sub(e->sha, 0, MIN(e->sha.len, 7)), &clicked);
            if (clicked) {
                Page *np = page_new(PG_ITEM);
                memcpy(np->owner, it->owner, sizeof np->owner);
                memcpy(np->repo, it->repo, sizeof np->repo);
                np->number = it->number;
                np->section = SEC_CHANGES;
                snprintf(np->range_old, sizeof np->range_old, "%.*s^", STR_ARG(e->sha));
                copy_str(np->range_new, sizeof np->range_new, e->sha);
                snprintf(np->range_title, sizeof np->range_title, "Commit %.7s: %.*s",
                         str_cstr(g.frame, e->sha), (int)MIN(e->text.len, 120), e->text.ptr);
                nav_to(np, !p || nav_new_tab_click());
                clip_pop();
                return;
            }
            break;
        }
        }
    }
    for (u32 k = 0; k < d->thread_count; k++)
        if (!shown[k]) {
            disc_thread(&dc, &d->threads[k]);
            if (dc.left) {
                clip_pop();
                return;
            }
        }
    // What the person wrote and is still on its way.
    for (usize i = 0; i < g.outbox.len; i++) {
        const OutEntry *e = g.outbox.items[i];
        if (e->number != it->number || strcasecmp(e->owner, it->owner) != 0 ||
            strcasecmp(e->repo, it->repo) != 0)
            continue;
        const char *tag = e->failed ? "Failed: see the outbox" : "Sending\xe2\x80\xa6";
        Str author = CS(e->login[0] ? e->login : g.login);
        if (e->kind == OUT_COMMENT)
            disc_card(&dc, author, "commented", T.dim, e->created, CS(e->body), false, tag, NULL);
        if (e->kind == OUT_REVIEW)
            disc_card(&dc, author,
                      e->event == HOST_REVIEW_APPROVE           ? "approved"
                      : e->event == HOST_REVIEW_REQUEST_CHANGES ? "requested changes"
                                                                : "reviewed",
                      T.dim, e->created,
                      CS(fmt("%s%s%u inline comment%s", e->body, e->body[0] ? "\n\n" : "",
                             e->draft_count, e->draft_count == 1 ? "" : "s")),
                      false, tag, NULL);
    }
    dc.y += px(6);
    if (it->kind == IT_PULL) {
        merge_card(&dc);
        if (dc.left) {
            clip_pop();
            return;
        }
    }

    // The reply box.
    u64 id = ui_id("comment", (u64)(usize)it);
    if (keys && ui_key('r', 0)) {
        ui_focus(id);
        *scroll = 1e9f;
    }
    f32 ah;
    bool send = te_area(comment, id, dc.x, dc.y, dc.w, 3,
                        "Leave a comment. Markdown; Cmd P previews, Cmd Enter sends.", &ah, false);
    dc.y += ah + px(8);
    f32 bx = dc.x;
    bool has_text = str_trim(te_str(comment)).len > 0;
    if (ui_button(&bx, dc.y, "Comment", g.focus == id ? KEY_ENTER : 0, MOD_CMD, BTN_PRIMARY) ||
        send) {
        if (has_text && send_comment(it, te_str(comment))) {
            te_set(comment, S(""));
            comment->preview = false;
            ui_focus(0);
        }
    }
    bool closed = d->state == ST_CLOSED || d->state == ST_MERGED;
    const char *what = it->kind == IT_PULL ? "pull request" : "issue";
    if (d->state != ST_MERGED && (d->can_push || is_me(d->author))) {
        const char *lbl = closed ? fmt("Reopen %s", what)
                                 : fmt(has_text ? "Comment and close %s" : "Close %s", what);
        if (out_pending(it, closed ? OUT_REOPEN : OUT_CLOSE)) {
            draw_text(F_SMALL, closed ? S("Reopening\xe2\x80\xa6") : S("Closing\xe2\x80\xa6"),
                      bx + px(4), dc.y + px(6), T.yellow);
        } else if (ui_button(&bx, dc.y, lbl, 0, 0, BTN_PLAIN)) {
            // A comment that was not taken stays, and the item is not closed without it.
            if (!has_text || send_comment(it, te_str(comment))) {
                if (has_text) te_set(comment, S(""));
                send_simple(it, closed ? OUT_REOPEN : OUT_CLOSE, "", S(""));
            }
        }
    }
    if (comment->preview)
        draw_text(F_SMALL, S("Preview \xc2\xb7 Cmd P to edit"), bx + px(8), dc.y + px(6), T.faint);
    dc.y += ui_button_h() + px(40);

    *content_h = dc.y - top + px(16);
    if (keys) {
        if (ui_key('j', 0) || ui_key(KEY_DOWN, 0)) *scroll += px(70);
        if (ui_key('k', 0) || ui_key(KEY_UP, 0)) *scroll -= px(70);
        if (ui_key('d', MOD_CTRL)) *scroll += r.h / 2;
        if (ui_key('u', MOD_CTRL)) *scroll -= r.h / 2;
        if (ui_key('k', MOD_CTRL)) *scroll = 0;
        if (ui_key('j', MOD_CTRL)) *scroll = 1e9f;
        // N and P: between what is new.
        bool next = ui_key('n', 0), prev = !next && ui_key('p', 0);
        if (next || prev) {
            f32 here = r.y + px(16), found = 0;
            bool any = false;
            for (u32 i = 0; i < dc.new_count; i++) {
                f32 yy = dc.new_y[i];
                if (next && yy > here + px(4) && (!any || yy < found)) found = yy, any = true;
                if (prev && yy < here - px(4) && (!any || yy > found)) found = yy, any = true;
            }
            if (any)
                *scroll += found - here;
            else
                ui_toast(dc.new_count ? "No more new activity that way" : "Nothing new here");
        }
    }
    ui_scroll(r, *content_h, scroll);
    ui_scrollbar(r, *content_h, *scroll);
    clip_pop();
}

// --- the page
// -------------------------------------------------------------------------------------------------

static f32 crumb(f32 x, f32 y, const char *text, bool last, bool *clicked) {
    Str s = CS(text);
    RectF r = {x - px(4), y - px(2), text_w(F_UI, s) + px(8), fm(F_UI).line_height + px(4)};
    bool hover = ui_hover(r);
    if (hover) draw_box(r, T.hover, px(4), 0, T.hover);
    draw_text(F_UI, s, x, y, last ? T.text : T.dim);
    *clicked = ui_click(r);
    x += text_w(F_UI, s) + px(6);
    if (!last) {
        draw_icon(IC_CHEV_RIGHT, x, y + px(3), px(12), T.faint);
        x += px(18);
    }
    return x;
}

f32 page_crumbs(RectF r, const char *root, const char *section, const char *leaf, int *clicked) {
    f32 x = r.x + px(20), y = r.y + px(12);
    bool c = false;
    *clicked = -1;
    draw_icon(IC_REPO, x, y + px(1), px(15), T.dim);
    x += px(22);
    x = crumb(x, y, root, false, &c);
    if (c) *clicked = 0;
    x = crumb(x, y, section, leaf == NULL, &c);
    if (c) *clicked = 1;
    x = ui_hint(x, y, 'g', 0) + px(4);
    if (leaf) {
        if (!g.hints) x -= px(4);
        draw_icon(IC_CHEV_RIGHT, x - px(18), y + px(3), px(12), T.faint);
        x = crumb(x, y, leaf, true, &c);
    }
    return y + fm(F_UI).line_height + px(10);
}

static void commits_section(Page *p, Item *it, RectF r) {
    ItemData *d = it->d;
    clip_push(r);
    f32 row = px(40);
    u32 n = d->commit_count;
    if (p->cursor >= n) p->cursor = n ? n - 1 : 0;
    bool moved = false;
    if (ui_key('j', 0) || ui_key(KEY_DOWN, 0))
        p->cursor = MIN(p->cursor + 1, n ? n - 1 : 0), moved = true;
    if (ui_key('k', 0) || ui_key(KEY_UP, 0))
        p->cursor = p->cursor ? p->cursor - 1 : 0, moved = true;
    if (ui_key('d', MOD_CTRL)) p->scroll += r.h / 2;
    if (ui_key('u', MOD_CTRL)) p->scroll -= r.h / 2;
    int open = -1;
    bool new_tab = false;
    if (n && (ui_key(KEY_ENTER, 0) || ui_key(KEY_ENTER, MOD_CMD))) {
        open = (int)p->cursor;
        new_tab = g.ev.mods & MOD_CMD;
    }
    f32 x = r.x + px(20), w = MIN(r.w - px(40), px(880));
    if (moved) {
        f32 cy = (f32)p->cursor * row;
        if (cy < p->scroll) p->scroll = cy;
        if (cy + row > p->scroll + r.h - px(16)) p->scroll = cy + row - r.h + px(16);
    }
    ui_scroll(r, row * (f32)n + px(40), &p->scroll);
    f32 y = r.y + px(12) - p->scroll;
    if (!n) draw_text(F_UI, S("No commits."), x, y, T.dim);
    for (u32 i = 0; i < n; i++) {
        const CommitInfo *c = &d->commits[i];
        RectF rr = {x, y, w, row - px(4)};
        if (clip_visible(y, row)) {
            if (i == p->cursor)
                draw_box(rr, T.sel, px(8), px(1), T.accent);
            else if (ui_hover(rr))
                draw_box(rr, T.hover, px(8), 0, T.hover);
            bool fresh = it->done_at && c->time > it->done_at;
            if (fresh)
                draw_box((RectF){rr.x + px(4), rr.y + px(15), px(6), px(6)}, T.blue, px(3), 0,
                         T.blue);
            draw_icon(IC_COMMIT, rr.x + px(14), rr.y + px(10), px(16), T.dim);
            draw_text(F_MONO, str_sub(c->sha, 0, MIN(c->sha.len, 7)), rr.x + px(40), rr.y + px(9),
                      T.accent);
            const char *meta = fmt("%.*s \xc2\xb7 %s", STR_ARG(c->author), time_ago(c->time));
            f32 mw = text_w(F_SMALL, CS(meta));
            draw_text(F_UI, text_fit(F_UI, c->subject, rr.w - mw - px(140)), rr.x + px(110),
                      rr.y + px(9), T.text);
            draw_text(F_SMALL, CS(meta), rr.x + rr.w - mw - px(12), rr.y + px(11), T.dim);
        }
        if (ui_click(rr)) {
            open = (int)i;
            new_tab = nav_new_tab_click();
        }
        y += row;
    }
    ui_scrollbar(r, row * (f32)n + px(40), p->scroll);
    clip_pop();
    if (open >= 0) {
        const CommitInfo *c = &d->commits[open];
        Page *np = page_new(PG_ITEM);
        memcpy(np->owner, it->owner, sizeof np->owner);
        memcpy(np->repo, it->repo, sizeof np->repo);
        np->number = it->number;
        np->section = SEC_CHANGES;
        snprintf(np->range_old, sizeof np->range_old, "%.*s^", STR_ARG(c->sha));
        copy_str(np->range_new, sizeof np->range_new, c->sha);
        snprintf(np->range_title, sizeof np->range_title, "Commit %.7s: %.*s",
                 str_cstr(g.frame, c->sha), (int)MIN(c->subject.len, 120), c->subject.ptr);
        nav_to(np, new_tab);
    }
}

static void changes_section(Page *p, Item *it, RectF r) {
    ItemData *d = it->d;
    f32 x = r.x + px(24), y = r.y + px(24);
    if (!repo_is_cloned(it->owner, it->repo)) {
        const char *err = sync_clone_error(it->owner, it->repo);
        bool small = d->repo_size_kb <= 100 * 1024;
        if (sync_cloning(it->owner, it->repo)) {
            draw_text(F_UI, CS(fmt("Fetching %s/%s\xe2\x80\xa6", it->owner, it->repo)), x, y,
                      T.dim);
        } else if (err[0]) {
            text_wrap(F_UI, CS(fmt("The repository could not be fetched: %s", err)), x, y,
                      r.w - px(48), T.red);
            f32 bx = x;
            if (ui_button(&bx, y + px(50), "Try again", 0, 0, BTN_PLAIN))
                sync_fetch_pull(it->owner, it->repo, it->number, str_cstr(g.frame, d->base_ref));
        } else if (!small && !sync_large_ok(it->owner, it->repo)) {
            draw_text(F_UI,
                      CS(fmt("%s/%s is %u MB. Rev keeps a copy of a repository to show its "
                             "diffs.",
                             it->owner, it->repo, d->repo_size_kb / 1024)),
                      x, y, T.text);
            f32 bx = x;
            if (ui_button(&bx, y + px(32), "Fetch the repository", 0, 0, BTN_PRIMARY)) {
                sync_allow_large(it->owner, it->repo);
                sync_fetch_pull(it->owner, it->repo, it->number, str_cstr(g.frame, d->base_ref));
            }
        } else {
            sync_fetch_pull(it->owner, it->repo, it->number, str_cstr(g.frame, d->base_ref));
        }
        return;
    }
    bool range = p->range_new[0] != 0;
    DiffSpec spec = {0};
    repo_clone_dir(it->owner, it->repo, spec.dir, sizeof spec.dir);
    if (range) {
        snprintf(spec.old_rev, sizeof spec.old_rev, "%s", p->range_old);
        snprintf(spec.new_rev, sizeof spec.new_rev, "%s", p->range_new);
    } else {
        copy_str(spec.old_rev, sizeof spec.old_rev, d->base_sha);
        copy_str(spec.new_rev, sizeof spec.new_rev, d->head_sha);
        spec.merge_base = true;
    }
    if (!p->dv) {
        p->dv = dv_new();
        dv_set_spec(p->dv, &spec, fmt("%s/%s#%u", it->owner, it->repo, it->number));
        if (p->goto_path[0]) {
            snprintf(p->dv->pending_path, sizeof p->dv->pending_path, "%s", p->goto_path);
            p->dv->pending_line = p->goto_line;
            p->dv->filter = FILTER_ALL;
            p->goto_path[0] = 0;
        }
    } else if (strcmp(p->dv->spec.new_rev, spec.new_rev) != 0 ||
               strcmp(p->dv->spec.old_rev, spec.old_rev) != 0) {
        // The branch moved: the same review, on the new commits.
        spec.full = p->dv->spec.full;
        dv_set_spec(p->dv, &spec, fmt("%s/%s#%u", it->owner, it->repo, it->number));
    }
    DiffView *dv = p->dv;
    if (dv->error[0]) {
        // The commits may not be here yet.
        if (dv->seen_generation != g.repo_generation) {
            dv->seen_generation = g.repo_generation;
            dv_reload(dv);
        } else if (!p->fetch_tried) {
            p->fetch_tried = true;
            sync_fetch_pull(it->owner, it->repo, it->number, str_cstr(g.frame, d->base_ref));
        }
        if (sync_cloning(it->owner, it->repo)) {
            draw_text(F_UI, S("Fetching the commits\xe2\x80\xa6"), x, y, T.dim);
            return;
        }
        if (!dv->loading) {
            text_wrap(F_UI, CS(fmt("The diff could not be made: %s", dv->error)), x, y,
                      r.w - px(48), T.red);
            f32 bx = x;
            if (ui_button(&bx, y + px(50), "Fetch again", 0, 0, BTN_PLAIN)) {
                sync_fetch_pull(it->owner, it->repo, it->number, str_cstr(g.frame, d->base_ref));
                dv->seen_generation = 0;
            }
            return;
        }
    }
    if (range) {
        f32 bh = px(34);
        draw_rect((RectF){r.x, r.y, r.w, bh}, T.hunk_bg);
        draw_icon(IC_DIFF, x - px(4), r.y + px(9), px(15), T.blue);
        f32 bw = ui_button_w("Show all changes", 0, 0);
        draw_text(F_UI, text_fit(F_UI, CS(p->range_title), r.w - bw - px(90)), x + px(18),
                  r.y + px(8), T.text);
        f32 bx = r.x + r.w - bw - px(16);
        if (ui_button(&bx, r.y + px(4), "Show all changes", 0, 0, BTN_PLAIN)) {
            p->range_old[0] = p->range_new[0] = 0;
            return;
        }
        r.y += bh, r.h -= bh;
    }
    dv_view(dv, r, it, p);
}

void item_view(Page *p, RectF r) {
    Item *it = item_get(p->owner, p->repo, p->number, IT_PULL);
    if (!it->d && !it->cache_tried) {
        it->cache_tried = true;
        sync_item_cached(it);
    }
    ItemData *d = it->d;
    bool pull = it->kind == IT_PULL;
    if (!pull && p->section != SEC_DISCUSSION) p->section = SEC_DISCUSSION;

    int clicked;
    f32 y = page_crumbs(r, fmt("%s/%s", p->owner, p->repo), pull ? "Pull requests" : "Issues",
                        fmt("#%u", p->number), &clicked);
    if (clicked == 0) {
        nav_repo(p->owner, p->repo, RS_HOME, nav_new_tab_click());
        return;
    }
    if (clicked == 1) {
        g.overlay = OV_GOTO;
        g.goto_new_tab = false;
    }
    {
        f32 gx = r.x + r.w - px(16) - ui_button_w("Open on GitHub", 0, 0);
        if (ui_button(&gx, r.y + px(8), "Open on GitHub", 0, 0, BTN_GHOST))
            open_url(fmt("https://github.com/%s/%s/%s/%u", p->owner, p->repo,
                         pull ? "pull" : "issues", p->number));
    }
    f32 x = r.x + px(20);

    // The buttons on the right.
    f32 bx = r.x + r.w - px(16);
    f32 by = y;
    {
        bx -= px(28);
        RectF mr = {bx, by, px(28), ui_button_h()};
        draw_box(mr, ui_hover(mr) ? T.hover : T.raised, px(6), px(1), T.border);
        draw_icon(IC_DOTS, mr.x + px(6), mr.y + px(5), px(16), T.dim);
        ui_hint(mr.x - px(4), mr.y - px(10), 'm', 0);
        if (ui_click(mr) || ui_key('m', 0)) {
            g.overlay = OV_ITEM_MENU;
            g.menu_item = it;
            g.menu_x = r.x + r.w - px(250);
            g.menu_y = by + ui_button_h() + px(4);
        }
    }
    if (it->in_inbox) {
        bx -= ui_button_w("Done", 'd', MOD_SHIFT) + px(6);
        f32 t = bx;
        if (ui_button(&t, by, "Done", 'd', MOD_SHIFT, BTN_PLAIN)) {
            // Done reads the item's data again: what this pass holds of it is gone.
            if (item_done(it)) ui_toast("Done");
            return;
        }
        if (ui_key('l', MOD_SHIFT)) {
            item_later(it);
            ui_toast(it->later ? "Saved for later" : "Back in the inbox");
        }
    } else {
        bx -= ui_button_w("Add to inbox", 0, 0) + px(6);
        f32 t = bx;
        if (ui_button(&t, by, "Add to inbox", 0, 0, BTN_PLAIN)) {
            item_add_to_inbox(it);
            ui_toast("Added to the inbox");
        }
    }
    if (pull && d && d->state != ST_MERGED && d->state != ST_CLOSED) {
        u32 drafts = (u32)drafts_of(it)->len;
        const char *lbl = drafts ? fmt("Review (%u)", drafts) : "Review";
        bx -= ui_button_w(lbl, 'r', MOD_SHIFT | MOD_CMD) + px(6);
        f32 t = bx;
        bool hit = ui_button(&t, by, lbl, 0, 0, BTN_PRIMARY);
        if (p->section != SEC_DISCUSSION && ui_key('r', 0)) hit = true;
        if (hit) {
            g.overlay = OV_REVIEW;
            g.menu_item = it;
            g_review_scroll = 0;
            g.review_event = HOST_REVIEW_COMMENT;
            ui_focus(ui_id("review-body", 0));
        }
    }
    {
        bx -= ui_button_w("Agent", 'a', MOD_SHIFT) + px(6);
        f32 t = bx;
        if (ui_button(&t, by, "Agent", 'a', MOD_SHIFT, p->agent_open ? BTN_ACTIVE : BTN_PLAIN)) {
            agent_toggle(p);
            return;
        }
    }

    // The title.
    Icon icon;
    Color ic;
    item_icon(it, &icon, &ic);
    draw_icon(icon, x, y + px(3), px(20), ic);
    Str title = item_title_shown(it);
    if (d && edit_is(it, ED_TITLE, 0, 0)) {
        f32 fx = x + px(28), sx;
        f32 fw = MAX(px(160),
                     bx - fx - px(24) - ui_button_w("Save", 0, 0) - ui_button_w("Cancel", 0, 0));
        u64 fid = edit_field_id();
        bool cancel = g.focus == fid && ui_key_any_focus(KEY_ESCAPE, 0);
        bool save =
            te_field(&g.edit.text, fid, (RectF){fx, y - px(2), fw, ui_button_h()}, "Title", false);
        sx = fx + fw + px(8);
        if (ui_button(&sx, y - px(2), "Save", 0, 0, BTN_PRIMARY)) save = true;
        if (ui_button(&sx, y - px(2), "Cancel", 0, 0, BTN_GHOST)) cancel = true;
        if (save) {
            Str text = str_trim(te_str(&g.edit.text));
            if (!text.len) {
                ui_toast("A title cannot be empty");
            } else {
                if (str_eq(text, str_trim(title)) ||
                    send_simple(it, OUT_EDIT_TITLE, str_cstr(g.frame, text), S("")))
                    edit_end();
            }
        } else if (cancel) {
            edit_end();
        }
    } else {
        f32 room = bx - x - px(40);
        const char *tag = d ? saving_tag(last_shown(it, OUT_EDIT_TITLE)) : NULL;
        if (tag) room -= text_w(F_SMALL, CS(tag)) + px(10);
        f32 tx = draw_text_bold(F_BIG, text_fit_bold(F_BIG, title, room), x + px(28), y, T.text);
        if (tag) draw_text(F_SMALL, CS(tag), tx + px(10), y + px(8), T.yellow);
    }
    y += fm(F_BIG).line_height + px(6);
    if (d) {
        const char *state = d->state == ST_MERGED   ? "Merged"
                            : d->state == ST_CLOSED ? "Closed"
                            : d->state == ST_DRAFT  ? "Draft"
                                                    : "Open";
        f32 tx = label(x, y, state, ic);
        if (pull) {
            tx += avatar_draw(d->author, tx + px(2), y, fm(F_SMALL).line_height + px(2)) + px(6);
            tx = draw_text_bold(F_SMALL, d->author, tx, y + px(1), T.dim);
            tx = draw_text(F_SMALL, S(" wants to merge "), tx, y + px(1), T.dim);
            tx = draw_text(F_MONO, d->head_ref, tx, y - px(1), T.accent);
            tx = draw_text(F_SMALL, S(" into "), tx, y + px(1), T.dim);
            tx = draw_text(F_MONO, d->base_ref, tx, y - px(1), T.accent);
            tx = draw_text(F_SMALL, CS(fmt("+%u", d->additions)), tx + px(12), y + px(1), T.green);
            tx = draw_text(F_SMALL, CS(fmt("\xe2\x88\x92%u", d->deletions)), tx + px(5), y + px(1),
                           T.red);
        } else {
            tx += avatar_draw(d->author, tx + px(2), y, fm(F_SMALL).line_height + px(2)) + px(6);
            tx = draw_text_bold(F_SMALL, d->author, tx, y + px(1), T.dim);
            tx = draw_text(F_SMALL, CS(fmt(" opened this %s ago", time_ago(d->created))), tx,
                           y + px(1), T.dim);
        }
        if (it->loading) {
            draw_icon(IC_REFRESH, tx + px(14), y + px(2), px(13), T.accent);
            draw_text(F_SMALL, S("Refreshing\xe2\x80\xa6"), tx + px(31), y + px(1), T.accent);
        }
    }
    y += px(28);
    // The sections.
    f32 tx = x - px(6);
    if (ui_tab(&tx, y, "Discussion", p->section == SEC_DISCUSSION, 'd', 0, -1))
        p->section = SEC_DISCUSSION;
    if (pull) {
        if (ui_tab(&tx, y, "Changes", p->section == SEC_CHANGES, 'c', 0,
                   d ? (int)d->changed_files : -1))
            p->section = SEC_CHANGES;
        if (ui_tab(&tx, y, "Commits", p->section == SEC_COMMITS, 'o', 0,
                   d ? (int)d->commit_count : -1))
            p->section = SEC_COMMITS;
        u32 check_count;
        item_checks(it, &check_count);
        if (ui_tab(&tx, y, "Checks", p->section == SEC_CHECKS, 'x', 0, d ? (int)check_count : -1))
            p->section = SEC_CHECKS;
    }
    y += px(34);
    draw_rect((RectF){r.x, y, r.w, MAX(1, px(1))}, T.border);
    RectF body = {r.x, y + 1, r.w, r.y + r.h - y - 1};
    if (p->section == SEC_DISCUSSION) {
        discussion_view(it, body, &p->scroll, &p->scroll2, &p->comment, p, true);
    } else if (!d) {
        const char *msg =
            it->error[0] ? fmt("Could not fetch this: %s", it->error) : "Fetching\xe2\x80\xa6";
        draw_text(F_UI, CS(msg), body.x + px(24), body.y + px(24), T.dim);
    } else if (p->section == SEC_CHANGES) {
        changes_section(p, it, body);
    } else if (p->section == SEC_CHECKS) {
        checks_section(p, it, body);
    } else {
        commits_section(p, it, body);
    }
}

// --- menus and dialogs
// ------------------------------------------------------------------------------------------

static bool menu_row(RectF r, f32 *y, const char *text, u32 key, u32 mods, bool danger) {
    RectF rr = {r.x + px(5), *y, r.w - px(10), px(30)};
    if (ui_hover(rr)) draw_box(rr, T.hover, px(6), 0, T.hover);
    draw_text(F_UI, CS(text), rr.x + px(10), rr.y + px(6), danger ? T.red : T.text);
    if (key) {
        bool saved = g.hints;
        g.hints = true;
        ui_hint(rr.x + rr.w - ui_hint_w(key, mods) - px(4), rr.y + px(6), key, mods);
        g.hints = saved;
    }
    *y += px(30);
    return ui_click(rr) || (key && ui_key_any_focus(key, mods));
}

static bool menu_begin(RectF r) {
    draw_box((RectF){r.x - px(1), r.y + px(3), r.w + px(2), r.h + px(3)},
             color_alpha(T.shadow, 0.5f), px(10), 0, T.shadow);
    draw_box(r, T.raised, px(8), px(1), T.border);
    if (ui_key_any_focus(KEY_ESCAPE, 0) ||
        (g.ev.kind == EV_MOUSE_DOWN && !rect_contains(r, g.ev.x, g.ev.y))) {
        ui_use();
        overlay_close();
        return false;
    }
    return true;
}

void item_menu(void) {
    Item *it = g.menu_item;
    if (!it) {
        overlay_close();
        return;
    }
    // On the pull request's own page: its review asked of the agent, in the panel.
    Page *here = page_cur();
    bool on_page = here && here->kind == PG_ITEM && here->number == it->number &&
                   !strcmp(here->owner, it->owner) && !strcmp(here->repo, it->repo);
    bool reviewable = it->kind == IT_PULL && on_page;
    // The title is edited where it is shown: on the item's own page.
    bool retitle = on_page && it->d && (is_me(it->d->author) || it->d->can_push);
    u32 rows = 4 + reviewable + retitle;
    RectF r = {g.menu_x, g.menu_y, px(230), px(30) * (f32)rows + px(10)};
    if (!menu_begin(r)) return;
    f32 y = r.y + px(5);
    const char *url = fmt("https://github.com/%s/%s/%s/%u", it->owner, it->repo,
                          it->kind == IT_PULL ? "pull" : "issues", it->number);
    if (it->in_inbox) {
        if (menu_row(r, &y, "Done", 'd', MOD_SHIFT, false)) {
            item_done(it);
            overlay_close();
            return;
        }
        if (menu_row(r, &y, it->later ? "Back in the inbox" : "Mark for later", 'l', MOD_SHIFT,
                     false)) {
            item_later(it);
            overlay_close();
            return;
        }
    } else {
        if (menu_row(r, &y, "Add to inbox", 'a', 0, false)) {
            item_add_to_inbox(it);
            overlay_close();
            return;
        }
        if (menu_row(r, &y, "Refresh", 'r', 0, false)) {
            sync_item(it);
            overlay_close();
            return;
        }
    }
    if (retitle && menu_row(r, &y, "Edit title", 'e', 0, false)) {
        overlay_close();
        edit_begin(it, ED_TITLE, 0, 0, item_title_shown(it));
        return;
    }
    if (reviewable && menu_row(r, &y, "Review with agent", 'v', 0, false)) {
        overlay_close();
        agent_review(here);
        return;
    }
    if (menu_row(r, &y, "Copy GitHub link", 'l', 0, false)) {
        clipboard_set(CS(url));
        ui_toast("Link copied");
        overlay_close();
        return;
    }
    if (menu_row(r, &y, "Open on GitHub", 'o', 0, false)) {
        open_url(url);
        overlay_close();
    }
}

void merge_menu(void) {
    Item *it = g.menu_item;
    if (!it || !it->d) {
        overlay_close();
        return;
    }
    u32 rows = 0;
    for (u8 m = 0; m < 3; m++)
        if (method_allowed(it->d, m)) rows++;
    RectF r = {g.menu_x, g.menu_y, px(240), px(30) * (f32)rows + px(10)};
    if (!menu_begin(r)) return;
    f32 y = r.y + px(5);
    for (u8 m = 0; m < 3; m++) {
        if (!method_allowed(it->d, m)) continue;
        if (menu_row(r, &y, method_label(m), 0, 0, false)) {
            g.merge_method = m;
            overlay_close();
            return;
        }
    }
}

// A list to choose labels or assignees from, narrowed by what is typed: those chosen are checked,
// and a click gives one or takes it off at once. Enter does it to the first that matches.
static void pick_menu(const char *placeholder, const Str *choices, u32 choice_count,
                      const Str *chosen, u32 chosen_count, OutKind on_kind, OutKind off_kind,
                      bool people, const char *none) {
    Item *it = g.menu_item;
    // What is chosen and not among the choices (an assignee GitHub no longer lists) can still be
    // taken off.
    Str *all = arena_alloc_n(g.frame, Str, choice_count + chosen_count + 1);
    u32 n = 0;
    for (u32 i = 0; i < chosen_count; i++) {
        bool listed = false;
        for (u32 k = 0; k < choice_count && !listed; k++) listed = name_eq(choices[k], chosen[i]);
        if (!listed) all[n++] = chosen[i];
    }
    for (u32 i = 0; i < choice_count; i++) all[n++] = choices[i];
    Str filter = str_trim(te_str(&g.pick_filter));
    Str *shown = arena_alloc_n(g.frame, Str, n + 1);
    u32 m = 0;
    for (u32 i = 0; i < n; i++) {
        bool match = !filter.len;
        for (usize k = 0; !match && k + filter.len <= all[i].len; k++)
            match = strncasecmp(all[i].ptr + k, filter.ptr, filter.len) == 0;
        if (match) shown[m++] = all[i];
    }
    f32 row = px(30), pad = px(6);
    u32 rows = MAX(1, MIN(m, 9));
    RectF r = {g.menu_x, g.menu_y, px(300), px(44) + row * (f32)rows + 2 * pad};
    r.x = CLAMP(r.x, px(8), MAX(px(8), (f32)g.w - r.w - px(8)));
    if (r.y + r.h > (f32)g.h - px(8)) r.y = MAX(px(8), (f32)g.h - r.h - px(8));
    if (!menu_begin(r)) return;
    u64 fid = ui_id("pick-filter", 0);
    bool enter = te_field(&g.pick_filter, fid, (RectF){r.x + pad, r.y + pad, r.w - 2 * pad, px(30)},
                          placeholder, false);
    RectF list = {r.x, r.y + pad + px(38), r.w, row * (f32)rows};
    if (!m) {
        draw_text(F_UI, CS(n ? "Nothing matches" : none), list.x + px(14), list.y + px(6), T.dim);
        return;
    }
    clip_push(list);
    for (u32 i = 0; i < m; i++) {
        RectF rr = {list.x + px(5), list.y + row * (f32)i - g.pick_scroll, list.w - px(10), row};
        bool on = false;
        for (u32 k = 0; k < chosen_count && !on; k++) on = name_eq(chosen[k], shown[i]);
        bool hit = false;
        if (clip_visible(rr.y, rr.h)) {
            if (ui_hover(rr)) draw_box(rr, T.hover, px(6), 0, T.hover);
            hit = ui_checkbox(rr.x + px(8), rr.y + px(7), on ? 1 : 0);
            f32 tx = rr.x + px(34);
            if (people) tx += avatar_draw(shown[i], tx, rr.y + px(5), px(20)) + px(6);
            draw_text(F_UI, text_fit(F_UI, shown[i], rr.x + rr.w - tx - px(8)), tx, rr.y + px(6),
                      T.text);
        }
        if (hit || ui_click(rr) || (enter && i == 0)) {
            item_toggle(it, on_kind, off_kind, shown[i], !on);
            ui_use();
            clip_pop();
            return;
        }
    }
    clip_pop();
    ui_scroll(list, row * (f32)m, &g.pick_scroll);
}

void labels_menu(void) {
    Item *it = g.menu_item;
    if (!it || !it->d) {
        overlay_close();
        return;
    }
    u32 n;
    Str *chosen = item_labels_shown(it, &n);
    pick_menu("Filter labels", it->d->repo_labels, it->d->repo_label_count, chosen, n, OUT_LABEL,
              OUT_UNLABEL, false, "This repository has no labels");
}

void assignees_menu(void) {
    Item *it = g.menu_item;
    if (!it || !it->d) {
        overlay_close();
        return;
    }
    u32 n;
    Str *chosen = item_assignees_shown(it, &n);
    pick_menu("Filter people", it->d->assignable, it->d->assignable_count, chosen, n, OUT_ASSIGN,
              OUT_UNASSIGN, true, "No one can be assigned");
}

// The reactions GitHub takes, under the face that opened it; the person's own are marked, and
// choosing one gives it or takes it back.
void react_menu(void) {
    Item *it = g.menu_item;
    if (!it || !g.react_subject[0]) {
        overlay_close();
        return;
    }
    f32 cell = px(36), pad = px(6);
    RectF r = {g.menu_x, g.menu_y, cell * RE_COUNT + 2 * pad, cell + 2 * pad};
    r.x = CLAMP(r.x, px(8), MAX(px(8), (f32)g.w - r.w - px(8)));
    if (r.y + r.h > (f32)g.h - px(8)) r.y = g.menu_y - r.h - px(36);
    if (!menu_begin(r)) return;
    f32 lh = fm(F_BIG).line_height;
    for (u32 k = 0; k < RE_COUNT; k++) {
        RectF c = {r.x + pad + cell * (f32)k, r.y + pad, cell, cell};
        bool mine = g.react_mine & (1u << k);
        if (mine)
            draw_box(c, color_alpha(T.accent, 0.18f), px(6), px(1), T.accent);
        else if (ui_hover(c))
            draw_box(c, T.hover, px(6), 0, T.hover);
        Str e = CS(react_emoji(k));
        draw_text(F_BIG, e, c.x + (cell - text_w(F_BIG, e)) / 2, c.y + (cell - lh) / 2, T.text);
        ui_tip(c, react_words(k));
        if (ui_click(c)) {
            react_set(it, CS(g.react_subject), k, !mine);
            overlay_close();
            return;
        }
    }
}

DraftCheck draft_check(const Diff *d, const Draft *dr) {
    if (!d) return DRAFT_UNCHECKED;
    if (!dr->line) return DRAFT_DETACHED;
    for (u32 f = 0; f < d->file_count; f++) {
        const DFile *file = &d->files[f];
        if (!str_eq(file->path, CS(dr->path))) continue;
        for (u32 h = 0; h < file->hunk_count; h++) {
            // GitHub takes a comment on several lines only when they are of one hunk.
            bool last = false, first = !dr->start_line;
            for (u32 l = 0; l < file->hunks[h].line_count; l++) {
                const DLine *line = &file->hunks[h].lines[l];
                if (dr->left ? line->kind == '+' : line->kind == '-') continue;
                u32 no = dr->left ? line->old_no : line->new_no;
                if (no == dr->line) last = true;
                if (dr->start_line && no == dr->start_line) first = true;
            }
            if (last) return first ? DRAFT_VALID : DRAFT_DETACHED;
        }
    }
    return DRAFT_DETACHED;
}

// The diff the review dialog checks the drafts against: all of the pull request at the commits
// GitHub last gave, whichever tab or commit the page shows and whether or not its Changes were
// opened. It is read for the dialog, and the last one is kept.
typedef struct ReviewCheck {
    char key[1400]; // the clone and the two commits
    Diff *diff;     // NULL until read; with an error when it could not be
    bool loading, fetch_tried;
    u64 request;
    u64 generation; // of the repositories when it was read
} ReviewCheck;
static ReviewCheck g_check;

typedef struct CheckJob {
    u64 request;
    DiffSpec spec;
    Diff *diff;
} CheckJob;

static void check_done(void *arg) {
    CheckJob *j = arg;
    if (g.jobs) g.jobs--;
    if (j->request == g_check.request) {
        diff_free(g_check.diff);
        g_check.diff = j->diff;
        g_check.loading = false;
        g.dirty = true;
    } else {
        diff_free(j->diff);
    }
    free(j);
}

static void check_run(void *arg) {
    CheckJob *j = arg;
    j->diff = diff_load(&j->spec);
    pool_post_main(g.pool, check_done, j);
}

// The pull request's diff, or NULL with the sentence that says why it is not there yet.
static const Diff *review_check(Item *it, const char **why) {
    ItemData *d = it->d;
    if (!repo_is_cloned(it->owner, it->repo)) {
        *why = sync_cloning(it->owner, it->repo)
                   ? "Fetching the repository\xe2\x80\xa6"
                   : "The comments cannot be checked without the repository: open Changes to "
                     "fetch it.";
        return NULL;
    }
    DiffSpec spec = {.merge_base = true};
    repo_clone_dir(it->owner, it->repo, spec.dir, sizeof spec.dir);
    copy_str(spec.old_rev, sizeof spec.old_rev, d->base_sha);
    copy_str(spec.new_rev, sizeof spec.new_rev, d->head_sha);
    const char *key = fmt("%s %s %s", spec.dir, spec.old_rev, spec.new_rev);
    bool other = strcmp(key, g_check.key) != 0;
    bool failed = g_check.diff && g_check.diff->error.len;
    // The commits may have arrived since the diff could not be made.
    bool again = failed && !g_check.loading && g_check.generation != g.repo_generation;
    if (other || again) {
        if (other) {
            snprintf(g_check.key, sizeof g_check.key, "%s", key);
            diff_free(g_check.diff);
            g_check.diff = NULL;
            g_check.fetch_tried = false;
        }
        CheckJob *j = calloc(1, sizeof *j);
        ASSERT(j);
        j->request = ++g_check.request;
        j->spec = spec;
        g_check.loading = true;
        g_check.generation = g.repo_generation;
        g.jobs++;
        pool_submit_named(g.pool, "Diff", check_run, j);
    }
    if (g_check.loading || !g_check.diff) {
        *why = "Checking the comments against the diff\xe2\x80\xa6";
        return NULL;
    }
    if (g_check.diff->error.len) {
        if (!g_check.fetch_tried) {
            g_check.fetch_tried = true;
            sync_fetch_pull(it->owner, it->repo, it->number, str_cstr(g.frame, d->base_ref));
        }
        *why = sync_cloning(it->owner, it->repo)
                   ? "Fetching the commits\xe2\x80\xa6"
                   : fmt("The comments could not be checked: %.*s",
                         (int)MIN(g_check.diff->error.len, 160), g_check.diff->error.ptr);
        return NULL;
    }
    return g_check.diff;
}

void review_dialog(void) {
    Item *it = g.menu_item;
    if (!it || !it->d) {
        overlay_close();
        return;
    }
    Page *p = page_cur();
    // Where a draft is given its new line: the Changes of the pull request, once opened.
    DiffView *dv = p && p->kind == PG_ITEM && !p->range_new[0] ? p->dv : NULL;
    Drafts *drafts = drafts_of(it);
    const char *unchecked = NULL;
    const Diff *diff = drafts->len ? review_check(it, &unchecked) : NULL;
    u32 detached = 0;
    for (usize i = 0; i < drafts->len; i++)
        if (draft_check(diff, &drafts->items[i]) == DRAFT_DETACHED) detached++;
    bool blocked = drafts->len && (!diff || detached);
    f32 w = MIN(px(620), (f32)g.w - px(40));
    f32 row = px(44);
    RectF list = {0, 0, 0, row * (f32)MIN(drafts->len, 6)};
    f32 h = px(250) + list.h + (drafts->len ? px(52) : 0);
    RectF r = {((f32)g.w - w) / 2, MAX(px(60), ((f32)g.h - h) / 2 - px(40)), w, h};
    draw_rect((RectF){0, 0, (f32)g.w, (f32)g.h}, T.shadow);
    draw_box(r, T.raised, px(10), px(1), T.border);
    u64 id = ui_id("review-body", 0);
    if (g.focus != id && ui_key_any_focus(KEY_ESCAPE, 0)) {
        overlay_close();
        return;
    }
    if (g.ev.kind == EV_MOUSE_DOWN && !rect_contains(r, g.ev.x, g.ev.y)) {
        ui_use();
        overlay_close();
        return;
    }
    f32 x = r.x + px(20), y = r.y + px(16), iw = w - px(40);
    draw_text_bold(F_BIG, S("Submit review"), x, y, T.text);
    y += px(34);
    if (drafts->len) {
        draw_text(F_SMALL,
                  CS(fmt("%u DRAFT COMMENT%s", (u32)drafts->len, drafts->len == 1 ? "" : "S")), x,
                  y, T.faint);
        y += px(22);
        // Every draft is in the list, which scrolls past six; those that hold the review back
        // come first.
        list.x = x, list.y = y, list.w = iw;
        f32 content = row * (f32)drafts->len;
        clip_push(list);
        ui_scroll(list, content, &g_review_scroll);
        f32 ry = y - g_review_scroll;
        for (int first = 1; first >= 0; first--)
            for (usize i = 0; i < drafts->len; i++) {
                Draft *dr = &drafts->items[i];
                bool gone = draft_check(diff, dr) == DRAFT_DETACHED;
                if (gone != (bool)first) continue;
                RectF rr = {x, ry, iw, row - px(4)};
                ry += row;
                draw_box(rr, T.panel, px(6), px(1), gone ? T.red : T.border);
                f32 dx = rr.x + rr.w - ui_button_w("Delete", 0, 0) - px(10);
                f32 t = dx;
                if (ui_button(&t, rr.y + px(7), "Delete", 0, 0, BTN_GHOST)) {
                    clip_pop();
                    if (!draft_remove(it, dr->id))
                        ui_toast("Deleted here, but the drafts could not be saved (%s): it may "
                                 "come back at the next start",
                                 strerror(errno));
                    return;
                }
                if (gone && dv) {
                    dx -= ui_button_w("Reposition", 0, 0) + px(4);
                    t = dx;
                    if (ui_button(&t, rr.y + px(7), "Reposition", 0, 0, BTN_PLAIN)) {
                        clip_pop();
                        dv->reposition = dr->id;
                        p->section = SEC_CHANGES;
                        overlay_close();
                        ui_toast("Click the line this comment belongs to");
                        return;
                    }
                }
                const char *where = fmt("%s:%u", dr->path, dr->line);
                draw_text(F_MONO, text_fit(F_MONO, CS(where), dx - rr.x - px(20)), rr.x + px(10),
                          rr.y + px(2), gone ? T.red : T.dim);
                Str body = CS(dr->body);
                usize nl = str_find_char(body, '\n');
                if (nl != STR_NPOS) body = str_sub(body, 0, nl);
                draw_text(F_UI, text_fit(F_UI, body, dx - rr.x - px(20)), rr.x + px(10),
                          rr.y + px(19), T.text);
            }
        ui_scrollbar(list, content, g_review_scroll);
        clip_pop();
        y += list.h + px(4);
        // Why the review cannot leave yet, when it cannot.
        const char *held = NULL;
        if (detached)
            held = fmt("%u on lines that are gone: reposition %s in Changes, or delete %s.",
                       detached, detached == 1 ? "it" : "them", detached == 1 ? "it" : "them");
        else if (!diff)
            held = unchecked;
        if (held)
            draw_text(F_SMALL, text_fit(F_SMALL, CS(held), iw), x, y, detached ? T.red : T.dim);
        y += px(26);
    }
    f32 ah;
    bool send = te_area(&g.review_body, id, x, y, iw, 4, "A summary (optional)", &ah, false);
    y += ah + px(12);
    // What the review says.
    bool own = is_me(it->d->author);
    static const char *const events[] = {"Comment", "Approve", "Request changes"};
    f32 cx = x;
    for (u8 e = 0; e < 3; e++) {
        if (own && e != HOST_REVIEW_COMMENT) continue;
        f32 cw = text_w(F_UI, CS(events[e])) + px(40);
        RectF cr = {cx, y, cw, px(30)};
        bool on = g.review_event == e;
        Color c = e == HOST_REVIEW_APPROVE           ? T.green
                  : e == HOST_REVIEW_REQUEST_CHANGES ? T.red
                                                     : T.accent;
        draw_box(cr, on ? color_alpha(c, 0.18f) : (Color){0}, px(6), px(1), on ? c : T.border);
        draw_box((RectF){cr.x + px(9), cr.y + px(9), px(12), px(12)}, on ? c : (Color){0}, px(6),
                 px(1), on ? c : T.faint);
        draw_text(F_UI, CS(events[e]), cr.x + px(28), cr.y + px(6), on ? T.text : T.dim);
        if (ui_click(cr)) g.review_event = e;
        cx += cw + px(8);
    }
    if (own)
        draw_text(F_SMALL, S("Your own pull request: comments only."), cx + px(4), y + px(8),
                  T.faint);
    y += px(46);
    bool empty = !drafts->len && !str_trim(te_str(&g.review_body)).len &&
                 g.review_event != HOST_REVIEW_APPROVE;
    f32 bx = x;
    bool hit = ui_button(&bx, y, "Submit review", KEY_ENTER, MOD_CMD,
                         blocked || empty ? BTN_PLAIN : BTN_PRIMARY);
    if (ui_button(&bx, y, "Cancel", 0, 0, BTN_GHOST)) {
        overlay_close();
        return;
    }
    if (empty) draw_text(F_SMALL, S("Nothing to submit yet."), bx + px(4), y + px(6), T.faint);
    if ((hit || send) && !blocked && !empty) {
        OutEntry *e = outbox_add(OUT_REVIEW, it);
        free(e->body);
        e->body = strdup(str_cstr(g.frame, str_trim(te_str(&g.review_body))));
        free(e->commit);
        e->commit = strdup(str_cstr(g.frame, it->d->head_sha));
        e->event = g.review_event;
        e->draft_count = (u32)drafts->len;
        if (e->draft_count) {
            e->drafts = calloc(e->draft_count, sizeof *e->drafts);
            ASSERT(e->drafts);
            for (u32 i = 0; i < e->draft_count; i++) {
                const Draft *dr = &drafts->items[i];
                e->drafts[i] = (OutDraft){.path = strdup(dr->path),
                                          .body = strdup(dr->body),
                                          .line = dr->line,
                                          .start_line = dr->start_line,
                                          .left = dr->left};
            }
        }
        // The entry holds copies of the drafts: they go only once it is in the saved outbox.
        if (!outbox_push(e)) return;
        bool cleared = drafts_clear(it);
        int why = errno;
        te_set(&g.review_body, S(""));
        overlay_close();
        // A review given is the item dealt with: it leaves the inbox as with Done.
        // When the Done could not be queued the item stays, and item_done said why.
        if (!it->in_inbox)
            ui_toast("Review submitted in the background");
        else if (item_done(it))
            ui_toast("Review submitted in the background, and marked Done");
        // Drafts left on disk would come back at the next start, ready to be sent again.
        if (!cleared)
            ui_toast("Review submitted, but its drafts could not be removed from disk (%s): "
                     "delete them if they come back",
                     strerror(why));
    }
}
