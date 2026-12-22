/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Shared Qualcomm SDM710 SMEM (Shared Memory) v11/v12 heap and partition client.
 * Hardware bases verified on SDM710:
 *   - SMEM physical region: 0x86000000 (2 MiB)
 *   - TCSR hardware spinlock: 0x01f43000 (APPS owner ID = 1)
 */
#ifndef SDM710_SMEM_H
#define SDM710_SMEM_H

#include "Sdm710IpcOps.h"

#define SDM710_SMEM_ANY_HOST 0xffffU

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const Sdm710IpcOps *ops;
    volatile uint8_t *data;
    uint32_t initialized;
    uint32_t sbl_version;
    uint32_t toc_magic;
    uint32_t toc_version;
    uint32_t toc_entries;
    uint32_t lock_owner;
    int32_t release_result;
    uint32_t capture_lookup;
} Sdm710Smem;

typedef struct {
    volatile uint8_t *data;
    uint64_t physical;
    uint32_t bytes;
    uint32_t host;
    uint32_t cached;
} Sdm710SmemItem;

/* Open and validate the firmware-initialized SDM710 SMEM region. */
int32_t sdm710_smem_open(const Sdm710IpcOps *ops, Sdm710Smem *smem);
int32_t sdm710_smem_find(Sdm710Smem *smem, unsigned host, unsigned item,
    unsigned cached, Sdm710SmemItem *out);

/* Inspect MPSS SMP2P items 428 and 435 under one spinlock acquisition. */
int32_t sdm710_smem_mpss_smp2p_find(Sdm710Smem *smem, Sdm710SmemItem items[2], int32_t status[2]);

/* Ensure AP-owned MPSS SMP2P TX item 428 (344 bytes) in 0:1 SMEM. */
int32_t sdm710_smem_mpss_smp2p_tx(Sdm710Smem *smem, Sdm710SmemItem *out);

/* Ensure AP-owned MPSS IPA filter item 497 (8192 bytes) in 0:1 SMEM. */
int32_t sdm710_smem_mpss_ipa_filters(Sdm710Smem *smem, Sdm710SmemItem *out);

/* Ensure AP-owned MPSS GLINK descriptor (478, 32 B) and TX FIFO (479, 16 KiB) in 0:1 SMEM. */
int32_t sdm710_smem_mpss_glink_tx(Sdm710Smem *smem, Sdm710SmemItem *descriptor, Sdm710SmemItem *tx);

/* Allocate or reuse AP-owned LPASS SMP2P/GLINK items (429/478/479) in 0:2 SMEM. */
int32_t sdm710_smem_lpass_get_or_allocate(Sdm710Smem *smem, unsigned item, Sdm710SmemItem *out);

#ifdef __cplusplus
}
#endif

#endif
