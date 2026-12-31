/* Run the browser event loop against a deterministic native-service fixture. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define opendir fixture_opendir
#define readdir fixture_readdir
#define closedir fixture_closedir
#define stat fixture_stat
#include <dir.h>
#include <UNIX/stat.h>
#include "abi.h"
#include "q9path_info.h"
#include "q9device_info.h"

#define Q9A_USER_H
struct result { int64_t value; uint64_t extra; };
struct wait_result { int64_t pid; uint64_t status, ticks; };
static struct result call4(unsigned, uint64_t, uint64_t, uint64_t, uint64_t);
static struct result call3(unsigned, uint64_t, uint64_t, uint64_t);
static struct result call(unsigned, uint64_t, uint64_t);
static struct result intercept(void (*)(uint32_t, uint32_t));
static struct result fork_program_paths(const char *, const char *, unsigned);
static struct wait_result wait_for(uint32_t, uint32_t);

#define main browser_main
#include "../gshell.c"
#undef main

struct q9_dir { unsigned item; const char *const *names; };
static struct q9_dir open_dir;
static struct direct record;
static char cwd[PATH_SIZE] = "/dd";
static unsigned presses, output_modes, launches, reads, argument_keys, paints, mouse_capture, active;
static unsigned wide_modes;
static unsigned paths[7] = {1, 1, 1};

DIR *opendir(const char *path)
{
    static const char *const root[] = {".", "..", "._CMDS", "CMDS", "notes", NULL};
    static const char *const cmds[] = {"mdir", NULL};
    static const char *const external[] = {"DATA", NULL};
    const char *resolved = !strcmp(path, ".") ? cwd : path;
    if (!strcmp(resolved, "/dd") || !strcmp(resolved, ".."))
        open_dir.names = root;
    else if (!strcmp(resolved, "/dd/CMDS"))
        open_dir.names = cmds;
    else if (!strcmp(resolved, "/h0"))
        open_dir.names = external;
    else
        return NULL;
    open_dir.item = 0;
    return &open_dir;
}

struct direct *readdir(DIR *dir)
{
    const char *name = dir->names[dir->item];
    if (!name) return NULL;
    strcpy(record.d_name, name);
    dir->item++;
    return &record;
}

int closedir(DIR *dir)
{
    assert(dir == &open_dir);
    return 0;
}

error_code _os_chgdir(const char *path, u_int32 mode)
{
    assert(mode == FAM_READ);
    if (!strcmp(path, ".."))
        path = "/dd";
    if (strcmp(path, "."))
        strcpy(cwd, path);
    return 0;
}

/* Use an alternate symbol for the fixture, avoiding the libc stat ABI. */
int stat(const char *path, struct stat *info)
{
    info->st_mode = !strcmp(path, "CMDS") || !strcmp(path, "DATA") ? S_IFDIR : 0;
    return 0;
}

static struct result ret(int64_t value) { return (struct result){value, 0}; }

static struct result call4(unsigned svc, uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    if (svc == Q9A_PATH_REPORT) {
        struct q9a_path_info *info = (void *)(uintptr_t)b;
        strcpy(info->device, "w2");
        return ret(1);
    }
    if (svc == Q9A_DIRECTORIES) {
        strcpy((char *)(uintptr_t)a, cwd);
        return ret(0);
    }
    if (svc == Q9A_DEVICE) {
        if (a) return ret(0);
        struct q9a_device_info *info = (void *)(uintptr_t)b;
        strcpy(info->name, "h0");
        strcpy(info->manager, "fatfm");
        info->selector = 0;
        return ret(1);
    }
    if (svc == Q9A_I_GETSTT && b == Q9A_SS_WSIZE)
        return ret((presses >= 2 ? 80 : 40) | (24 << 16));
    if (svc == Q9A_I_GETSTT && b == Q9A_SS_CANVAS_SIZE) {
        assert(d == sizeof(uint32_t));
        *(uint32_t *)(uintptr_t)c = 640 | (240 << 16);
        return ret(0);
    }
    if (svc == Q9A_I_GETSTT && b == Q9A_SS_CANVAS_MOUSE) {
        struct q9a_canvas_mouse *out = (void *)(uintptr_t)c;
        assert(d == sizeof(*out));
        /* Initial and post-launch baseline reads must not dispatch presses. */
        if (mouse_capture) {
            mouse_capture = 0;
            *out = (struct q9a_canvas_mouse){.sequence = presses};
            return ret(0);
        }
        static const unsigned actions[][2] = {
            {70, 12}, {75, 61}, /* Disk > Home. */
            {104, 57}, {104, 57}, {104, 57}, /* slow selection, then double-click CMDS */
            {104, 57}, {104, 57}, /* double-click mdir */
            {28, 75} /* Open /h0 directly from the persistent drive rail. */
        };
        *out = (struct q9a_canvas_mouse){.sequence = presses};
        if (active && presses < sizeof(actions)/sizeof(actions[0])) {
            out->press_x = actions[presses][0];
            out->press_y = actions[presses][1];
            out->sequence = ++presses;
        }
        return ret(0);
    }
    if (svc == Q9A_I_GETSTT && b == Q9A_SS_MOUSE) {
        struct q9a_mouse_state *out = (void *)(uintptr_t)c;
        *out = (struct q9a_mouse_state){0};
        return ret(0);
    }
    if (svc == Q9A_I_GETSTT && b == Q9A_SS_CANVAS_TEXT) {
        assert(d == sizeof(uint32_t));
        *(uint32_t *)(uintptr_t)c = 1;
        return ret(0);
    }
    if (svc == Q9A_I_GETSTT && b == Q9A_SS_READY)
        return ret((dialog == RUN_ARGS && argument_keys < 3) || presses == 8 ?
                   1 : -246);
    if (svc == Q9A_I_READ) {
        char *key = (void *)(uintptr_t)b;
        if (dialog == RUN_ARGS)
            *key = "-u\r"[argument_keys++];
        else {
            *key = 'q';
            reads++;
        }
        return ret(1);
    }
    if (svc == Q9A_I_OPEN) {
        assert(!strcmp((const char *)(uintptr_t)a, "/w") && b == (FAM_READ | FAM_WRITE));
        paths[3] = 2;
        return ret(3);
    }
    if (svc == Q9A_I_CLOSE) {
        assert(a < 7 && paths[a]);
        paths[a] = 0;
        return ret(0);
    }
    if (svc == Q9A_I_DUP) {
        assert(a < 7 && paths[a]);
        for (unsigned i = 0; i < 7; ++i)
            if (!paths[i]) {
                paths[i] = paths[a];
                return ret(i);
            }
        assert(0);
    }
    if (svc == Q9A_I_WRITE) {
        assert(paths[a] == 1);
        const uint8_t *bytes = (void *)(uintptr_t)b;
        if (c >= 3 && bytes[0] == 27 && bytes[1] == 0x71) {
            output_modes++;
            wide_modes += bytes[2] == 3;
            mouse_capture = bytes[2] != 0;
        }
        if (c >= 2 && bytes[0] == 27 && bytes[1] == 0x21)
            active = 1;
        if (c >= 2 && bytes[c - 2] == 27 && bytes[c - 1] == 0x7a) {
            int cleared = 0, labels = 0;
            for (unsigned i = 1; i < c; ++i) {
                cleared |= bytes[i - 1] == 27 && bytes[i] == 0x66;
                labels |= bytes[i - 1] == 27 && (bytes[i] == 0x67 || bytes[i] == 0x7b);
            }
            assert(cleared && labels);
            paints++;
        }
        return ret(c);
    }
    if (svc == Q9A_TICKS)
        return ret(presses == 1 ? 1 : 44 + presses * 8);
    assert(svc == Q9A_SLEEP);
    return ret(0);
}

static struct result call3(unsigned svc, uint64_t a, uint64_t b, uint64_t c)
{ return call4(svc, a, b, c, 0); }
static struct result call(unsigned svc, uint64_t a, uint64_t b)
{ return call4(svc, a, b, 0, 0); }
static struct result intercept(void (*handler)(uint32_t, uint32_t))
{ assert(handler); return ret(0); }

static struct result fork_program_paths(const char *path, const char *args, unsigned count)
{
    assert(!strcmp(path, "gshell") && !strcmp(cwd, "/dd/CMDS"));
    assert(!strcmp(args, "--run-window \"/dd/CMDS/mdir\" \"-u\"") && count == 3 && canvas);
    assert(paths[0] == 2 && paths[1] == 2 && paths[2] == 2);
    launches++;
    return ret(42);
}

static struct wait_result wait_for(uint32_t pid, uint32_t ticks)
{
    assert(pid == 0 && ticks == Q9A_WAIT_NOHANG);
    return (struct wait_result){42, 0, 0};
}

int main(void)
{
    char *argv[] = {"gshell", "/dd", NULL};
    assert(!browser_main(2, argv));
    assert(launches == 1 && !strcmp(cwd, "/h0"));
    assert(output_modes == 5 && paints >= 5 && reads == 1);
    assert(paths[0] == 1 && paths[1] == 1 && paths[2] == 1);
    assert(!paths[3] && !paths[4] && !paths[5] && !paths[6]);
    assert(wide_modes && columns() == 7 && page_size() == 28);
    FILE *file = tmpfile();
    assert(file);
    fputs("# associations\r\nTXT /dd/CMDS/list quoted\rwav -\nlog more raw", file);
    rewind(file);
    struct association_table table = default_associations();
    assert(!read_associations(file, &table));
    associations = table;
    const struct association *item = association_for("/dd/notes.TXT");
    assert(item && item->quoted && !strcmp(item->handler, "/dd/CMDS/list"));
    assert(!association_for("/dd/AUDIO/stereo.WAV") && !association_for("/dd/readme.txt/pac"));
    item = association_for("/dd/startup.log");
    assert(item && !item->quoted && !strcmp(item->handler, "more"));
    fclose(file);
    char malformed[] = "txt list quoted extra";
    assert(!config_entry(&table, malformed));
    puts("PASS GShell menus, persistent drives, resize reflow, program arguments and file associations");
}
