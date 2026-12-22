/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Shared Qualcomm SDM710 RMTFS (Remote Filesystem) QMI storage codec.
 *
 * Slots 0..3 hold the four standard Qualcomm modem partitions:
 *   /boot/modem_fs1, /boot/modem_fs2, /boot/modem_fsc, /boot/modem_fsg.
 * Slots 4..5 are optional board/OEM partitions configured via `extra_paths`
 * (leave NULL when unused by a board).
 */
#ifndef SDM710_RMTFS_H
#define SDM710_RMTFS_H

#include "Sdm710Rfsa.h"

constexpr uint32_t Sdm710RmtfsService = 0x0eU;
constexpr uint32_t Sdm710RmtfsInstance = 1U;
constexpr uint32_t Sdm710RmtfsPort = 0x4103U;
constexpr unsigned Sdm710RmtfsMessageBytes = 7U + 0xc07U;
constexpr unsigned Sdm710RmtfsSectorBytes = 512U;
constexpr unsigned Sdm710RmtfsRequiredPartitions = 4U;
constexpr unsigned Sdm710RmtfsExtraPartitions = 2U;
constexpr unsigned Sdm710RmtfsPartitionCount = Sdm710RmtfsRequiredPartitions + Sdm710RmtfsExtraPartitions;

struct Sdm710RmtfsFile {
    uint8_t *data;
    uint32_t bytes;
};

struct Sdm710RmtfsStorage {
    const Sdm710RfsaWindows *windows;
    uint64_t generation;
    Sdm710RmtfsFile files[Sdm710RmtfsPartitionCount];
    /* Optional board-specific paths for slots 4..5 (NULL when unused). */
    const char *extra_paths[Sdm710RmtfsExtraPartitions];
    void *context;
    int32_t (*transfer)(void *context, unsigned window, uint32_t offset, uint8_t *storage,
        uint32_t bytes, bool write_partition);
};

struct Sdm710Rmtfs {
    struct Handle {
        uint32_t node;
        /* One-based file ID; zero marks an unused handle. */
        uint8_t file_id;
    } handles[10];
};

struct Sdm710RmtfsReply {
    uint8_t wire[25];
    unsigned length;
    uint16_t transaction, message, result, error;
    unsigned file;
    uint32_t transferred, value;
    int32_t storage_result;
};

bool sdm710_rmtfs_storage_valid(const Sdm710RmtfsStorage &storage,
    const Sdm710RfsaWindows *windows, uint64_t generation);
int32_t sdm710_rmtfs_reply(Sdm710Rmtfs &state, const Sdm710RmtfsStorage &storage,
    uint32_t node, const uint8_t *wire, size_t bytes, Sdm710RmtfsReply &reply);

#endif
