/* SPDX-License-Identifier: GPL-2.0-only */
#include "Sdm710Rfsa.h"

namespace {
constexpr unsigned Header = 7U;
constexpr uint16_t GetBuffer = 0x23U, NoMemory = 2U, Internal = 3U, Encoding = 0x3aU, Unsupported = 0x5eU;

uint32_t get_le(const uint8_t *p, unsigned bytes)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value |= uint32_t(p[i]) << (8U * i);
    return value;
}

void put_le(uint8_t *p, unsigned bytes, uint64_t value)
{
    for (unsigned i = 0; i < bytes; ++i)
        p[i] = uint8_t(value >> (8U * i));
}

uint16_t buffer_address(const Sdm710RfsaWindows &windows, const uint8_t *body, size_t bytes,
    Sdm710RfsaReply &reply)
{
    /* Qualcomm remote_filesystem_access_v01 defines two mandatory u32 TLVs (tags 1 and 2). */
    if (bytes != 14U || get_le(body + 1, 2) != 4U || get_le(body + 8, 2) != 4U)
        return Encoding;
    if ((body[0] != 1U || body[7] != 2U) && (body[0] != 2U || body[7] != 1U))
        return Encoding;
    const bool client_first = body[0] == 1U;
    reply.client = get_le(body + (client_first ? 3U : 10U), 4);
    reply.requested = get_le(body + (client_first ? 10U : 3U), 4);
    if (!reply.requested) return NoMemory;
    for (unsigned i = 0; i < Sdm710RfsaWindowCount; ++i) {
        if (reply.client != Sdm710RfsaClients[i]) continue;
        if (reply.requested > Sdm710RfsaBytes[i]) return NoMemory;
        reply.physical = windows.physical[i];
        return reply.physical ? 0U : Internal;
    }
    return Internal;
}
} /* namespace */

bool sdm710_rfsa_windows_valid(const Sdm710RfsaWindows &windows, uint64_t generation)
{
    if (!generation || windows.generation != generation) return false;
    for (unsigned i = 0; i < Sdm710RfsaWindowCount; ++i) {
        const uint32_t pa = windows.physical[i];
        if (pa < Sdm710RfsaGuard || (pa & (Sdm710RfsaGuard - 1U)) ||
            uint64_t(pa) + Sdm710RfsaBytes[i] + Sdm710RfsaGuard > UINT64_C(0x100000000))
            return false;
    }
    const uint64_t a = windows.physical[0], b = windows.physical[1];
    return a + Sdm710RfsaBytes[0] + 2U * Sdm710RfsaGuard <= b ||
           b + Sdm710RfsaBytes[1] + 2U * Sdm710RfsaGuard <= a;
}

int32_t sdm710_rfsa_reply(const Sdm710RfsaWindows &windows, const uint8_t *request,
    size_t bytes, Sdm710RfsaReply &reply)
{
    if (bytes < Header || request[0] != 0U) return -71;
    reply = {};
    reply.transaction = uint16_t(get_le(request + 1, 2));
    reply.message = uint16_t(get_le(request + 3, 2));
    if (get_le(request + 5, 2) != bytes - Header) reply.error = Encoding;
    else if (reply.message != GetBuffer) reply.error = Unsupported;
    else reply.error = buffer_address(windows, request + Header, bytes - Header, reply);
    reply.result = reply.error ? 1U : 0U;
    uint8_t *wire = reply.wire;
    wire[0] = 2U;
    put_le(wire + 1, 2, reply.transaction);
    put_le(wire + 3, 2, reply.message);
    put_le(wire + 5, 2, reply.error ? 7U : 18U);
    wire[7] = 2U;
    put_le(wire + 8, 2, 4U);
    put_le(wire + 10, 2, reply.result);
    put_le(wire + 12, 2, reply.error);
    if (!reply.error) {
        wire[14] = 0x10U;
        put_le(wire + 15, 2, 8U);
        put_le(wire + 17, 8, reply.physical);
    }
    reply.length = reply.error ? 14U : 25U;
    return 0;
}
