/* SPDX-License-Identifier: MIT
 * osrsnx: reading files out of an APK (a zip archive).
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct ApkEntry {
    char* name;
    uint16_t method;        // 0 = stored, 8 = deflated
    uint64_t comp_size;
    uint64_t size;
    uint64_t local_offset;  // offset of the local file header
} ApkEntry;

typedef struct Apk Apk;

/// Opens an APK and reads its central directory. NULL on failure (logged).
Apk* apk_open(const char* path);
void apk_close(Apk* apk);
const char* apk_path(const Apk* apk);
size_t apk_count(const Apk* apk);
const ApkEntry* apk_entry(const Apk* apk, size_t index);
/// Finds an entry by its full name, NULL if absent.
const ApkEntry* apk_find(const Apk* apk, const char* name);
/// Reads and inflates an entry into a malloc'd buffer (one extra zero byte at
/// the end). NULL on failure (logged).
void* apk_read(Apk* apk, const ApkEntry* entry, size_t* out_size);
/// Reads an entry into a buffer the caller gives, which must hold entry->size bytes.
int apk_read_into(Apk* apk, const ApkEntry* entry, void* out);
/// Extracts an entry to a file. 0 on success.
int apk_extract(Apk* apk, const char* name, const char* dest_path);
