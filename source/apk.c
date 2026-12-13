/* SPDX-License-Identifier: MIT
 * osrsnx: a small zip reader for APKs: the central directory, and stored or
 * deflated entries.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>
#include <zlib.h>

#include "apk.h"
#include "osrsnx.h"

struct Apk {
    FILE* file;
    char* path;
    ApkEntry* entries;
    size_t count;
    Mutex lock;   // one reader of the FILE at a time
};

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static int read_at(FILE* f, uint64_t off, void* buf, size_t size) {
    if (fseeko(f, (off_t)off, SEEK_SET) != 0)
        return -1;
    return fread(buf, 1, size, f) == size ? 0 : -1;
}

Apk* apk_open(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        LOGE("apk_open: cannot open %s", path);
        return NULL;
    }
    if (fseeko(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    const uint64_t file_size = (uint64_t)ftello(f);
    const size_t tail = (size_t)(file_size < 65557 ? file_size : 65557);
    uint8_t* buf = malloc(tail);
    if (!buf || read_at(f, file_size - tail, buf, tail) != 0) {
        LOGE("apk_open: cannot read the end of %s", path);
        free(buf);
        fclose(f);
        return NULL;
    }
    // The end of central directory record is the last one with its signature.
    const uint8_t* eocd = NULL;
    for (size_t i = tail >= 22 ? tail - 22 + 1 : 0; i-- > 0;) {
        if (rd32(buf + i) == 0x06054b50) {
            eocd = buf + i;
            break;
        }
    }
    if (!eocd) {
        LOGE("apk_open: %s has no end of central directory", path);
        free(buf);
        fclose(f);
        return NULL;
    }
    const uint32_t count = rd16(eocd + 10);
    const uint32_t cd_size = rd32(eocd + 12);
    const uint32_t cd_off = rd32(eocd + 16);
    free(buf);
    if (cd_off == 0xFFFFFFFFu || count == 0xFFFF) {
        LOGE("apk_open: %s is a zip64 archive, which is not supported", path);
        fclose(f);
        return NULL;
    }

    uint8_t* cd = malloc(cd_size);
    Apk* apk = calloc(1, sizeof(*apk));
    if (!cd || !apk || read_at(f, cd_off, cd, cd_size) != 0) {
        LOGE("apk_open: cannot read the central directory of %s", path);
        free(cd);
        free(apk);
        fclose(f);
        return NULL;
    }
    apk->entries = calloc(count ? count : 1, sizeof(ApkEntry));
    size_t pos = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (pos + 46 > cd_size || rd32(cd + pos) != 0x02014b50) {
            LOGE("apk_open: bad central directory entry %u in %s", i, path);
            break;
        }
        const uint8_t* e = cd + pos;
        const uint16_t name_len = rd16(e + 28), extra_len = rd16(e + 30), comment_len = rd16(e + 32);
        if (pos + 46 + name_len > cd_size)
            break;
        ApkEntry* out = &apk->entries[apk->count++];
        out->method = rd16(e + 10);
        out->comp_size = rd32(e + 20);
        out->size = rd32(e + 24);
        out->local_offset = rd32(e + 42);
        out->name = malloc(name_len + 1);
        memcpy(out->name, e + 46, name_len);
        out->name[name_len] = 0;
        pos += 46 + name_len + extra_len + comment_len;
    }
    free(cd);
    apk->file = f;
    apk->path = strdup(path);
    mutexInit(&apk->lock);
    LOGI("apk_open: %s, %zu entries", path, apk->count);
    return apk;
}

void apk_close(Apk* apk) {
    if (!apk)
        return;
    for (size_t i = 0; i < apk->count; i++)
        free(apk->entries[i].name);
    free(apk->entries);
    free(apk->path);
    if (apk->file)
        fclose(apk->file);
    free(apk);
}

const char* apk_path(const Apk* apk) { return apk->path; }
size_t apk_count(const Apk* apk) { return apk->count; }
const ApkEntry* apk_entry(const Apk* apk, size_t index) { return index < apk->count ? &apk->entries[index] : NULL; }

const ApkEntry* apk_find(const Apk* apk, const char* name) {
    for (size_t i = 0; i < apk->count; i++)
        if (strcmp(apk->entries[i].name, name) == 0)
            return &apk->entries[i];
    return NULL;
}

int apk_read_into(Apk* apk, const ApkEntry* entry, void* out) {
    uint8_t lh[30];
    int rc = -1;
    mutexLock(&apk->lock);
    if (read_at(apk->file, entry->local_offset, lh, sizeof(lh)) != 0 || rd32(lh) != 0x04034b50) {
        LOGE("apk_read: bad local header for %s", entry->name);
        goto done;
    }
    const uint64_t data_off = entry->local_offset + 30 + rd16(lh + 26) + rd16(lh + 28);
    if (entry->method == 0) {
        if (entry->comp_size != entry->size || read_at(apk->file, data_off, out, entry->size) != 0) {
            LOGE("apk_read: cannot read stored entry %s", entry->name);
            goto done;
        }
        rc = 0;
        goto done;
    }
    if (entry->method != 8) {
        LOGE("apk_read: %s uses compression method %u", entry->name, entry->method);
        goto done;
    }
    if (fseeko(apk->file, (off_t)data_off, SEEK_SET) != 0)
        goto done;

    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
        goto done;
    uint8_t chunk[64 * 1024];
    uint64_t remaining = entry->comp_size;
    zs.next_out = out;
    zs.avail_out = (uInt)entry->size;
    int zrc = Z_OK;
    while (zrc != Z_STREAM_END) {
        if (zs.avail_in == 0) {
            if (remaining == 0)
                break;
            const size_t want = remaining < sizeof(chunk) ? (size_t)remaining : sizeof(chunk);
            if (fread(chunk, 1, want, apk->file) != want)
                break;
            remaining -= want;
            zs.next_in = chunk;
            zs.avail_in = (uInt)want;
        }
        zrc = inflate(&zs, Z_NO_FLUSH);
        if (zrc != Z_OK && zrc != Z_STREAM_END)
            break;
    }
    const uint64_t produced = entry->size - zs.avail_out;
    inflateEnd(&zs);
    if (zrc != Z_STREAM_END || produced != entry->size) {
        LOGE("apk_read: inflating %s failed (zlib %d, %llu of %llu bytes)", entry->name, zrc,
             (unsigned long long)produced, (unsigned long long)entry->size);
        goto done;
    }
    rc = 0;
done:
    mutexUnlock(&apk->lock);
    return rc;
}

void* apk_read(Apk* apk, const ApkEntry* entry, size_t* out_size) {
    uint8_t* out = malloc((size_t)entry->size + 1);
    if (!out) {
        LOGE("apk_read: out of memory for %s (%llu bytes)", entry->name, (unsigned long long)entry->size);
        return NULL;
    }
    if (apk_read_into(apk, entry, out) != 0) {
        free(out);
        return NULL;
    }
    out[entry->size] = 0;
    if (out_size)
        *out_size = (size_t)entry->size;
    return out;
}

int apk_extract(Apk* apk, const char* name, const char* dest_path) {
    const ApkEntry* e = apk_find(apk, name);
    if (!e) {
        LOGE("apk_extract: %s is not in %s", name, apk->path);
        return -1;
    }
    size_t size;
    void* data = apk_read(apk, e, &size);
    if (!data)
        return -1;
    FILE* f = fopen(dest_path, "wb");
    int rc = -1;
    if (f) {
        rc = fwrite(data, 1, size, f) == size ? 0 : -1;
        fclose(f);
    }
    free(data);
    if (rc != 0)
        LOGE("apk_extract: cannot write %s", dest_path);
    return rc;
}
