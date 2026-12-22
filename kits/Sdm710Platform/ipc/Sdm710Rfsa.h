/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared Qualcomm SDM710 RFSA (Remote Filesystem Access) QMI codec. */
#ifndef SDM710_RFSA_H
#define SDM710_RFSA_H

#include <stddef.h>
#include <stdint.h>

constexpr uint32_t Sdm710RfsaService = 0x1cU;
constexpr uint32_t Sdm710RfsaInstance = 0x101U;
constexpr uint32_t Sdm710RfsaPort = 0x4102U;
constexpr unsigned Sdm710RfsaWindowCount = 2U;
constexpr uint32_t Sdm710RfsaClients[Sdm710RfsaWindowCount] = {1U, 4U};
constexpr uint32_t Sdm710RfsaBytes[Sdm710RfsaWindowCount] = {0x200000U, 0x100000U};
constexpr uint32_t Sdm710RfsaGuard = 16384U;

struct Sdm710RfsaWindows {
    uint64_t generation;
    uint32_t physical[Sdm710RfsaWindowCount];
};

struct Sdm710RfsaReply {
    uint8_t wire[25];
    unsigned length;
    uint32_t client, requested, physical;
    uint16_t transaction, message, result, error;
};

bool sdm710_rfsa_windows_valid(const Sdm710RfsaWindows &windows, uint64_t generation);
int32_t sdm710_rfsa_reply(const Sdm710RfsaWindows &windows, const uint8_t *request,
    size_t bytes, Sdm710RfsaReply &reply);

#endif
