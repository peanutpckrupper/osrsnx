/* Linked first: the executable's TLS block starts at tp+16 on aarch64 glibc,
 * so slot 5 of bionic's TLS (tp+0x28, the stack canary the engine reads with
 * mrs tpidr_el0; ldr [x,#0x28]) lands in pad[3]. Initialised, so every
 * thread's copy carries the canary. glibc keeps its own guard elsewhere. */
#include <stdint.h>
__thread uint64_t g_host_tls_pad[6] __attribute__((aligned(16))) = {0, 0, 0, 0x5a17c0deb0a7e100ULL, 0, 0};

int host_tls_check(void) {
    uintptr_t tp;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(tp));
    return (uintptr_t)&g_host_tls_pad[3] == tp + 0x28;
}
