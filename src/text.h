#ifndef MENU_TEXT_H
#define MENU_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

uint32_t utf8_next(const char **text);
bool copy_title(char *out, size_t capacity, const char *text);
int title_compare(const char *a, const char *b);

#endif
