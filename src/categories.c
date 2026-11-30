#include "categories.h"
#include "metadata.h"

#include <ctype.h>
#include <pspiofilemgr.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define CATEGORY_NUMBERS 100
#define FOLDER_PATH_LIMIT 30
#define XMB_FOLDER_LIMIT 8
#define FAT_MOVE 0x02415830

const char *const game_roots[2] = { "/PSP/GAME", "/ISO" };

static bool read_settings(const char *device, uint32_t values[5])
{
    char path[48];
    snprintf(path, sizeof(path), "%s/seplugins/gclite.bin", device);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return false;
    int bytes = sceIoRead(fd, values, 5 * sizeof(*values));
    sceIoClose(fd);
    if (bytes == 16)
        values[4] = 0;
    return (bytes == 16 || bytes == 20) && values[0] <= 2 && values[1] <= 1 &&
           values[2] <= 3 && values[4] <= 1;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s))
        ++s;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        --end;
    *end = '\0';
    return s;
}

static bool plugin_name(const char *path)
{
    const char *leaf = strrchr(path, '/');
    if (leaf)
        path = leaf + 1;
    static const char *const names[] = {
        "category_lite.prx", "categories_lite.prx", "gclite.prx"
    };
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i)
        if (strcasecmp(path, names[i]) == 0)
            return true;
    return false;
}

static bool xmb_runlevel(char *field)
{
    for (char *word = strtok(field, " \t"); word; word = strtok(NULL, " \t"))
        if (!strcasecmp(word, "vsh") || !strcasecmp(word, "xmb") ||
            !strcasecmp(word, "all") || !strcasecmp(word, "always"))
            return true;
    return false;
}

enum { PLUGIN_ENABLED = 1, PLUGIN_DISABLED = 2 };

static unsigned plugin_line(char *line, bool ark)
{
    if (!strncmp(line, "\xef\xbb\xbf", 3))
        line += 3;
    char *comment = strpbrk(line, "#;");
    char *slashes = strstr(line, "//");
    if (slashes && (!comment || slashes < comment))
        comment = slashes;
    if (comment)
        *comment = '\0';
    char *path = trim(line);
    char *state;
    if (ark) {
        char *separator = strchr(path, ',');
        if (!separator)
            return 0;
        *separator = '\0';
        if (!xmb_runlevel(path))
            return 0;
        path = separator + 1;
        state = strrchr(path, ',');
    } else {
        state = path + strlen(path);
        while (state > path && !isspace((unsigned char)state[-1]))
            --state;
        if (state == path)
            return 0;
        --state;
    }
    if (!state)
        return 0;
    *state++ = '\0';
    if (!plugin_name(trim(path)))
        return 0;
    state = trim(state);
    if (!strcmp(state, "1") || (ark && (!strcasecmp(state, "on") ||
        !strcasecmp(state, "true") || !strcasecmp(state, "enabled"))))
        return PLUGIN_ENABLED;
    return PLUGIN_DISABLED;
}

static unsigned plugin_list(const char *device, const char *filename, bool ark)
{
    char path[96];
    snprintf(path, sizeof(path), "%s%s", device, filename);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return 0;

    char chunk[256], line[MENU_PATH];
    unsigned used = 0, found = 0;
    bool overflow = false;
    int bytes;
    while ((bytes = sceIoRead(fd, chunk, sizeof(chunk))) > 0) {
        for (int i = 0; i < bytes; ++i) {
            if (chunk[i] == '\n' || chunk[i] == '\r') {
                line[used] = '\0';
                if (!overflow && used)
                    found |= plugin_line(line, ark);
                used = 0;
                overflow = false;
            } else if (used < sizeof(line) - 1) {
                line[used++] = chunk[i];
            } else {
                overflow = true;
            }
        }
    }
    if (!overflow && used && bytes == 0) {
        line[used] = '\0';
        found |= plugin_line(line, ark);
    }
    sceIoClose(fd);
    return found;
}

CategorySettings categories_detect(void)
{
    static const char *const devices[] = { SYSTEM_DEVICE, MEMORY_DEVICE };
    uint32_t config[5] = {0};
    bool settings = read_settings(SYSTEM_DEVICE, config) || read_settings(MEMORY_DEVICE, config);
    unsigned registered = 0;
    for (unsigned i = 0; i < sizeof(devices) / sizeof(*devices); ++i) {
        registered |= plugin_list(devices[i], "/seplugins/vsh.txt", false);
        registered |= plugin_list(devices[i], "/seplugins/plugins.txt", true);
        registered |= plugin_list(devices[i], "/PSP/SAVEDATA/ARK_01234/PLUGINS.TXT", true);
    }
    return (CategorySettings){
        .detected = (registered & PLUGIN_ENABLED) || (!registered && settings),
        .cat_prefix = settings && config[1],
        .numbered = settings && config[4],
        .folder_mode = settings && config[0] == 2,
        .uncategorized = settings ? config[2] : 0
    };
}

bool category_folder(const char *name, bool cat_prefix)
{
    return component_ok(name, strlen(name)) && strcasecmp(name, "VIDEO") != 0 &&
           strcasecmp(name, "UPDATE") != 0 &&
           (!cat_prefix || (strncmp(name, "CAT_", 4) == 0 && name[4]));
}

static bool fat_name(const char *name)
{
    size_t length = strlen(name);
    return component_ok(name, length) && strpbrk(name, "\"*<>?|") == NULL &&
           name[length - 1] != '.' && name[length - 1] != ' ';
}

static int number_prefix(const char *name)
{
    if (name[0] < '0' || name[0] > '9' || name[1] < '0' || name[1] > '9')
        return -1;
    return (name[0] - '0') * 10 + name[1] - '0';
}

static const char *strip_cat(const char *name)
{
    return strncasecmp(name, "CAT_", 4) == 0 ? name + 4 : name;
}

static int scan_names(const char *device, const char *name, bool cat_prefix,
                     bool *numbered, bool used[CATEGORY_NUMBERS])
{
    for (unsigned root = 0; root < 2; ++root) {
        char path[32];
        snprintf(path, sizeof(path), "%s%s", device, game_roots[root]);
        SceUID fd = sceIoDopen(path);
        if (fd == MENU_NO_FILE)
            continue;
        if (fd < 0)
            return fd;
        SceIoDirent entry = {0};
        int status;
        while ((status = sceIoDread(fd, &entry)) > 0) {
            entry.d_name[sizeof(entry.d_name) - 1] = '\0';
            if (!FIO_S_ISDIR(entry.d_stat.st_mode) || !category_folder(entry.d_name, false))
                continue;
            const char *display = strip_cat(entry.d_name);
            int number = number_prefix(display);
            if (number >= 0) {
                used[number] = true;
                if (!cat_prefix || display != entry.d_name)
                    *numbered = true;
            }
            if (category_folder(entry.d_name, cat_prefix) &&
                (!strcasecmp(display, name) || (number >= 0 && !strcasecmp(display + 2, name)))) {
                status = MENU_CATEGORY_EXISTS;
                break;
            }
        }
        sceIoDclose(fd);
        if (status < 0)
            return status;
    }
    return 0;
}

int category_plan(const char *device, const CategorySettings *settings,
                  const char *name, NewCategory *category)
{
    if (!device || !settings->detected)
        return MENU_CATEGORY_TARGET;
    if (strlen(name) > CATEGORY_NAME_MAX)
        return MENU_CATEGORY_NAME;
    char input[CATEGORY_NAME_MAX + 1];
    strcpy(input, name);
    const char *title = trim(input);
    const char *plain = strip_cat(title);
    bool explicitly_numbered = plain != title && number_prefix(plain) >= 0;
    title = explicitly_numbered ? plain + 2 : plain;
    while (*title == ' ')
        ++title;
    if (!fat_name(title) || !strcasecmp(title, "Uncategorized") || !strcasecmp(title, "All groups"))
        return MENU_CATEGORY_NAME;

    bool used[CATEGORY_NUMBERS] = {0};
    bool numbered = settings->numbered || explicitly_numbered;
    int status = scan_names(device, title, settings->cat_prefix, &numbered, used);
    if (status < 0)
        return status;

    const char *prefix = settings->cat_prefix ? "CAT_" : "";
    char digits[3] = "";
    if (numbered) {
        /* Append to the existing order. Reuse a gap if it already reaches 99. */
        int number = CATEGORY_NUMBERS - 1;
        while (number >= 0 && !used[number])
            --number;
        number = (number + 1) % CATEGORY_NUMBERS;
        unsigned checked = 0;
        while (checked < CATEGORY_NUMBERS && used[number]) {
            number = (number + 1) % CATEGORY_NUMBERS;
            ++checked;
        }
        if (checked == CATEGORY_NUMBERS)
            return MENU_CATEGORY_NUMBERS;
        digits[0] = '0' + number / 10;
        digits[1] = '0' + number % 10;
    }
    strcpy(category->title, title);
    snprintf(category->folder, sizeof(category->folder), "%s%s%s", prefix, digits, title);
    if (!category_folder(category->folder, settings->cat_prefix))
        return MENU_CATEGORY_NAME;
    if (settings->folder_mode && strlen(category->folder) >= FOLDER_PATH_LIMIT)
        return MENU_CATEGORY_PATH;
    strcpy(category->requested, name);
    return 0;
}

static int directory_status(const char *path)
{
    SceIoStat stat;
    int status = sceIoGetstat(path, &stat);
    if (status == MENU_NO_FILE)
        return 0;
    if (status < 0)
        return status;
    return FIO_S_ISDIR(stat.st_mode) ? 1 : MENU_CATEGORY_TARGET;
}

static int ensure_directory(const char *path)
{
    int status = directory_status(path);
    return status == 0 ? sceIoMkdir(path, 0777) : status < 0 ? status : 0;
}

static int create_game_root(const char *device)
{
    char path[32];
    snprintf(path, sizeof(path), "%s/PSP", device);
    int status = ensure_directory(path);
    if (status < 0)
        return status;
    snprintf(path, sizeof(path), "%s%s", device, game_roots[0]);
    return ensure_directory(path);
}

int category_create(const char *device, const CategorySettings *settings,
                    const NewCategory *category)
{
    NewCategory current;
    int status = category_plan(device, settings, category->requested, &current);
    if (status < 0)
        return status;
    if (strcmp(current.folder, category->folder) != 0)
        return MENU_CATEGORY_CHANGED;

    status = create_game_root(device);
    if (status < 0)
        return status;
    char path[MENU_PATH];
    snprintf(path, sizeof(path), "%s%s/%s", device, game_roots[0], current.folder);
    return sceIoMkdir(path, 0777);
}

static int move_destination(const char *parent, const MenuGroup *target, const MenuItem *item,
                            bool folder_mode, char path[MENU_PATH])
{
    size_t base = strlen(parent);
    if (strncmp(item->path, parent, base) != 0 || item->path[base] != '/' || *item->category)
        return MENU_CATEGORY_CHANGED;
    const char *name = item->path + base + 1;
    if (!component_ok(name, strlen(name)) || (item->image && !image_name(name)))
        return MENU_CATEGORY_CHANGED;
    if (folder_mode && !item->image && strlen(target->folder) + strlen(name) > FOLDER_PATH_LIMIT)
        return MENU_CATEGORY_PATH;

    int length = snprintf(path, MENU_PATH, "%s/%s/%s", parent, target->folder, name);
    if (length < 0 || length >= MENU_PATH)
        return MENU_CATEGORY_PATH;
    SceIoStat stat;
    int status = sceIoGetstat(item->path, &stat);
    if (status < 0)
        return status;
    if (item->image ? !FIO_S_ISREG(stat.st_mode) : !FIO_S_ISDIR(stat.st_mode))
        return MENU_CATEGORY_CHANGED;
    status = sceIoGetstat(path, &stat);
    if (status == MENU_NO_FILE)
        return 0;
    return status < 0 ? status : MENU_CATEGORY_COLLISION;
}

static bool folder_limit_reached(const StorageVolume *volume, const Catalog *catalog,
                                 const MenuGroup *target, bool keeps_uncategorized)
{
    if (!catalog->categories.folder_mode || target->count)
        return false;
    unsigned visible = keeps_uncategorized &&
                       (catalog->categories.uncategorized & (1u << volume->id));
    for (unsigned i = 0; i < catalog->group_count; ++i)
        if (*catalog->groups[i].folder && catalog->groups[i].count)
            ++visible;
    return visible >= XMB_FOLDER_LIMIT;
}

static int move_entry(const StorageVolume *volume, const char *source, const char *dest)
{
    /* The PSP FAT driver's move takes paths relative to the device root.
       sceIoRename changes the name within the source directory. */
    const char *paths[] = { source + 4, dest + 4 };
    return sceIoDevctl(volume->device, FAT_MOVE, paths, sizeof(paths), NULL, 0);
}

CategoryMoveResult category_move(const StorageVolume *volume, const Catalog *catalog,
                                 const bool *selected, const MenuGroup *target)
{
    if (!volume->device || !catalog->categories.detected || !catalog->group_count ||
        *catalog->groups[0].folder || !category_folder(target->folder, catalog->categories.cat_prefix) ||
        !fat_name(target->folder))
        return (CategoryMoveResult){ .error = MENU_CATEGORY_TARGET };

    const MenuGroup *uncategorized = &catalog->groups[0];
    char base[2][32], folders[2][MENU_PATH];
    int exists[2];
    for (unsigned kind = 0; kind < 2; ++kind) {
        snprintf(base[kind], sizeof(base[kind]), "%s%s", volume->device, game_roots[kind]);
        snprintf(folders[kind], sizeof(folders[kind]), "%s/%s", base[kind], target->folder);
        exists[kind] = directory_status(folders[kind]);
    }
    if (exists[0] <= 0 && exists[1] <= 0)
        return (CategoryMoveResult){ .error = MENU_CATEGORY_TARGET };

    CategoryMoveResult result = {0};
    unsigned count = 0;
    char path[MENU_PATH];
    for (unsigned row = 0; row < uncategorized->count; ++row) {
        if (!selected[row])
            continue;
        const MenuItem *item = &catalog->items[uncategorized->first + row];
        int status = exists[item->image];
        if (status >= 0)
            status = move_destination(base[item->image], target, item, catalog->categories.folder_mode, path);
        if (status < 0)
            return (CategoryMoveResult){ .error = status, .item = item };
        ++count;
    }
    if (count && folder_limit_reached(volume, catalog, target, count < uncategorized->count))
        return (CategoryMoveResult){ .error = MENU_CATEGORY_COUNT };

    for (unsigned row = 0; row < uncategorized->count; ++row) {
        if (!selected[row])
            continue;
        const MenuItem *item = &catalog->items[uncategorized->first + row];
        unsigned kind = item->image;
        int status = move_destination(base[kind], target, item, catalog->categories.folder_mode, path);
        if (status >= 0 && !exists[kind]) {
            status = ensure_directory(folders[kind]);
            if (status >= 0)
                exists[kind] = 1;
        }
        if (status >= 0)
            status = move_entry(volume, item->path, path);
        if (status < 0) {
            result.error = status;
            result.item = item;
            break;
        }
        ++result.moved;
    }
    return result;
}
