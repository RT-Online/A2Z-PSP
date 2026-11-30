#ifndef MENU_ORDER_H
#define MENU_ORDER_H

#include "catalog.h"
#include "storage.h"

#define MENU_BAD_BACKUP ((int)0x8a010001u)
#define MENU_FILE_CHANGED ((int)0x8a010002u)
#define MENU_DATES_UNCHANGED ((int)0x8a010003u)
#define MENU_RECOVERY_REQUIRED ((int)0x8a010004u)
#define MENU_BAD_DATES ((int)0x8a010005u)
#define MENU_SHORT_IO ((int)0x8a010006u)
#define MENU_INVALID_ORDER ((int)0x8a010007u)

typedef struct {
    int error;
    unsigned changed;
    unsigned skipped;
    bool rolled_back;
    char item[MENU_NAME];
} OrderResult;

int backup_status(const char *device, bool pending);
OrderResult order_read_group(const Catalog *catalog, const MenuGroup *group,
                             unsigned *rows, MenuProgress progress);
OrderResult order_apply(const StorageVolume *volume, const Catalog *catalog, int group,
                        const unsigned *rows, MenuProgress progress);
OrderResult order_restore(const StorageVolume *volume, bool pending, MenuProgress progress);

#endif
