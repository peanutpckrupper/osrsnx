/* SPDX-License-Identifier: MIT
 * osrsnx: declarations shared by the bionic and NDK shims.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "bionic.h"
#include "elf_loader.h"

/* ---- fd layer (bionic_fd.c) ---- */
/// Internal descriptors (pipes, socket pairs, virtual files) use numbers in
/// [FD_INTERNAL_BASE, FD_INTERNAL_END), below bionic's FD_SETSIZE.
#define FD_INTERNAL_BASE 768
#define FD_INTERNAL_END  1024

bool fd_is_internal(int fd);
void fd_mark_socket(int fd, bool is_socket);
bool fd_is_socket(int fd);
/// Wakes every thread waiting in poll/select/ALooper on internal descriptors.
void fd_notify_all(void);
/// Readiness of an internal descriptor: POLLIN/POLLOUT/POLLHUP bits (poll.h values).
int fd_internal_revents(int fd, int events);
/// The count of internal descriptor state changes so far.
uint64_t fd_internal_generation(void);
/// Waits until internal descriptor state changes after the count
/// fd_internal_generation returned, up to timeout_ns (forever if < 0).
void fd_internal_wait(uint64_t seen_generation, int64_t timeout_ns);
void fd_init(void);

/* Files on the SD card, shared between opens (bionic_file.c). */
#include <sys/types.h>
struct stat;
typedef struct OpenFile OpenFile;
OpenFile* of_open(const char* path, int bflags, int mode, int* err);
void of_retain(OpenFile* of);
void of_release(OpenFile* of);
int of_flags(const OpenFile* of);
void of_set_flags(OpenFile* of, int flags);
ssize_t of_read(OpenFile* of, void* buf, size_t count);
ssize_t of_pread(OpenFile* of, void* buf, size_t count, int64_t offset);
ssize_t of_write(OpenFile* of, const void* buf, size_t count);
int64_t of_seek(OpenFile* of, int64_t offset, int whence);
int of_fstat(OpenFile* of, struct stat* st);
int of_truncate(OpenFile* of, int64_t length);
int of_sync(OpenFile* of);
bool of_path_is_open(const char* path);
void of_init(void);
void of_flush_all(bool wait);
/// Translates a bionic open() flag set to newlib's.
int open_flags_from_bionic(int flags);
/// Builds the contents of a virtual file (/proc, /sys). Returns a malloc'd
/// buffer and its size, or NULL if the path is not virtual.
char* vfs_generate(const char* path, size_t* out_size);
/// Converts a Linux path the engine uses to one Horizon can open (it may
/// return the input). out must have room for 512 bytes.
const char* path_from_bionic(const char* path, char* out);

/* ---- stdio (bionic_stdio.c) ---- */
FILE* fp_from_bionic(FILE* f);

/* ---- the engine module, for dl* and crash reports (main.c) ---- */
extern SoModule g_engine;

/* ---- import table (imports.c) ---- */
void* imports_resolve(const char* name, bool weak);
/// Looks a name up in the import table only (for dlsym).
void* imports_lookup(const char* name);

/* ---- misc ---- */
int cpu_core_count(void);
