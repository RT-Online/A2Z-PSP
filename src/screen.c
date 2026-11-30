#include "screen.h"
#include "text.h"

#include <pspdisplay.h>
#include <pspge.h>

#define FRAME_STRIDE 512
#define FRAME_BYTES (FRAME_STRIDE * HEIGHT * sizeof(uint32_t))

typedef struct {
    uint16_t code;
    int8_t left, top;
    uint8_t width, height, advance;
    uint32_t offset;
} Glyph;

typedef struct {
    const Glyph *glyphs;
    const unsigned char *pixels;
    unsigned count;
    int baseline;
} Font;

#include "font_data.inc"

static uintptr_t video_base;
static uint32_t *draw_buffer;
static unsigned draw_index;

bool screen_init(void)
{
    video_base = (uintptr_t)sceGeEdramGetAddr();
    return video_base && sceDisplaySetMode(0, WIDTH, HEIGHT) >= 0;
}

void screen_begin(uint32_t color)
{
    uintptr_t address = video_base + draw_index * FRAME_BYTES;
    draw_buffer = (uint32_t *)(address | 0x40000000u);
    screen_rect(0, 0, WIDTH, HEIGHT, color);
}

void screen_present(void)
{
    sceDisplaySetFrameBuf((void *)(video_base + draw_index * FRAME_BYTES),
                          FRAME_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888,
                          PSP_DISPLAY_SETBUF_NEXTFRAME);
    sceDisplayWaitVblankStart();
    draw_index ^= 1;
}

void screen_rect(int x, int y, int w, int h, uint32_t color)
{
    int right = x + w < WIDTH ? x + w : WIDTH;
    int bottom = y + h < HEIGHT ? y + h : HEIGHT;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    for (int row = y; row < bottom; ++row) {
        uint32_t *line = draw_buffer + row * FRAME_STRIDE;
        for (int col = x; col < right; ++col)
            line[col] = color;
    }
}

void screen_darken(void)
{
    for (int y = 0; y < HEIGHT; ++y) {
        uint32_t *line = draw_buffer + y * FRAME_STRIDE;
        for (int x = 0; x < WIDTH; ++x)
            line[x] = 0xff000000u | ((line[x] & 0x00fefefeu) >> 1);
    }
}

static const Glyph *find_glyph(const Font *font, uint32_t code)
{
    unsigned left = 0, right = font->count;
    while (left < right) {
        unsigned mid = left + (right - left) / 2;
        uint16_t value = font->glyphs[mid].code;
        if (code == value)
            return &font->glyphs[mid];
        if (code < value)
            right = mid;
        else
            left = mid + 1;
    }
    return &font->glyphs['?' - ' '];
}

int screen_text_width(const char *text, bool heading)
{
    const Font *font = heading ? &heading_font : &body_font;
    int width = 0;
    while (*text)
        width += find_glyph(font, utf8_next(&text))->advance;
    return width;
}

static uint32_t blend(uint32_t dst, uint32_t src, unsigned alpha)
{
    unsigned back = 255 - alpha;
    uint32_t red = ((src & 255) * alpha + (dst & 255) * back + 127) / 255;
    uint32_t green = (((src >> 8) & 255) * alpha + ((dst >> 8) & 255) * back + 127) / 255;
    uint32_t blue = (((src >> 16) & 255) * alpha + ((dst >> 16) & 255) * back + 127) / 255;
    return 0xff000000u | (blue << 16) | (green << 8) | red;
}

static void draw_glyph(int x, int top, int right, uint32_t color,
                       const Font *font, const Glyph *glyph)
{
    int left = x + glyph->left;
    top += font->baseline + glyph->top;
    const unsigned char *pixels = font->pixels + glyph->offset;
    for (int y = 0; y < glyph->height; ++y) {
        if (y + top < 0 || y + top >= HEIGHT)
            continue;
        uint32_t *line = draw_buffer + (y + top) * FRAME_STRIDE;
        for (int col = 0; col < glyph->width; ++col) {
            int px = col + left;
            if (px >= 0 && px < right && px < WIDTH) {
                unsigned alpha = pixels[y * glyph->width + col];
                if (alpha)
                    line[px] = alpha == 255 ? color : blend(line[px], color, alpha);
            }
        }
    }
}

void screen_text(int x, int y, int width, uint32_t color, const char *text, bool heading)
{
    const Font *font = heading ? &heading_font : &body_font;
    const int right = x + width;
    bool truncated = screen_text_width(text, heading) > width;
    const char *ellipsis = heading ? "..." : "…";
    if (truncated)
        width -= screen_text_width(ellipsis, heading);
    int stop = x + width;
    while (*text) {
        const Glyph *glyph = find_glyph(font, utf8_next(&text));
        if (x + glyph->advance > stop)
            break;
        draw_glyph(x, y, right, color, font, glyph);
        x += glyph->advance;
    }
    if (truncated) {
        while (*ellipsis) {
            const Glyph *glyph = find_glyph(font, utf8_next(&ellipsis));
            draw_glyph(x, y, right, color, font, glyph);
            x += glyph->advance;
        }
    }
}
