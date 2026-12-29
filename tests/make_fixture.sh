#!/bin/sh
# Builds what the tests run against: a "remote" bare repository with a pull request, and a
# local worktree with uncommitted changes. Usage: make_fixture.sh <dir>
set -e
FIX=${1:?usage: make_fixture.sh <dir>}
rm -rf "$FIX"
mkdir -p "$FIX/remotes/acme" "$FIX/data"
W="$FIX/work"
git init -q -b main "$W"
cd "$W"
git config user.name "Ada Lovelace"
git config user.email ada@example.com
# The person's own git settings must not reach the fixture's commits.
git config commit.gpgsign false
git config core.hooksPath /dev/null
mkdir -p src docs
cat > README.md <<'T'
# Widgets

A small library of **widgets**.

## Building

```sh
make
```

- fast
- small
T
cat > src/widget.c <<'T'
#include "widget.h"

#include <stdio.h>
#include <stdlib.h>

// A widget has a name and a size.
Widget *widget_new(const char *name, int size) {
    Widget *w = malloc(sizeof *w);
    w->name = name;
    w->size = size;
    return w;
}

void widget_print(const Widget *w) {
    printf("%s: %d\n", w->name, w->size);
}

int widget_area(const Widget *w) {
    return w->size * w->size;
}

void widget_free(Widget *w) {
    free(w);
}
T
cat > src/widget.h <<'T'
#ifndef WIDGET_H
#define WIDGET_H

typedef struct Widget {
    const char *name;
    int size;
} Widget;

Widget *widget_new(const char *name, int size);
void widget_print(const Widget *w);
int widget_area(const Widget *w);
void widget_free(Widget *w);

#endif
T
cat > src/main.c <<'T'
#include "widget.h"

int main(void) {
    Widget *w = widget_new("gear", 3);
    widget_print(w);
    widget_free(w);
    return 0;
}
T
printf 'all:\n\tcc -o widgets src/*.c\n' > Makefile
echo "Notes about widgets." > docs/notes.md
git add -A && git commit -q -m "Start the widgets library"
git checkout -q -b feature/scale
cat > src/widget.c <<'T'
#include "widget.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A widget has a name and a size.
Widget *widget_new(const char *name, int size) {
    Widget *w = malloc(sizeof *w);
    if (!w) return NULL;
    w->name = strdup(name);
    w->size = size;
    return w;
}

void widget_print(const Widget *w) {
    printf("%s: %d\n", w->name, w->size);
}

int widget_area(const Widget *w) {
    return w->size * w->size;
}

void widget_scale(Widget *w, int factor) {
    w->size = w->size * factor;
}

void widget_free(Widget *w) {
    free((void *)w->name);
    free(w);
}
T
awk '/^void widget_free/{print "void widget_scale(Widget *w, int factor);"} {print}' src/widget.h > src/widget.h.new && mv src/widget.h.new src/widget.h
git commit -q -am "Own the name, add widget_scale"
cat > src/main.c <<'T'
#include "widget.h"

int main(void) {
    Widget *w = widget_new("gear", 3);
    if (!w) return 1;
    widget_scale(w, 2);
    widget_print(w);
    widget_free(w);
    return 0;
}
T
echo "Scaling multiplies the size." >> docs/notes.md
git commit -q -am "Scale the gear in main"
git checkout -q main
git clone -q --bare "$W" "$FIX/remotes/acme/widgets.git"
git -C "$FIX/remotes/acme/widgets.git" update-ref refs/pull/7/head refs/heads/feature/scale
# The local worktree: on a branch, with committed and uncommitted changes.
git checkout -q -b local-work
cat >> src/widget.c <<'T'

int widget_perimeter(const Widget *w) {
    return 4 * w->size;
}
T
git commit -q -am "Add widget_perimeter"
sed -i.bak 's/"gear", 3/"cog", 5/' src/main.c && rm src/main.c.bak
echo "int widget_perimeter(const Widget *w);" > src/extra.h
echo "fixture ready in $FIX"
