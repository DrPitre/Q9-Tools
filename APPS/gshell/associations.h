/* GShell file associations. Handlers are programs, with one path argument. */
enum { ASSOCIATION_LIMIT = 24, SUFFIX_CAPACITY = 16, HANDLER_CAPACITY = 80 };
struct association {
    char suffix[SUFFIX_CAPACITY], handler[HANDLER_CAPACITY];
    int quoted;
};

struct association_table {
    struct association items[ASSOCIATION_LIMIT];
    unsigned count;
};

static struct association_table default_associations(void)
{
    return (struct association_table){ .items = {{"wav", "/dd/CMDS/play", 0}}, .count = 1 };
}

static struct association_table associations;

static int suffix_matches(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == (unsigned char)*b) {
        ++a;
        ++b;
    }
    return !*a && !*b;
}

static const struct association *association_for(const char *path)
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    const char *suffix = strrchr(name, '.');
    if (suffix && suffix != name)
        for (unsigned i = 0; i < associations.count; ++i)
            if (suffix_matches(suffix + 1, associations.items[i].suffix))
                return associations.items[i].handler[0] ? &associations.items[i] : NULL;
    return NULL;
}

static char *config_word(char **cursor)
{
    char *s = *cursor;
    while (*s && isspace((unsigned char)*s)) ++s;
    char *word = s;
    while (*s && !isspace((unsigned char)*s)) ++s;
    if (*s) *s++ = 0;
    *cursor = s;
    return word;
}

static int config_entry(struct association_table *table, char *line)
{
    char *comment = strchr(line, '#');
    if (comment) *comment = 0;
    char *suffix = config_word(&line);
    if (!*suffix) return 1;
    char *handler = config_word(&line);
    char *mode = config_word(&line);
    if (strlen(suffix) >= SUFFIX_CAPACITY || !*handler || strlen(handler) >= HANDLER_CAPACITY ||
        (*mode && strcmp(mode, "raw") && strcmp(mode, "quoted")) || *config_word(&line))
        return 0;
    for (char *c = suffix; *c; ++c) {
        if (!isalnum((unsigned char)*c)) return 0;
        *c = (char)tolower((unsigned char)*c);
    }
    for (const char *c = handler; *c; ++c)
        if (!isalnum((unsigned char)*c) && !strchr("/_.-", *c)) return 0;

    unsigned i = 0;
    while (i < table->count && strcmp(suffix, table->items[i].suffix)) ++i;
    if (i == ASSOCIATION_LIMIT) return 0;
    if (i == table->count) ++table->count;
    struct association *item = &table->items[i];
    strcpy(item->suffix, suffix);
    strcpy(item->handler, !strcmp(handler, "-") ? "" : handler);
    item->quoted = !strcmp(mode, "quoted");
    return 1;
}

static unsigned read_associations(FILE *file, struct association_table *next)
{
    char line[128];
    unsigned number = 0;
    unsigned used = 0;
    int byte;
    while ((byte = fgetc(file)) != EOF) {
        if (byte == '\r' || byte == '\n') {
            line[used] = 0;
            if (!config_entry(next, line)) return number + 1;
            ++number;
            used = 0;
            if (byte == '\r') {
                byte = fgetc(file);
                if (byte != '\n' && byte != EOF) ungetc(byte, file);
            }
        } else {
            if (!byte || used == sizeof(line) - 1) return number + 1;
            line[used++] = (char)byte;
        }
    }
    line[used] = 0;
    return ferror(file) || !config_entry(next, line) ? number + 1 : 0;
}

static void load_associations(int notify)
{
    struct association_table next = default_associations();
    FILE *file = fopen("/dd/SYS/gshell.cfg", "r");
    if (!file) {
        associations = next;
        if (notify) strcpy(status, "Using default file associations");
        return;
    }
    unsigned bad_line = read_associations(file, &next);
    fclose(file);
    if (bad_line) {
        snprintf(status, sizeof status, "Invalid gshell.cfg line %u", bad_line);
        return;
    }
    associations = next;
    if (notify) strcpy(status, "File associations loaded");
}
