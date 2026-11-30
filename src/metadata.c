#include "metadata.h"
#include "text.h"

#include <lz4.h>
#include <pspiofilemgr.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zlib.h>

#define SECTOR_SIZE 2048
#define SFO_LIMIT 32768
#define DISC_DIRECTORY_LIMIT (256 * 1024)

typedef struct {
    SceUID fd;
    uint64_t length;
} File;

typedef enum { RAW, CSO, CSO2, ZSO, DAX, JSO } DiscFormat;

typedef struct {
    File file;
    DiscFormat format;
    uint64_t length;
    uint64_t blocks;
    uint64_t index;
    uint64_t data_start;
    uint64_t cached_block;
    unsigned block_size;
    unsigned align;
    unsigned block_header;
    unsigned coded_capacity;
    unsigned char *plain;
    unsigned char *coded;
} Disc;

typedef struct {
    uint32_t sector;
    uint32_t length;
} Extent;

static unsigned le16(const unsigned char *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

static uint32_t le32(const unsigned char *p)
{
    return le16(p) | (uint32_t)le16(p + 2) << 16;
}

static uint64_t le64(const unsigned char *p)
{
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static bool in_range(uint64_t offset, uint64_t length, uint64_t limit)
{
    return offset <= limit && length <= limit - offset;
}

static bool open_file(File *file, const char *path)
{
    file->fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (file->fd < 0)
        return false;
    SceOff length = sceIoLseek(file->fd, 0, PSP_SEEK_END);
    if (length < 0) {
        sceIoClose(file->fd);
        return false;
    }
    file->length = (uint64_t)length;
    return true;
}

static bool read_file(const File *file, uint64_t offset, void *out, unsigned size)
{
    return in_range(offset, size, file->length) &&
           sceIoLseek(file->fd, (SceOff)offset, PSP_SEEK_SET) == (SceOff)offset &&
           sceIoRead(file->fd, out, size) == (int)size;
}

static bool parse_sfo(const unsigned char *sfo, unsigned length,
                      char *title, size_t capacity)
{
    if (length < 20 || memcmp(sfo, "\0PSF", 4) != 0)
        return false;
    uint32_t keys = le32(sfo + 8);
    uint32_t values = le32(sfo + 12);
    uint32_t count = le32(sfo + 16);
    if (keys < 20 || count > (keys - 20) / 16 || keys > values || values > length)
        return false;

    for (uint32_t i = 0; i < count; ++i) {
        const unsigned char *entry = sfo + 20 + i * 16;
        unsigned key = le16(entry);
        unsigned format = le16(entry + 2);
        uint32_t bytes = le32(entry + 4);
        uint32_t offset = le32(entry + 12);
        if (!in_range(key, sizeof("TITLE"), values - keys) ||
            memcmp(sfo + keys + key, "TITLE", sizeof("TITLE")) != 0 ||
            (format != 0x0204 && format != 0x0004) ||
            !in_range(offset, bytes, length - values))
            continue;
        const char *text = (const char *)sfo + values + offset;
        if (memchr(text, 0, bytes))
            return copy_title(title, capacity, text);
    }
    return false;
}

bool read_pbp_title(const char *path, char *title, size_t capacity)
{
    File file;
    if (!open_file(&file, path))
        return false;
    unsigned char header[40];
    bool found = false;
    if (read_file(&file, 0, header, sizeof(header)) &&
        memcmp(header, "\0PBP", 4) == 0) {
        uint32_t start = le32(header + 8);
        uint32_t end = le32(header + 12);
        if (start >= sizeof(header) && end > start && end - start <= SFO_LIMIT) {
            unsigned char *sfo = malloc(end - start);
            if (sfo && read_file(&file, start, sfo, end - start))
                found = parse_sfo(sfo, end - start, title, capacity);
            free(sfo);
        }
    }
    sceIoClose(file.fd);
    return found;
}

bool image_name(const char *name)
{
    static const char *const extensions[] = {".iso", ".cso", ".zso", ".dax", ".jso"};
    const char *dot = strrchr(name, '.');
    for (unsigned i = 0; dot && i < sizeof(extensions) / sizeof(*extensions); ++i) {
        if (strcasecmp(dot, extensions[i]) == 0)
            return true;
    }
    return false;
}

static bool read_disc_header(Disc *disc)
{
    unsigned char header[48];
    if (!read_file(&disc->file, 0, header, sizeof(header)))
        return false;

    if (memcmp(header, "CISO", 4) == 0 || memcmp(header, "ZISO", 4) == 0) {
        bool zso = header[0] == 'Z';
        if (header[20] > 2 || (zso && header[20] > 1))
            return false;
        disc->format = zso ? ZSO : header[20] == 2 ? CSO2 : CSO;
        disc->index = le32(header + 4);
        if (disc->index == 0 && disc->format == CSO)
            disc->index = 24; /* Older CISO writers left header_size unset. */
        if (disc->index < 24)
            return false;
        disc->length = le64(header + 8);
        disc->block_size = le32(header + 16);
        disc->align = header[21];
    } else if (memcmp(header, "DAX\0", 4) == 0) {
        if (le32(header + 8) > 1)
            return false;
        disc->format = DAX;
        disc->index = 32;
        disc->length = le32(header + 4);
        disc->block_size = 8192;
    } else if (memcmp(header, "JISO", 4) == 0) {
        if (header[8] > 1 || header[10] != 1)
            return false;
        disc->format = JSO;
        disc->index = 48;
        disc->length = le32(header + 12);
        disc->block_size = le16(header + 6);
        disc->block_header = 4 * header[8];
    } else {
        disc->format = RAW;
        disc->length = disc->file.length;
        return true;
    }

    if (disc->block_size < SECTOR_SIZE || disc->block_size > 65536 ||
        disc->align > 16 || disc->length < 17 * SECTOR_SIZE ||
        disc->length > UINT32_MAX)
        return false;
    disc->blocks = (disc->length + disc->block_size - 1) / disc->block_size;
    uint64_t table_size = (disc->blocks + 1) * 4;
    if (disc->format == DAX) {
        uint32_t areas = le32(header + 12);
        if (areas > disc->blocks)
            return false;
        table_size = disc->blocks * 6 + (uint64_t)areas * 8;
    }
    if (!in_range(disc->index, table_size, disc->file.length))
        return false;
    disc->data_start = disc->index + table_size;
    disc->cached_block = UINT64_MAX;
    disc->coded_capacity = disc->block_size * 2 + (1u << disc->align);
    disc->plain = malloc(disc->block_size);
    disc->coded = malloc(disc->coded_capacity);
    return disc->plain && disc->coded;
}

static bool inflate_block(Disc *disc, unsigned bytes, unsigned expected, int window)
{
    z_stream stream = {0};
    if (inflateInit2(&stream, window) != Z_OK)
        return false;
    stream.next_in = disc->coded;
    stream.avail_in = bytes;
    stream.next_out = disc->plain;
    stream.avail_out = disc->block_size;
    int result = inflate(&stream, Z_FINISH);
    bool complete = result == Z_STREAM_END && stream.total_out >= expected;
    inflateEnd(&stream);
    return complete;
}

static bool read_disc_block(Disc *disc, uint64_t block)
{
    if (block == disc->cached_block)
        return true;

    unsigned char entry[8];
    unsigned expected = disc->block_size;
    uint64_t remaining = disc->length - block * disc->block_size;
    if (remaining < expected)
        expected = (unsigned)remaining;
    unsigned index_bytes = disc->format == DAX ? 4 : 8;
    if (!read_file(&disc->file, disc->index + block * 4, entry, index_bytes))
        return false;

    uint32_t first = le32(entry);
    uint64_t start = first;
    uint64_t end;
    bool raw = false;
    if (disc->format == DAX) {
        if (!read_file(&disc->file, disc->index + disc->blocks * 4 + block * 2, entry, 2))
            return false;
        end = start + le16(entry);
    } else {
        uint32_t next = le32(entry + 4);
        if (disc->format == JSO) {
            end = next;
            start += disc->block_header;
            raw = end == start + disc->block_size;
        } else {
            start = (uint64_t)(first & 0x7fffffff) << disc->align;
            end = (uint64_t)(next & 0x7fffffff) << disc->align;
            raw = disc->format == CSO2 ? end >= start + disc->block_size :
                  (first >> 31) != 0;
        }
    }
    if (start < disc->data_start || end <= start || end > disc->file.length)
        return false;
    uint64_t span = end - start;
    if (raw) {
        if (span < expected || !read_file(&disc->file, start, disc->plain, expected))
            return false;
    } else {
        if (span > disc->coded_capacity ||
            !read_file(&disc->file, start, disc->coded, (unsigned)span))
            return false;
        bool ok;
        if (disc->format == ZSO || (disc->format == CSO2 && first >> 31)) {
            int bytes = LZ4_decompress_safe_partial((const char *)disc->coded,
                            (char *)disc->plain, (int)span, expected, disc->block_size);
            ok = bytes >= (int)expected;
        } else {
            ok = inflate_block(disc, (unsigned)span, expected,
                               disc->format == DAX ? MAX_WBITS : -MAX_WBITS);
            if (!ok && disc->format == DAX && span == expected) {
                memcpy(disc->plain, disc->coded, expected);
                ok = true;
            }
        }
        if (!ok)
            return false;
    }
    disc->cached_block = block;
    return true;
}

static bool read_disc(Disc *disc, uint64_t offset, void *out, unsigned bytes)
{
    if (!in_range(offset, bytes, disc->length))
        return false;
    if (disc->format == RAW)
        return read_file(&disc->file, offset, out, bytes);

    unsigned char *dest = out;
    while (bytes) {
        uint64_t block = offset / disc->block_size;
        unsigned within = offset % disc->block_size;
        unsigned take = disc->block_size - within;
        if (take > bytes)
            take = bytes;
        if (!read_disc_block(disc, block))
            return false;
        memcpy(dest, disc->plain + within, take);
        dest += take;
        offset += take;
        bytes -= take;
    }
    return true;
}

static bool read_root(Disc *disc, Extent *root)
{
    unsigned char sector[SECTOR_SIZE];
    for (unsigned i = 16; i < 48; ++i) {
        if (!read_disc(disc, i * SECTOR_SIZE, sector, sizeof(sector)) ||
            memcmp(sector + 1, "CD001", 5) != 0 || sector[0] == 255)
            return false;
        if (sector[0] == 1 && le16(sector + 128) == SECTOR_SIZE && sector[156] >= 34) {
            root->sector = le32(sector + 158);
            root->length = le32(sector + 166);
            return true;
        }
    }
    return false;
}

static bool find_extent(Disc *disc, Extent directory, const char *name,
                        bool want_directory, Extent *result)
{
    if (directory.length > DISC_DIRECTORY_LIMIT)
        return false;
    size_t name_length = strlen(name);
    unsigned char sector[SECTOR_SIZE];
    for (unsigned pos = 0; pos < directory.length; pos += SECTOR_SIZE) {
        unsigned size = directory.length - pos;
        if (size > SECTOR_SIZE)
            size = SECTOR_SIZE;
        if (!read_disc(disc, (uint64_t)directory.sector * SECTOR_SIZE + pos, sector, size))
            return false;
        for (unsigned at = 0; at < size && sector[at]; at += sector[at]) {
            const unsigned char *record = sector + at;
            if (record[0] < 34 || record[0] > size - at || record[32] > record[0] - 33)
                return false;
            const char *id = (const char *)record + 33;
            unsigned id_length = record[32];
            const char *version = memchr(id, ';', id_length);
            if (version)
                id_length = version - id;
            if (id_length == name_length && strncasecmp(id, name, name_length) == 0 &&
                ((record[25] & 2) != 0) == want_directory) {
                result->sector = le32(record + 2) + record[1];
                result->length = le32(record + 10);
                return true;
            }
        }
    }
    return false;
}

bool read_disc_title(const char *path, char *title, size_t capacity)
{
    Disc disc = {0};
    if (!open_file(&disc.file, path))
        return false;

    Extent root, game, info;
    bool found = false;
    if (read_disc_header(&disc) && read_root(&disc, &root) &&
        find_extent(&disc, root, "PSP_GAME", true, &game) &&
        find_extent(&disc, game, "PARAM.SFO", false, &info) &&
        info.length && info.length <= SFO_LIMIT) {
        unsigned char *sfo = malloc(info.length);
        if (sfo && read_disc(&disc, (uint64_t)info.sector * SECTOR_SIZE, sfo, info.length))
            found = parse_sfo(sfo, info.length, title, capacity);
        free(sfo);
    }
    free(disc.plain);
    free(disc.coded);
    sceIoClose(disc.file.fd);
    return found;
}
