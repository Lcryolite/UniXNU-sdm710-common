/* SPDX-License-Identifier: GPL-2.0-only */
#include "Sdm710Rmtfs.h"

namespace {
constexpr unsigned Header = 7U, MaxVectors = 5U;
constexpr uint16_t Open = 1U, Close = 2U, ReadWrite = 3U, Allocate = 4U;
constexpr uint16_t Malformed = 1U, Internal = 3U, Unsupported = 0x5eU;
constexpr const char *RequiredPaths[Sdm710RmtfsRequiredPartitions] = {
    "/boot/modem_fs1",
    "/boot/modem_fs2",
    "/boot/modem_fsc",
    "/boot/modem_fsg",
};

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

struct Tlv {
    const uint8_t *data;
    unsigned bytes;
};

bool tlvs(const uint8_t *wire, size_t bytes, Tlv (&fields)[4], unsigned count)
{
    while (bytes) {
        if (bytes < 3U) return false;
        const unsigned tag = wire[0], length = get_le(wire + 1, 2);
        if (length > bytes - 3U) return false;
        if (tag && tag <= count) {
            if (fields[tag - 1].data) return false;
            fields[tag - 1] = {wire + 3, length};
        } else if (tag < 0x10U) {
            return false;
        }
        wire += 3U + length;
        bytes -= 3U + length;
    }
    for (unsigned i = 0; i < count; ++i)
        if (!fields[i].data) return false;
    return true;
}

const char *path_for_slot(const Sdm710RmtfsStorage &storage, unsigned slot)
{
    if (slot < Sdm710RmtfsRequiredPartitions)
        return RequiredPaths[slot];
    return storage.extra_paths[slot - Sdm710RmtfsRequiredPartitions];
}

int partition_slot(const Sdm710RmtfsStorage &storage, const Tlv &path)
{
    for (unsigned i = 0; i < Sdm710RmtfsPartitionCount; ++i) {
        const char *expected = path_for_slot(storage, i);
        if (!expected) continue;
        unsigned match = 0;
        while (match < path.bytes && expected[match] &&
               uint8_t(expected[match]) == path.data[match])
            ++match;
        if (match == path.bytes && !expected[match]) return int(i);
    }
    return -1;
}

uint16_t handle_open(Sdm710Rmtfs &state, const Sdm710RmtfsStorage &storage, uint32_t node,
    const Tlv &path, Sdm710RmtfsReply &reply)
{
    if (!path.bytes || path.bytes > 255U) return Malformed;
    const int file = partition_slot(storage, path);
    if (file < 0 || !storage.files[file].bytes) {
        reply.storage_result = -2;
        return Internal;
    }
    reply.file = unsigned(file) + 1U;
    unsigned empty = 0;
    for (unsigned i = 0; i < sizeof(state.handles) / sizeof(state.handles[0]); ++i) {
        const auto &handle = state.handles[i];
        if (!handle.file_id && !empty) empty = i + 1U;
        if (handle.file_id == reply.file && handle.node == node) {
            reply.value = i + 1U;
            return 0U;
        }
    }
    if (!empty) {
        reply.storage_result = -24;
        return Internal;
    }
    state.handles[empty - 1U] = {node, uint8_t(reply.file)};
    reply.value = empty;
    return 0U;
}

unsigned window_for(unsigned file)
{
    return file < Sdm710RmtfsRequiredPartitions ? 0U : 1U;
}

uint16_t handle_transfer(const Sdm710RmtfsStorage &storage, unsigned file,
    const Tlv (&fields)[4], Sdm710RmtfsReply &reply)
{
    if (fields[1].bytes != 1U || fields[1].data[0] > 1U ||
        fields[3].bytes != 1U || fields[3].data[0] > 1U || fields[2].bytes < 1U)
        return Malformed;
    const unsigned count = fields[2].data[0];
    if (!count || count > MaxVectors || fields[2].bytes != 1U + count * 12U)
        return Malformed;
    const bool write_partition = fields[1].data[0] == 1U;
    const unsigned window = window_for(file);
    const Sdm710RmtfsFile &backing = storage.files[file];
    struct Vector {
        uint32_t file_offset, memory_offset, bytes;
    } vectors[MaxVectors];
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *p = fields[2].data + 1U + i * 12U;
        const uint64_t offset = uint64_t(get_le(p, 4)) * Sdm710RmtfsSectorBytes;
        const uint32_t memory = get_le(p + 4, 4);
        const uint64_t bytes = uint64_t(get_le(p + 8, 4)) * Sdm710RmtfsSectorBytes;
        if (!bytes || offset + bytes > backing.bytes ||
            uint64_t(memory) + bytes > Sdm710RfsaBytes[window]) {
            reply.storage_result = -34;
            return Internal;
        }
        vectors[i] = {uint32_t(offset), memory, uint32_t(bytes)};
    }
    for (unsigned i = 0; i < count; ++i) {
        const auto &vector = vectors[i];
        reply.storage_result = storage.transfer(storage.context, window, vector.memory_offset,
            backing.data + vector.file_offset, vector.bytes, write_partition);
        if (reply.storage_result) return Internal;
        reply.transferred += vector.bytes;
    }
    return 0U;
}

uint16_t dispatch_request(Sdm710Rmtfs &state, const Sdm710RmtfsStorage &storage, uint32_t node,
    const uint8_t *body, size_t bytes, Sdm710RmtfsReply &reply)
{
    const unsigned message = reply.message;
    const unsigned field_count = message == ReadWrite ? 4U : message == Allocate ? 2U : 1U;
    Tlv fields[4]{};
    if (message < Open || message > Allocate) return Unsupported;
    if (!tlvs(body, bytes, fields, field_count)) return Malformed;
    if (message == Open) return handle_open(state, storage, node, fields[0], reply);
    if (fields[0].bytes != 4U || (message == Allocate && fields[1].bytes != 4U))
        return Malformed;
    const unsigned caller = get_le(fields[0].data, 4);
    if (!caller || caller > sizeof(state.handles) / sizeof(state.handles[0])) {
        reply.storage_result = -9;
        return Internal;
    }
    auto &handle = state.handles[caller - 1U];
    if (!handle.file_id || handle.node != node) {
        reply.storage_result = -9;
        return Internal;
    }
    reply.file = handle.file_id;
    if (message == Close) {
        handle = {};
        return 0U;
    }
    const unsigned file = handle.file_id - 1U;
    if (message == ReadWrite) return handle_transfer(storage, file, fields, reply);
    const unsigned window = window_for(file);
    if (get_le(fields[1].data, 4) > Sdm710RfsaBytes[window]) {
        reply.storage_result = -12;
        return Internal;
    }
    reply.value = storage.windows->physical[window];
    return 0U;
}
} /* namespace */

bool sdm710_rmtfs_storage_valid(const Sdm710RmtfsStorage &storage,
    const Sdm710RfsaWindows *windows, uint64_t generation)
{
    if (!windows || storage.windows != windows || storage.generation != generation ||
        !storage.transfer || !sdm710_rfsa_windows_valid(*windows, generation))
        return false;
    for (unsigned i = 0; i < Sdm710RmtfsPartitionCount; ++i) {
        const auto &file = storage.files[i];
        if (bool(file.data) != bool(file.bytes) || (file.bytes % Sdm710RmtfsSectorBytes) ||
            (i < Sdm710RmtfsRequiredPartitions && !file.data))
            return false;
        if (i >= Sdm710RmtfsRequiredPartitions && file.bytes &&
            !storage.extra_paths[i - Sdm710RmtfsRequiredPartitions])
            return false;
    }
    return true;
}

int32_t sdm710_rmtfs_reply(Sdm710Rmtfs &state, const Sdm710RmtfsStorage &storage,
    uint32_t node, const uint8_t *wire, size_t bytes, Sdm710RmtfsReply &reply)
{
    if (node == UINT32_MAX || bytes < Header || wire[0] != 0U) return -71;
    reply = {};
    reply.transaction = uint16_t(get_le(wire + 1, 2));
    reply.message = uint16_t(get_le(wire + 3, 2));
    reply.error = bytes > Sdm710RmtfsMessageBytes || get_le(wire + 5, 2) != bytes - Header
        ? Malformed
        : dispatch_request(state, storage, node, wire + Header, bytes - Header, reply);
    reply.result = reply.error ? 1U : 0U;
    const unsigned value_bytes =
        reply.error ? 0U : reply.message == Open ? 4U : reply.message == Allocate ? 8U : 0U;
    uint8_t *response = reply.wire;
    reply.length = Header + 7U;
    if (value_bytes) {
        response[14] = 0x10U;
        put_le(response + 15, 2, value_bytes);
        put_le(response + 17, value_bytes, reply.value);
        reply.length += 3U + value_bytes;
    }
    response[0] = 2U;
    put_le(response + 1, 2, reply.transaction);
    put_le(response + 3, 2, reply.message);
    put_le(response + 5, 2, reply.length - Header);
    response[7] = 2U;
    put_le(response + 8, 2, 4U);
    put_le(response + 10, 2, reply.result);
    put_le(response + 12, 2, reply.error);
    return 0;
}
