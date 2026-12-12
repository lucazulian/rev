// menus: the menu bar of macOS. An item names an action; most actions are a key the interface
// already hears, so choosing the item presses that key and the two cannot drift apart.
#include "app/app.h"

#include <string.h>

typedef struct MenuDef {
    u8 level;
    const char *title; // "-" is a separator
    const char *action;
    u32 mods, key; // the key the action presses; shown in the menu when it is a chord
} MenuDef;

static const MenuDef k_bar[] = {
    {0, REV_NAME, NULL, 0, 0},
    {1, "About " REV_NAME, "about", 0, 0},
    {1, "-", NULL, 0, 0},
    {1, "Settings", NULL, 0, 0},
    {2, "Open Settings", "open-settings", MOD_CMD, ','},
    {2, "Open Default Settings", "open-default-settings", 0, 0},
    {2, "Open Keymap", "open-keymap", 0, 0},
    {2, "Open Default Keymap", "open-default-keymap", 0, 0},
    {1, "Install Command Line Tool", "install-cli", 0, 0},
    {1, "-", NULL, 0, 0},
    {1, "Hide " REV_NAME, "native:hide", MOD_CMD, 'h'},
    {1, "Hide Others", "native:hide-others", MOD_CMD | MOD_ALT, 'h'},
    {1, "Show All", "native:show-all", 0, 0},
    {1, "-", NULL, 0, 0},
    {1, "Quit " REV_NAME, "quit", MOD_CMD, 'q'},

    {0, "File", NULL, 0, 0},
    {1, "New Tab", "new-tab", MOD_CMD, 't'},
    {1, "Open Local Repository\xe2\x80\xa6", "open-folder", MOD_CMD, 'o'},
    {1, "-", NULL, 0, 0},
    {1, "Close Tab", "close-tab", MOD_CMD, 'w'},
    {1, "Reopen Closed Tab", "reopen-tab", MOD_CMD | MOD_SHIFT, 't'},

    // The names of these four are the ones a system panel's text field understands.
    {0, "Edit", NULL, 0, 0},
    {1, "Cut", "cut", MOD_CMD, 'x'},
    {1, "Copy", "copy", MOD_CMD, 'c'},
    {1, "Paste", "paste", MOD_CMD, 'v'},
    {1, "Select All", "select-all", MOD_CMD, 'a'},

    {0, "View", NULL, 0, 0},
    {1, "Inbox", "inbox", MOD_CMD, '1'},
    {1, "Filter Inbox by Repository\xe2\x80\xa6", "filter", 0, 'f'},
    {1, "Refresh", "refresh", MOD_CMD, 'r'},
    {1, "Sync Status", "sync-status", 0, 0},
    {1, "-", NULL, 0, 0},
    {1, "Agent Panel", "agent", MOD_SHIFT, 'a'},
    {1, "-", NULL, 0, 0},
    {1, "Status Bar", "status-bar", 0, 0},
    {1, "Performance", "performance", 0, 0},
    {1, "Telemetry", "telemetry", 0, 0},
    {1, "-", NULL, 0, 0},
    {1, "Shortcut Hints", "hints", 0, '/'},
    {1, "-", NULL, 0, 0},
    {1, "Enter Full Screen", "native:fullscreen", MOD_CMD | MOD_CTRL, 'f'},

    {0, "Go", NULL, 0, 0},
    {1, "Back", "back", MOD_CMD, '['},
    {1, "Forward", "forward", MOD_CMD, ']'},
    {1, "-", NULL, 0, 0},
    {1, "Next Tab", "next-tab", MOD_CTRL, KEY_TAB},
    {1, "Previous Tab", "previous-tab", MOD_CTRL | MOD_SHIFT, KEY_TAB},
    {1, "-", NULL, 0, 0},
    {1, "Go to Section\xe2\x80\xa6", "goto", 0, 'g'},
    {1, "Search in Repository\xe2\x80\xa6", "search", MOD_CMD | MOD_SHIFT, 'f'},

    {0, "Window", NULL, 0, 0},
    {1, "Minimize", "native:minimize", MOD_CMD, 'm'},
    {1, "Zoom", "native:zoom", 0, 0},
    {1, "-", NULL, 0, 0},
    {1, "Bring All to Front", "native:front", 0, 0},

    {0, "Help", NULL, 0, 0},
    {1, "Shortcut Hints", "hints", 0, '/'},
};

static bool is(const char *action, const char *name) {
    return strcmp(action, name) == 0;
}

static bool has_repository(const Page *p) {
    return p && (p->kind == PG_ITEM || p->kind == PG_REPO || p->kind == PG_LOCAL);
}

// Asked by the system before it shows a menu, and before it takes a shortcut.
static bool menus_enabled(void *user, const char *action) {
    UNUSED(user);
    if (is(action, "quit")) return true;
    if (is(action, "cut") || is(action, "copy") || is(action, "paste") || is(action, "select-all"))
        return g.focus != 0;
    // The connection page has no tabs, and an open menu or dialog keeps the pages from hearing.
    if (!g.connected || g.overlay || !g.tabs.len) return false;
    const Tab *t = &g.tabs.items[g.tab];
    if (is(action, "back")) return t->pos > 0;
    if (is(action, "forward")) return t->pos + 1 < t->hist.len;
    if (is(action, "close-tab")) return g.tab > 0;
    if (is(action, "reopen-tab")) return g.closed.len > 0;
    if (is(action, "next-tab") || is(action, "previous-tab")) return g.tabs.len > 1;
    if (is(action, "goto")) return !g.focus && has_repository(page_cur());
    if (is(action, "search")) return has_repository(page_cur());
    if (is(action, "hints")) return !g.focus;
    if (is(action, "agent"))
        return !g.focus && page_cur() &&
               (page_cur()->kind == PG_ITEM || page_cur()->kind == PG_LOCAL);
    // The two panels hang above the status bar.
    if (is(action, "performance") || is(action, "telemetry")) return g.settings.status_bar;
    if (is(action, "filter")) return !g.focus && page_cur() && page_cur()->kind == PG_INBOX;
    return true;
}

void menus_install(void) {
    static MenuItem items[ARRAY_LEN(k_bar)];
    for (usize i = 0; i < ARRAY_LEN(k_bar); i++) {
        const MenuDef *d = &k_bar[i];
        // A key without Cmd or Ctrl is not given to the system: it would take the letter from
        // a text field.
        u32 key = d->key, mods = d->mods;
        // The key keymap.json gave the action, when it gave one.
        if (key && !(d->action && strncmp(d->action, "native:", 7) == 0))
            keymap_shown_anywhere(&key, &mods);
        bool chord = key && (mods & (MOD_CMD | MOD_CTRL)) != 0;
        items[i] = (MenuItem){.level = d->level,
                              .separator = d->title[0] == '-' && !d->title[1],
                              .title = d->title,
                              .action = d->action,
                              .mods = chord ? mods : 0,
                              .key = chord ? key : 0};
    }
    window_set_menus(g.window, items, (u32)ARRAY_LEN(items), menus_enabled, NULL);
}

// An item was chosen with the pointer. (Its shortcut, when typed, arrives as a key instead.)
void menus_action(const char *action) {
    if (!menus_enabled(NULL, action)) return;
    if (is(action, "quit")) {
        g.quit = true;
    } else if (is(action, "about")) {
        about_open();
    } else if (is(action, "open-settings")) {
        config_open(CFG_SETTINGS);
    } else if (is(action, "open-default-settings")) {
        config_open(CFG_DEFAULT_SETTINGS);
    } else if (is(action, "open-keymap")) {
        config_open(CFG_KEYMAP);
    } else if (is(action, "open-default-keymap")) {
        config_open(CFG_DEFAULT_KEYMAP);
    } else if (is(action, "sync-status")) {
        g.overlay = OV_SYNC;
    } else if (is(action, "status-bar")) {
        g.settings.status_bar = !g.settings.status_bar;
        settings_save();
    } else if (is(action, "performance")) {
        status_toggle(false);
    } else if (is(action, "telemetry")) {
        status_toggle(true);
    } else if (is(action, "install-cli")) {
        char where[1024], error[300];
        if (cli_install(where, sizeof where, error, sizeof error))
            ui_toast("Installed: %s", where);
        else
            ui_toast("Could not install: %s", error);
    } else {
        for (usize i = 0; i < ARRAY_LEN(k_bar); i++)
            if (k_bar[i].action && k_bar[i].key && is(k_bar[i].action, action)) {
                app_key(k_bar[i].key, k_bar[i].mods);
                break;
            }
    }
    g.dirty = true;
}
