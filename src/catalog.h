#ifndef MENU_CATALOG_H
#define MENU_CATALOG_H

#include <stdbool.h>
#include <stddef.h>

#define MENU_PATH 552
#define MENU_NAME 256
#define MENU_LIMIT 4096

#define MENU_NO_FILE ((int)0x80010002u)
#define MENU_NO_MEMORY ((int)0x8001000cu)
#define MENU_LIMIT_REACHED ((int)0x8001001cu)

typedef enum { PREFIX_AUTO, PREFIX_CAT, PREFIX_ANY } PrefixMode;

typedef struct {
    bool detected;
    bool cat_prefix;
    bool numbered;
    bool folder_mode;
    unsigned uncategorized;
} CategorySettings;

typedef struct {
    char path[MENU_PATH];
    char title[MENU_NAME];
    char category[MENU_NAME];
    bool image;
    bool filename;
} MenuItem;

typedef struct {
    char title[MENU_NAME];
    char folder[MENU_NAME];
    unsigned first;
    unsigned count;
} MenuGroup;

typedef struct {
    MenuItem *items;
    MenuGroup *groups;
    unsigned count;
    unsigned capacity;
    unsigned group_count;
    unsigned filenames;
    bool cat_prefix;
    CategorySettings categories;
} Catalog;

typedef void (*MenuProgress)(const char *phase, unsigned done, unsigned total);

bool component_ok(const char *name, size_t length);
int game_folder_boot(const char *directory, char path[MENU_PATH]);
int catalog_scan(Catalog *catalog, const char *device, PrefixMode mode, MenuProgress progress);
void catalog_clear(Catalog *catalog);

#endif
