#include "catalog.h"
#include "categories.h"
#include "metadata.h"
#include "storage.h"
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
    unsigned group_capacity;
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

int game_folder_boot(const char *directory, char path[MENU_PATH])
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

static int add_group(Scan *scan, const char *folder)
{
    Catalog *catalog = scan->catalog;
    for (unsigned i = 0; i < catalog->group_count; ++i)
        if (!strcmp(catalog->groups[i].folder, folder))
            return 0;
    if (catalog->group_count == MENU_LIMIT)
        return MENU_LIMIT_REACHED;
    if (catalog->group_count == scan->group_capacity) {
        unsigned capacity = scan->group_capacity ? 2 * scan->group_capacity : 16;
        MenuGroup *groups = realloc(catalog->groups, capacity * sizeof(*groups));
        if (!groups)
            return MENU_NO_MEMORY;
        scan->group_capacity = capacity;
        catalog->groups = groups;
    }
    MenuGroup *group = &catalog->groups[catalog->group_count++];
    *group = (MenuGroup){0};
    strcpy(group->folder, folder);
    const char *name = folder;
    if (*name && catalog->cat_prefix)
        name += 4;
    if (catalog->categories.numbered && name[0] >= '0' && name[0] <= '9' &&
        name[1] >= '0' && name[1] <= '9' && name[2])
        name += 2;
    if (!copy_title(group->title, sizeof(group->title), name))
        strcpy(group->title, "Uncategorized");
    return 0;
}

static int scan_directory(Scan *scan, const char *base, const char *category, bool images)
{
    SceUID fd = sceIoDopen(base);
    if (fd < 0)
        return fd == MENU_NO_FILE && !*category ? 0 : fd;

    unsigned before = scan->catalog->count;
    bool has_entries = false;
    SceIoDirent entry = {0};
    int status;
    while ((status = sceIoDread(fd, &entry)) > 0) {
        entry.d_name[sizeof(entry.d_name) - 1] = '\0';
        const char *name = entry.d_name;
        if (!component_ok(name, strlen(name)))
            continue;
        has_entries = true;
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
        } else if (!images && directory && (status = game_folder_boot(path, boot)) != 0) {
            if (status > 0)
                status = add_item(scan, path, name, category, boot, false);
        } else if (directory && !*category && category_folder(name, scan->catalog->cat_prefix)) {
            status = scan_directory(scan, path, name, images);
        }
        if (status < 0)
            break;
    }
    sceIoDclose(fd);
    if (status >= 0 && *category && (scan->catalog->count > before ||
        (!has_entries && scan->catalog->categories.detected && category_folder(category, false))))
        status = add_group(scan, category);
    return status;
}

static int compare_folders(const char *a, const char *b)
{
    int result = title_compare(a, b);
    return result ? result : strcmp(a, b);
}

static int compare_items(const void *left, const void *right)
{
    const MenuItem *a = left, *b = right;
    int result = compare_folders(a->category, b->category);
    if (!result)
        result = title_compare(a->title, b->title);
    if (!result)
        result = strcmp(a->path, b->path);
    return result;
}

static int compare_groups(const void *left, const void *right)
{
    const MenuGroup *a = left, *b = right;
    return compare_folders(a->folder, b->folder);
}

static int build_groups(Scan *scan)
{
    Catalog *catalog = scan->catalog;
    if (catalog->count) {
        qsort(catalog->items, catalog->count, sizeof(*catalog->items), compare_items);
        if (!*catalog->items[0].category) {
            int status = add_group(scan, "");
            if (status < 0)
                return status;
        }
    }
    if (catalog->group_count)
        qsort(catalog->groups, catalog->group_count, sizeof(*catalog->groups), compare_groups);

    unsigned next = 0;
    for (unsigned i = 0; i < catalog->group_count; ++i) {
        MenuGroup *group = &catalog->groups[i];
        group->first = next;
        while (next < catalog->count && !strcmp(group->folder, catalog->items[next].category))
            ++next;
        group->count = next - group->first;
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
    catalog->categories = categories_detect();
    catalog->cat_prefix = mode == PREFIX_CAT ||
                          (mode == PREFIX_AUTO && catalog->categories.cat_prefix);

    char path[32];
    snprintf(path, sizeof(path), "%s%s", device, game_roots[0]);
    int status = scan_directory(&scan, path, "", false);
    if (status >= 0) {
        snprintf(path, sizeof(path), "%s%s", device, game_roots[1]);
        status = scan_directory(&scan, path, "", true);
    }
    if (status >= 0)
        status = build_groups(&scan);
    if (status < 0)
        catalog_clear(catalog);
    return status;
}
