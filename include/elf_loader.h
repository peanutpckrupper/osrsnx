/* SPDX-License-Identifier: MIT
 * osrsnx: loading an Android arm64 shared library into this process.
 *
 * The image is laid out and relocated in page-aligned heap pages, then RO
 * maps those pages at a free code address with each segment's permission
 * (kaihenMapJitImage). A game-role process cannot map code itself.
 */
#pragma once
#include <elf.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void* (*SoImportResolver)(const char* name, bool weak);

typedef struct SoModule {
    char name[128];
    uintptr_t base;         // address the image runs at
    size_t size;            // size of the mapping (page aligned)
    void* source;           // heap pages under the mapping (not accessible while mapped)

    const Elf64_Phdr* phdr; // inside the mapped image
    uint16_t phnum;
    const Elf64_Dyn* dynamic;
    const Elf64_Sym* symtab;
    const char* strtab;
    uint32_t symcount;
    const void* eh_frame_hdr;
    size_t eh_frame_hdr_size;

    void (**init_array)(int, char**, char**);
    size_t init_count;
    void (**fini_array)(void);
    size_t fini_count;

    uintptr_t text_start, text_end;  // executable range, for crash reports
    unsigned unresolved;             // imports the resolver did not find
} SoModule;

/// Loads, relocates and maps an ELF image. 0 on success; failures are logged.
int so_load(SoModule* mod, const char* name, const void* file, size_t file_size, SoImportResolver resolve);
/// Runs the image's constructors (DT_INIT_ARRAY).
void so_run_init(SoModule* mod);
/// Address of an exported symbol, or NULL.
void* so_sym(const SoModule* mod, const char* name);
/// Finds the exported symbol at or before an address. Returns its name or NULL.
const char* so_addr_to_sym(const SoModule* mod, uintptr_t addr, uintptr_t* sym_addr);
bool so_contains(const SoModule* mod, uintptr_t addr);
