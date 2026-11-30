#include "order.h"
#include "metadata.h"
#include "text.h"

#include <pspiofilemgr.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define JOURNAL_DIR "/PSP/MENUAZ"
#define JOURNAL_TEMP "staging.dat"
#define JOURNAL_PENDING "pending.dat"
#define JOURNAL_UNDO "undo.dat"

enum { CHANGE_CREATION = 0x08, CHANGE_MODIFIED = 0x20 };

typedef struct {
    uint64_t size;
    ScePspDateTime creation;
    ScePspDateTime modified;
    ScePspDateTime sorted;
    char path[MENU_PATH];
    uint32_t directory;
} Change;

typedef struct {
    unsigned char magic[8];
    uint32_t count;
    uint32_t record_size;
    uint32_t crc;
} Header;

typedef struct {
    Change *changes;
    unsigned count;
} Plan;

typedef struct {
    ScePspDateTime primary;
    ScePspDateTime secondary;
    unsigned row;
} OrderKey;

static const unsigned char magic[8] = { 'M', 'E', 'N', 'U', 'A', 'Z', 0, 1 };

static void journal_path(char path[64], const char *device, const char *file)
{
    snprintf(path, 64, "%s" JOURNAL_DIR "/%s", device, file);
}

static int date_compare(const ScePspDateTime *a, const ScePspDateTime *b)
{
    const unsigned first[] = { a->year, a->month, a->day, a->hour, a->minute, a->second, a->microsecond };
    const unsigned second[] = { b->year, b->month, b->day, b->hour, b->minute, b->second, b->microsecond };
    for (unsigned i = 0; i < sizeof(first) / sizeof(*first); ++i) {
        if (first[i] != second[i])
            return first[i] < second[i] ? -1 : 1;
    }
    return 0;
}

static bool date_ok(const ScePspDateTime *date)
{
    return date->year >= 1980 && date->year <= 2107 && date->month >= 1 &&
           date->month <= 12 && date->day >= 1 && date->day <= 31 &&
           date->hour < 24 && date->minute < 60 && date->second < 60 &&
           date->microsecond < 1000000;
}

static ScePspDateTime date_for_rank(unsigned rank)
{
    /* Even seconds are exactly representable by a FAT modification timestamp. */
    return (ScePspDateTime){
        .year = 2020, .month = 6, .day = 1,
        .hour = 12 + rank / (60 * 30),
        .minute = rank / 30 % 60, .second = rank % 30 * 2
    };
}

static bool same_item(const Change *change, const SceIoStat *stat)
{
    if (change->directory)
        return FIO_S_ISDIR(stat->st_mode);
    return FIO_S_ISREG(stat->st_mode) && change->size == (uint64_t)stat->st_size;
}

static void set_error(OrderResult *result, int error, const char *path)
{
    if (result->error)
        return;
    result->error = error;
    if (path) {
        const char *name = strrchr(path, '/');
        copy_title(result->item, sizeof(result->item), name ? name + 1 : path);
    }
}

static int read_item_stat(const MenuItem *item, SceIoStat *stat)
{
    int status = sceIoGetstat(item->path, stat);
    if (status < 0)
        return status;
    bool matches = item->image ? FIO_S_ISREG(stat->st_mode) : FIO_S_ISDIR(stat->st_mode);
    return matches ? 0 : MENU_FILE_CHANGED;
}

static int compare_order_keys(const void *left, const void *right)
{
    const OrderKey *a = left, *b = right;
    int result = date_compare(&b->primary, &a->primary);
    if (!result)
        result = date_compare(&b->secondary, &a->secondary);
    if (!result)
        result = (a->row > b->row) - (a->row < b->row);
    return result;
}

OrderResult order_read_group(const Catalog *catalog, const MenuGroup *group,
                             unsigned *rows, MenuProgress progress)
{
    OrderResult result = {0};
    OrderKey *keys = malloc(group->count * sizeof(*keys));
    if (!keys)
        return (OrderResult){ .error = MENU_NO_MEMORY };

    for (unsigned i = 0; i < group->count; ++i) {
        const MenuItem *item = &catalog->items[group->first + i];
        SceIoStat stat;
        int status = read_item_stat(item, &stat);
        if (status < 0) {
            set_error(&result, status, item->path);
            break;
        }
        /* CFW uses the image creation date for the virtual game entry. */
        keys[i].primary = item->image ? stat.sce_st_ctime : stat.sce_st_mtime;
        keys[i].secondary = item->image ? stat.sce_st_mtime : stat.sce_st_ctime;
        keys[i].row = i;
        progress("Reading current order", i + 1, group->count);
    }
    if (!result.error) {
        qsort(keys, group->count, sizeof(*keys), compare_order_keys);
        for (unsigned i = 0; i < group->count; ++i)
            rows[i] = keys[i].row;
    }
    free(keys);
    return result;
}

static bool valid_rows(const unsigned *rows, unsigned count)
{
    bool seen[MENU_LIMIT] = {0};
    for (unsigned i = 0; i < count; ++i) {
        if (rows[i] >= count || seen[rows[i]])
            return false;
        seen[rows[i]] = true;
    }
    return true;
}

static OrderResult make_plan(Plan *plan, const Catalog *catalog, int group,
                             const unsigned *rows, MenuProgress progress)
{
    OrderResult result = {0};
    unsigned first = group < 0 ? 0 : (unsigned)group;
    unsigned last = group < 0 ? catalog->group_count : first + 1;
    unsigned capacity = group < 0 ? catalog->count : catalog->groups[first].count;
    if (capacity < 2)
        return result;
    plan->changes = calloc(capacity, sizeof(*plan->changes));
    if (!plan->changes) {
        result.error = MENU_NO_MEMORY;
        return result;
    }

    unsigned checked = 0;
    for (unsigned n = first; n < last; ++n) {
        const MenuGroup *section = &catalog->groups[n];
        if (section->count < 2)
            continue;
        Change *entries = plan->changes + plan->count;
        bool ordered = true;
        for (unsigned i = 0; i < section->count; ++i) {
            unsigned row = rows ? rows[i] : i;
            const MenuItem *item = &catalog->items[section->first + row];
            SceIoStat stat;
            int status = read_item_stat(item, &stat);
            if (status < 0) {
                set_error(&result, status, item->path);
                return result;
            }
            if (!date_ok(&stat.sce_st_ctime) || !date_ok(&stat.sce_st_mtime)) {
                set_error(&result, MENU_BAD_DATES, item->path);
                return result;
            }
            Change *entry = &entries[i];
            memset(entry, 0, sizeof(*entry));
            strcpy(entry->path, item->path);
            entry->directory = !item->image;
            entry->size = item->image ? (uint64_t)stat.st_size : 0;
            entry->creation = stat.sce_st_ctime;
            entry->modified = stat.sce_st_mtime;
            entry->sorted = date_for_rank(section->count - 1 - i);
            if (i && (date_compare(&entries[i - 1].creation, &entry->creation) <= 0 ||
                      date_compare(&entries[i - 1].modified, &entry->modified) <= 0))
                ordered = false;
            progress("Checking dates", ++checked, capacity);
        }
        if (!ordered)
            plan->count += section->count;
    }
    return result;
}

static int present_file(const char *path)
{
    SceIoStat stat;
    int status = sceIoGetstat(path, &stat);
    if (status == MENU_NO_FILE)
        return 0;
    if (status < 0)
        return status;
    return FIO_S_ISREG(stat.st_mode) ? 1 : MENU_BAD_BACKUP;
}

int backup_status(const char *device, bool pending)
{
    if (!device)
        return MENU_NO_FILE;
    char path[64];
    journal_path(path, device, pending ? JOURNAL_PENDING : JOURNAL_UNDO);
    return present_file(path);
}

static int sync_device(const StorageVolume *volume)
{
    int status = sceIoSync(volume->device, 0);
    if (status >= 0)
        return 0;
    /* Some drivers expose their filesystem sync under the FAT device name. */
    return sceIoSync(volume->fat_driver, 0);
}

static bool valid_change(const Change *change, const char *device)
{
    const char *path = change->path;
    if (change->directory > 1 || !memchr(path, '\0', sizeof(change->path)) ||
        strncmp(path, device, 4) != 0 || !date_ok(&change->creation) ||
        !date_ok(&change->modified) || !date_ok(&change->sorted))
        return false;
    const char *prefix = change->directory ? "/PSP/GAME/" : "/ISO/";
    size_t length = strlen(prefix);
    if (strncmp(path + 4, prefix, length) != 0)
        return false;
    const char *leaf = path + 4 + length;
    const char *split = strchr(leaf, '/');
    if (split) {
        if (!component_ok(leaf, split - leaf))
            return false;
        leaf = split + 1;
    }
    return component_ok(leaf, strlen(leaf)) && (change->directory || image_name(leaf));
}

static int read_all(SceUID fd, void *dest, unsigned size)
{
    unsigned char *out = dest;
    while (size) {
        unsigned request = size < 65536 ? size : 65536;
        int bytes = sceIoRead(fd, out, request);
        if (bytes <= 0)
            return bytes < 0 ? bytes : MENU_SHORT_IO;
        out += bytes;
        size -= (unsigned)bytes;
    }
    return 0;
}

static int write_all(SceUID fd, const void *source, unsigned size)
{
    const unsigned char *data = source;
    while (size) {
        unsigned request = size < 65536 ? size : 65536;
        int bytes = sceIoWrite(fd, data, request);
        if (bytes <= 0)
            return bytes < 0 ? bytes : MENU_SHORT_IO;
        data += bytes;
        size -= (unsigned)bytes;
    }
    return 0;
}

static int load_plan(const char *filename, const char *device, const char *alternate, Plan *plan)
{
    char path[64];
    journal_path(path, device, filename);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return fd;

    Header header;
    int status = read_all(fd, &header, sizeof(header));
    if (status >= 0 && (memcmp(header.magic, magic, sizeof(magic)) ||
        !header.count || header.count > MENU_LIMIT || header.record_size != sizeof(Change)))
        status = MENU_BAD_BACKUP;
    if (status >= 0) {
        unsigned bytes = header.count * sizeof(Change);
        SceOff end = sceIoLseek(fd, 0, PSP_SEEK_END);
        if (end != (SceOff)(sizeof(header) + bytes) ||
            sceIoLseek(fd, sizeof(header), PSP_SEEK_SET) != sizeof(header)) {
            status = MENU_BAD_BACKUP;
        } else {
            plan->changes = malloc(bytes);
            status = plan->changes ? read_all(fd, plan->changes, bytes) : MENU_NO_MEMORY;
            if (status >= 0 && crc32(0, (const Bytef *)plan->changes, bytes) != header.crc)
                status = MENU_BAD_BACKUP;
            const char *recorded_device = device;
            if (status >= 0 && alternate && strncmp(plan->changes[0].path, alternate, 4) == 0)
                recorded_device = alternate;
            for (unsigned i = 0; status >= 0 && i < header.count; ++i) {
                Change *change = &plan->changes[i];
                if (!valid_change(change, recorded_device))
                    status = MENU_BAD_BACKUP;
                else if (recorded_device != device)
                    memcpy(change->path, device, 4);
            }
            if (status >= 0)
                plan->count = header.count;
        }
    }
    sceIoClose(fd);
    return status;
}

static int save_pending(const StorageVolume *volume, const Plan *plan)
{
    const char *device = volume->device;
    char directory[48];
    snprintf(directory, sizeof(directory), "%s" JOURNAL_DIR, device);
    SceIoStat stat;
    int status = sceIoGetstat(directory, &stat);
    if (status == MENU_NO_FILE) {
        /* Some ISO-only cards lack the PSP directory. */
        char parent[16];
        snprintf(parent, sizeof(parent), "%s/PSP", device);
        sceIoMkdir(parent, 0777);
        status = sceIoMkdir(directory, 0777);
    } else if (status >= 0 && !FIO_S_ISDIR(stat.st_mode)) {
        status = MENU_BAD_BACKUP;
    }
    if (status < 0)
        return status;

    char temporary[64], pending[64];
    journal_path(temporary, device, JOURNAL_TEMP);
    journal_path(pending, device, JOURNAL_PENDING);
    SceUID fd = sceIoOpen(temporary, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0666);
    if (fd < 0)
        return fd;
    const unsigned bytes = plan->count * sizeof(*plan->changes);
    Header header = { .count = plan->count, .record_size = sizeof(Change),
                      .crc = crc32(0, (const Bytef *)plan->changes, bytes) };
    memcpy(header.magic, magic, sizeof(magic));
    status = write_all(fd, &header, sizeof(header));
    if (status >= 0)
        status = write_all(fd, plan->changes, bytes);
    int close_status = sceIoClose(fd);
    if (status >= 0)
        status = close_status;
    if (status >= 0) {
        Plan verification = {0};
        status = load_plan(JOURNAL_TEMP, device, NULL, &verification);
        free(verification.changes);
    }
    if (status >= 0)
        status = sceIoRename(temporary, pending);
    if (status >= 0)
        status = sync_device(volume);
    return status;
}

static int update_dates(const Change *entry, SceIoStat *stat,
                        const ScePspDateTime *creation, const ScePspDateTime *modified)
{
    int flags = 0;
    if (date_compare(creation, &stat->sce_st_ctime))
        flags |= CHANGE_CREATION;
    if (date_compare(modified, &stat->sce_st_mtime))
        flags |= CHANGE_MODIFIED;
    if (!flags)
        return 0;
    stat->sce_st_ctime = *creation;
    stat->sce_st_mtime = *modified;
    int status = sceIoChstat(entry->path, stat, flags);
    if (status < 0)
        return status;
    status = sceIoGetstat(entry->path, stat);
    if (status < 0)
        return status;
    if (date_compare(creation, &stat->sce_st_ctime) || date_compare(modified, &stat->sce_st_mtime))
        return MENU_DATES_UNCHANGED;
    return 1;
}

static OrderResult write_dates(const Plan *plan, bool restore, MenuProgress progress)
{
    OrderResult result = {0};
    for (unsigned i = 0; i < plan->count; ++i) {
        const Change *entry = &plan->changes[i];
        SceIoStat stat;
        int status = sceIoGetstat(entry->path, &stat);
        if (status >= 0) {
            bool creation_matches = date_compare(&stat.sce_st_ctime, &entry->creation) == 0 ||
                (restore && date_compare(&stat.sce_st_ctime, &entry->sorted) == 0);
            bool modified_matches = date_compare(&stat.sce_st_mtime, &entry->modified) == 0 ||
                (restore && date_compare(&stat.sce_st_mtime, &entry->sorted) == 0);
            if (!same_item(entry, &stat) || !creation_matches || !modified_matches) {
                status = MENU_FILE_CHANGED;
            } else {
                status = update_dates(entry, &stat, restore ? &entry->creation : &entry->sorted,
                                                   restore ? &entry->modified : &entry->sorted);
            }
        }
        if (status > 0)
            ++result.changed;
        if (restore && (status == MENU_FILE_CHANGED || status == MENU_NO_FILE)) {
            ++result.skipped;
        } else if (status < 0) {
            set_error(&result, status, entry->path);
            if (!restore)
                break;
        }
        progress(restore ? "Restoring dates" : "Saving order", i + 1, plan->count);
    }
    return result;
}

static int finish_restore(const StorageVolume *volume, bool pending)
{
    int status = sync_device(volume);
    if (status < 0)
        return status;
    char path[64];
    journal_path(path, volume->device, pending ? JOURNAL_PENDING : JOURNAL_UNDO);
    return sceIoRemove(path);
}

static int commit_sort(const StorageVolume *volume)
{
    const char *device = volume->device;
    char undo[64], pending[64];
    journal_path(undo, device, JOURNAL_UNDO);
    journal_path(pending, device, JOURNAL_PENDING);
    int status = sceIoRemove(undo);
    if (status >= 0 || status == MENU_NO_FILE)
        status = sceIoRename(pending, undo);
    if (status >= 0)
        status = sync_device(volume);
    return status;
}

OrderResult order_apply(const StorageVolume *volume, const Catalog *catalog, int group,
                        const unsigned *rows, MenuProgress progress)
{
    const char *device = volume->device;
    if (!device)
        return (OrderResult){ .error = MENU_NO_FILE };
    if (group < -1 || group >= (int)catalog->group_count ||
        (rows && (group < 0 || catalog->groups[group].count > MENU_LIMIT ||
                  !valid_rows(rows, catalog->groups[group].count))))
        return (OrderResult){ .error = MENU_INVALID_ORDER };

    int pending = backup_status(device, true);
    if (pending != 0)
        return (OrderResult){ .error = pending < 0 ? pending : MENU_RECOVERY_REQUIRED };

    Plan plan = {0};
    OrderResult result = make_plan(&plan, catalog, group, rows, progress);
    if (!result.error && plan.count) {
        progress("Saving original dates", 0, 0);
        result.error = save_pending(volume, &plan);
        if (!result.error) {
            result = write_dates(&plan, false, progress);
            if (!result.error)
                result.error = sync_device(volume);
            if (result.error) {
                OrderResult recovery = write_dates(&plan, true, progress);
                result.rolled_back = !recovery.error && finish_restore(volume, true) >= 0;
                result.skipped = recovery.skipped;
            } else {
                result.error = commit_sort(volume);
            }
        }
    }
    free(plan.changes);
    return result;
}

OrderResult order_restore(const StorageVolume *volume, bool pending, MenuProgress progress)
{
    const char *device = volume->device;
    if (!device)
        return (OrderResult){ .error = MENU_NO_FILE };
    /* System Storage may have an older journal written through its ms0: alias. */
    const char *alternate = NULL;
    if (volume->id == SYSTEM_STORAGE)
        alternate = strcmp(device, SYSTEM_DEVICE) == 0 ? MEMORY_DEVICE : SYSTEM_DEVICE;
    Plan plan = {0};
    progress("Reading saved dates", 0, 0);
    OrderResult result = { .error = load_plan(pending ? JOURNAL_PENDING : JOURNAL_UNDO,
                                              device, alternate, &plan) };
    if (!result.error) {
        result = write_dates(&plan, true, progress);
        if (!result.error)
            result.error = finish_restore(volume, pending);
    }
    free(plan.changes);
    return result;
}
