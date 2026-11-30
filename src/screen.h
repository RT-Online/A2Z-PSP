#ifndef MENU_SCREEN_H
#define MENU_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

#define WIDTH 480
#define HEIGHT 272
#define RGB(hex) (0xff000000u | ((hex) & 0x00ff00u) | ((hex) >> 16) | (((hex) & 0xffu) << 16))

bool screen_init(void);
void screen_begin(uint32_t color);
void screen_present(void);
void screen_rect(int x, int y, int w, int h, uint32_t color);
void screen_darken(void);
int screen_text_width(const char *text, bool heading);
void screen_text(int x, int y, int width, uint32_t color, const char *text, bool heading);

#endif
