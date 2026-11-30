#ifndef MENU_METADATA_H
#define MENU_METADATA_H

#include <stdbool.h>
#include <stddef.h>

bool image_name(const char *name);
bool read_disc_title(const char *path, char *title, size_t capacity);
bool read_pbp_title(const char *path, char *title, size_t capacity);

#endif
