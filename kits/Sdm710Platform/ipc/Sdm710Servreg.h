/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared Qualcomm SDM710 Service Locator (SERVREG) QMI codec. */
#ifndef SDM710_SERVREG_H
#define SDM710_SERVREG_H

#include <stddef.h>
#include <stdint.h>

constexpr uint32_t Sdm710ServregService = 0x40U;
constexpr uint32_t Sdm710ServregInstance = 0x101U;
constexpr uint32_t Sdm710ServregPort = 0x4040U;

struct Sdm710ServregReply {
    /* Header, result, two optional counters, and at most two domain entries. */
    uint8_t bytes[96];
    unsigned length;
    uint16_t result, error;
};

int32_t sdm710_servreg_reply(const uint8_t *request, size_t length, Sdm710ServregReply *reply);

#endif
