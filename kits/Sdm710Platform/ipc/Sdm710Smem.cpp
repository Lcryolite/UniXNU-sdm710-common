/* SPDX-License-Identifier: GPL-2.0-only */
/* Layout and lock protocol: Qualcomm msm_smem.c and msm_remote_spinlock.c (SDM710). */
#include "Sdm710Smem.h"

namespace {
constexpr uint64_t PhysicalBase = 0x86000000ULL;
constexpr uint64_t LockAddress = 0x01f43000ULL;
constexpr uint32_t RegionBytes = 0x200000U;
constexpr uint32_t TocOffset = RegionBytes - 4096U;
constexpr uint32_t LegacyEntries = 208U;
constexpr uint32_t LegacyCount = 512U;
constexpr uint32_t HeapStart = LegacyEntries + LegacyCount * 16U;
constexpr uint32_t FixedHeaderPage = 0x1000U;
constexpr uint32_t CommonHost = 0xfffeU;
unsigned g_apps_lock;

uint16_t u16(const volatile uint8_t *p)
{
    return uint16_t(p[0]) | uint16_t(uint16_t(p[1]) << 8);
}

uint32_t u32(const volatile uint8_t *p)
{
    return *reinterpret_cast<const volatile uint32_t *>(p);
}

void store32(volatile uint8_t *p, uint32_t value)
{
    *reinterpret_cast<volatile uint32_t *>(p) = value;
}

bool bounds(uint32_t at, uint32_t bytes, uint32_t limit)
{
    return at <= limit && bytes <= limit - at;
}

int32_t acquire_remote(Sdm710Smem *s)
{
    const Sdm710IpcOps *o = s->ops;
    if (s->release_result) return s->release_result;
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        int32_t error = o->read32(o->context, LockAddress, &s->lock_owner);
        if (error) return error;
        if (s->lock_owner == 1U) return -16;
        error = o->write32(o->context, LockAddress, 1U);
        if (error) { s->release_result = error; return error; }
        error = o->read32(o->context, LockAddress, &s->lock_owner);
        if (error) { s->release_result = error; return error; }
        if (s->lock_owner == 1U) return 0;
        o->delay_us(o->context, 10U);
    }
    return -16;
}

int32_t release_remote(Sdm710Smem *s)
{
    const Sdm710IpcOps *o = s->ops;
    int32_t error = o->read32(o->context, LockAddress, &s->lock_owner);
    if (error) return s->release_result = error;
    if (s->lock_owner != 1U) return s->release_result = -71;
    error = o->write32(o->context, LockAddress, 0U);
    s->release_result = error;
    if (!error) s->lock_owner = 0U;
    return error;
}

int32_t acquire(Sdm710Smem *s)
{
    /* LPASS and MPSS operations on APPS both present hardware owner ID 1.
     * Serialize local cores before either claims that hardware spinlock. */
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        if (!__atomic_exchange_n(&g_apps_lock, 1U, __ATOMIC_ACQUIRE)) {
            const int32_t error = acquire_remote(s);
            if (error) __atomic_store_n(&g_apps_lock, 0U, __ATOMIC_RELEASE);
            return error;
        }
        s->ops->delay_us(s->ops->context, 10U);
    }
    return -16;
}

int32_t release(Sdm710Smem *s)
{
    const int32_t error = release_remote(s);
    __atomic_store_n(&g_apps_lock, 0U, __ATOMIC_RELEASE);
    return error;
}

int32_t legacy(Sdm710Smem *s, unsigned id, unsigned cached, Sdm710SmemItem *item,
    uint32_t allocate_bytes, uint32_t heap_limit)
{
    if (cached) return -2;
    volatile uint8_t *entry = s->data + LegacyEntries + id * 16U;
    if (!u32(entry)) {
        if (!allocate_bytes) return -2;
        const uint32_t free_off = u32(s->data + 196U), remaining = u32(s->data + 200U);
        if ((free_off & 7U) || free_off < HeapStart || !bounds(free_off, remaining, heap_limit))
            return -71;
        if (allocate_bytes > remaining) return -28;
        for (uint32_t at = 0; at < allocate_bytes; at += 4U)
            store32(s->data + free_off + at, 0U);
        store32(entry + 4U, free_off);
        store32(entry + 8U, allocate_bytes);
        store32(entry + 12U, 0U);
        store32(s->data + 196U, free_off + allocate_bytes);
        store32(s->data + 200U, remaining - allocate_bytes);
        sdm710_ipc_barrier();
        store32(entry, 1U);
        sdm710_ipc_barrier();
    }
    const uint32_t at = u32(entry + 4U), size = u32(entry + 8U), auxiliary = u32(entry + 12U);
    if (auxiliary & 0xfffffffcU) return -95;
    if (u32(entry) != 1U || (at & 7U) || (size & 7U) ||
        at < HeapStart || !bounds(at, size, TocOffset))
        return -71;
    if (allocate_bytes && size != allocate_bytes) return -71;
    *item = {s->data + at, PhysicalBase + at, size, SDM710_SMEM_ANY_HOST, 0U};
    return 0;
}

int32_t partition(Sdm710Smem *s, unsigned host, unsigned id, unsigned cached,
    Sdm710SmemItem *item, uint32_t allocate_bytes)
{
    const auto invalid = [s](unsigned part, uint64_t first, uint64_t second,
                             uint64_t third, uint64_t fourth) {
        if (s->capture_lookup)
            sdm710_ipc_record(s->ops, 0x46c, part, first, second, third, fourth);
        return -71;
    };
    uint32_t selected = 0, common = 0, heap_limit = TocOffset;
    const volatile uint8_t *toc = s->data + TocOffset;
    const uint32_t count = u32(toc + 8U), toc_magic = u32(toc);
    if (toc_magic != 0x434f5424U || count > (4096U - 32U) / 48U)
        return invalid(0, toc_magic, count, 0, 0);
    for (uint32_t index = 0; index < count; ++index) {
        const uint32_t at = TocOffset + 32U + index * 48U;
        const uint32_t offset = u32(s->data + at), size = u32(s->data + at + 4U);
        if (size && offset && offset < heap_limit) heap_limit = offset;
        const uint16_t first = u16(s->data + at + 12U), second = u16(s->data + at + 14U);
        if (host != SDM710_SMEM_ANY_HOST &&
            ((first == 0 && second == host) || (first == host && second == 0))) {
            if (selected) return invalid(1, selected, at, first, second);
            selected = at;
        }
        if (first == CommonHost && second == CommonHost) {
            if (common) return invalid(1, common, at, first, second);
            common = at;
        }
    }
    if (!selected) {
        if (allocate_bytes && (host != 2U || s->sbl_version != 0xb0000U)) return -2;
        if (s->sbl_version == 0xb0000U)
            return legacy(s, id, cached, item, allocate_bytes, heap_limit);
        selected = common;
        if (!selected) return -2;
        host = CommonHost;
    }
    const volatile uint8_t *entry = s->data + selected;
    const uint32_t base = u32(entry), size = u32(entry + 4U), line = u32(entry + 16U);
    /* SMEM v12 keeps dynamic entries in secured partitions outside the fixed header page. */
    const uint32_t partition_floor = s->sbl_version == 0xc0000U ? FixedHeaderPage : HeapStart;
    if (base < partition_floor || (base & 7U) || size < 32U ||
        !bounds(base, size, TocOffset) || !line || (line & (line - 1U)) || line > 4096U)
        return invalid(2, base, size, line, selected);
    volatile uint8_t *p = s->data + base;
    const uint32_t uncached_end = u32(p + 12U), cached_start = u32(p + 16U);
    const uint16_t first = u16(p + 4U), second = u16(p + 6U);
    const uint32_t partition_magic = u32(p);
    uint32_t partition_size = 0;
    if (partition_magic != 0x54525024U || (partition_size = u32(p + 8U)) != size ||
        !((first == 0 && second == host) || (first == host && second == 0) ||
          (host == CommonHost && first == CommonHost && second == CommonHost)) ||
        uncached_end < 32U || uncached_end > cached_start || cached_start > size)
        return invalid(3, partition_magic, first | (uint32_t(second) << 16), partition_size,
                       uncached_end | (uint64_t(cached_start) << 32));
    uint32_t at = 32U;
    const uint32_t header_bytes = (16U + line - 1U) & ~(line - 1U);
    if (cached) {
        if (header_bytes > size) return -71;
        at = size - header_bytes;
    }
    for (uint32_t visited = 0; visited <= LegacyCount; ++visited) {
        if (!cached && at == uncached_end && allocate_bytes) {
            if (at & 7U) return -71;
            if (!bounds(at, 16U + allocate_bytes, cached_start)) return -28;
            store32(p + at, 0xa5a5U | (id << 16));
            store32(p + at + 4U, allocate_bytes);
            store32(p + at + 8U, 0U);
            store32(p + at + 12U, 0U);
            const uint32_t data_at = at + 16U;
            for (uint32_t i = 0; i < allocate_bytes; i += 4U)
                store32(p + data_at + i, 0U);
            sdm710_ipc_barrier();
            store32(p + 12U, data_at + allocate_bytes);
            sdm710_ipc_barrier();
            *item = {p + data_at, PhysicalBase + base + data_at, allocate_bytes, host, 0U};
            return 0;
        }
        if ((!cached && at == uncached_end) || (cached && at <= cached_start)) return -2;
        if (!bounds(at, 16U, size) || (!cached && !bounds(at, 16U, uncached_end)))
            return invalid(4, at, size, uncached_end, cached_start);
        const volatile uint8_t *a = p + at;
        const uint32_t bytes = u32(a + 4U), padding = u16(a + 8U), header_padding = u16(a + 10U);
        const uint16_t canary = u16(a);
        if (canary != 0xa5a5U || padding > bytes || bytes > size || (bytes & 7U))
            return invalid(5, at, canary, bytes, padding | (header_padding << 16));
        uint32_t data_at, next;
        if (cached) {
            if (bytes > at || at - bytes < cached_start) return -71;
            data_at = at - bytes;
            if (header_bytes > data_at) return -71;
            next = data_at - header_bytes;
        } else {
            if (!bounds(at + 16U, header_padding, uncached_end))
                return invalid(6, at, header_padding, bytes, uncached_end);
            data_at = at + 16U + header_padding;
            if (!bounds(data_at, bytes, uncached_end))
                return invalid(6, at, header_padding, bytes, uncached_end);
            next = data_at + bytes;
        }
        if ((data_at & 7U) || next == at)
            return invalid(6, at, header_padding, bytes, uncached_end);
        if (u16(a + 2U) == id) {
            const uint32_t reported = (bytes - padding + 7U) & ~7U;
            if (reported > bytes) return -71;
            if (allocate_bytes && reported != allocate_bytes) return host == 1U ? -90 : -71;
            *item = {s->data + base + data_at, PhysicalBase + base + data_at, reported, host, cached};
            return 0;
        }
        at = next;
    }
    return -71;
}

int32_t get(Sdm710Smem *s, unsigned host, unsigned id, unsigned cached,
    Sdm710SmemItem *item, uint32_t allocate_bytes)
{
    *item = {};
    if ((host != 1U && host != 2U && host != SDM710_SMEM_ANY_HOST) ||
        id >= LegacyCount || cached > 1U)
        return -22;
    if (!s->data || s->initialized != 1U ||
        (s->sbl_version != 0xb0000U && s->sbl_version != 0xc0000U) ||
        s->toc_magic != 0x434f5424U || s->toc_entries > (4096U - 32U) / 48U)
        return -19;
    int32_t error = acquire(s);
    if (error) return error;
    error = partition(s, host, id, cached, item, allocate_bytes);
    const int32_t unlocked = release(s);
    if (unlocked) {
        if (s->capture_lookup)
            sdm710_ipc_record(s->ops, 0x46c, 7, uint32_t(error), uint32_t(unlocked),
                              s->lock_owner, 0);
        *item = {};
    }
    return error ? error : unlocked;
}
} /* namespace */

extern "C" int32_t sdm710_smem_open(const Sdm710IpcOps *ops, Sdm710Smem *s)
{
    *s = {};
    s->ops = ops;
    const int32_t error = ops->map(ops->context, PhysicalBase, RegionBytes, &s->data);
    if (error) return error;
    s->initialized = u32(s->data + 192U);
    s->sbl_version = u32(s->data + 64U + 7U * 4U);
    s->toc_magic = u32(s->data + TocOffset);
    s->toc_version = u32(s->data + TocOffset + 4U);
    s->toc_entries = u32(s->data + TocOffset + 8U);
    if (s->initialized != 1U || u32(s->data + 204U) != 0U ||
        (s->sbl_version != 0xb0000U && s->sbl_version != 0xc0000U))
        return -19;
    if (s->toc_magic != 0x434f5424U || s->toc_entries > (4096U - 32U) / 48U)
        return -71;
    return 0;
}

extern "C" int32_t sdm710_smem_find(Sdm710Smem *s, unsigned host, unsigned id,
    unsigned cached, Sdm710SmemItem *item)
{
    return get(s, host, id, cached, item, 0U);
}

extern "C" int32_t sdm710_smem_mpss_smp2p_find(Sdm710Smem *s, Sdm710SmemItem items[2],
    int32_t status[2])
{
    items[0] = {};
    items[1] = {};
    if (!s->data || s->initialized != 1U) return -19;
    if (const int32_t locked = acquire(s)) return locked;
    status[0] = partition(s, 1U, 428U, 0U, &items[0], 0U);
    status[1] = partition(s, 1U, 435U, 0U, &items[1], 0U);
    const int32_t unlocked = release(s);
    if (unlocked) {
        items[0] = {};
        items[1] = {};
    }
    return unlocked;
}

extern "C" int32_t sdm710_smem_mpss_smp2p_tx(Sdm710Smem *s, Sdm710SmemItem *item)
{
    *item = {};
    if (!s->data || s->initialized != 1U) return -19;
    const int32_t locked = acquire(s);
    if (locked) return locked;
    /* Five header words + 16 twenty-byte records, rounded to SMEM alignment. */
    const int32_t result = partition(s, 1U, 428U, 0U, item, 344U);
    const int32_t unlocked = release(s);
    if (result || unlocked) *item = {};
    return result ? result : unlocked;
}

extern "C" int32_t sdm710_smem_mpss_glink_tx(Sdm710Smem *s, Sdm710SmemItem *descriptor,
    Sdm710SmemItem *tx)
{
    *descriptor = {};
    *tx = {};
    if (!s->data || s->initialized != 1U) return -19;
    const int32_t locked = acquire(s);
    if (locked) return locked;
    int32_t result = partition(s, 1U, 478U, 0U, descriptor, 32U);
    if (!result) result = partition(s, 1U, 479U, 0U, tx, 0x4000U);
    const int32_t unlocked = release(s);
    if (result || unlocked) {
        *descriptor = {};
        *tx = {};
    }
    return result ? result : unlocked;
}

extern "C" int32_t sdm710_smem_lpass_get_or_allocate(Sdm710Smem *s, unsigned id,
    Sdm710SmemItem *item)
{
    if (id != 429U && id != 478U && id != 479U) return -22;
    const uint32_t bytes = id == 429U ? 344U : id == 478U ? 32U : 16384U;
    return get(s, 2U, id, 0U, item, bytes);
}

extern "C" int32_t sdm710_smem_mpss_ipa_filters(Sdm710Smem *s, Sdm710SmemItem *item)
{
    return get(s, 1U, 497U, 0U, item, 8192U);
}
