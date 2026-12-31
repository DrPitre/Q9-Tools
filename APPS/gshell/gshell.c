/* GShell, a graphical shell for native WINMAN window paths. */
#include <ctype.h>
#include <dir.h>
#include <q9errno.h>
#include <modes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <UNIX/stat.h>
#include <programs/user.h>
#include <q9device_info.h>
#include <q9io_abi.h>
#include <q9path_info.h>

enum { LIST_TOP = 44, ROW_HEIGHT = 15, GRID_LEFT = 65, DRIVE_ROWS_TOP = 42, PATH_SIZE = 256, DOUBLE_CLICK_TICKS = 40 };
enum { DESKTOP, PANEL, ROW_ALT, SELECTED, INK, MUTED, ACCENT, GOLD, LINE };
enum { UNKNOWN, FOLDER, FILE_ENTRY, INACCESSIBLE };
enum { NORMAL, PASTE_NAME, RENAME_NAME, NEW_FOLDER, CONFIRM_DELETE, RUN_PROGRAM, RUN_ARGS };
enum { COPY, MOVE, PASTE, RENAME, DELETE, MKDIR, SHELL, RUN,
       OPEN, REFRESH, HIDDEN, RELOAD, UP, VOLUMES, HOME, APPS, LAYOUT };
enum { MENU_NONE = -1, MENU_FILE = 0, MENU_GO, MENU_VIEW, MENU_ROW = 15, MENU_TOP = 23 };
enum { TILE_WIDTH = 80, TILE_HEIGHT = 40, DRIVE_HEIGHT = 27, SCROLL_MARGIN = 15 };

struct menu_item {
    const char *label;
    unsigned action;
};

static const struct menu_item file_items[] = {
    {"Open", OPEN}, {"Copy", COPY}, {"Move", MOVE}, {"Paste", PASTE},
    {"Rename", RENAME}, {"Delete", DELETE}, {"New folder", MKDIR},
    {"Run program", RUN}, {"Shell", SHELL}
};
static const struct menu_item view_items[] = {
    {"Details", LAYOUT}, {"Refresh", REFRESH}, {"Show hidden", HIDDEN}, {"Reload associations", RELOAD}
};
static const struct menu_item go_items[] = {
    {"Parent folder", UP}, {"Drives", VOLUMES}, {"Home", HOME}, {"Applications", APPS}
};
static const struct {
    const char *label;
    unsigned x, width, count;
    const struct menu_item *items;
} menus[] = {
    {"Files", 8, 116, sizeof file_items / sizeof file_items[0], file_items},
    {"Disk", 60, 124, sizeof go_items / sizeof go_items[0], go_items},
    {"View", 112, 172, sizeof view_items / sizeof view_items[0], view_items}
};

struct entry {
    char name[Q9_DIR_NAME_MAX];
    unsigned kind;
};

struct listing {
    struct entry *entries;
    size_t count, capacity;
};

static struct listing list, drives;
static size_t selected, first, drive_selected, drive_first;
static unsigned canvas_width = 320, canvas_height = 200, requested_mode;
static int fixed_canvas;
static int details;

static unsigned content_bottom(void) { return canvas_height - 34; }
static unsigned page_rows(void)
{
    return (content_bottom() - LIST_TOP) / (details ? ROW_HEIGHT : TILE_HEIGHT);
}
static unsigned columns(void) { return details ? 1 : (canvas_width - GRID_LEFT - SCROLL_MARGIN) / TILE_WIDTH; }
static unsigned page_size(void) { return columns() * page_rows(); }
static unsigned drive_rows(void) { return (content_bottom() - DRIVE_ROWS_TOP) / DRIVE_HEIGHT; }
static char directory[PATH_SIZE], status[80];
static int dialog, menu = MENU_NONE;
static unsigned menu_row;
#include "associations.h"
static struct {
    char path[PATH_SIZE];
    int move;
} clipboard;
static char edit_name[PATH_SIZE], edit_source[PATH_SIZE];
static unsigned edit_length, edit_kind;
static uint8_t commands[4096];
static unsigned used;
static uint32_t mouse_sequence, mouse_wheel, last_click;
static int pending_click;
static int failed, volumes, show_hidden, quit, canvas, keyboard_escape;
static unsigned children;
static uint32_t native_text;

static int write_window(const void *data, unsigned n)
{
    return call3(Q9A_I_WRITE, 1, (uintptr_t)data, n).value == n;
}

static void flush(void)
{
    if (used && !failed)
        failed = !write_window(commands, used);
    used = 0;
}

static void command(const uint8_t *data, unsigned n)
{
    if (n > sizeof(commands) - used)
        flush();
    memcpy(commands + used, data, n);
    used += n;
}

static void rect(unsigned x, unsigned y, unsigned w, unsigned h, unsigned color)
{
    unsigned right = x + w - 1, bottom = y + h - 1;
    if (fixed_canvas) {
        const uint8_t code[] = {27, 0x77, x >> 8, x, y >> 8, y, right >> 8, right,
                                bottom >> 8, bottom, color};
        command(code, sizeof code);
    } else {
        const uint8_t code[] = {27, 0x77, x >> 8, x, y, right >> 8, right, bottom, color};
        command(code, sizeof code);
    }
}

static void label(unsigned x, unsigned y, const char *name, unsigned limit, unsigned color)
{
    int native = native_text && canvas_width == 320;
    while (*name && limit--) {
        unsigned ch = (unsigned char)*name++;
        if (ch < 32 || ch >= 127)
            ch = '?';
        if (fixed_canvas) {
            const uint8_t code[] = {27, 0x7b, x >> 8, x, y >> 8, y, ch, color};
            command(code, sizeof code);
        } else {
            const uint8_t code[] = {27, native ? 0x67 : 0x7b, x >> 8, x,
                                    native ? y - 2 : y, ch, color};
            command(code, sizeof code);
        }
        x += 8;
    }
}

static void button(unsigned x, unsigned y, unsigned w, const char *title, unsigned active)
{
    rect(x, y, w, 16, active ? ACCENT : PANEL);
    label(x + 5, y + 4, title, (w - 5) / 8, INK);
}

static int append(struct listing *out, const char *name, unsigned kind)
{
    if (out->count == out->capacity) {
        size_t limit = SIZE_MAX / sizeof(*out->entries);
        if (out->capacity > limit / 2)
            return 0;
        size_t capacity = out->capacity ? out->capacity * 2 : 32;
        struct entry *entries = realloc(out->entries, capacity * sizeof(*entries));
        if (!entries)
            return 0;
        out->entries = entries;
        out->capacity = capacity;
    }
    struct entry *entry = &out->entries[out->count++];
    snprintf(entry->name, sizeof entry->name, "%s", name);
    entry->kind = kind;
    return 1;
}

static int by_name(const void *a, const void *b)
{
    return strcmp(((const struct entry *)a)->name, ((const struct entry *)b)->name);
}

static void display_list(struct listing next)
{
    if (next.count > 1)
        qsort(next.entries, next.count, sizeof(*next.entries), by_name);
    free(list.entries);
    list = next;
    volumes = 0;
    first = selected = 0;
    status[0] = 0;
}

static int open_directory(const char *path)
{
    DIR *dir = opendir(path);
    if (!dir) {
        strcpy(status, "Could not open folder");
        return 0;
    }
    struct listing next = {0};
    struct direct *record;
    while ((record = readdir(dir))) {
        const char *name = record->d_name;
        if ((!show_hidden && name[0] == '.') || !strcmp(name, ".") || !strcmp(name, "..") ||
            strchr(name, '/'))
            continue;
        if (!append(&next, name, UNKNOWN)) {
            strcpy(status, "Not enough memory for folder");
            closedir(dir);
            free(next.entries);
            return 0;
        }
    }
    closedir(dir);
    struct { char data[PATH_SIZE], execution[PATH_SIZE]; } paths;
    if (_os_chgdir(path, FAM_READ) ||
        call(Q9A_DIRECTORIES, (uintptr_t)&paths, 0).value < 0) {
        strcpy(status, "Could not change folder");
        free(next.entries);
        return 0;
    }
    strcpy(directory, paths.data);
    display_list(next);
    return 1;
}

static void refresh_drives(void)
{
    struct listing next = {0};
    int ok = append(&next, "/dd", FOLDER);
    struct q9a_device_info device;
    int64_t cursor = 0;
    while (ok && (cursor = call(Q9A_DEVICE, cursor, (uintptr_t)&device).value) > 0) {
        const char *leaf = device.name + (device.name[0] == '/');
        if (device.selector || !strcmp(leaf, "dd"))
            continue;
        if (strcmp(device.manager, "fatfm") && strcmp(device.manager, "rbf") &&
            strcmp(device.manager, "rfm") && strcmp(device.manager, "dhfmgr"))
            continue;
        char name[sizeof device.name + 1];
        snprintf(name, sizeof name, "/%s", leaf);
        ok = append(&next, name, FOLDER);
    }
    if (!ok) {
        free(next.entries);
        strcpy(status, "Not enough memory for volumes");
        return;
    }
    if (next.count > 1)
        qsort(next.entries, next.count, sizeof(*next.entries), by_name);
    free(drives.entries);
    drives = next;
    if (drive_selected >= drives.count) drive_selected = 0;
    drive_first = drive_selected / drive_rows() * drive_rows();
}

static void open_volumes(void)
{
    refresh_drives();
    volumes = 1;
}

static int child_path(char path[PATH_SIZE], const char *name)
{
    size_t n = strlen(directory);
    const char *separator = n && directory[n-1] == '/' ? "" : "/";
    int length = snprintf(path, PATH_SIZE, "%s%s%s", directory, separator, name);
    return length >= 0 && length < PATH_SIZE;
}

static int entry_path(char path[PATH_SIZE], const struct entry *entry)
{
    return child_path(path, entry->name);
}

static unsigned kind(struct entry *entry)
{
    if (entry->kind == UNKNOWN) {
        struct stat info;
        entry->kind = stat(entry->name, &info) ? INACCESSIBLE :
                      (info.st_mode & S_IFDIR) ? FOLDER : FILE_ENTRY;
    }
    return entry->kind;
}

static void draw_dialog(void)
{
    rect(24, 48, 272, 112, DESKTOP);
    rect(25, 49, 270, 110, PANEL);
    const char *title = dialog == PASTE_NAME ? (clipboard.move ? "Move here as" : "Copy here as") :
                        dialog == RENAME_NAME ? "Rename to" :
                        dialog == NEW_FOLDER ? "New folder name" :
                        dialog == RUN_PROGRAM ? "Program name or path" :
                        dialog == RUN_ARGS ? "Program arguments" : "Permanently delete?";
    label(34, 56, title, 31, INK);
    rect(34, 76, 252, 24, DESKTOP);
    unsigned start = edit_length > 29 ? edit_length - 29 : 0;
    label(40, 84, edit_name + start, 29, INK);
    if (dialog != CONFIRM_DELETE)
        rect(40 + (edit_length - start) * 8, 95, 6, 1, ACCENT);
    label(34, 108, dialog == CONFIRM_DELETE && edit_kind == FOLDER ?
          "Only empty folders can be deleted" : dialog == CONFIRM_DELETE ? "This cannot be undone" :
          dialog == RUN_ARGS ? "Enter to run   Esc to cancel" :
          "Enter to confirm   Esc to cancel", 31, MUTED);
    button(34, 131, 78, "Cancel", 0);
    button(210, 131, 76, dialog == CONFIRM_DELETE ? "Delete" : "OK", 1);
}

static void draw_drives(void)
{
    rect(6, 26, 52, content_bottom() - 26, ROW_ALT);
    rect(57, 26, 1, content_bottom() - 26, LINE);
    for (unsigned i = 0; i < drive_rows() && drive_first + i < drives.count; ++i) {
        size_t index = drive_first + i;
        unsigned y = DRIVE_ROWS_TOP + i * DRIVE_HEIGHT;
        const char *name = drives.entries[index].name;
        size_t n = strlen(name);
        if (n > 6) n = 6;
        int current = volumes ? index == drive_selected :
                      !strncmp(name, directory, strlen(name)) &&
                      (!directory[strlen(name)] || directory[strlen(name)] == '/');
        if (current) {
            rect(8, y, 48, DRIVE_HEIGHT - 1, SELECTED);
            rect(8, y, 48, 1, ACCENT);
        }
        rect(19, y + 2, 26, 11, INK);
        rect(21, y + 4, 22, 6, PANEL);
        rect(23, y + 6, 11, 2, LINE);
        rect(39, y + 7, 3, 2, current ? ACCENT : MUTED);
        label(6 + (52 - n * 8) / 2, y + 14, name, n, current ? PANEL : INK);
    }
}

static void draw_grid(void)
{
    for (unsigned i = 0; i < page_size() && first + i < list.count; ++i) {
        unsigned x = GRID_LEFT + i % columns() * TILE_WIDTH;
        unsigned y = LIST_TOP + i / columns() * TILE_HEIGHT;
        struct entry *entry = &list.entries[first + i];
        int chosen = !volumes && first + i == selected;
        unsigned ink = chosen ? PANEL : INK;
        if (chosen) rect(x + 2, y + 1, TILE_WIDTH - 4, TILE_HEIGHT - 2, SELECTED);
        if (kind(entry) == FOLDER) {
            rect(x + 28, y + 7, 26, 17, INK);
            rect(x + 29, y + 5, 10, 4, INK);
            rect(x + 30, y + 6, 8, 2, PANEL);
            rect(x + 27, y + 10, 25, 13, LINE);
            rect(x + 27, y + 11, 24, 11, GOLD);
            rect(x + 27, y + 10, 23, 1, PANEL);
        } else if (association_for(entry->name)) {
            rect(x + 29, y + 5, 24, 19, INK);
            rect(x + 31, y + 7, 20, 15, ACCENT);
            rect(x + 34, y + 11, 14, 2, INK);
            rect(x + 34, y + 16, 11, 2, INK);
        } else {
            rect(x + 33, y + 5, 16, 19, INK);
            rect(x + 34, y + 6, 14, 17, PANEL);
            rect(x + 34, y + 5, 10, 1, LINE);
            rect(x + 36, y + 12, 10, 1, LINE);
            rect(x + 36, y + 16, 10, 1, LINE);
        }
        size_t n = strlen(entry->name);
        if (n > 9) n = 9;
        label(x + (TILE_WIDTH - n * 8) / 2, y + 27, entry->name, n, ink);
    }
}

static void draw_menu(void)
{
    unsigned x = menus[menu].x, width = menus[menu].width;
    rect(x, MENU_TOP, width, menus[menu].count * MENU_ROW + 2, LINE);
    for (unsigned i = 0; i < menus[menu].count; ++i) {
        unsigned y = MENU_TOP + 1 + i * MENU_ROW;
        const struct menu_item *item = &menus[menu].items[i];
        const char *text = item->action == HIDDEN && show_hidden ? "Hide hidden" :
                           item->action == LAYOUT && details ? "Icons" : item->label;
        rect(x + 1, y, width - 2, MENU_ROW, i == menu_row ? SELECTED : PANEL);
        label(x + 6, y + 3, text, (width - 7) / 8, i == menu_row ? PANEL : INK);
    }
}

static unsigned scroll_top(void)
{
    size_t pages = (list.count - 1) / page_size();
    return LIST_TOP + 9 + (first / page_size()) * (content_bottom() - LIST_TOP - 32) / pages;
}

static void draw(void)
{
    if (native_text && !fixed_canvas)
        command((const uint8_t *)"\033\146", 2);
    rect(0, 0, canvas_width, canvas_height, DESKTOP);
    rect(0, 0, canvas_width, 23, ROW_ALT);
    for (unsigned i = 0; i < sizeof menus / sizeof menus[0]; ++i)
        button(menus[i].x, 6, 46, menus[i].label, menu == (int)i);
    rect(0, MENU_TOP - 1, canvas_width, 1, LINE);
    draw_drives();
    rect(GRID_LEFT - 2, 26, canvas_width - GRID_LEFT - 6, content_bottom() - 26, LINE);
    rect(GRID_LEFT, 27, canvas_width - GRID_LEFT - 9, content_bottom() - 29, PANEL);
    rect(GRID_LEFT, 27, canvas_width - GRID_LEFT - 9, 15, SELECTED);
    rect(GRID_LEFT + 3, 29, 21, 11, ROW_ALT);
    label(GRID_LEFT + 6, 31, "Up", 2, INK);
    unsigned limit = (canvas_width - GRID_LEFT - 40) / 8;
    size_t n = strlen(directory);
    const char *path = n > limit ? directory + n - limit : directory;
    label(GRID_LEFT + 28, 31, path, limit, PANEL);
    if (!list.count)
        label(GRID_LEFT + 8, LIST_TOP + 8, "Empty folder", limit, MUTED);
    else if (!details)
        draw_grid();
    else {
        for (unsigned row = 0; row < page_rows() && first + row < list.count; ++row) {
            size_t i = first + row;
            struct entry *entry = &list.entries[i];
            unsigned y = LIST_TOP + row * ROW_HEIGHT;
            unsigned active = !volumes && i == selected;
            rect(GRID_LEFT, y, canvas_width - GRID_LEFT - SCROLL_MARGIN, ROW_HEIGHT,
                 active ? SELECTED : row & 1 ? ROW_ALT : PANEL);
            label(GRID_LEFT + 4, y + 3, kind(entry) == FOLDER ? "Dir" : "File", 4,
                  active ? PANEL : MUTED);
            label(GRID_LEFT + 43, y + 3, entry->name, limit - 2, active ? PANEL : INK);
        }
    }
    if (list.count > page_size()) {
        unsigned x = canvas_width - SCROLL_MARGIN;
        rect(x, LIST_TOP, 8, content_bottom() - LIST_TOP, ROW_ALT);
        rect(x, LIST_TOP, 8, 9, LINE);
        rect(x, content_bottom() - 9, 8, 9, LINE);
        label(x, LIST_TOP + 1, "^", 1, PANEL);
        label(x, content_bottom() - 8, "v", 1, PANEL);
        rect(x + 1, scroll_top(), 6, 14, SELECTED);
    }
    unsigned footer = content_bottom() + 2;
    if (drives.count > drive_rows()) {
        button(6, footer, 24, "-", 0);
        button(33, footer, 25, "+", 0);
    }
    button(GRID_LEFT, footer, 54, "Prev", 0);
    button(GRID_LEFT + 60, footer, 54, "Next", 0);
    char count[32];
    snprintf(count, sizeof count, "%lu/%lu", (unsigned long)(list.count ? selected + 1 : 0),
             (unsigned long)list.count);
    label(GRID_LEFT + 123, footer + 4, count, 7, MUTED);
    if (list.count)
        button(canvas_width - 61, footer, 53, "Open", 1);
    const char *footer_text = status[0] ? status : volumes && drives.count ? drives.entries[drive_selected].name :
                              list.count ? list.entries[selected].name : "";
    label(8, canvas_height - 13, footer_text, (canvas_width - 16) / 8, INK);
    if (menu != MENU_NONE) draw_menu();
    else if (dialog != NORMAL) draw_dialog();
    command((const uint8_t *)"\033\172", 2);
    flush();
}

static void select_entry(size_t i)
{
    if (!list.count)
        return;
    selected = i < list.count ? i : list.count - 1;
    first = selected / page_size() * page_size();
    status[0] = 0;
}

static void parent(void)
{
    const char *slash = strrchr(directory, '/');
    if (volumes || slash == directory)
        open_volumes();
    else
        open_directory("..");
}

static int mouse_position(struct q9a_canvas_mouse *mouse)
{
    return call4(Q9A_I_GETSTT, 1, Q9A_SS_CANVAS_MOUSE, (uintptr_t)mouse, sizeof(*mouse)).value >= 0;
}

static uint32_t read_wheel(void)
{
    struct q9a_mouse_state mouse;
    return call4(Q9A_I_GETSTT, 1, Q9A_SS_MOUSE, (uintptr_t)&mouse, sizeof mouse).value < 0 ?
           mouse_wheel : mouse.wheel;
}

static unsigned preferred_mode(void)
{
    int64_t size = call(Q9A_I_GETSTT, 1, Q9A_SS_WSIZE).value;
    return size > 0 && ((uint32_t)size & 0xffffU) >= 58 && ((uint32_t)size >> 16) >= 18 ? 3 : 1;
}

static int read_canvas_size(uint32_t *size)
{
    return call4(Q9A_I_GETSTT, 1, Q9A_SS_CANVAS_SIZE,
                 (uintptr_t)size, sizeof(*size)).value >= 0;
}

static int begin_canvas(void)
{
    static const uint32_t colors[] = {
        0xbfc9bb, 0xf5efdb, 0xd5dfce, 0x284e62, 0x192e3c, 0x4b6466, 0x68bcad, 0xeab36b, 0x75898a
    };
    const uint8_t viewport_mode[] = {27, 0x71, Q9A_CANVAS_VIEWPORT_MODE};
    if (!write_window(viewport_mode, sizeof viewport_mode))
        return 0;
    uint32_t dimensions = 0;
    fixed_canvas = read_canvas_size(&dimensions) && (dimensions & Q9A_CANVAS_FIXED);
    if (fixed_canvas) {
        canvas_width = dimensions & 0xffffU;
        canvas_height = (dimensions & ~Q9A_CANVAS_FIXED) >> 16;
    } else {
        requested_mode = preferred_mode();
        const uint8_t mode[] = {27, 0x71, requested_mode};
        if (!write_window(mode, sizeof mode))
            return 0;
        int wide = requested_mode == 3 && read_canvas_size(&dimensions) &&
                   dimensions == (640U | (240U << 16));
        if (requested_mode == 3 && !wide && !write_window("\033\161\001", 3))
            return 0;
        canvas_width = wide ? 640 : 320;
        canvas_height = wide ? 240 : 200;
    }
    first = selected / page_size() * page_size();
    drive_first = drive_selected / drive_rows() * drive_rows();
    canvas = 1;
    if (!write_window("\033\157GShell\0\0\0\0\0\0", 14))
        return 0;
    struct q9a_canvas_mouse mouse;
    if (!mouse_position(&mouse))
        return 0;
    mouse_sequence = mouse.sequence;
    mouse_wheel = read_wheel();
    for (unsigned i = 0; i < sizeof colors / sizeof colors[0]; i++) {
        uint32_t rgb = colors[i];
        const uint8_t code[] = {27, 0x72, i, rgb >> 16, rgb >> 8, rgb};
        command(code, sizeof code);
    }
    return 1;
}

static int read_key(void)
{
    int64_t ready = call(Q9A_I_GETSTT, 0, Q9A_SS_READY).value;
    if (ready == -246 || ready == 0)
        return -1;
    uint8_t key;
    if (ready < 0 || call3(Q9A_I_READ, 0, (uintptr_t)&key, 1).value != 1) {
        failed = 1;
        return -1;
    }
    return key;
}

static void signal_handler(uint32_t signal, uint32_t data);

static char *quote_arg(char *out, const char *arg)
{
    *out++ = '"';
    for (; *arg; ++arg) {
        if (*arg == '"' || *arg == '\\')
            *out++ = '\\';
        *out++ = *arg;
    }
    *out++ = '"';
    *out = 0;
    return out;
}

/* The launcher keeps the new window open long enough to read command output. */
static int run_window(const char *path, const char *arguments)
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    char title[14] = {27, 0x6f};
    size_t n = strlen(name);
    memcpy(title + 2, name, n < 12 ? n : 12);
    if (intercept(signal_handler).value < 0 || !write_window(title, sizeof title) ||
        !write_window("\033\041", 2))
        return 1;

    struct result child = fork_program_paths(path, arguments, 3);
    if (child.value < 0) {
        printf("\r\nCould not run program (%ld).", (long)-child.value);
    } else {
        struct wait_result result;
        do {
            result = wait_for((uint32_t)child.value, 0);
        } while (!result.pid && !quit);
        if (quit) {
            if (!result.pid)
                call(Q9A_SEND, child.value, Q9A_S_QUIT);
            return 0;
        }
        if (result.pid < 0)
            printf("\r\nWait failed (%ld).", (long)-result.pid);
        else if (result.status)
            printf("\r\nProgram exited (%lu).", (unsigned long)result.status);
        else
            printf("\r\nProgram finished.");
    }
    puts(" Press Enter to close.\r");
    fflush(stdout);
    while (!quit && !failed) {
        int key = read_key();
        if (key == '\r' || key == '\n')
            break;
        if (key < 0)
            call(Q9A_SLEEP, 3, 0);
    }
    return failed;
}

static void launch(const char *path, const char *arguments)
{
    char params[PATH_SIZE * 6 + 32] = "--run-window ";
    if (strchr(path, '\r') || strchr(arguments, '\r')) {
        strcpy(status, "Cannot pass a carriage return to a program");
        return;
    }
    char *out = quote_arg(params + strlen(params), path);
    *out++ = ' ';
    quote_arg(out, arguments);

    int64_t window = call(Q9A_I_OPEN, (uintptr_t)"/w", FAM_READ | FAM_WRITE).value;
    if (window < 0) {
        snprintf(status, sizeof status, "Could not open a new window (%ld)", (long)-window);
        return;
    }

    int64_t saved[3];
    unsigned count = 0, redirected = 0;
    int64_t result = 0;
    for (; count < 3; ++count) {
        saved[count] = call(Q9A_I_DUP, count, 0).value;
        if (saved[count] < 0) {
            result = saved[count];
            break;
        }
    }
    while (!result && redirected < 3) {
        unsigned fd = redirected++;
        call(Q9A_I_CLOSE, fd, 0);
        int64_t copy = call(Q9A_I_DUP, window, 0).value;
        if (copy < 0)
            result = copy;
    }
    if (!result)
        result = fork_program_paths("gshell", params, 3).value;
    for (unsigned fd = 0; fd < redirected; ++fd) {
        call(Q9A_I_CLOSE, fd, 0);
        if (call(Q9A_I_DUP, saved[fd], 0).value != fd)
            failed = 1;
    }
    while (count)
        call(Q9A_I_CLOSE, saved[--count], 0);
    call(Q9A_I_CLOSE, window, 0);

    if (result > 0) {
        ++children;
        strcpy(status, "Opened in a new window");
    } else {
        snprintf(status, sizeof status, "Could not run program (%ld)", (long)-result);
    }
}

static void begin_edit(int mode, const char *initial);

static void run_with_arguments(const char *path)
{
    strcpy(edit_source, path);
    begin_edit(RUN_ARGS, "");
}

static void activate(void)
{
    if (volumes) {
        if (drives.count) open_directory(drives.entries[drive_selected].name);
        return;
    }
    if (!list.count)
        return;
    struct entry *entry = &list.entries[selected];
    unsigned type = kind(entry);
    char path[PATH_SIZE];
    if (type == INACCESSIBLE) {
        strcpy(status, "Entry is unavailable");
    } else if (!entry_path(path, entry)) {
        strcpy(status, "Path is too long");
    } else if (type == FOLDER) {
        open_directory(path);
    } else {
        const struct association *item = association_for(path);
        if (!item) {
            run_with_arguments(path);
        } else if (strchr(path, '\r')) {
            strcpy(status, "Cannot pass this filename to a program");
        } else if (!item->quoted) {
            launch(item->handler, path);
        } else {
            char argument[PATH_SIZE * 2 + 2];
            quote_arg(argument, path);
            launch(item->handler, argument);
        }
    }
}

static void refresh(void)
{
    refresh_drives();
    open_directory(".");
}

static void toggle_hidden(void)
{
    show_hidden = !show_hidden;
    if (!open_directory("."))
        show_hidden = !show_hidden;
}

static void page(int forward)
{
    if (!list.count)
        return;
    unsigned count = page_size();
    size_t row = selected - first;
    if (forward) {
        if (list.count - first <= count)
            return;
        first += count;
    } else {
        first = first >= count ? first - count : 0;
    }
    select_entry(first + row);
}

/* An exclusive destination prevents overwrites even after a collision
 * with a second process. Keep the source locked until the readback succeeds. */
static int64_t read_chunk(path_id path, uint8_t *buffer, unsigned size)
{
    unsigned used = 0;
    while (used < size) {
        int64_t n = call3(Q9A_I_READ, path, (uintptr_t)(buffer + used), size - used).value;
        if (n == -Q9_ERR_EOF || !n) break;
        if (n < 0) return n;
        used += (unsigned)n;
    }
    return used;
}

static const char *transfer_file(const char *destination)
{
    const char *source = clipboard.path;
    int64_t input = call(Q9A_I_OPEN, (uintptr_t)source, FAM_READ | FAM_SHARE).value;
    if (input < 0) return "Could not open source file";
    int64_t output = call4(Q9A_I_CREATE, (uintptr_t)destination,
                           FAM_READ | FAM_WRITE | FAM_SHARE | Q9A_MODE_EXCL, 0x333, 0).value;
    if (output < 0) {
        (void)call(Q9A_I_CLOSE, input, 0);
        return output == -Q9_ERR_CEF ? "A file with that name already exists" : "Could not create destination";
    }
    uint8_t bytes[1024], check[1024];
    int64_t n = 0;
    const char *error = NULL;
    while (!quit && (n = read_chunk(input, bytes, sizeof bytes)) > 0) {
        unsigned written = 0;
        while (written < (unsigned)n) {
            int64_t count = call3(Q9A_I_WRITE, output, (uintptr_t)(bytes + written),
                                  (unsigned)n - written).value;
            if (count <= 0) { error = "Could not write destination"; break; }
            written += (unsigned)count;
        }
        if (error) break;
    }
    if (!quit && !error && n < 0) error = "Could not read source";
    if (!quit && !error && (call(Q9A_I_SEEK, input, 0).value || call(Q9A_I_SEEK, output, 0).value))
        error = "Could not verify destination";
    while (!quit && !error) {
        n = read_chunk(input, bytes, sizeof bytes);
        int64_t copied = read_chunk(output, check, sizeof check);
        if (n < 0 || n != copied || memcmp(bytes, check, (size_t)n))
            error = "Copy readback failed";
        if (n <= 0) break;
    }
    if (call(Q9A_I_CLOSE, output, 0).value && !error) error = "Could not save destination";
    if (call(Q9A_I_CLOSE, input, 0).value && !error) error = "Could not close source";
    if (quit || error) {
        if (call(Q9A_I_DELETE, (uintptr_t)destination, 0).value) return "Transfer failed; check destination";
        return error ? error : "Transfer canceled";
    }
    if (!clipboard.move) return "File copied";
    if (call(Q9A_I_DELETE, (uintptr_t)source, 0).value) return "Copied; original could not be removed";
    clipboard.path[0] = 0;
    return "File moved";
}

static int valid_leaf(const char *name, unsigned length)
{
    if (!length || name[0] == ' ' || name[length-1] == '.' || name[length-1] == ' ')
        return 0;
    for (unsigned i = 0; i < length; ++i)
        if (name[i] < 32 || name[i] > 126 || strchr("/\\:*?\"<>|", name[i])) return 0;
    return 1;
}

static void begin_edit(int mode, const char *initial)
{
    keyboard_escape = 0;
    dialog = mode;
    snprintf(edit_name, sizeof edit_name, "%s", initial);
    edit_length = strlen(edit_name);
}

static void confirm_edit(void)
{
    const char *message;
    char destination[PATH_SIZE];
    if (dialog == RUN_PROGRAM) {
        if (!edit_length || strchr(edit_name, ' ')) {
            strcpy(status, "Enter a program name or path");
            return;
        }
        run_with_arguments(edit_name);
        return;
    }
    if (dialog == RUN_ARGS) {
        dialog = NORMAL;
        launch(edit_source, edit_name);
        return;
    }
    if (dialog != CONFIRM_DELETE && (!valid_leaf(edit_name, edit_length) ||
        !child_path(destination, edit_name))) {
        strcpy(status, "Enter a valid name");
        return;
    }
    switch (dialog) {
    case PASTE_NAME:
        message = transfer_file(destination);
        break;
    case RENAME_NAME:
        message = rename(edit_source, destination) ? "Could not rename entry" : "Entry renamed";
        break;
    case NEW_FOLDER:
        message = call4(Q9A_I_MAKDIR, (uintptr_t)destination, FAM_WRITE, 0x333, 0).value < 0 ?
                  "Could not create folder" : "Folder created";
        break;
    default:
        message = call(Q9A_I_DELETE, (uintptr_t)edit_source, edit_kind == FOLDER ? FAM_DIR : 0).value < 0 ?
                  (edit_kind == FOLDER ? "Could not delete; folder may not be empty" : "Could not delete file") :
                  "Entry deleted";
        break;
    }
    dialog = NORMAL;
    refresh();
    snprintf(status, sizeof status, "%s", message);
}

static void file_action(unsigned action)
{
    dialog = NORMAL;
    if (action == SHELL) {
        launch("q9sh", "");
        return;
    }
    if (action == RUN) {
        begin_edit(RUN_PROGRAM, "");
        return;
    }
    if (volumes) return;
    if (action == MKDIR) {
        begin_edit(NEW_FOLDER, "");
        return;
    }
    if (action == PASTE) {
        if (!clipboard.path[0]) strcpy(status, "Copy or move a file first");
        else begin_edit(PASTE_NAME, strrchr(clipboard.path, '/') + 1);
        return;
    }
    if (!list.count) return;
    struct entry *entry = &list.entries[selected];
    edit_kind = kind(entry);
    if (edit_kind == INACCESSIBLE || !entry_path(edit_source, entry)) {
        strcpy(status, "Entry is unavailable");
        return;
    }
    if (action == COPY || action == MOVE) {
        if (edit_kind != FILE_ENTRY) {
            strcpy(status, "Select a file to copy or move");
            return;
        }
        strcpy(clipboard.path, edit_source);
        clipboard.move = action == MOVE;
        strcpy(status, "Browse to a folder and choose Paste");
    } else {
        begin_edit(action == RENAME ? RENAME_NAME : CONFIRM_DELETE, entry->name);
    }
}

static void menu_action(unsigned action)
{
    menu = MENU_NONE;
    switch (action) {
    case OPEN: activate(); break;
    case REFRESH: refresh(); break;
    case HIDDEN: toggle_hidden(); break;
    case LAYOUT: details = !details; select_entry(selected); break;
    case RELOAD: load_associations(1); break;
    case UP: parent(); break;
    case VOLUMES: open_volumes(); break;
    case HOME: open_directory("/dd"); break;
    case APPS: open_directory("/dd/CMDS"); break;
    default: file_action(action); break;
    }
}

static void select_menu(int next)
{
    menu = next;
    menu_row = 0;
}

static int edit_key(int key)
{
    if (key == 27 || (dialog == CONFIRM_DELETE && (key == 'n' || key == 'N'))) {
        dialog = NORMAL;
        strcpy(status, "Canceled");
    } else if (key == '\r' || key == '\n' ||
               (dialog == CONFIRM_DELETE && (key == 'y' || key == 'Y'))) {
        confirm_edit();
    } else if (dialog != CONFIRM_DELETE && (key == 8 || key == 127 || key == 21)) {
        if (key == 21) edit_length = 0;
        else if (edit_length) --edit_length;
        edit_name[edit_length] = 0;
    } else if (dialog != CONFIRM_DELETE && key >= 32 && key < 127 &&
               edit_length + 1 < (dialog == RUN_ARGS || dialog == RUN_PROGRAM ?
                                  sizeof edit_name : Q9_DIR_NAME_MAX)) {
        edit_name[edit_length++] = (char)key;
        edit_name[edit_length] = 0;
    } else return 0;
    return 1;
}

static int key_action(int key)
{
    if (dialog != NORMAL) return edit_key(key);
    if (keyboard_escape == 2) {
        keyboard_escape = 0;
        unsigned step = columns();
        if (menu != MENU_NONE) {
            if (key == 'A' && menu_row) --menu_row;
            if (key == 'B' && menu_row + 1 < menus[menu].count) ++menu_row;
            if (key == 'C') select_menu(menu == MENU_VIEW ? MENU_FILE : menu + 1);
            if (key == 'D') select_menu(menu == MENU_FILE ? MENU_VIEW : menu - 1);
        } else if (volumes) {
            if (key == 'A' && drive_selected) --drive_selected;
            if (key == 'B' && drive_selected + 1 < drives.count) ++drive_selected;
            if (key == 'C') volumes = 0;
            drive_first = drive_selected / drive_rows() * drive_rows();
        } else if (key == 'A') select_entry(selected >= step ? selected - step : 0);
        else if (key == 'B') select_entry(selected + step);
        else if (key == 'C' && !details) select_entry(selected + 1);
        else if (key == 'D' && !details) select_entry(selected ? selected - 1 : 0);
        else if (key == 'C') activate();
        else if (key == 'D') parent();
        else return 0;
        return 1;
    }
    if (keyboard_escape == 1 && key == '[') {
        keyboard_escape = 2;
        return 0;
    }
    keyboard_escape = key == 27;
    if (key == 'f' || key == 'F' || key == 'o' || key == 'O' || key == 'j' || key == 'J') {
        int next = tolower(key) == 'f' ? MENU_FILE : tolower(key) == 'o' ? MENU_VIEW : MENU_GO;
        select_menu(menu == next ? MENU_NONE : next);
        return 1;
    }
    if (menu != MENU_NONE) {
        if (key == '\r' || key == '\n') {
            menu_action(menus[menu].items[menu_row].action);
            return 1;
        }
        return 0;
    }
    switch (key) {
    case 'q': case 'Q': case 17: quit = 1; break;
    case '\r': case '\n': activate(); break;
    case 8: case 127: parent(); break;
    case 'v': case 'V': open_volumes(); break;
    case 'd': case 'D': open_directory("/dd"); break;
    case 'a': case 'A': open_directory("/dd/CMDS"); break;
    case 'r': case 'R': refresh(); break;
    case 'h': case 'H': toggle_hidden(); break;
    case 'c': case 'C': file_action(COPY); break;
    case 'm': case 'M': file_action(MOVE); break;
    case 'p': case 'P': file_action(PASTE); break;
    case 'e': case 'E': file_action(RENAME); break;
    case 'x': case 'X': file_action(DELETE); break;
    case 'n': case 'N': file_action(MKDIR); break;
    case 's': case 'S': file_action(SHELL); break;
    case 'g': case 'G': file_action(RUN); break;
    case '-': page(0); break;
    case '+': page(1); break;
    default: return 0;
    }
    return 1;
}

static int click(unsigned x, unsigned y)
{
    int was_pending = pending_click;
    pending_click = 0;
    if (dialog != NORMAL) {
        if (y < 131 || y >= 147) return 0;
        if (x >= 34 && x < 112) dialog = NORMAL;
        else if (x >= 210 && x < 286) confirm_edit();
        else return 0;
    } else if (y >= 6 && y < 22) {
        for (unsigned i = 0; i < sizeof menus / sizeof menus[0]; ++i) {
            if (x - menus[i].x < 46) {
                select_menu(menu == (int)i ? MENU_NONE : (int)i);
                return 1;
            }
        }
        select_menu(MENU_NONE);
    } else if (menu != MENU_NONE) {
        unsigned row = (y - MENU_TOP - 1) / MENU_ROW;
        if (x - menus[menu].x < menus[menu].width && row < menus[menu].count)
            menu_action(menus[menu].items[row].action);
        else
            select_menu(MENU_NONE);
    } else if (x - (GRID_LEFT + 3) < 21 && y - 29 < 11) {
        menu_action(UP);
    } else if (x >= 6 && x < 58 && y >= DRIVE_ROWS_TOP && y < DRIVE_ROWS_TOP + drive_rows() * DRIVE_HEIGHT) {
        size_t index = drive_first + (y - DRIVE_ROWS_TOP) / DRIVE_HEIGHT;
        if (index >= drives.count) return 0;
        drive_selected = index;
        open_directory(drives.entries[index].name);
    } else if (y >= LIST_TOP && y < content_bottom() &&
               x - (canvas_width - SCROLL_MARGIN) < 8 && list.count > page_size()) {
        unsigned top = scroll_top();
        if (y < top || y >= top + 14)
            page(y >= top + 14);
    } else if (y >= LIST_TOP && y < content_bottom() &&
               x >= GRID_LEFT && x < canvas_width - SCROLL_MARGIN) {
        unsigned col = details ? 0 : (x - GRID_LEFT) / TILE_WIDTH;
        unsigned row_in_page = (y - LIST_TOP) / (details ? ROW_HEIGHT : TILE_HEIGHT);
        if (col >= columns() || row_in_page >= page_rows()) return 0;
        size_t row = first + row_in_page * columns() + col;
        if (volumes) was_pending = 0;
        volumes = 0;
        if (row >= list.count)
            return 0;
        uint32_t now = (uint32_t)call(Q9A_TICKS, 0, 0).value;
        if (was_pending && row == selected && now - last_click <= DOUBLE_CLICK_TICKS) {
            activate();
        } else {
            select_entry(row);
            last_click = now;
            pending_click = 1;
        }
    } else if (y >= content_bottom() + 2 && y < content_bottom() + 18) {
        if (x - 6 < 24 && drive_first >= drive_rows()) drive_first -= drive_rows();
        else if (x - 33 < 25 && drive_first + drive_rows() < drives.count) drive_first += drive_rows();
        else if (x - GRID_LEFT < 54) page(0);
        else if (x - (GRID_LEFT + 60) < 54) page(1);
        else if (x - (canvas_width - 61) < 53) activate();
        else return 0;
    } else {
        return 0;
    }
    return 1;
}

static void signal_handler(uint32_t signal, uint32_t data)
{
    (void)data;
    if (signal == Q9A_S_INT || signal == Q9A_S_QUIT)
        quit = 1;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--run-window"))
        return run_window(argv[2], argv[3]);
    if (argc > 2 || (argc == 2 && argv[1][0] == '-')) {
        puts("Usage: gshell [volume-or-folder] <>>>/w &");
        return argc != 2 || strcmp(argv[1], "--help");
    }

    struct q9a_path_info paths[3];
    for (unsigned i = 0; i < 3; i++) {
        if (call4(Q9A_PATH_REPORT, i, (uintptr_t)&paths[i], Q9A_PATH_LOCAL, 0).value <= 0 ||
            strcmp(paths[i].device, paths[0].device)) {
            fputs("gshell: use gshell [folder] <>>>/w &\r\n", stderr);
            return 1;
        }
    }
    const char *pane = paths[0].device + (paths[0].device[0] == '/');
    if (!strcmp(pane, "term") || !strcmp(pane, "w1")) {
        fputs("gshell: open a separate pane with <>>>/w &\r\n", stderr);
        return 1;
    }
    struct q9a_canvas_mouse mouse;
    if (!mouse_position(&mouse)) {
        fputs("gshell: needs a WINMAN window\r\n", stderr);
        return 1;
    }
    native_text = 0;
    (void)call4(Q9A_I_GETSTT, 1, Q9A_SS_CANVAS_TEXT, (uintptr_t)&native_text, sizeof native_text);
    if (intercept(signal_handler).value < 0)
        return 1;
    associations = default_associations();
    refresh_drives();
    if (!open_directory(argc == 2 ? argv[1] : ".")) {
        char error[sizeof status];
        strcpy(error, status);
        strcpy(directory, "/dd");
        open_volumes();
        strcpy(status, error);
    }
    load_associations(0);
    failed = !begin_canvas() || !write_window("\033\041", 2);
    int dirty = 1;
    while (!quit && !failed) {
        if (children && wait_for(0, Q9A_WAIT_NOHANG).pid != 0)
            --children;
        uint32_t dimensions;
        if ((!fixed_canvas && preferred_mode() != requested_mode) ||
            (read_canvas_size(&dimensions) && !dimensions)) {
            failed = !begin_canvas();
            pending_click = 0;
            dirty = 1;
        }
        if (dirty)
            draw();
        dirty = 0;
        if (!mouse_position(&mouse)) {
            failed = 1;
            break;
        }
        uint32_t wheel = read_wheel();
        int32_t scroll = (int32_t)(wheel - mouse_wheel);
        mouse_wheel = wheel;
        if (menu == MENU_NONE && dialog == NORMAL && scroll && mouse.inside &&
            mouse.y >= LIST_TOP && mouse.y < content_bottom() && mouse.x >= GRID_LEFT) {
            pending_click = 0;
            size_t step = scroll > 0 ? (uint32_t)scroll : 0u - (uint32_t)scroll;
            select_entry(scroll < 0 ? selected + step : selected > step ? selected - step : 0);
            dirty = 1;
        }
        if (mouse.sequence != mouse_sequence) {
            mouse_sequence = mouse.sequence;
            dirty |= click(mouse.press_x, mouse.press_y);
        }
        for (unsigned i = 0; i < 16 && !quit && !failed; i++) {
            int key = read_key();
            if (key < 0) {
                if (keyboard_escape == 1 && menu != MENU_NONE) {
                    keyboard_escape = 0;
                    select_menu(MENU_NONE);
                    dirty = 1;
                }
                break;
            }
            pending_click = 0;
            dirty |= key_action(key);
        }
        if (!dirty && !quit && !failed)
            call(Q9A_SLEEP, 3, 0);
    }
    if (canvas)
        write_window("\033\161\000\033\157\0\0\0\0\0\0\0\0\0\0\0\0", 17);
    free(list.entries);
    free(drives.entries);
    return failed;
}
