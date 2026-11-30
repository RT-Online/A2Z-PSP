#ifndef MENU_CATEGORIES_H
#define MENU_CATEGORIES_H

#include "catalog.h"
#include "storage.h"

#define CATEGORY_NAME_MAX 40

#define MENU_CATEGORY_NAME ((int)0x8a020001u)
#define MENU_CATEGORY_EXISTS ((int)0x8a020002u)
#define MENU_CATEGORY_NUMBERS ((int)0x8a020003u)
#define MENU_CATEGORY_PATH ((int)0x8a020004u)
#define MENU_CATEGORY_TARGET ((int)0x8a020005u)
#define MENU_CATEGORY_COLLISION ((int)0x8a020006u)
#define MENU_CATEGORY_CHANGED ((int)0x8a020007u)
#define MENU_CATEGORY_COUNT ((int)0x8a020008u)

typedef struct {
    char title[MENU_NAME];
    char folder[MENU_NAME];
    char requested[CATEGORY_NAME_MAX + 1];
} NewCategory;

typedef struct {
    int error;
    unsigned moved;
    const MenuItem *item;
} CategoryMoveResult;

/* Indexed by MenuItem.image. */
extern const char *const game_roots[2];

CategorySettings categories_detect(void);
bool category_folder(const char *name, bool cat_prefix);
int category_plan(const char *device, const CategorySettings *settings,
                  const char *name, NewCategory *category);
int category_create(const char *device, const CategorySettings *settings,
                    const NewCategory *category);
CategoryMoveResult category_move(const StorageVolume *volume, const Catalog *catalog,
                                 const bool *selected, const MenuGroup *target);

#endif
