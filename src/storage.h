#ifndef MENU_STORAGE_H
#define MENU_STORAGE_H

#include <stdbool.h>

#define MEMORY_DEVICE "ms0:"
#define SYSTEM_DEVICE "ef0:"

typedef enum { MEMORY_STICK, SYSTEM_STORAGE } StorageId;

typedef struct {
    const char *device;
    const char *fat_driver;
    StorageId id;
} StorageVolume;

typedef struct {
    StorageVolume volumes[2];
    bool card_redirected;
} Storage;

bool device_present(const char *device);
int storage_redirection(void);
Storage storage_probe(bool internal_launch, int redirection);

#endif
