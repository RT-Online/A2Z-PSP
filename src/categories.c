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

const char *category_title_part(const char *folder)
{
    const char *name = strip_cat(folder);
    return number_prefix(name) >= 0 ? name + 2 : name;
}

static int scan_names(const char *device, const char *name, const char *previous, bool cat_prefix,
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
            if ((!previous || strcmp(previous, entry.d_name)) &&
                category_folder(entry.d_name, cat_prefix) &&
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
                  const char *name, const char *previous, CategoryName *category)
{
    if (!device || !settings->detected ||
        (previous && !category_folder(previous, settings->cat_prefix)))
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
    int status = scan_names(device, title, previous, settings->cat_prefix, &numbered, used);
    if (status < 0)
        return status;

    int number = previous ? number_prefix(strip_cat(previous)) : -1;
    if (previous)
        numbered = explicitly_numbered || number_prefix(title) >= 0;
    char prefix[5] = "";
    if (previous && strip_cat(previous) != previous)
        memcpy(prefix, previous, 4);
    else if (settings->cat_prefix)
        strcpy(prefix, "CAT_");
    char digits[3] = "";
    if (number < 0 && numbered) {
        /* Append to the existing order. Reuse a gap if it already reaches 99. */
        number = CATEGORY_NUMBERS - 1;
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
    }
    if (number >= 0) {
        digits[0] = '0' + number / 10;
        digits[1] = '0' + number % 10;
    }
    strcpy(category->title, title);
    snprintf(category->folder, sizeof(category->folder), "%s%s%s", prefix, digits, title);
    if (!category_folder(category->folder, settings->cat_prefix))
        return MENU_CATEGORY_NAME;
    if (previous && !strcmp(previous, category->folder))
        return MENU_CATEGORY_UNCHANGED;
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
                    const CategoryName *category)
{
    CategoryName current;
    int status = category_plan(device, settings, category->requested, NULL, &current);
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

static int group_path(const char *device, unsigned kind, const char *folder, char path[MENU_PATH])
{
    char root[32];
    snprintf(root, sizeof(root), "%s%s", device, game_roots[kind]);
    if (!*folder) {
        strcpy(path, root);
        return directory_status(path);
    }

    snprintf(path, MENU_PATH, "%s/%s", root, folder);
    SceUID fd = sceIoDopen(root);
    if (fd < 0)
        return fd == MENU_NO_FILE ? 0 : fd;

    /* Categories Lite pairs exact folder names, even on case-insensitive FAT. */
    SceIoDirent entry = {0};
    int status, found = 0;
    while ((status = sceIoDread(fd, &entry)) > 0) {
        entry.d_name[sizeof(entry.d_name) - 1] = '\0';
        if (!strcmp(entry.d_name, folder)) {
            found = FIO_S_ISDIR(entry.d_stat.st_mode) ? 1 : MENU_CATEGORY_EXISTS;
            break;
        }
        if (!strcasecmp(entry.d_name, folder))
            found = MENU_CATEGORY_EXISTS;
    }
    sceIoDclose(fd);
    if (status < 0)
        return status;
    if (found > 0 && kind == 0) {
        char boot[MENU_PATH];
        status = game_folder_boot(path, boot);
        if (status)
            return status < 0 ? status : MENU_CATEGORY_EXISTS;
    }
    return found;
}

static int read_group(const char *device, const CategorySettings *settings, const char *folder,
                      char paths[2][MENU_PATH], bool present[2])
{
    if (!device || !settings->detected || !category_folder(folder, settings->cat_prefix) ||
        !fat_name(folder))
        return MENU_CATEGORY_TARGET;
    for (unsigned kind = 0; kind < 2; ++kind) {
        int status = group_path(device, kind, folder, paths[kind]);
        if (status < 0 && status != MENU_CATEGORY_EXISTS)
            return status;
        present[kind] = status > 0;
    }
    return present[0] || present[1] ? 0 : MENU_CATEGORY_TARGET;
}

static int check_group_contents(const char *path, size_t new_name_length)
{
    SceUID fd = sceIoDopen(path);
    if (fd < 0)
        return fd;
    SceIoDirent entry = {0};
    int status;
    while ((status = sceIoDread(fd, &entry)) > 0) {
        entry.d_name[sizeof(entry.d_name) - 1] = '\0';
        if (!strcmp(entry.d_name, ".") || !strcmp(entry.d_name, ".."))
            continue;
        if (!new_name_length) {
            status = MENU_CATEGORY_NOT_EMPTY;
            break;
        }
        if (FIO_S_ISDIR(entry.d_stat.st_mode) &&
            new_name_length + strlen(entry.d_name) > FOLDER_PATH_LIMIT) {
            status = MENU_CATEGORY_PATH;
            break;
        }
    }
    sceIoDclose(fd);
    return status;
}

static int rename_folder(const char *from, const char *to)
{
    if (strcasecmp(from, to))
        return sceIoRename(from, to);

    /* A case-only rename needs an intermediate name on FAT. */
    char temporary[MENU_PATH];
    int parent = (int)(strrchr(from, '/') - from);
    SceIoStat stat;
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        snprintf(temporary, sizeof(temporary), "%.*s/CAT_A2Z rename %02u", parent, from, attempt);
        int status = sceIoGetstat(temporary, &stat);
        if (status >= 0)
            continue;
        if (status != MENU_NO_FILE)
            return status;
        status = sceIoRename(from, temporary);
        if (status < 0)
            return status;
        status = sceIoRename(temporary, to);
        if (status < 0 && sceIoRename(temporary, from) < 0)
            return MENU_CATEGORY_ROLLBACK;
        return status;
    }
    return MENU_CATEGORY_EXISTS;
}

int category_rename(const char *device, const CategorySettings *settings,
                    const char *previous, const CategoryName *category)
{
    char from[2][MENU_PATH], to[2][MENU_PATH];
    bool present[2];
    int status = read_group(device, settings, previous, from, present);
    if (status < 0)
        return status;

    CategoryName current;
    status = category_plan(device, settings, category->requested, previous, &current);
    if (status < 0)
        return status;
    if (strcmp(current.folder, category->folder))
        return MENU_CATEGORY_CHANGED;

    bool case_only = !strcasecmp(previous, current.folder);
    for (unsigned kind = 0; kind < 2; ++kind) {
        status = group_path(device, kind, current.folder, to[kind]);
        if (status > 0)
            return MENU_CATEGORY_EXISTS;
        if (status < 0 && !(case_only && present[kind] && status == MENU_CATEGORY_EXISTS))
            return status;
    }
    if (settings->folder_mode && present[0]) {
        status = check_group_contents(from[0], strlen(current.folder));
        if (status < 0)
            return status;
    }

    if (present[0]) {
        status = rename_folder(from[0], to[0]);
        if (status < 0)
            return status;
    }
    if (present[1]) {
        status = rename_folder(from[1], to[1]);
        if (status < 0 && present[0] && rename_folder(to[0], from[0]) < 0)
            return MENU_CATEGORY_ROLLBACK;
        return status;
    }
    return 0;
}

int category_delete(const char *device, const CategorySettings *settings, const char *folder)
{
    char paths[2][MENU_PATH];
    bool present[2];
    int status = read_group(device, settings, folder, paths, present);
    if (status < 0)
        return status;
    for (unsigned kind = 0; kind < 2; ++kind) {
        if (!present[kind])
            continue;
        status = check_group_contents(paths[kind], 0);
        if (status < 0)
            return status;
    }

    if (present[0]) {
        status = sceIoRmdir(paths[0]);
        if (status < 0)
            return status;
    }
    if (present[1]) {
        status = sceIoRmdir(paths[1]);
        if (status < 0 && present[0] && ensure_directory(paths[0]) < 0)
            return MENU_CATEGORY_ROLLBACK;
        return status;
    }
    return 0;
}

static int move_destination(const char *parent, const char *destination, const MenuGroup *source,
                            const MenuGroup *target, const MenuItem *item, bool folder_mode,
                            char path[MENU_PATH])
{
    size_t base = strlen(parent);
    if (strncmp(item->path, parent, base) || item->path[base] != '/' ||
        strcmp(item->category, source->folder))
        return MENU_CATEGORY_CHANGED;
    const char *name = item->path + base + 1;
    if (!component_ok(name, strlen(name)) || (item->image && !image_name(name)))
        return MENU_CATEGORY_CHANGED;
    if (folder_mode && !item->image && strlen(target->folder) + strlen(name) > FOLDER_PATH_LIMIT)
        return MENU_CATEGORY_PATH;

    int length = snprintf(path, MENU_PATH, "%s/%s", destination, name);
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
                                 const MenuGroup *source, const MenuGroup *target, unsigned moved)
{
    bool show_uncategorized = catalog->categories.uncategorized & (1u << volume->id);
    if (!catalog->categories.folder_mode || target->count ||
        (!*target->folder && !show_uncategorized))
        return false;
    unsigned visible = 0;
    for (unsigned i = 0; i < catalog->group_count; ++i) {
        const MenuGroup *group = &catalog->groups[i];
        if (group == source && moved == group->count)
            continue;
        if (group->count && (*group->folder || show_uncategorized))
            ++visible;
    }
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
                                 const MenuGroup *source, const bool *selected,
                                 const MenuGroup *target)
{
    bool prefixed = catalog->categories.cat_prefix;
    if (!volume->device || !catalog->categories.detected ||
        !strcasecmp(source->folder, target->folder) ||
        (*source->folder && !category_folder(source->folder, prefixed)) ||
        (*target->folder && (!category_folder(target->folder, prefixed) || !fat_name(target->folder))))
        return (CategoryMoveResult){ .error = MENU_CATEGORY_TARGET };

    char from[2][MENU_PATH], to[2][MENU_PATH];
    int source_exists[2], target_exists[2];
    for (unsigned kind = 0; kind < 2; ++kind) {
        source_exists[kind] = group_path(volume->device, kind, source->folder, from[kind]);
        target_exists[kind] = group_path(volume->device, kind, target->folder, to[kind]);
    }
    if (target_exists[0] <= 0 && target_exists[1] <= 0)
        return (CategoryMoveResult){ .error = MENU_CATEGORY_TARGET };

    CategoryMoveResult result = {0};
    unsigned count = 0;
    char path[MENU_PATH];
    for (unsigned row = 0; row < source->count; ++row) {
        if (!selected[row])
            continue;
        const MenuItem *item = &catalog->items[source->first + row];
        unsigned kind = item->image;
        int status = source_exists[kind] > 0 ? target_exists[kind] : MENU_CATEGORY_CHANGED;
        if (status >= 0)
            status = move_destination(from[kind], to[kind], source, target, item,
                                      catalog->categories.folder_mode, path);
        if (status < 0)
            return (CategoryMoveResult){ .error = status, .item = item };
        ++count;
    }
    if (count && folder_limit_reached(volume, catalog, source, target, count))
        return (CategoryMoveResult){ .error = MENU_CATEGORY_COUNT };

    for (unsigned row = 0; row < source->count; ++row) {
        if (!selected[row])
            continue;
        const MenuItem *item = &catalog->items[source->first + row];
        unsigned kind = item->image;
        int status = move_destination(from[kind], to[kind], source, target, item,
                                      catalog->categories.folder_mode, path);
        if (status >= 0 && !target_exists[kind]) {
            status = sceIoMkdir(to[kind], 0777);
            if (status >= 0)
                target_exists[kind] = 1;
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
