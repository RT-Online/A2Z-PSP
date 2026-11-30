#include "catalog.h"
#include "metadata.h"
#include "text.h"

#include <pspiofilemgr.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *const boot_files[] = { "EBOOT.PBP", "FBOOT.PBP", "VBOOT.PBP" };

typedef struct {
    Catalog *catalog;
    MenuProgress progress;
    bool numbered;
} Scan;

bool component_ok(const char *name, size_t length)
{
    if (!length || length >= MENU_NAME || name[0] == '.')
        return false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 32 || c == ':' || c == '/' || c == '\\')
            return false;
    }
    return true;
}

bool device_present(const char *device)
{
    char path[8];
    snprintf(path, sizeof(path), "%s/", device);
    SceUID fd = sceIoDopen(path);
    if (fd < 0)
        return false;
    sceIoDclose(fd);
    return true;
}

static bool config_at(const char *device, uint32_t config[5])
{
    char path[48];
    snprintf(path, sizeof(path), "%s/seplugins/gclite.bin", device);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return false;
    int size = sceIoRead(fd, config, 5 * sizeof(*config));
    sceIoClose(fd);
    /* Older Game Categories Lite versions did not store a category-sort flag. */
    if (size == 4 * (int)sizeof(*config))
        config[4] = 0;
    return (size == 4 * (int)sizeof(*config) || size == 5 * (int)sizeof(*config)) && config[0] <= 2 &&
           config[1] <= 1 && config[4] <= 1;
}

static void category_options(Scan *scan, PrefixMode mode)
{
    uint32_t config[5] = {0};
    bool configured = config_at("ef0:", config) || config_at("ms0:", config);
    scan->numbered = configured && config[4];
    scan->catalog->cat_prefix = mode == PREFIX_CAT ||
                                 (mode == PREFIX_AUTO && configured && config[1]);
}

static int find_boot(const char *directory, char *path)
{
    for (unsigned i = 0; i < sizeof(boot_files) / sizeof(*boot_files); ++i) {
        int length = snprintf(path, MENU_PATH, "%s/%s", directory, boot_files[i]);
        if (length < 0 || length >= MENU_PATH)
            return MENU_LIMIT_REACHED;
        SceIoStat stat;
        int status = sceIoGetstat(path, &stat);
        if (status >= 0 && FIO_S_ISREG(stat.st_mode))
            return 1;
        if (status < 0 && status != MENU_NO_FILE)
            return status;
    }
    return 0;
}

static int add_item(Scan *scan, const char *path, const char *name,
                    const char *category, const char *boot, bool image)
{
    Catalog *catalog = scan->catalog;
    if (catalog->count == MENU_LIMIT)
        return MENU_LIMIT_REACHED;
    if (catalog->count == catalog->capacity) {
        unsigned capacity = catalog->capacity ? catalog->capacity * 2 : 32;
        MenuItem *items = realloc(catalog->items, capacity * sizeof(*items));
        if (!items)
            return MENU_NO_MEMORY;
        catalog->items = items;
        catalog->capacity = capacity;
    }

    MenuItem *item = &catalog->items[catalog->count++];
    strcpy(item->path, path);
    strcpy(item->category, category);
    item->image = image;
    item->filename = image ? !read_disc_title(path, item->title, sizeof(item->title)) :
                             !read_pbp_title(boot, item->title, sizeof(item->title));
    if (item->filename) {
        char basename[MENU_NAME];
        strcpy(basename, name);
        if (image)
            *strrchr(basename, '.') = '\0';
        if (!copy_title(item->title, sizeof(item->title), basename))
            strcpy(item->title, "(Untitled)");
        ++catalog->filenames;
    }
    scan->progress("Reading titles", catalog->count, 0);
    return 0;
}

static int scan_directory(Scan *scan, const char *base, const char *category, bool images)
{
    SceUID fd = sceIoDopen(base);
    if (fd < 0)
        return fd == MENU_NO_FILE && !*category ? 0 : fd;

    SceIoDirent entry = {0};
    int status;
    while ((status = sceIoDread(fd, &entry)) > 0) {
        entry.d_name[sizeof(entry.d_name) - 1] = '\0';
        const char *name = entry.d_name;
        if (!component_ok(name, strlen(name)))
            continue;
        if (images && !*category && strcasecmp(name, "VIDEO") == 0)
            continue;
        if (!images && strcasecmp(name, "UPDATE") == 0)
            continue;

        char path[MENU_PATH], boot[MENU_PATH];
        int length = snprintf(path, sizeof(path), "%s/%s", base, name);
        if (length < 0 || length >= (int)sizeof(path)) {
            status = MENU_LIMIT_REACHED;
            break;
        }
        bool directory = FIO_S_ISDIR(entry.d_stat.st_mode);
        if (images && FIO_S_ISREG(entry.d_stat.st_mode) && image_name(name)) {
            status = add_item(scan, path, name, category, NULL, true);
        } else if (!images && directory && (status = find_boot(path, boot)) != 0) {
            if (status > 0)
                status = add_item(scan, path, name, category, boot, false);
        } else if (directory && !*category) {
            bool prefixed = strncmp(name, "CAT_", 4) == 0;
            if (!scan->catalog->cat_prefix || (prefixed && name[4]))
                status = scan_directory(scan, path, name + (scan->catalog->cat_prefix ? 4 : 0),
                                        images);
        }
        if (status < 0)
            break;
    }
    sceIoDclose(fd);
    return status;
}

static int compare_items(const void *left, const void *right)
{
    const MenuItem *a = left, *b = right;
    int result = title_compare(a->category, b->category);
    if (!result)
        result = strcmp(a->category, b->category);
    if (!result)
        result = title_compare(a->title, b->title);
    if (!result)
        result = strcmp(a->path, b->path);
    return result;
}

static int build_groups(Catalog *catalog, bool numbered)
{
    if (!catalog->count)
        return 0;
    qsort(catalog->items, catalog->count, sizeof(*catalog->items), compare_items);
    unsigned count = 1;
    for (unsigned i = 1; i < catalog->count; ++i)
        if (strcmp(catalog->items[i - 1].category, catalog->items[i].category) != 0)
            ++count;

    catalog->groups = calloc(count, sizeof(*catalog->groups));
    if (!catalog->groups)
        return MENU_NO_MEMORY;

    unsigned first = 0;
    while (first < catalog->count) {
        const char *name = catalog->items[first].category;
        unsigned end = first + 1;
        while (end < catalog->count && strcmp(name, catalog->items[end].category) == 0)
            ++end;
        MenuGroup *group = &catalog->groups[catalog->group_count++];
        group->first = first;
        group->count = end - first;
        if (numbered && name[0] >= '0' && name[0] <= '9' &&
            name[1] >= '0' && name[1] <= '9' && name[2])
            name += 2;
        if (!copy_title(group->title, sizeof(group->title), name))
            strcpy(group->title, "Uncategorized");
        first = end;
    }
    return 0;
}

void catalog_clear(Catalog *catalog)
{
    free(catalog->items);
    free(catalog->groups);
    *catalog = (Catalog){0};
}

int catalog_scan(Catalog *catalog, const char *device, PrefixMode mode, MenuProgress progress)
{
    catalog_clear(catalog);
    if (!device_present(device))
        return MENU_NO_FILE;
    Scan scan = { .catalog = catalog, .progress = progress };
    category_options(&scan, mode);

    char path[32];
    snprintf(path, sizeof(path), "%s/PSP/GAME", device);
    int status = scan_directory(&scan, path, "", false);
    if (status >= 0) {
        snprintf(path, sizeof(path), "%s/ISO", device);
        status = scan_directory(&scan, path, "", true);
    }
    if (status >= 0)
        status = build_groups(catalog, scan.numbered);
    if (status < 0)
        catalog_clear(catalog);
    return status;
}
