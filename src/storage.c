#include "storage.h"

#include <pspiofilemgr.h>
#include <stdio.h>

#ifdef __PSP__
#include <stdint.h>

int sctrlKernelMsIsEf(void);
#endif

bool device_present(const char *device)
{
    if (!device)
        return false;
    char path[8];
    snprintf(path, sizeof(path), "%s/", device);
    SceUID fd = sceIoDopen(path);
    if (fd < 0)
        return false;
    sceIoDclose(fd);
    return true;
}

int storage_redirection(void)
{
#ifdef __PSP__
    /* PSPDrop uses this weak import so firmware without the export can still boot.
       Check for a real syscall before calling it. PPSSPP uses a reserved stub. */
    const volatile uint32_t *stub = (const volatile uint32_t *)(uintptr_t)sctrlKernelMsIsEf;
    uint32_t instruction = stub[1];
    if (stub[0] == 0x03e00008 && (instruction & 0xfc00003f) == 0x0000000c &&
        instruction >> 6 >= 0x2000 && instruction != 0x03ffffcc) {
        int redirected = sctrlKernelMsIsEf();
        if (redirected == 0 || redirected == 1)
            return redirected;
    }
#endif
    return -1;
}

Storage storage_probe(bool internal_launch, int redirection)
{
    Storage storage = {
        .volumes = {
            [MEMORY_STICK] = { .fat_driver = "fatms0:", .id = MEMORY_STICK },
            [SYSTEM_STORAGE] = { .fat_driver = "fatef0:", .id = SYSTEM_STORAGE }
        },
        .card_redirected = redirection < 0 ? internal_launch : redirection == 1
    };
    if (device_present(SYSTEM_DEVICE))
        storage.volumes[SYSTEM_STORAGE].device = SYSTEM_DEVICE;
    if (device_present(MEMORY_DEVICE)) {
        if (!storage.card_redirected)
            storage.volumes[MEMORY_STICK].device = MEMORY_DEVICE;
        else if (!storage.volumes[SYSTEM_STORAGE].device)
            storage.volumes[SYSTEM_STORAGE].device = MEMORY_DEVICE;
    }
    return storage;
}
