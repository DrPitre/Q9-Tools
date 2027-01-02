/* A graphical directory browser for native WINMAN window paths. */
#include <dir.h>
#include <q9errno.h>
#include <modes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <UNIX/stat.h>
#include <programs/user.h>
#include <q9device_info.h>
#include <q9path_info.h>

enum { WIDTH = 320, LIST_TOP = 44, ROW_HEIGHT = 15, PAGE = 8, PATH_SIZE = 256, DOUBLE_CLICK_TICKS = 40 };
enum { DESKTOP, PANEL, ROW_ALT, SELECTED, INK, MUTED, ACCENT, GOLD, LINE };
enum { UNKNOWN, FOLDER, FILE_ENTRY, INACCESSIBLE };
enum { NORMAL, ACTIONS, PASTE_NAME, RENAME_NAME, NEW_FOLDER, CONFIRM_DELETE };
enum { COPY, MOVE, PASTE, RENAME, DELETE, MKDIR };
static const char *const action_labels[] = {"Copy", "Move", "Paste", "Rename", "Delete", "New folder"};

enum { PLACE_UP, PLACE_VOLUMES, PLACE_HOME, PLACE_APPS, PLACE_REFRESH, PLACE_HIDDEN };
static const struct {
    unsigned x, width;
    const char *name;
} places[] = {
    {8, 28, "Up"}, {40, 64, "Volumes"}, {108, 40, "Home"},
    {152, 40, "Apps"}, {196, 64, "Refresh"}, {264, 48, "Dots"}
};

struct entry {
    char name[Q9_DIR_NAME_MAX];
    unsigned kind;
};

struct listing {
    struct entry *entries;
    size_t count, capacity;
};

static struct listing list;
static size_t selected, first;
static char directory[PATH_SIZE], status[80];
static int apps_place, dialog;
static struct {
    char path[PATH_SIZE];
    int move;
} clipboard;
static char edit_name[Q9_DIR_NAME_MAX], edit_source[PATH_SIZE];
static unsigned edit_length, edit_kind;
static uint8_t commands[4096];
static unsigned used;
static uint32_t mouse_sequence, mouse_wheel, last_click;
static int pending_click;
static int failed, volumes, show_hidden, quit, canvas, keyboard_escape;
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
    unsigned right = x + w - 1;
    const uint8_t code[] = {27, 0x77, x >> 8, x, y, right >> 8, right, y + h - 1, color};
    command(code, sizeof code);
}

static void label(unsigned x, unsigned y, const char *name, unsigned limit, unsigned color)
{
    while (*name && limit--) {
        unsigned ch = (unsigned char)*name++;
        const uint8_t code[] = {27, native_text ? 0x67 : 0x7b, x >> 8, x,
                                native_text ? y - 2 : y, ch >= 32 && ch < 127 ? ch : '?', color};
        command(code, sizeof code);
        x += 8;
    }
}

static void button(unsigned x, unsigned y, unsigned w, const char *title, unsigned active)
{
    rect(x, y, w, 16, active ? ACCENT : PANEL);
    label(x + 5, y + 4, title, (w - 5) / 8, active ? DESKTOP : INK);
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

static void display_list(struct listing next, int show_volumes)
{
    if (next.count > 1)
        qsort(next.entries, next.count, sizeof(*next.entries), by_name);
    free(list.entries);
    list = next;
    volumes = show_volumes;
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
    if (strcmp(path, ".")) apps_place = !strcmp(path, "/dd/CMDS");
    display_list(next, 0);
    return 1;
}

static void open_volumes(void)
{
    struct listing next = {0};
    int ok = append(&next, "/dd", FOLDER);
    struct q9a_device_info device;
    int64_t cursor = 0;
    while (ok && (cursor = call(Q9A_DEVICE, cursor, (uintptr_t)&device).value) > 0) {
        if (device.selector || !strcmp(device.name, "dd"))
            continue;
        if (strcmp(device.manager, "fatfm") && strcmp(device.manager, "rbf") &&
            strcmp(device.manager, "rfm") && strcmp(device.manager, "dhfmgr"))
            continue;
        char name[sizeof device.name + 1];
        snprintf(name, sizeof name, "/%s", device.name);
        ok = append(&next, name, FOLDER);
    }
    if (!ok) {
        free(next.entries);
        strcpy(status, "Not enough memory for volumes");
        return;
    }
    display_list(next, 1);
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
    if (volumes) {
        strcpy(path, entry->name);
        return 1;
    }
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
    if (dialog == ACTIONS) {
        label(34, 55, "File actions", 28, INK);
        for (unsigned i = 0; i < sizeof action_labels / sizeof action_labels[0]; ++i)
            button(34 + (i % 2) * 126, 73 + (i / 2) * 21, 116, action_labels[i], 0);
        return;
    }
    const char *title = dialog == PASTE_NAME ? (clipboard.move ? "Move here as" : "Copy here as") :
                        dialog == RENAME_NAME ? "Rename to" :
                        dialog == NEW_FOLDER ? "New folder name" : "Permanently delete?";
    label(34, 56, title, 31, INK);
    rect(34, 76, 252, 24, DESKTOP);
    unsigned start = edit_length > 29 ? edit_length - 29 : 0;
    label(40, 84, edit_name + start, 29, INK);
    if (dialog != CONFIRM_DELETE)
        rect(40 + (edit_length - start) * 8, 95, 6, 1, ACCENT);
    label(34, 108, dialog == CONFIRM_DELETE && edit_kind == FOLDER ?
          "Only empty folders can be deleted" : dialog == CONFIRM_DELETE ? "This cannot be undone" :
          "Enter to confirm   Esc to cancel", 31, MUTED);
    button(34, 131, 78, "Cancel", 0);
    button(210, 131, 76, dialog == CONFIRM_DELETE ? "Delete" : "OK", 1);
}

static void draw(void)
{
    if (native_text)
        command((const uint8_t *)"\033\146", 2);
    rect(0, 0, WIDTH, 200, DESKTOP);
    for (unsigned i = 0; i < sizeof places / sizeof places[0]; ++i) {
        if (volumes && i == PLACE_HIDDEN) continue;
        int active = i == PLACE_VOLUMES ? volumes :
                     i == PLACE_APPS ? !volumes && apps_place :
                     i == PLACE_HIDDEN && show_hidden;
        button(places[i].x, 6, places[i].width, places[i].name, active);
    }
    rect(8, 26, 304, 14, PANEL);
    const char *path = volumes ? "Volumes" : directory;
    size_t n = strlen(path);
    if (n > 36) {
        label(12, 29, "...", 3, MUTED);
        label(36, 29, path + n - 33, 33, INK);
    } else {
        label(12, 29, path, 36, INK);
    }
    rect(8, LIST_TOP, 304, PAGE * ROW_HEIGHT, PANEL);
    if (!list.count)
        label(16, LIST_TOP + 8, "Empty folder", 35, MUTED);
    for (unsigned row = 0; row < PAGE && first + row < list.count; row++) {
        size_t i = first + row;
        struct entry *entry = &list.entries[i];
        unsigned y = LIST_TOP + row * ROW_HEIGHT;
        unsigned type = kind(entry);
        rect(8, y, 304, ROW_HEIGHT, i == selected ? SELECTED : row & 1 ? ROW_ALT : PANEL);
        if (type == FOLDER) {
            rect(14, y + 4, 5, 2, GOLD);
            rect(14, y + 6, 11, 6, GOLD);
        } else {
            rect(16, y + 3, 7, 10, MUTED);
            rect(17, y + 7, 5, 1, LINE);
            rect(17, y + 9, 5, 1, LINE);
        }
        label(31, y + 4, entry->name, 34, type == INACCESSIBLE ? MUTED : INK);
    }
    button(8, 169, 53, "Prev", 0);
    button(67, 169, 53, "Next", 0);
    char count[32];
    snprintf(count, sizeof count, "%lu/%lu", (unsigned long)(list.count ? selected + 1 : 0),
             (unsigned long)list.count);
    label(125, 173, count, 5, MUTED);
    if (!volumes)
        button(170, 169, 83, "Actions", dialog == ACTIONS);
    if (list.count)
        button(259, 169, 53, kind(&list.entries[selected]) == FOLDER ? "Open" : "Run", 1);
    label(8, 190, status[0] ? status : clipboard.path[0] ?
          "P Paste here   E Rename   X Delete" : "C Copy  M Move  N Folder  Q Close", 38, MUTED);
    if (dialog != NORMAL) draw_dialog();
    command((const uint8_t *)"\033\172", 2);
    flush();
}

static void select_entry(size_t i)
{
    if (!list.count)
        return;
    selected = i < list.count ? i : list.count - 1;
    if (selected < first)
        first = selected;
    if (selected - first >= PAGE)
        first = selected - PAGE + 1;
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

static int begin_canvas(void)
{
    static const uint32_t colors[] = {
        0x121a24, 0x202c39, 0x253342, 0x2b5264, 0xf0f5f9, 0xaebdca, 0x70ddc3, 0xffce73, 0x627181
    };
    if (!write_window("\033\161\001", 3))
        return 0;
    canvas = 1;
    if (!write_window("\033\157Files\0\0\0\0\0\0\0", 14))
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

static void launch(const char *path)
{
    if (!write_window("\033\161\000\033\157\0\0\0\0\0\0\0\0\0\0\0\0", 17)) {
        failed = 1;
        return;
    }
    canvas = 0;
    struct result child = fork_program_paths(path, "", 3);
    if (child.value > 0) {
        struct wait_result result;
        do {
            result = wait_for((uint32_t)child.value, 0);
        } while (!result.pid && !quit);
        if (quit)
            return;
        if (result.pid < 0)
            snprintf(status, sizeof status, "Wait failed (%ld)", (long)-result.pid);
        else if (result.status)
            snprintf(status, sizeof status, "Program exited (%lu)", (unsigned long)result.status);
        else
            strcpy(status, "Program finished");
        if (!write_window("\033\161\000", 3)) {
            failed = 1;
            return;
        }
        printf("\r\n%s. Press Enter for Files.\r\n", status);
        while (!quit && !failed) {
            int key = read_key();
            if (key == '\r' || key == '\n')
                break;
            if (key < 0)
                call(Q9A_SLEEP, 2, 0);
        }
    } else {
        snprintf(status, sizeof status, "Could not run program (%ld)", (long)-child.value);
    }
    keyboard_escape = 0;
    if (!quit && !failed)
        failed = !begin_canvas();
}

static void activate(void)
{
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
        launch(path);
    }
}

static void refresh(void)
{
    if (volumes) open_volumes();
    else open_directory(".");
}

static void toggle_hidden(void)
{
    if (!volumes) {
        show_hidden = !show_hidden;
        if (!open_directory("."))
            show_hidden = !show_hidden;
    }
}

static void page(int forward)
{
    if (!list.count)
        return;
    size_t row = selected - first;
    if (forward) {
        if (list.count - first <= PAGE)
            return;
        first += PAGE;
    } else {
        first = first > PAGE ? first - PAGE : 0;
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

static const char action_keys[] = "cmpexn";

static int edit_key(int key)
{
    if (key == 27 || (dialog == CONFIRM_DELETE && (key == 'n' || key == 'N'))) {
        dialog = NORMAL;
        strcpy(status, "Canceled");
    } else if (dialog == ACTIONS) {
        if (key >= 'A' && key <= 'Z') key += 'a' - 'A';
        const char *shortcut = key ? strchr(action_keys, key) : NULL;
        if (!shortcut) return 0;
        file_action((unsigned)(shortcut - action_keys));
    } else if (key == '\r' || key == '\n' ||
               (dialog == CONFIRM_DELETE && (key == 'y' || key == 'Y'))) {
        confirm_edit();
    } else if (dialog != CONFIRM_DELETE && (key == 8 || key == 127 || key == 21)) {
        if (key == 21) edit_length = 0;
        else if (edit_length) --edit_length;
        edit_name[edit_length] = 0;
    } else if (dialog != CONFIRM_DELETE && key >= 32 && key < 127 && edit_length+1 < sizeof edit_name) {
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
        if (key == 'A') select_entry(selected ? selected - 1 : 0);
        else if (key == 'B') select_entry(selected + 1);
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
    if (dialog == ACTIONS) {
        if (y >= 73 && y < 136) {
            unsigned row = (y - 73) / 21;
            if (y - 73 - row*21 < 16) {
                if (x >= 34 && x < 150) { file_action(2*row); return 1; }
                if (x >= 160 && x < 276) { file_action(2*row+1); return 1; }
            }
        }
        dialog = NORMAL;
    } else if (dialog != NORMAL) {
        if (y < 131 || y >= 147) return 0;
        if (x >= 34 && x < 112) dialog = NORMAL;
        else if (x >= 210 && x < 286) confirm_edit();
        else return 0;
    } else if (y >= 6 && y < 22) {
        unsigned i = 0;
        while (i < sizeof places / sizeof places[0] &&
               x - places[i].x >= places[i].width) ++i;
        switch (i) {
        case PLACE_UP: parent(); break;
        case PLACE_VOLUMES: open_volumes(); break;
        case PLACE_HOME: open_directory("/dd"); break;
        case PLACE_APPS: open_directory("/dd/CMDS"); break;
        case PLACE_REFRESH: refresh(); break;
        case PLACE_HIDDEN: if (volumes) return 0; toggle_hidden(); break;
        default: return 0;
        }
    } else if (y >= LIST_TOP && y < LIST_TOP + PAGE * ROW_HEIGHT && x >= 8 && x < 312) {
        size_t row = first + (y - LIST_TOP) / ROW_HEIGHT;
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
    } else if (y >= 169 && y < 185) {
        if (x >= 8 && x < 61) page(0);
        else if (x >= 67 && x < 120) page(1);
        else if (x >= 170 && x < 253 && !volumes) dialog = ACTIONS;
        else if (x >= 259 && x < 312) activate();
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
    if (argc > 2 || (argc == 2 && argv[1][0] == '-')) {
        puts("Usage: fbrowse [volume-or-folder] <>>>/w &");
        return argc != 2 || strcmp(argv[1], "--help");
    }

    struct q9a_path_info paths[3];
    for (unsigned i = 0; i < 3; i++) {
        if (call4(Q9A_PATH_REPORT, i, (uintptr_t)&paths[i], Q9A_PATH_LOCAL, 0).value <= 0 ||
            strcmp(paths[i].device, paths[0].device)) {
            fputs("fbrowse: use fbrowse [folder] <>>>/w &\r\n", stderr);
            return 1;
        }
    }
    const char *pane = paths[0].device + (paths[0].device[0] == '/');
    if (!strcmp(pane, "term") || !strcmp(pane, "w1")) {
        fputs("fbrowse: open a separate pane with <>>>/w &\r\n", stderr);
        return 1;
    }
    struct q9a_canvas_mouse mouse;
    if (!mouse_position(&mouse)) {
        fputs("fbrowse: needs a WINMAN window\r\n", stderr);
        return 1;
    }
    native_text = 0;
    (void)call4(Q9A_I_GETSTT, 1, Q9A_SS_CANVAS_TEXT, (uintptr_t)&native_text, sizeof native_text);
    if (intercept(signal_handler).value < 0)
        return 1;
    if (!open_directory(argc == 2 ? argv[1] : ".")) {
        char error[sizeof status];
        strcpy(error, status);
        strcpy(directory, "/dd");
        open_volumes();
        strcpy(status, error);
    }
    failed = !begin_canvas() || !write_window("\033\041", 2);
    int dirty = 1;
    while (!quit && !failed) {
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
        if (dialog == NORMAL && scroll && mouse.inside && mouse.y >= LIST_TOP && mouse.y < LIST_TOP + PAGE * ROW_HEIGHT) {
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
            if (key < 0)
                break;
            pending_click = 0;
            dirty |= key_action(key);
        }
        if (!dirty && !quit && !failed)
            call(Q9A_SLEEP, 3, 0);
    }
    if (canvas)
        write_window("\033\161\000\033\157\0\0\0\0\0\0\0\0\0\0\0\0", 17);
    free(list.entries);
    return failed;
}
