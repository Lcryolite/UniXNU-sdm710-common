/* SPDX-License-Identifier: GPL-2.0-only */
/* Qualcomm SDM710 service-locator QMI GetDomainList codec (modem root_pd / wlan_pd). */
#include "Sdm710Servreg.h"

namespace {
constexpr unsigned QmiHeader = 7U;
constexpr uint16_t GetDomainList = 0x21U, Malformed = 1U, Unsupported = 0x5eU;

uint32_t get_le(const uint8_t *data, unsigned bytes)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value |= uint32_t(data[i]) << (i * 8U);
    return value;
}

void put_le(uint8_t *data, unsigned bytes, uint32_t value)
{
    for (unsigned i = 0; i < bytes; ++i)
        data[i] = uint8_t(value >> (i * 8U));
}

uint8_t *tlv(uint8_t *data, uint8_t tag, unsigned bytes)
{
    data[0] = tag;
    put_le(data + 1, 2, bytes);
    return data + 3;
}

bool matches(const uint8_t *data, unsigned length, const char *name)
{
    unsigned i = 0;
    while (i < length && name[i] && data[i] == uint8_t(name[i])) ++i;
    return i == length && !name[i];
}

struct Lookup {
    const uint8_t *name;
    unsigned bytes, offset;
};

bool decode_lookup(const uint8_t *body, unsigned length, Lookup &lookup)
{
    bool offset_valid = false;
    while (length) {
        if (length < 3U) return false;
        const unsigned bytes = get_le(body + 1, 2);
        if (bytes > length - 3U) return false;
        if (body[0] == 1U) {
            if (lookup.name || !bytes || bytes > 64U) return false;
            for (unsigned i = 0; i < bytes; ++i)
                if (!body[3 + i]) return false;
            lookup.name = body + 3;
            lookup.bytes = bytes;
        } else if (body[0] == 0x10U) {
            if (offset_valid || bytes != 4U) return false;
            offset_valid = true;
            lookup.offset = get_le(body + 3, 4);
        } else if (body[0] < 0x10U) {
            return false;
        }
        body += 3U + bytes;
        length -= 3U + bytes;
    }
    return lookup.name != nullptr;
}

uint8_t *domain_entry(uint8_t *data, const char *name)
{
    unsigned count = 0;
    while (name[count]) {
        data[1 + count] = uint8_t(name[count]);
        ++count;
    }
    data[0] = uint8_t(count);
    put_le(data + 1 + count, 4, 180U);
    data[5 + count] = 0U;
    put_le(data + 6 + count, 4, 0U);
    return data + 10 + count;
}

uint8_t *domain_list(uint8_t *body, const Lookup &lookup)
{
    const char *names[2];
    unsigned count = 0;
    if (matches(lookup.name, lookup.bytes, "tms/servreg")) {
        names[count++] = "msm/modem/root_pd";
        names[count++] = "msm/modem/wlan_pd";
    } else if (matches(lookup.name, lookup.bytes, "tms/pdr_enabled")) {
        names[count++] = "msm/modem/root_pd";
    } else if (matches(lookup.name, lookup.bytes, "wlan/fw") ||
               matches(lookup.name, lookup.bytes, "kernel/elf_loader")) {
        names[count++] = "msm/modem/wlan_pd";
    }
    put_le(tlv(body, 0x10U, 2), 2, count);
    put_le(tlv(body + 5, 0x11U, 2), 2, 1U);
    body += 10;
    if (lookup.offset >= count) return body;
    uint8_t *cursor = body + 4;
    for (unsigned i = lookup.offset; i < count; ++i)
        cursor = domain_entry(cursor, names[i]);
    *tlv(body, 0x12U, unsigned(cursor - body - 3)) = uint8_t(count - lookup.offset);
    return cursor;
}
} /* namespace */

int32_t sdm710_servreg_reply(const uint8_t *request, size_t length, Sdm710ServregReply *reply)
{
    if (length < QmiHeader || request[0] != 0U) return -71;
    const unsigned command = get_le(request + 3, 2), wire_length = get_le(request + 5, 2);
    uint8_t *body = reply->bytes + QmiHeader;
    uint8_t *end = body + 7;
    Lookup lookup{};
    if (wire_length != length - QmiHeader) reply->error = Malformed;
    else if (command != GetDomainList) reply->error = Unsupported;
    else if (!decode_lookup(request + QmiHeader, wire_length, lookup)) reply->error = Malformed;
    else {
        reply->error = 0U;
        end = domain_list(end, lookup);
    }
    reply->result = reply->error ? 1U : 0U;
    uint8_t *result = tlv(body, 2U, 4U);
    put_le(result, 2, reply->result);
    put_le(result + 2, 2, reply->error);
    reply->bytes[0] = 2U;
    for (unsigned i = 1; i < 5; ++i) reply->bytes[i] = request[i];
    put_le(reply->bytes + 5, 2, unsigned(end - body));
    reply->length = unsigned(end - reply->bytes);
    return 0;
}
