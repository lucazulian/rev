#!/usr/bin/env python3
"""A small stand-in for the GitHub API, for testing Rev without an account.

Usage: fake_github.py <fixture dir> [port]
Serves one repository, acme/widgets, with a pull request (#7), an issue (#3) and
notifications for both. Every change asked for is written to <fixture>/requests.log.
Avatars (/<login>.png) and the images of the pull request (/images/<name>.png) are generated
pictures; each one asked for is written to <fixture>/images.log. The repository is private: a
picture attached to it (/user-attachments/assets/<id>) is not served at that address, only at the
signed one GraphQL's bodyHTML gives, as GitHub does. Reactions are read and given through
GraphQL, by the node ids REST names. Titles, descriptions, comments, labels and assignees can be
changed, auto-merge turned on and off, the branch of #7 updated and pull requests created.

It is strict where GitHub is, so that a wrong request fails a test: 401 for anything but a
picture asked without the token of the tests, 400 for a body that is not a JSON object, 405 for
the wrong method on a review, a merge or a notification, 422 for a review with nothing in it or
with a comment on a line the diff of #7 does not have. A picture asked for with the token is
refused and written to images.log as TOKEN.

With FAKE_EDIT=1 in its environment, the person has a comment on #7 and a reply in its first
thread, and the branch of #7 is behind its base.

With FAKE_OUTBOX=1, three requests go wrong as a network or GitHub can: the title "First title"
is answered 502 the first time, without being taken; the comment "Lost answer" is taken and
answered 502; the comment "Slow answer" is answered after a second.

With FAKE_MERGED=1, #7 is merged by someone else when the notifications are asked for the
second time, and no notification says so: only the states asked over GraphQL do.

With FAKE_DRAFT=1, #7 is a draft, until it is marked ready for review.

With FAKE_CHECKS=1, the check "lint" of #7, which runs, has passed eight seconds after the checks
were first asked for.
"""
import json, os, re, struct, subprocess, sys, time, zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs, unquote

FIX = sys.argv[1]
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8765
GIT = FIX + "/remotes/acme/widgets.git"
ME = "tester"


def git(*args):
    return subprocess.check_output(["git", "-C", GIT] + list(args), text=True).strip()


HEAD = git("rev-parse", "refs/pull/7/head")
BASE = git("rev-parse", "refs/heads/main")
COMMITS = git("rev-list", "--reverse", BASE + ".." + HEAD).split()


def png(w, h, rgb):
    """A picture of one color, w x h, as the bytes of a PNG file."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = b"".join(b"\0" + bytes(rgb) * w for _ in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


IMAGES = {"diagram": (320, 120, (70, 130, 220)), "badge": (60, 16, (40, 170, 90)),
          "inside": (80, 40, (200, 120, 60)), "light": (120, 30, (230, 230, 230)),
          "dark": (120, 30, (40, 40, 40))}
ASSET = "7387a75a-4193-4150-a2d1-1c29c493db1f"
ATTACHED = "http://127.0.0.1:%d/user-attachments/assets/%s" % (PORT, ASSET)
SIGNED = "http://127.0.0.1:%d/private-user-images/1/2-%s.png?jwt=test&amp;v=1" % (PORT, ASSET)


def iso(ago):
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() - ago))


H, D = 3600, 86400
user = lambda login: {"login": login, "id": abs(hash(login)) % 100000}
REPO = {"id": 1, "name": "widgets", "full_name": "acme/widgets", "private": True, "size": 120,
        "default_branch": "main", "allow_squash_merge": True, "allow_merge_commit": True,
        "allow_rebase_merge": False, "allow_auto_merge": True,
        "permissions": {"push": True, "pull": True}, "html_url": "https://github.com/acme/widgets"}
REPO_LABELS = ["bug", "documentation", "enhancement", "good first issue"]
ASSIGNABLE = [ME, "grace", "linus"]
EDIT = bool(os.environ.get("FAKE_EDIT"))
OUTBOX = bool(os.environ.get("FAKE_OUTBOX"))
MERGED = bool(os.environ.get("FAKE_MERGED"))
CHECKS = bool(os.environ.get("FAKE_CHECKS"))
DRAFT = bool(os.environ.get("FAKE_DRAFT"))
# The tokens of the tests and of `make demo`.
TOKENS = ("Bearer ghp_testtoken", "Bearer ghp_demotoken")


def diff_lines():
    """The lines a review may comment on: (path, side, line) for every line of the diff of #7."""
    out, path, old, new = set(), None, 0, 0
    for line in git("diff", "--no-color", "--no-ext-diff", "-U3", BASE + "..." + HEAD).split("\n"):
        if line.startswith("+++ "):
            path = line[6:] if line.startswith("+++ b/") else None
        elif line.startswith("@@"):
            m = re.match(r"@@ -(\d+)(?:,\d+)? \+(\d+)", line)
            old, new = int(m.group(1)), int(m.group(2))
        elif path and line.startswith("+") and not line.startswith("+++"):
            out.add((path, "RIGHT", new))
            new += 1
        elif path and line.startswith("-") and not line.startswith("---"):
            out.add((path, "LEFT", old))
            old += 1
        elif path and line.startswith(" "):
            out.add((path, "RIGHT", new))
            out.add((path, "LEFT", old))
            old, new = old + 1, new + 1
    return out


DIFF_LINES = diff_lines()
# What GitHub keeps of the job "test (linux)": a time before each line, the markers of groups
# and of an error, and colours.
JOB_LOG = "".join("2026-01-31T12:00:%02d.1234567Z %s\n" % (i, line) for i, line in enumerate([
    "##[group]Run make test",
    "make test",
    "##[endgroup]",
    "cc -o gear_test gear_test.c",
    "\x1b[32mok\x1b[0m   gear_ratio",
    "FAIL gear_sign: expected 3, got -3",
    "##[error]Process completed with exit code 2.",
]))
# When each notification last moved: it does not move again by itself.
NOTIFIED = {"101": iso(H), "102": iso(5 * H)}

state = {
    "next_id": 9000,
    "notifications": {"101": True, "102": True},
    "polls": 0,
    "checks_first_asked": 0,
    "refused": False,
    "pull_state": "open", "merged": False, "issue_state": "open", "draft": DRAFT,
    "issue_comments": {
        7: [{"id": 501, "node_id": "IC_501", "user": user("grace"), "created_at": iso(20 * H),
             "body": "Could @tester take a look? The `strdup` needs a matching `free`."}],
        3: [{"id": 601, "node_id": "IC_601", "user": user("linus"), "created_at": iso(2 * D),
             "body": "I can reproduce this on Linux.\n\n```\n$ ./widgets\ngear: -3\n```"},
            {"id": 602, "node_id": "IC_602", "user": user("grace"), "created_at": iso(5 * H),
             "body": "@tester do you know where the sign is lost?"},
            # A bot's comment as such bots write them: a picture for each theme, sections in
            # <details> that GitHub shows closed, the layout of <dl> and <dd> inside them.
            {"id": 603, "node_id": "IC_603", "user": user("rabbit"), "created_at": iso(4 * H),
             "body": "<picture><source media=\"(prefers-color-scheme: dark)\" "
                     "srcset=\"http://127.0.0.1:%d/images/dark.png\"><img "
                     "src=\"http://127.0.0.1:%d/images/light.png\" alt=\"Score\"></picture>\n\n"
                     "<details>\n<summary><strong>Walkthrough</strong></summary>\n<dl>\n<dd>\n<br>\n\n"
                     "Inside the section <img src=\"http://127.0.0.1:%d/images/inside.png\">\n\n"
                     "</dd>\n</dl>\n</details>\n\nAfter it." % (PORT, PORT, PORT)}],
    },
    "review_comments": [
        {"id": 701, "node_id": "PRRC_701", "pull_request_review_id": 801, "user": user("linus"), "path": "src/widget.c",
         "line": 11, "original_line": 11, "side": "RIGHT", "commit_id": HEAD,
         "original_commit_id": HEAD, "created_at": iso(18 * H),
         "diff_hunk": "@@ -7,7 +8,8 @@\n Widget *widget_new(const char *name, int size) {\n     Widget *w = malloc(sizeof *w);\n-    w->name = name;\n+    if (!w) return NULL;\n+    w->name = strdup(name);",
         "body": "`strdup` can fail too: check its result."},
        {"id": 702, "node_id": "PRRC_702", "pull_request_review_id": 801, "user": user("grace"), "path": "src/widget.c",
         "line": 11, "original_line": 11, "side": "RIGHT", "commit_id": HEAD,
         "original_commit_id": HEAD, "in_reply_to_id": 701, "created_at": iso(17 * H),
         "diff_hunk": "@@ -7,7 +8,8 @@", "body": "Good point, will do."},
        {"id": 703, "node_id": "PRRC_703", "pull_request_review_id": 801, "user": user("linus"), "path": "src/widget.c",
         "line": 24, "original_line": 24, "side": "RIGHT", "commit_id": HEAD,
         "original_commit_id": HEAD, "created_at": iso(18 * H),
         "diff_hunk": "@@ -18,6 +20,11 @@\n+void widget_scale(Widget *w, int factor) {\n+    w->size = w->size * factor;",
         "body": "This can overflow for large factors."},
    ],
    "reviews": [{"id": 801, "node_id": "PRR_801", "user": user("linus"), "state": "CHANGES_REQUESTED",
                 "submitted_at": iso(18 * H), "commit_id": HEAD,
                 "body": "Two things to look at before this goes in."}],
    "resolved": {"703": True},
    "titles": {}, "bodies": {},
    "labels": {7: ["enhancement"], 3: ["bug"]},
    "assignees": {7: [], 3: []},
    "auto_merge": None,
    "behind": EDIT,
    # Pull requests made by Rev, by number: their title, description and branches.
    "created": {},
    # Who gave which reaction to which node: the description of #7, grace's comment, linus's
    # first line comment.
    "reactions": {"PR_7": {"HOORAY": ["linus"]},
                  "IC_501": {"THUMBS_UP": ["grace", "linus"], "EYES": [ME]},
                  "PRRC_701": {"HEART": ["grace"]}},
}

if EDIT:
    state["issue_comments"][7].append({"id": 950, "node_id": "IC_950", "user": user(ME),
                                       "created_at": iso(10 * H), "body": "I will look at it today."})
    state["reviews"].append({"id": 802, "node_id": "PRR_802", "user": user(ME), "state": "COMMENTED",
                             "submitted_at": iso(9 * H), "commit_id": HEAD, "body": ""})
    state["review_comments"].append(
        {"id": 951, "node_id": "PRRC_951", "pull_request_review_id": 802, "user": user(ME),
         "path": "src/widget.c", "line": 11, "original_line": 11, "side": "RIGHT", "commit_id": HEAD,
         "original_commit_id": HEAD, "in_reply_to_id": 701, "created_at": iso(9 * H),
         "diff_hunk": "@@ -7,7 +8,8 @@", "body": "And free it on every path."})

REACTIONS = ["THUMBS_UP", "THUMBS_DOWN", "LAUGH", "HOORAY", "CONFUSED", "HEART", "ROCKET", "EYES"]


def reactable(node_id):
    """A node as the fragment on Reactable asks for it."""
    given = state["reactions"].get(node_id, {})
    return {"id": node_id, "viewerCanReact": True,
            "reactionGroups": [{"content": c, "viewerHasReacted": ME in given.get(c, []),
                                "reactors": {"totalCount": len(given.get(c, []))}} for c in REACTIONS]}


def reactions_answer(n):
    item = issue_json(n)
    if not item:
        return {"data": {"repository": {"issueOrPullRequest": None}}}
    out = reactable(item["node_id"])
    out["comments"] = {"nodes": [reactable(c["node_id"]) for c in state["issue_comments"].get(n, [])]}
    if n == 7:
        out["reviews"] = {"nodes": [dict(reactable(r["node_id"]), comments={"nodes": [
            reactable(c["node_id"]) for c in state["review_comments"]
            if c.get("pull_request_review_id") == r["id"]]}) for r in state["reviews"]]}
    return {"data": {"repository": {"issueOrPullRequest": out}}}


def issue_json(n):
    out = base_issue(n)
    if out:
        out["title"] = state["titles"].get(n, out["title"])
        out["body"] = state["bodies"].get(n, out["body"])
        out["labels"] = [{"name": l} for l in state["labels"].get(n, [])]
        out["assignees"] = [user(a) for a in state["assignees"].get(n, [])]
    return out


def base_issue(n):
    if n in state["created"]:
        c = state["created"][n]
        return {"number": n, "title": c["title"], "user": user(ME), "state": "open",
                "node_id": "PR_%d" % n, "created_at": iso(0), "updated_at": iso(0), "comments": 0,
                "html_url": "https://github.com/acme/widgets/pull/%d" % n,
                "pull_request": {"url": "x"}, "draft": c["draft"], "body": c["body"]}
    if n == 7:
        return {"number": 7, "title": "Own the widget's name and add scaling", "user": user("grace"),
                "state": state["pull_state"], "node_id": "PR_7", "created_at": iso(D),
                "updated_at": iso(H), "comments": len(state["issue_comments"][7]),
                "labels": [{"name": "enhancement"}], "html_url": "https://github.com/acme/widgets/pull/7",
                "pull_request": {"url": "x"}, "draft": state["draft"],
                "body": "The widget now **owns** its name, and there is `widget_scale`.\n\n- [x] copy the name\n- [x] free it\n- [ ] tests\n\n"
                        "Build <img src=\"http://127.0.0.1:%d/images/badge.png\" alt=\"passing\">\n\n"
                        "![How the name is owned](http://127.0.0.1:%d/images/diagram.png)\n\n"
                        "![Screenshot](%s)" % (PORT, PORT, ATTACHED)}
    if n == 3:
        return {"number": 3, "title": "Negative sizes print garbage", "user": user("linus"),
                "state": state["issue_state"], "node_id": "I_3", "created_at": iso(3 * D),
                "updated_at": iso(5 * H), "comments": len(state["issue_comments"][3]),
                "labels": [{"name": "bug"}], "html_url": "https://github.com/acme/widgets/issues/3",
                "body": "Creating a widget with a negative size prints a wrong area.\n\n1. `widget_new(\"gear\", -3)`\n2. print it"}
    return None


def pull_json(n=7):
    if n in state["created"]:
        c = state["created"][n]
        return {"number": n, "node_id": "PR_%d" % n, "state": "open", "merged": False,
                "draft": c["draft"], "title": c["title"], "user": user(ME),
                "head": {"ref": c["head"], "sha": HEAD, "repo": {"full_name": "acme/widgets"}},
                "base": {"ref": c["base"], "sha": BASE, "repo": {"full_name": "acme/widgets"}},
                "mergeable": True, "mergeable_state": "clean", "additions": 0, "deletions": 0,
                "changed_files": 0, "requested_reviewers": [], "requested_teams": [],
                "auto_merge": None, "created_at": iso(0), "updated_at": iso(0),
                "html_url": "https://github.com/acme/widgets/pull/%d" % n}
    am = state["auto_merge"]
    return {"number": 7, "node_id": "PR_7", "state": state["pull_state"], "merged": state["merged"],
            "draft": state["draft"], "title": issue_json(7)["title"], "user": user("grace"),
            "head": {"ref": "feature/scale", "sha": HEAD, "repo": {"full_name": "acme/widgets"}},
            "base": {"ref": "main", "sha": BASE, "repo": {"full_name": "acme/widgets"}},
            "mergeable": True, "mergeable_state": "behind" if state["behind"] else "blocked",
            "additions": 14, "deletions": 2,
            "changed_files": 4, "requested_reviewers": [user(ME)], "requested_teams": [],
            "auto_merge": {"merge_method": am, "enabled_by": user(ME)} if am else None,
            "created_at": iso(D), "updated_at": iso(H), "html_url": "https://github.com/acme/widgets/pull/7"}


def timeline(n):
    out = []
    if n == 7:
        for sha in COMMITS:
            msg = git("log", "-1", "--format=%B", sha)
            out.append({"event": "committed", "sha": sha, "message": msg,
                        "author": {"name": "Ada Lovelace", "date": iso(22 * H)}})
        out.append({"event": "review_requested", "actor": user("grace"),
                    "requested_reviewer": user(ME), "created_at": iso(21 * H)})
        out.append({"event": "labeled", "actor": user("grace"), "label": {"name": "enhancement"},
                    "created_at": iso(21 * H)})
        for r in state["reviews"]:
            out.append(dict(r, event="reviewed"))
    for c in state["issue_comments"].get(n, []):
        out.append(dict(c, event="commented", actor=c["user"]))
    out.sort(key=lambda e: e.get("created_at") or e.get("submitted_at") or (e.get("author") or {}).get("date", ""))
    return out


def states_answer(query):
    """The states of the items a query names, each under its alias; null for one not here."""
    asked = re.findall(r'(i\d+):repository\(owner:"([^"]*)",name:"([^"]*)"\)'
                       r'\{item:issueOrPullRequest\(number:(\d+)\)', query)
    out = {}
    for alias, owner, repo, number in asked:
        item = None
        if (owner, repo, number) == ("acme", "widgets", "7"):
            merged = state["merged"]
            item = {"pull": "MERGED" if merged else state["pull_state"].upper(),
                    "isDraft": state["draft"]}
        elif (owner, repo, number) == ("acme", "widgets", "3"):
            item = {"issue": state["issue_state"].upper()}
        out[alias] = {"item": item}
    return out


def log(method, path, body):
    with open(FIX + "/requests.log", "a") as f:
        f.write("%s %s %s\n" % (method, path, json.dumps(body)))


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, obj):
        data = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def send_text(self, text):
        data = text.encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def send_png(self, data):
        self.send_response(200)
        self.send_header("Content-Type", "image/png")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n) if n else b""
        try:
            out = json.loads(raw) if raw else {}
        except ValueError:
            return None
        return out if isinstance(out, dict) else None

    def authorized(self):
        return self.headers.get("Authorization") in TOKENS

    def picture_without_token(self, path):
        """Whether a picture is asked as it must be: the token is never sent with one."""
        if self.headers.get("Authorization") is None:
            return True
        with open(FIX + "/images.log", "a") as f:
            f.write("TOKEN %s\n" % path)
        self.send(400, {"message": "A picture was asked for with the token"})
        return False

    def do_GET(self):
        u = urlparse(self.path)
        p, q = u.path.rstrip("/"), parse_qs(u.query)
        page = int(q.get("page", ["1"])[0])
        parts = p.split("/")[1:]
        picture = (parts[:2] in (["user-attachments", "assets"], ["private-user-images", "1"])
                   or (p.endswith(".png") and len(parts) in (1, 2)))
        if picture and not self.picture_without_token(self.path):
            return
        if not picture and not self.authorized():
            return self.send(401, {"message": "Bad credentials"})
        if p == "/user":
            return self.send(200, user(ME))
        if parts[:2] in (["user-attachments", "assets"], ["private-user-images", "1"]):
            with open(FIX + "/images.log", "a") as f:
                f.write("GET %s\n" % self.path)
            if parts[0] == "private-user-images" and q.get("jwt") == ["test"] and q.get("v") == ["1"]:
                return self.send_png(png(200, 150, (200, 120, 40)))
            return self.send(404, {"message": "Not Found"})
        if p.endswith(".png") and len(parts) in (1, 2):
            with open(FIX + "/images.log", "a") as f:
                f.write("GET %s\n" % p)
            name = parts[-1][:-4]
            if len(parts) == 1:
                seed = sum(name.encode())
                return self.send_png(png(96, 96, ((seed * 37) % 200, (seed * 91) % 200, (seed * 53) % 200)))
            if parts[0] == "images" and name in IMAGES:
                return self.send_png(png(*IMAGES[name]))
        if p == "/notifications":
            if page > 1:
                return self.send(200, [])
            state["polls"] += 1
            if MERGED and state["polls"] == 2:
                state["pull_state"], state["merged"] = "closed", True
            out = []
            if state["notifications"].get("101"):
                out.append({"id": "101", "reason": "review_requested", "unread": True,
                            "updated_at": NOTIFIED["101"], "last_read_at": None,
                            "subject": {"title": issue_json(7)["title"], "type": "PullRequest",
                                        "url": "https://api.github.com/repos/acme/widgets/pulls/7"},
                            "repository": {"full_name": "acme/widgets"}})
            if state["notifications"].get("102"):
                out.append({"id": "102", "reason": "mention", "unread": True,
                            "updated_at": NOTIFIED["102"], "last_read_at": None,
                            "subject": {"title": issue_json(3)["title"], "type": "Issue",
                                        "url": "https://api.github.com/repos/acme/widgets/issues/3"},
                            "repository": {"full_name": "acme/widgets"}})
            return self.send(200, out)
        if p == "/search/issues":
            # The launcher's search of what the person reviewed or is involved in: #7, which Rev
            # knows, and #9, which it never saw. The inbox's own search finds nothing.
            words = q.get("q", [""])[0]
            if "reviewed-by:" in words or "involves:" in words:
                log("GET", self.path, {})
                if "scaling" in words:
                    found = [dict(issue_json(7), state="closed"),
                             {"number": 9, "title": "Scaling of the old widgets", "user": user("ada"),
                              "state": "closed", "updated_at": iso(40 * D),
                              "html_url": "https://github.com/acme/widgets/pull/9",
                              "pull_request": {"url": "x", "merged_at": iso(40 * D)}}]
                    return self.send(200, {"total_count": len(found), "items": found})
            return self.send(200, {"total_count": 0, "items": []})
        if parts[:3] == ["repos", "acme", "widgets"]:
            rest = parts[3:]
            if not rest:
                return self.send(200, REPO)
            if page > 1:
                return self.send(200, [])
            if rest == ["labels"]:
                return self.send(200, [{"name": l, "color": "ededed"} for l in REPO_LABELS])
            if rest == ["assignees"]:
                return self.send(200, [user(a) for a in ASSIGNABLE])
            if rest == ["pulls"]:
                return self.send(200, [dict(pull_json(), comments=1)] if state["pull_state"] == "open" else [])
            if rest == ["issues"]:
                return self.send(200, [i for i in (issue_json(7), issue_json(3)) if i["state"] == "open"])
            if rest[0] == "issues" and len(rest) == 2:
                i = issue_json(int(rest[1]))
                return self.send(200, i) if i else self.send(404, {"message": "Not Found"})
            if rest[0] == "issues" and rest[2:] == ["timeline"]:
                return self.send(200, timeline(int(rest[1])))
            if rest[0] == "pulls" and len(rest) >= 2 and int(rest[1]) in state["created"]:
                if len(rest) == 2:
                    return self.send(200, pull_json(int(rest[1])))
                return self.send(200, [])
            if rest[:2] == ["pulls", "7"]:
                if len(rest) == 2:
                    return self.send(200, pull_json())
                if rest[2] == "comments":
                    return self.send(200, state["review_comments"])
                if rest[2] == "reviews":
                    return self.send(200, state["reviews"])
                if rest[2] == "commits":
                    return self.send(200, [{"sha": s, "commit": {
                        "message": git("log", "-1", "--format=%B", s),
                        "author": {"name": "Ada Lovelace", "date": iso(22 * H)}}} for s in COMMITS])
            if rest[0] == "commits" and rest[-1] == "check-runs":
                log("GET", p, {})
                state["checks_first_asked"] = state["checks_first_asked"] or time.time()
                actions = {"slug": "github-actions"}
                lint = {"id": 3, "name": "lint", "status": "in_progress", "conclusion": None,
                        "started_at": iso(90), "completed_at": None, "app": {"slug": "linter"},
                        "html_url": "https://example.com/3"}
                if CHECKS and time.time() - state["checks_first_asked"] >= 8:
                    lint.update(status="completed", conclusion="success", completed_at=iso(0))
                return self.send(200, {"total_count": 3, "check_runs": [
                    {"id": 1, "name": "build", "status": "completed", "conclusion": "success",
                     "started_at": iso(600), "completed_at": iso(535), "app": actions,
                     "html_url": "https://example.com/1"},
                    {"id": 2, "name": "test (linux)", "status": "completed",
                     "conclusion": "failure", "started_at": iso(600), "completed_at": iso(420),
                     "app": actions, "html_url": "https://example.com/2"},
                    lint]})
            if rest[:2] == ["actions", "jobs"] and rest[-1] == "logs":
                log("GET", p, {})
                if rest[2] == "2":
                    return self.send_text(JOB_LOG)
        self.send(404, {"message": "Not Found"})

    def change(self, method):
        u = urlparse(self.path)
        p = u.path.rstrip("/")
        b = self.body()
        if not self.authorized():
            return self.send(401, {"message": "Bad credentials"})
        if b is None:
            log(method, p, "not JSON")
            return self.send(400, {"message": "Problems parsing JSON"})
        log(method, p, b)
        parts = p.split("/")[1:]
        if OUTBOX and b.get("title") == "First title" and not state["refused"]:
            state["refused"] = True
            return self.send(502, {"message": "Bad Gateway"})
        if OUTBOX and b.get("body") == "Slow answer":
            time.sleep(1)
        if p == "/graphql":
            query = b.get("query", "")
            vs = b.get("variables") or {}
            if "isDraft" in query:
                return self.send(200, {"data": states_answer(query)})
            if "reactionGroups" in query:
                return self.send(200, reactions_answer(int(vs.get("n", 0))))
            if "addReaction(" in query or "removeReaction(" in query:
                subject, content = str(vs.get("s", "")), vs.get("c")
                if content not in REACTIONS or not subject:
                    return self.send(200, {"data": None, "errors": [{"message": "Bad reaction"}]})
                who = state["reactions"].setdefault(subject, {}).setdefault(content, [])
                if "addReaction(" in query and ME not in who:
                    who.append(ME)
                if "removeReaction(" in query and ME in who:
                    who.remove(ME)
                return self.send(200, {"data": {"r": {"reaction": {"content": content}}}})
            if "enablePullRequestAutoMerge(" in query:
                if vs.get("p") != "PR_7" or vs.get("m") not in ("SQUASH", "MERGE", "REBASE"):
                    return self.send(200, {"data": None, "errors": [{"message": "Bad pull request"}]})
                state["auto_merge"] = vs["m"].lower()
                return self.send(200, {"data": {"enablePullRequestAutoMerge": {"clientMutationId": None}}})
            if "markPullRequestReadyForReview(" in query:
                named = vs.get("p") or "".join(re.findall(r'pullRequestId:\s*"([^"]*)"', query))
                if named != "PR_7":
                    return self.send(200, {"data": None, "errors": [{"message": "Bad pull request"}]})
                state["draft"] = False
                return self.send(200, {"data": {"markPullRequestReadyForReview": {"clientMutationId": None}}})
            if "disablePullRequestAutoMerge(" in query:
                state["auto_merge"] = None
                return self.send(200, {"data": {"disablePullRequestAutoMerge": {"clientMutationId": None}}})
            if "reviewThreads" in query:
                firsts = [c for c in state["review_comments"] if not c.get("in_reply_to_id")]
                nodes = [{"id": "T_%d" % c["id"], "isResolved": bool(state["resolved"].get(str(c["id"]))),
                          "comments": {"nodes": [{"databaseId": c["id"]}]}} for c in firsts]
                return self.send(200, {"data": {"repository": {"pullRequest": {"reviewThreads": {
                    "nodes": nodes, "pageInfo": {"hasNextPage": False, "endCursor": None}}}}}})
            if "bodyHTML" in query:
                html = '<p><a href="%s"><img src="%s" alt="Screenshot"></a></p>' % (SIGNED, SIGNED)
                return self.send(200, {"data": {"repository": {"issueOrPullRequest": {
                    "bodyHTML": html, "comments": {"nodes": []}, "reviews": {"nodes": []}}}}})
            tid = str((b.get("variables") or {}).get("id", "")).replace("T_", "")
            if "unresolveReviewThread" in query:
                state["resolved"][tid] = False
            elif "resolveReviewThread" in query:
                state["resolved"][tid] = True
            return self.send(200, {"data": {"ok": {"thread": {"id": "T_" + tid}}}})
        if parts[:2] == ["notifications", "threads"]:
            # DELETE marks as done, PATCH as read; Rev only ever asks the first.
            if method != "DELETE" or len(parts) != 3:
                return self.send(405, {"message": "Method Not Allowed"})
            state["notifications"][parts[2]] = False
            return self.send(204, {})
        if parts[:3] == ["repos", "acme", "widgets"]:
            rest = parts[3:]
            state["next_id"] += 1
            nid = state["next_id"]
            if rest[:2] in (["issues", "comments"], ["pulls", "comments"]) and len(rest) == 3:
                cid = int(rest[2])
                lists = (list(state["issue_comments"].values()) if rest[0] == "issues"
                         else [state["review_comments"]])
                for comments in lists:
                    for c in comments:
                        if c["id"] == cid:
                            if method == "DELETE":
                                comments.remove(c)
                                return self.send(204, {})
                            c["body"] = b.get("body", c["body"])
                            return self.send(200, c)
                return self.send(404, {"message": "Not Found"})
            if rest[:3] == ["pulls", "7", "reviews"] and len(rest) == 4 and method == "PUT":
                r = next((r for r in state["reviews"] if r["id"] == int(rest[3])), None)
                if not r:
                    return self.send(404, {"message": "Not Found"})
                r["body"] = b.get("body", r["body"])
                return self.send(200, r)
            if rest[0] == "issues" and rest[2:3] == ["labels"]:
                n = int(rest[1])
                have = state["labels"].setdefault(n, [])
                if method == "POST":
                    for l in b.get("labels") or []:
                        if l not in REPO_LABELS:
                            return self.send(422, {"message": "Validation Failed"})
                        if l not in have:
                            have.append(l)
                elif method == "DELETE" and len(rest) == 4:
                    name = unquote(rest[3])
                    if name not in have:
                        return self.send(404, {"message": "Label does not exist"})
                    have.remove(name)
                return self.send(200, [{"name": l} for l in have])
            if rest[0] == "issues" and rest[2:] == ["assignees"]:
                n = int(rest[1])
                have = state["assignees"].setdefault(n, [])
                for a in b.get("assignees") or []:
                    if method == "POST" and a in ASSIGNABLE and a not in have:
                        have.append(a)
                    if method == "DELETE" and a in have:
                        have.remove(a)
                return self.send(201 if method == "POST" else 200, issue_json(n))
            if rest == ["pulls", "7", "update-branch"] and method == "PUT":
                if b.get("expected_head_sha") not in (None, HEAD):
                    return self.send(422, {"message": "expected head sha didn't match current head ref."})
                state["behind"] = False
                return self.send(202, {"message": "Updating pull request branch."})
            if rest == ["pulls"] and method == "POST":
                if not b.get("title") or not b.get("head") or not b.get("base"):
                    return self.send(422, {"message": "Validation Failed"})
                n = 8 + len(state["created"])
                state["created"][n] = {"title": b["title"], "body": b.get("body") or "",
                                       "head": b["head"], "base": b["base"],
                                       "draft": bool(b.get("draft"))}
                state["issue_comments"][n] = []
                return self.send(201, pull_json(n))
            if rest[0] == "issues" and rest[2:] == ["comments"]:
                c = {"id": nid, "node_id": "IC_%d" % nid, "user": user(ME), "created_at": iso(0),
                     "body": b.get("body", "")}
                state["issue_comments"].setdefault(int(rest[1]), []).append(c)
                if OUTBOX and c["body"] == "Lost answer":
                    return self.send(502, {"message": "Bad Gateway"})
                return self.send(201, c)
            if rest[0] == "issues" and len(rest) == 2 and method == "PATCH":
                n = int(rest[1])
                key = "pull_state" if rest[1] == "7" else "issue_state"
                state[key] = b.get("state", state[key])
                if "title" in b:
                    state["titles"][n] = b["title"]
                if "body" in b:
                    state["bodies"][n] = b["body"]
                return self.send(200, issue_json(n))
            if rest[:2] == ["pulls", "7"] and rest[2:3] == ["comments"] and rest[-1] == "replies":
                parent = next((c for c in state["review_comments"] if c["id"] == int(rest[3])), None)
                if not parent:
                    return self.send(404, {"message": "Not Found"})
                c = dict(parent, id=nid, node_id="PRRC_%d" % nid, user=user(ME), body=b.get("body", ""),
                         created_at=iso(0),
                         in_reply_to_id=parent.get("in_reply_to_id") or parent["id"])
                state["review_comments"].append(c)
                return self.send(201, c)
            if rest == ["pulls", "7", "reviews"]:
                if method != "POST":
                    return self.send(405, {"message": "Method Not Allowed"})
                comments = b.get("comments") or []
                if not comments and not b.get("body") and b.get("event") != "APPROVE":
                    return self.send(422, {"message": "Unprocessable Entity: the review is empty"})
                for c in comments:
                    side = c.get("side", "RIGHT")
                    start = c.get("start_line")
                    if ((c.get("path"), side, c.get("line")) not in DIFF_LINES or not c.get("body")
                            or (start is not None and (c.get("path"), c.get("start_side", side), start)
                                not in DIFF_LINES)):
                        return self.send(422, {"message": "Unprocessable Entity: pull_request_review_thread.line must be part of the diff"})
                ev = {"APPROVE": "APPROVED", "REQUEST_CHANGES": "CHANGES_REQUESTED"}.get(b.get("event"), "COMMENTED")
                r = {"id": nid, "node_id": "PRR_%d" % nid, "user": user(ME), "state": ev,
                     "submitted_at": iso(0),
                     "commit_id": HEAD, "body": b.get("body", "")}
                state["reviews"].append(r)
                for i, c in enumerate(b.get("comments") or []):
                    state["review_comments"].append({
                        "id": nid * 10 + i, "node_id": "PRRC_%d" % (nid * 10 + i),
                        "pull_request_review_id": nid, "user": user(ME),
                        "path": c.get("path"), "line": c.get("line"), "original_line": c.get("line"),
                        "start_line": c.get("start_line"), "side": c.get("side", "RIGHT"),
                        "commit_id": HEAD, "original_commit_id": HEAD, "created_at": iso(0),
                        "diff_hunk": "@@", "body": c.get("body", "")})
                return self.send(200, r)
            if rest == ["pulls", "7", "merge"]:
                if method != "PUT":
                    return self.send(405, {"message": "Method Not Allowed"})
                if state["draft"] or state["pull_state"] != "open":
                    return self.send(405, {"message": "Pull Request is not mergeable"})
                if b.get("merge_method") not in ("squash", "merge", "rebase"):
                    return self.send(422, {"message": "Invalid merge method"})
                state["pull_state"], state["merged"] = "closed", True
                return self.send(200, {"merged": True, "sha": HEAD})
        self.send(404, {"message": "Not Found"})

    def do_POST(self):
        self.change("POST")

    def do_PUT(self):
        self.change("PUT")

    def do_PATCH(self):
        self.change("PATCH")

    def do_DELETE(self):
        self.change("DELETE")


if __name__ == "__main__":
    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print("fake GitHub on http://127.0.0.1:%d (repository acme/widgets)" % PORT, flush=True)
    # For tests/run.sh: the port is held, by this server and no other.
    open(FIX + "/server.ready", "w").close()
    server.serve_forever()
