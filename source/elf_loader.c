/* SPDX-License-Identifier: MIT
 * osrsnx: an ELF loader for the engine's shared library.
 */
#include <stdlib.h>
#include <string.h>
#include <switch.h>
#include <kaihen.h>

#include "elf_loader.h"
#include "osrsnx.h"

/* In case the toolchain's elf.h predates any of these. */
#ifndef DT_RELRSZ
#define DT_RELRSZ 35
#endif
#ifndef DT_RELR
#define DT_RELR 36
#endif
#ifndef PT_GNU_EH_FRAME
#define PT_GNU_EH_FRAME 0x6474e550
#endif
#ifndef PT_GNU_RELRO
#define PT_GNU_RELRO 0x6474e552
#endif
#ifndef R_AARCH64_NONE
#define R_AARCH64_NONE 0
#endif
#ifndef R_AARCH64_ABS64
#define R_AARCH64_ABS64 257
#endif
#ifndef R_AARCH64_GLOB_DAT
#define R_AARCH64_GLOB_DAT 1025
#endif
#ifndef R_AARCH64_JUMP_SLOT
#define R_AARCH64_JUMP_SLOT 1026
#endif
#ifndef R_AARCH64_RELATIVE
#define R_AARCH64_RELATIVE 1027
#endif

#define PAGE 0x1000UL
#define PAGE_DOWN(x) ((x) & ~(PAGE - 1))
#define PAGE_UP(x) (((x) + PAGE - 1) & ~(PAGE - 1))

enum { PERM_NONE = 0, PERM_R = 1, PERM_RW = 2, PERM_RX = 3 };

static const Elf64_Dyn* find_dyn(const Elf64_Dyn* dyn, Elf64_Sxword tag) {
    for (; dyn->d_tag != DT_NULL; dyn++)
        if (dyn->d_tag == tag)
            return dyn;
    return NULL;
}

/// Writes a relocated value into the heap image, which RO maps at mod->base.
static inline void put64(uint8_t* src, uintptr_t base, uint64_t vaddr_off, uint64_t value) {
    memcpy(src + vaddr_off, &value, sizeof(value));
    (void)base;
}

static int relocate_table(SoModule* mod, uint8_t* src, const Elf64_Rela* rela, size_t count,
                          SoImportResolver resolve) {
    for (size_t i = 0; i < count; i++) {
        const Elf64_Rela* r = &rela[i];
        const uint32_t type = ELF64_R_TYPE(r->r_info);
        const uint32_t symi = ELF64_R_SYM(r->r_info);
        if (r->r_offset + 8 > mod->size) {
            LOGE("so_load: relocation %zu writes outside the image (0x%llx)", i, (unsigned long long)r->r_offset);
            return -1;
        }
        uint64_t sym_value = 0;
        if (type == R_AARCH64_ABS64 || type == R_AARCH64_GLOB_DAT || type == R_AARCH64_JUMP_SLOT) {
            const Elf64_Sym* sym = &mod->symtab[symi];
            const char* sym_name = mod->strtab + sym->st_name;
            if (sym->st_shndx != SHN_UNDEF) {
                sym_value = mod->base + sym->st_value;
            } else {
                const bool weak = ELF64_ST_BIND(sym->st_info) == STB_WEAK;
                void* addr = resolve(sym_name, weak);
                if (!addr && !weak) {
                    LOGE("so_load: unresolved import %s", sym_name);
                    mod->unresolved++;
                }
                sym_value = (uint64_t)(uintptr_t)addr;
            }
        }
        switch (type) {
        case R_AARCH64_NONE:
            break;
        case R_AARCH64_RELATIVE:
            put64(src, mod->base, r->r_offset, mod->base + r->r_addend);
            break;
        case R_AARCH64_ABS64:
        case R_AARCH64_GLOB_DAT:
            put64(src, mod->base, r->r_offset, sym_value + r->r_addend);
            break;
        case R_AARCH64_JUMP_SLOT:
            // A call through the PLT: the flight recorder sees it first.
            if (sym_value && mod->symtab[symi].st_shndx == SHN_UNDEF)
                sym_value = (uint64_t)(uintptr_t)trace_wrap(mod->strtab + mod->symtab[symi].st_name,
                                                            (void*)(uintptr_t)sym_value);
            put64(src, mod->base, r->r_offset, sym_value);
            break;
        default:
            LOGE("so_load: relocation type %u is not supported (offset 0x%llx)", type,
                 (unsigned long long)r->r_offset);
            return -1;
        }
    }
    return 0;
}

static int relocate_relr(SoModule* mod, uint8_t* src, const Elf64_Xword* relr, size_t count) {
    uint64_t where = 0;
    for (size_t i = 0; i < count; i++) {
        const uint64_t entry = relr[i];
        if ((entry & 1) == 0) {
            where = entry;
            uint64_t v;
            memcpy(&v, src + where, 8);
            v += mod->base;
            memcpy(src + where, &v, 8);
            where += 8;
        } else {
            uint64_t bits = entry >> 1;
            for (uint64_t off = where; bits; bits >>= 1, off += 8) {
                if (bits & 1) {
                    uint64_t v;
                    memcpy(&v, src + off, 8);
                    v += mod->base;
                    memcpy(src + off, &v, 8);
                }
            }
            where += 63 * 8;
        }
    }
    return 0;
}

int so_load(SoModule* mod, const char* name, const void* file, size_t file_size, SoImportResolver resolve) {
    memset(mod, 0, sizeof(*mod));
    strncpy(mod->name, name, sizeof(mod->name) - 1);

    const Elf64_Ehdr* eh = file;
    if (file_size < sizeof(*eh) || memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 ||
        eh->e_ident[EI_CLASS] != ELFCLASS64 || eh->e_machine != EM_AARCH64 || eh->e_type != ET_DYN) {
        LOGE("so_load: %s is not an arm64 shared library", name);
        return -1;
    }
    if (eh->e_phoff + (uint64_t)eh->e_phnum * sizeof(Elf64_Phdr) > file_size) {
        LOGE("so_load: %s has a truncated program header table", name);
        return -1;
    }
    const Elf64_Phdr* ph = (const Elf64_Phdr*)((const uint8_t*)file + eh->e_phoff);

    // The image spans from address 0 to the end of the last loadable segment.
    uint64_t span = 0;
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD)
            continue;
        if (ph[i].p_offset + ph[i].p_filesz > file_size) {
            LOGE("so_load: segment %d of %s is outside the file", i, name);
            return -1;
        }
        if (PAGE_DOWN(ph[i].p_vaddr) != PAGE_DOWN(ph[i].p_offset) &&
            (ph[i].p_vaddr & (PAGE - 1)) != (ph[i].p_offset & (PAGE - 1))) {
            LOGW("so_load: segment %d of %s is not congruent with its file offset", i, name);
        }
        const uint64_t end = ph[i].p_vaddr + ph[i].p_memsz;
        if (end > span)
            span = end;
    }
    mod->size = PAGE_UP(span);
    if (!mod->size) {
        LOGE("so_load: %s has no loadable segments", name);
        return -1;
    }

    uint8_t* src = aligned_alloc(PAGE, mod->size);
    if (!src) {
        LOGE("so_load: no memory for %s (%zu bytes)", name, mod->size);
        return -1;
    }
    memset(src, 0, mod->size);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type == PT_LOAD && ph[i].p_filesz)
            memcpy(src + ph[i].p_vaddr, (const uint8_t*)file + ph[i].p_offset, ph[i].p_filesz);
    }
    mod->source = src;

    // The address the image will run at. The find-and-map must be done under
    // the virtual memory manager's lock.
    virtmemLock();
    void* dest = virtmemFindCodeMemory(mod->size, PAGE);
    if (!dest) {
        virtmemUnlock();
        LOGE("so_load: no free code address space for %s (%zu bytes)", name, mod->size);
        free(src);
        return -1;
    }
    mod->base = (uintptr_t)dest;

    // Parse the dynamic section from the heap image, then fix the pointers
    // to the run address after mapping.
    const Elf64_Dyn* dyn_src = NULL;
    uint64_t relro_start = 0, relro_end = 0;
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type == PT_DYNAMIC)
            dyn_src = (const Elf64_Dyn*)(src + ph[i].p_vaddr);
        else if (ph[i].p_type == PT_GNU_RELRO) {
            relro_start = PAGE_DOWN(ph[i].p_vaddr);
            relro_end = PAGE_DOWN(ph[i].p_vaddr + ph[i].p_memsz);
        } else if (ph[i].p_type == PT_GNU_EH_FRAME) {
            mod->eh_frame_hdr = (const void*)(mod->base + ph[i].p_vaddr);
            mod->eh_frame_hdr_size = ph[i].p_memsz;
        }
    }
    if (!dyn_src) {
        virtmemUnlock();
        LOGE("so_load: %s has no dynamic section", name);
        free(src);
        return -1;
    }
    const Elf64_Dyn* d;
    const Elf64_Sym* symtab_src = (d = find_dyn(dyn_src, DT_SYMTAB)) ? (const Elf64_Sym*)(src + d->d_un.d_ptr) : NULL;
    const char* strtab_src = (d = find_dyn(dyn_src, DT_STRTAB)) ? (const char*)(src + d->d_un.d_ptr) : NULL;
    if (!symtab_src || !strtab_src) {
        virtmemUnlock();
        LOGE("so_load: %s has no dynamic symbol table", name);
        free(src);
        return -1;
    }
    // Relocations use the heap copies of the tables, which are what they are
    // until RO maps the image.
    mod->symtab = symtab_src;
    mod->strtab = strtab_src;
    if ((d = find_dyn(dyn_src, DT_HASH)))
        mod->symcount = ((const uint32_t*)(src + d->d_un.d_ptr))[1];

    int rc = 0;
    if ((d = find_dyn(dyn_src, DT_RELA))) {
        const Elf64_Dyn* sz = find_dyn(dyn_src, DT_RELASZ);
        rc = relocate_table(mod, src, (const Elf64_Rela*)(src + d->d_un.d_ptr),
                            sz ? sz->d_un.d_val / sizeof(Elf64_Rela) : 0, resolve);
    }
    if (rc == 0 && (d = find_dyn(dyn_src, DT_JMPREL))) {
        const Elf64_Dyn* sz = find_dyn(dyn_src, DT_PLTRELSZ);
        rc = relocate_table(mod, src, (const Elf64_Rela*)(src + d->d_un.d_ptr),
                            sz ? sz->d_un.d_val / sizeof(Elf64_Rela) : 0, resolve);
    }
    if (rc == 0 && (d = find_dyn(dyn_src, DT_RELR))) {
        const Elf64_Dyn* sz = find_dyn(dyn_src, DT_RELRSZ);
        rc = relocate_relr(mod, src, (const Elf64_Xword*)(src + d->d_un.d_ptr),
                           sz ? sz->d_un.d_val / sizeof(Elf64_Xword) : 0);
    }
    if (rc == 0 && (find_dyn(dyn_src, DT_REL) || find_dyn(dyn_src, 0x6000000f) || find_dyn(dyn_src, 0x60000011))) {
        LOGE("so_load: %s uses REL or Android packed relocations, which are not supported", name);
        rc = -1;
    }
    if (rc != 0) {
        virtmemUnlock();
        free(src);
        return -1;
    }

    // One permission per page: the highest of the segments on it, and R for
    // RELRO once the relocations are written.
    const size_t pages = mod->size / PAGE;
    uint8_t* perm = calloc(pages, 1);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD)
            continue;
        uint8_t p = (ph[i].p_flags & PF_X) ? PERM_RX : (ph[i].p_flags & PF_W) ? PERM_RW : PERM_R;
        if ((ph[i].p_flags & PF_X) && (ph[i].p_flags & PF_W))
            LOGW("so_load: segment %d of %s is writable and executable; mapping it RX", i, name);
        for (uint64_t a = PAGE_DOWN(ph[i].p_vaddr); a < PAGE_UP(ph[i].p_vaddr + ph[i].p_memsz); a += PAGE)
            if (p > perm[a / PAGE])
                perm[a / PAGE] = p;
        if (p == PERM_RX) {
            mod->text_start = mod->base + ph[i].p_vaddr;
            mod->text_end = mod->base + ph[i].p_vaddr + ph[i].p_memsz;
        }
    }
    for (uint64_t a = relro_start; a < relro_end; a += PAGE)
        if (perm[a / PAGE] == PERM_RW)
            perm[a / PAGE] = PERM_R;

    KaihenJitImageRange* ranges = calloc(pages, sizeof(*ranges));
    size_t nranges = 0;
    for (size_t p = 0; p < pages;) {
        const uint8_t v = perm[p];
        size_t q = p + 1;
        while (q < pages && perm[q] == v)
            q++;
        if (v == PERM_RW || v == PERM_RX) {
            ranges[nranges].offset = p * PAGE;
            ranges[nranges].size = (q - p) * PAGE;
            ranges[nranges].permission = v == PERM_RX ? Perm_Rx : Perm_Rw;
            nranges++;
        }
        p = q;
    }
    free(perm);

    armDCacheFlush(src, mod->size);
    Result r = kaihenMapJitImage(dest, src, mod->size, ranges, nranges);
    virtmemUnlock();
    free(ranges);
    if (R_FAILED(r)) {
        LOGE("so_load: kaihenMapJitImage(%p, %zu bytes, %zu ranges) failed: 0x%x", dest, mod->size, nranges, r);
        free(src);
        return -1;
    }
    armICacheInvalidate(dest, mod->size);

    // From here the image is read at its run address only.
    const uint8_t* img = (const uint8_t*)mod->base;
    mod->phdr = (const Elf64_Phdr*)(img + eh->e_phoff);   // the first segment holds the headers
    mod->phnum = eh->e_phnum;
    mod->dynamic = (const Elf64_Dyn*)(img + ((const uint8_t*)dyn_src - src));
    mod->symtab = (const Elf64_Sym*)(img + ((const uint8_t*)symtab_src - src));
    mod->strtab = (const char*)img + (strtab_src - (const char*)src);
    if ((d = find_dyn(mod->dynamic, DT_INIT_ARRAY))) {
        mod->init_array = (void*)(img + d->d_un.d_ptr);
        const Elf64_Dyn* sz = find_dyn(mod->dynamic, DT_INIT_ARRAYSZ);
        mod->init_count = sz ? sz->d_un.d_val / sizeof(void*) : 0;
    }
    if ((d = find_dyn(mod->dynamic, DT_FINI_ARRAY))) {
        mod->fini_array = (void*)(img + d->d_un.d_ptr);
        const Elf64_Dyn* sz = find_dyn(mod->dynamic, DT_FINI_ARRAYSZ);
        mod->fini_count = sz ? sz->d_un.d_val / sizeof(void*) : 0;
    }
    if (find_dyn(mod->dynamic, DT_INIT))
        LOGW("so_load: %s has DT_INIT, which is not run", name);

    LOGI("so_load: %s mapped at 0x%lx-0x%lx (%zu ranges), text 0x%lx-0x%lx, %u symbols, %u unresolved",
         name, (unsigned long)mod->base, (unsigned long)(mod->base + mod->size), nranges,
         (unsigned long)mod->text_start, (unsigned long)mod->text_end, mod->symcount, mod->unresolved);
    return 0;
}

void so_run_init(SoModule* mod) {
    static char* empty_argv[] = {NULL};
    LOGI("so_run_init: %s: %zu constructors", mod->name, mod->init_count);
    for (size_t i = 0; i < mod->init_count; i++) {
        void (*fn)(int, char**, char**) = mod->init_array[i];
        if ((uintptr_t)fn == 0 || (uintptr_t)fn == (uintptr_t)-1)
            continue;
        fn(0, empty_argv, empty_argv);
    }
    LOGI("so_run_init: %s: done", mod->name);
}

void* so_sym(const SoModule* mod, const char* name) {
    for (uint32_t i = 1; i < mod->symcount; i++) {
        const Elf64_Sym* s = &mod->symtab[i];
        if (s->st_shndx == SHN_UNDEF || ELF64_ST_BIND(s->st_info) == STB_LOCAL)
            continue;
        if (strcmp(mod->strtab + s->st_name, name) == 0)
            return (void*)(mod->base + s->st_value);
    }
    return NULL;
}

bool so_contains(const SoModule* mod, uintptr_t addr) {
    return mod->base && addr >= mod->base && addr < mod->base + mod->size;
}

const char* so_addr_to_sym(const SoModule* mod, uintptr_t addr, uintptr_t* sym_addr) {
    if (!so_contains(mod, addr))
        return NULL;
    const char* best = NULL;
    uintptr_t best_addr = 0;
    for (uint32_t i = 1; i < mod->symcount; i++) {
        const Elf64_Sym* s = &mod->symtab[i];
        if (s->st_shndx == SHN_UNDEF || ELF64_ST_TYPE(s->st_info) != STT_FUNC)
            continue;
        const uintptr_t a = mod->base + s->st_value;
        if (a <= addr && a >= best_addr) {
            best_addr = a;
            best = mod->strtab + s->st_name;
        }
    }
    if (sym_addr)
        *sym_addr = best_addr;
    return best;
}
