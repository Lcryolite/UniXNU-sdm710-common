/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Shared Qualcomm SDM710 AOSS QMP (Qualcomm Messaging Protocol) mailbox client.
 * Hardware bases verified on SDM710:
 *   - AOSS QMP mailbox RAM: 0x0c300000 (1 MiB window)
 *   - APCS IPC kick doorbell: 0x1799000c (bit 0)
 */
#ifndef SDM710_QMP_H
#define SDM710_QMP_H

#include "Sdm710IpcOps.h"

namespace sdm710_qmp {

constexpr uint64_t MailboxBase = 0x0c300000ULL;
constexpr uint32_t MailboxWindowBytes = 0x100000U;
constexpr uint64_t KickDoorbell = 0x1799000cULL;
constexpr uint32_t Magic = 0x4d41494cU; /* "MAIL" */
constexpr uint32_t Version = 1U;

struct Qmp {
    uint32_t words[16];
};

inline int32_t read_word(const Sdm710IpcOps *ops, unsigned type, unsigned part,
    uint64_t physical, uint32_t *value)
{
    *value = 0;
    const int32_t result = ops->read32(ops->context, physical, value);
    sdm710_ipc_record(ops, type, part, physical, *value, uint32_t(result), !result);
    return result;
}

inline int32_t read_descriptor(const Sdm710IpcOps *ops, Qmp *qmp, unsigned first_part = 0)
{
    for (unsigned i = 0; i < 16; ++i) {
        const int32_t result = read_word(ops, 0x410, first_part + i, MailboxBase + 4 * i, &qmp->words[i]);
        if (result) return result;
    }
    const uint32_t *d = qmp->words;
    if (d[0] != Magic || d[1] != Version || d[2]) return -71;
    for (unsigned i = 7; i <= 13; i += 6) {
        if (d[i] < 4 || (d[i] & 3) || d[i] > MailboxWindowBytes ||
            d[i + 1] < 64 || (d[i + 1] & 3) || d[i + 1] > MailboxWindowBytes - d[i])
            return -71;
    }
    if (d[8] < d[14] + d[13] && d[14] < d[8] + d[7]) return -71;
    return 0;
}

inline int32_t poll(const Sdm710IpcOps *ops, unsigned phase, uint64_t address,
    uint32_t expected, uint32_t timeout_us)
{
    const uint64_t start = ops->now_us(ops->context);
    uint32_t value = 0;
    int32_t result = 0;
    unsigned polls = 0;
    do {
        ++polls;
        uint32_t magic = 0, version = 0;
        result = ops->read32(ops->context, MailboxBase, &magic);
        if (!result) result = ops->read32(ops->context, MailboxBase + 4, &version);
        if (result || magic != Magic || version != Version) {
            if (!result) result = -104;
            sdm710_ipc_record(ops, 0x414, phase + 1, MailboxBase, magic, version, uint32_t(result));
        }
        if (!result && phase == 0) {
            const uint64_t fields[] = {MailboxBase + 0x14, MailboxBase + 0x2c, MailboxBase + 0x30};
            for (uint64_t field : fields) {
                uint32_t state = 0;
                result = ops->read32(ops->context, field, &state);
                if (result || state != 0xffffU) {
                    if (!result) result = -104;
                    sdm710_ipc_record(ops, 0x414, 0, field, state, uint32_t(result), 0);
                    break;
                }
            }
        }
        if (!result) result = ops->read32(ops->context, address, &value);
        if (result || value == expected) break;
        ops->delay_us(ops->context, 1000);
    } while (polls <= timeout_us / 1000 && ops->now_us(ops->context) - start < timeout_us);
    if (!result && value != expected) result = -110;
    sdm710_ipc_record(ops, 0x412, phase, address, value, uint32_t(result), polls);
    return result;
}

inline int32_t connect(const Sdm710IpcOps *ops, Qmp *qmp)
{
    uint32_t *d = qmp->words;
    uint32_t queued = 0;
    for (unsigned i = 8; i <= 14; i += 6) {
        const int32_t result = read_word(ops, 0x411, i, MailboxBase + d[i], &queued);
        if (result) return result;
        if (queued) return -16;
    }
    unsigned writes = 0;
    auto write = [&](uint64_t address, uint32_t value) -> int32_t {
        const int32_t error = ops->write32(ops->context, address, value);
        sdm710_ipc_record(ops, 0x413, writes++, address, value, uint32_t(error), 0);
        return error;
    };
    auto kick = [&]() -> int32_t {
        sdm710_ipc_barrier();
        return write(KickDoorbell, 1U);
    };
    int32_t result = poll(ops, 1, MailboxBase + 0x0c, 0xffffU, 5000000U);
    if (result) return result;
    d[3] = 0xffffU;
    if (d[9] != 0xffffU || d[10] != 0xffffU) {
        const uint32_t state[] = {0xffffU, 0xffff0000U, 0xffff0000U, 0xffff0000U};
        result = write(MailboxBase + 0x10, 0xffffU);
        for (unsigned i = 0; !result && i < 4; ++i)
            result = write(MailboxBase + 0x24 + 4 * i, state[i]);
        if (!result) result = kick();
        if (!result) result = poll(ops, 2, MailboxBase + 0x28, 0xffffU, 5000000U);
        if (result) return result;
        d[9] = d[10] = 0xffffU;
        d[11] = d[12] = 0xffff0000U;
    }
    if (d[11] != 0xffffU || d[12] != 0xffffU) {
        result = write(MailboxBase + 0x2c, 0xffffU);
        if (!result) result = kick();
        if (!result) result = poll(ops, 3, MailboxBase + 0x30, 0xffffU, 5000000U);
        if (result) return result;
        d[11] = d[12] = 0xffffU;
    }
    result = poll(ops, 4, MailboxBase + 0x14, 0xffffU, 5000000U);
    if (result) return result;
    d[5] = 0xffffU;
    if (d[6] != 0xffffU) {
        result = write(MailboxBase + 0x18, 0xffffU);
        if (!result) result = kick();
    }
    return result;
}

inline int32_t send(const Sdm710IpcOps *ops, const Qmp &qmp, const char (&message)[96])
{
    const uint32_t *d = qmp.words;
    if (d[3] != 0xffffU || d[5] != 0xffffU || d[9] != 0xffffU ||
        d[10] != 0xffffU || d[11] != 0xffffU || d[12] != 0xffffU)
        return -107;
    if (d[13] < 100U) return -90;
    const uint64_t mailbox = MailboxBase + d[14];
    uint32_t queued = 0;
    int32_t result = read_word(ops, 0x411, 0, mailbox, &queued);
    if (result) return result;
    if (queued) return -16;
    unsigned writes = 64;
    auto write = [&](uint64_t address, uint32_t value) -> int32_t {
        const int32_t error = ops->write32(ops->context, address, value);
        sdm710_ipc_record(ops, 0x413, writes++, address, value, uint32_t(error), 0);
        return error;
    };
    for (unsigned i = 0; i < 24; ++i) {
        const uint32_t word = uint32_t(uint8_t(message[4 * i])) |
                              (uint32_t(uint8_t(message[4 * i + 1])) << 8) |
                              (uint32_t(uint8_t(message[4 * i + 2])) << 16) |
                              (uint32_t(uint8_t(message[4 * i + 3])) << 24);
        result = write(mailbox + 4 + 4 * i, word);
        if (result) return result;
    }
    result = write(mailbox, uint32_t(sizeof(message)));
    if (result) return result;
    sdm710_ipc_barrier();
    result = write(KickDoorbell, 1U);
    if (result) return result;
    return poll(ops, 0, mailbox, 0U, 1000000U);
}

} /* namespace sdm710_qmp */

#endif
