/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef SDM710_IPC_OPS_H
#define SDM710_IPC_OPS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Platform callbacks supplied by the caller (bootloader, kernel worker, or host
 * unit-test harness) for shared SDM710 IPC modules.
 *
 * `record` is optional and may be NULL when diagnostic tracing is disabled.
 */
typedef struct {
    void *context;
    int32_t (*read32)(void *context, uint64_t physical, uint32_t *value);
    int32_t (*write32)(void *context, uint64_t physical, uint32_t value);
    int32_t (*map)(void *context, uint64_t physical, size_t bytes, volatile uint8_t **out);
    uint64_t (*now_us)(void *context);
    void (*delay_us)(void *context, uint32_t microseconds);
    void (*record)(void *context, unsigned type, unsigned part,
                   uint64_t a, uint64_t b, uint64_t c, uint64_t d);
} Sdm710IpcOps;

static inline void sdm710_ipc_record(const Sdm710IpcOps *ops, unsigned type, unsigned part,
    uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    if (ops && ops->record)
        ops->record(ops->context, type, part, a, b, c, d);
}

static inline void sdm710_ipc_barrier(void)
{
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

#ifdef __cplusplus
}
#endif

#endif
