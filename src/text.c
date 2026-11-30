#include "text.h"

#include <string.h>

uint32_t utf8_next(const char **text)
{
    const unsigned char *p = (const unsigned char *)*text;
    unsigned lead = *p;
    if (!lead)
        return 0;
    *text += 1;
    if (lead < 0x80)
        return lead;

    unsigned n = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
    if (lead < 0xc2 || lead > 0xf4)
        return 0xfffd;
    uint32_t value = lead & (0x7f >> n);
    for (unsigned i = 1; i < n; ++i) {
        if ((p[i] & 0xc0) != 0x80)
            return 0xfffd;
        value = (value << 6) | (p[i] & 0x3f);
    }
    if ((n == 3 && value < 0x800) || (n == 4 && value < 0x10000) ||
        (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff)
        return 0xfffd;
    *text += n - 1;
    return value;
}

bool copy_title(char *out, size_t capacity, const char *text)
{
    size_t length = 0;
    bool space = false;
    while (*text) {
        const char *start = text;
        uint32_t c = utf8_next(&text);
        if (c <= 32 || (c >= 127 && c <= 160)) {
            space = length != 0;
            continue;
        }
        const char *glyph = c == 0xfffd ? "\xef\xbf\xbd" : start;
        size_t bytes = c == 0xfffd ? 3 : (size_t)(text - start);
        if (length + space + bytes >= capacity)
            break;
        if (space)
            out[length++] = ' ';
        space = false;
        memcpy(out + length, glyph, bytes);
        length += bytes;
    }
    out[length] = '\0';
    return length != 0;
}

static uint32_t fold(uint32_t c)
{
    /* Collate Latin-1 accented initials with their base letters. */
    static const char latin[] =
        "aaaaaaaceeeeiiiidnooooo*ouuuuyts"
        "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
    if (c >= 'A' && c <= 'Z')
        return c + ('a' - 'A');
    if (c >= 0xc0 && c <= 0xff)
        return (unsigned char)latin[c - 0xc0];
    return c;
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

static int compare_number(const char **a, const char **b)
{
    const char *left = *a;
    const char *right = *b;
    while (*left == '0' && digit(left[1]))
        ++left;
    while (*right == '0' && digit(right[1]))
        ++right;
    const char *left_end = left, *right_end = right;
    while (digit(*left_end))
        ++left_end;
    while (digit(*right_end))
        ++right_end;
    *a = left_end;
    *b = right_end;
    if (left_end - left != right_end - right)
        return left_end - left < right_end - right ? -1 : 1;
    return memcmp(left, right, (size_t)(left_end - left));
}

int title_compare(const char *a, const char *b)
{
    while (*a && *b) {
        if (digit(*a) && digit(*b)) {
            int result = compare_number(&a, &b);
            if (result)
                return result;
        } else {
            uint32_t left = fold(utf8_next(&a));
            uint32_t right = fold(utf8_next(&b));
            if (left != right)
                return left < right ? -1 : 1;
        }
    }
    return (*a != 0) - (*b != 0);
}
