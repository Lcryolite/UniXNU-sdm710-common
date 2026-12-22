/* SPDX-License-Identifier: GPL-2.0-only */
/* Standalone host unit tests for kits/Sdm710Platform/ipc/. */
#include "Sdm710Qmp.h"
#include "Sdm710Rfsa.h"
#include "Sdm710Rmtfs.h"
#include "Sdm710Servreg.h"
#include "Sdm710Smem.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = uint8_t(v & 0xffU);
    p[1] = uint8_t((v >> 8) & 0xffU);
}

void put_u32(uint8_t *p, uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t((v >> (8U * i)) & 0xffU);
}

uint16_t get_u16(const uint8_t *p)
{
    return uint16_t(p[0]) | uint16_t(uint16_t(p[1]) << 8);
}

uint64_t get_u64(const uint8_t *p)
{
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) v |= uint64_t(p[i]) << (8U * i);
    return v;
}

/* --- 1. QMP tests --- */
struct FakeQmpBus {
    std::vector<uint8_t> ram = std::vector<uint8_t>(0x1000, 0);
    uint64_t clock_us = 0;
    unsigned kicks = 0;
    bool auto_ack = true;
    uint32_t tx_offset = 0x100;
    uint32_t rx_offset = 0x200;

    void init_valid()
    {
        std::fill(ram.begin(), ram.end(), 0);
        put_u32(&ram[0x00], sdm710_qmp::Magic);
        put_u32(&ram[0x04], sdm710_qmp::Version);
        put_u32(&ram[0x08], 0);       /* features */
        put_u32(&ram[0x0c], 0xffffU); /* aop_ack / link */
        put_u32(&ram[0x14], 0xffffU); /* ch_state */
        put_u32(&ram[0x1c], 0x100U);  /* rx_size (d[7]) */
        put_u32(&ram[0x20], rx_offset); /* rx_offset (d[8]) */
        put_u32(&ram[0x24], 0U);      /* d[9] */
        put_u32(&ram[0x28], 0U);      /* d[10] */
        put_u32(&ram[0x2c], 0U);      /* d[11] */
        put_u32(&ram[0x30], 0U);      /* d[12] */
        put_u32(&ram[0x34], 0x100U);  /* tx_size (d[13]) */
        put_u32(&ram[0x38], tx_offset); /* tx_offset (d[14]) */
    }
};

int32_t qmp_read32(void *ctx, uint64_t pa, uint32_t *val)
{
    auto *b = static_cast<FakeQmpBus *>(ctx);
    if (pa < sdm710_qmp::MailboxBase || pa + 4 > sdm710_qmp::MailboxBase + b->ram.size())
        return -5;
    const size_t off = size_t(pa - sdm710_qmp::MailboxBase);
    std::memcpy(val, &b->ram[off], 4);
    return 0;
}

int32_t qmp_write32(void *ctx, uint64_t pa, uint32_t val)
{
    auto *b = static_cast<FakeQmpBus *>(ctx);
    if (pa == sdm710_qmp::KickDoorbell) {
        b->kicks++;
        if (b->auto_ack) {
            /* Mirror APPS handshake fields to peer ack fields and consume TX length. */
            uint32_t ap_d9 = 0, ap_d11 = 0, tx_len = 0;
            std::memcpy(&ap_d9, &b->ram[0x24], 4);
            std::memcpy(&ap_d11, &b->ram[0x2c], 4);
            std::memcpy(&tx_len, &b->ram[b->tx_offset], 4);
            if (ap_d9 == 0xffffU) put_u32(&b->ram[0x28], 0xffffU);
            if (ap_d11 == 0xffffU) put_u32(&b->ram[0x30], 0xffffU);
            if (tx_len != 0) put_u32(&b->ram[b->tx_offset], 0U);
        }
        return 0;
    }
    if (pa < sdm710_qmp::MailboxBase || pa + 4 > sdm710_qmp::MailboxBase + b->ram.size())
        return -5;
    const size_t off = size_t(pa - sdm710_qmp::MailboxBase);
    std::memcpy(&b->ram[off], &val, 4);
    return 0;
}

uint64_t qmp_now_us(void *ctx) { return static_cast<FakeQmpBus *>(ctx)->clock_us; }
void qmp_delay_us(void *ctx, uint32_t us) { static_cast<FakeQmpBus *>(ctx)->clock_us += us; }

void test_qmp()
{
    FakeQmpBus bus;
    bus.init_valid();
    Sdm710IpcOps ops{&bus, qmp_read32, qmp_write32, nullptr, qmp_now_us, qmp_delay_us, nullptr};

    sdm710_qmp::Qmp q{};
    assert(sdm710_qmp::read_descriptor(&ops, &q) == 0);
    assert(sdm710_qmp::connect(&ops, &q) == 0);
    assert(bus.kicks >= 2);

    char msg[96]{};
    std::snprintf(msg, sizeof(msg), "{class: clock, res: qdss, val: 1}");
    const unsigned before_kicks = bus.kicks;
    assert(sdm710_qmp::send(&ops, q, msg) == 0);
    assert(bus.kicks == before_kicks + 1);
    assert(std::memcmp(&bus.ram[bus.tx_offset + 4], msg, sizeof(msg)) == 0);

    /* Reject overlapping RX/TX mailbox windows. */
    put_u32(&bus.ram[0x38], bus.rx_offset + 0x40);
    assert(sdm710_qmp::read_descriptor(&ops, &q) == -71);

    /* Reject bad magic. */
    bus.init_valid();
    put_u32(&bus.ram[0x00], 0xdeadbeefU);
    assert(sdm710_qmp::read_descriptor(&ops, &q) == -71);
    std::puts("PASS: test_qmp");
}

/* --- 2. SMEM tests --- */
struct FakeSmemBus {
    std::vector<uint8_t> mem = std::vector<uint8_t>(0x200000, 0);
    uint32_t spinlock = 0;
    uint64_t clock_us = 0;

    void init_v12()
    {
        std::fill(mem.begin(), mem.end(), 0);
        put_u32(&mem[192], 1U);            /* initialized */
        put_u32(&mem[204], 0U);            /* reserved */
        put_u32(&mem[64 + 7 * 4], 0xc0000U); /* SMEM v12 */
        const uint32_t toc = 0x200000U - 4096U;
        put_u32(&mem[toc + 0], 0x434f5424U); /* $TOC */
        put_u32(&mem[toc + 4], 1U);          /* toc_version */
        put_u32(&mem[toc + 8], 2U);          /* 2 partitions: APPS:MPSS (0:1) & APPS:LPASS (0:2) */

        auto setup_part = [&](unsigned idx, uint32_t base, uint32_t size, uint16_t host) {
            const uint32_t e = toc + 32U + idx * 48U;
            put_u32(&mem[e + 0], base);
            put_u32(&mem[e + 4], size);
            put_u16(&mem[e + 12], 0U);
            put_u16(&mem[e + 14], host);
            put_u32(&mem[e + 16], 64U); /* cacheline */
            put_u32(&mem[base + 0], 0x54525024U); /* $PRT */
            put_u16(&mem[base + 4], 0U);
            put_u16(&mem[base + 6], host);
            put_u32(&mem[base + 8], size);
            put_u32(&mem[base + 12], 32U);   /* uncached_end */
            put_u32(&mem[base + 16], size);  /* cached_start */
        };
        setup_part(0, 0x10000U, 0x20000U, 1U); /* MPSS */
        setup_part(1, 0x30000U, 0x20000U, 2U); /* LPASS */
    }
};

int32_t smem_read32(void *ctx, uint64_t pa, uint32_t *val)
{
    auto *b = static_cast<FakeSmemBus *>(ctx);
    if (pa != 0x01f43000ULL) return -5;
    *val = b->spinlock;
    return 0;
}

int32_t smem_write32(void *ctx, uint64_t pa, uint32_t val)
{
    auto *b = static_cast<FakeSmemBus *>(ctx);
    if (pa != 0x01f43000ULL) return -5;
    if (val == 0U || b->spinlock == 0U) b->spinlock = val;
    return 0;
}

int32_t smem_map(void *ctx, uint64_t pa, size_t bytes, volatile uint8_t **out)
{
    auto *b = static_cast<FakeSmemBus *>(ctx);
    if (pa != 0x86000000ULL || bytes != b->mem.size()) return -22;
    *out = b->mem.data();
    return 0;
}

uint64_t smem_now_us(void *ctx) { return static_cast<FakeSmemBus *>(ctx)->clock_us; }
void smem_delay_us(void *ctx, uint32_t us) { static_cast<FakeSmemBus *>(ctx)->clock_us += us; }

void test_smem()
{
    FakeSmemBus bus;
    bus.init_v12();
    Sdm710IpcOps ops{&bus, smem_read32, smem_write32, smem_map, smem_now_us, smem_delay_us, nullptr};

    Sdm710Smem s{};
    assert(sdm710_smem_open(&ops, &s) == 0);
    assert(s.sbl_version == 0xc0000U);

    /* Allocate & rediscover MPSS SMP2P TX (428), GLINK (478/479), IPA filters (497). */
    Sdm710SmemItem tx{}, desc{}, fifo{}, ipa{};
    assert(sdm710_smem_mpss_smp2p_tx(&s, &tx) == 0 && tx.bytes == 344U);
    assert(sdm710_smem_mpss_glink_tx(&s, &desc, &fifo) == 0 && desc.bytes == 32U && fifo.bytes == 0x4000U);
    assert(sdm710_smem_mpss_ipa_filters(&s, &ipa) == 0 && ipa.bytes == 8192U);
    assert(bus.spinlock == 0U);

    Sdm710SmemItem smp2p[2]{};
    int32_t st[2]{};
    assert(sdm710_smem_mpss_smp2p_find(&s, smp2p, st) == 0);
    assert(st[0] == 0 && smp2p[0].physical == tx.physical && st[1] == -2);

    /* Allocate & reuse LPASS SMP2P (429). */
    Sdm710SmemItem lpass1{}, lpass2{};
    assert(sdm710_smem_lpass_get_or_allocate(&s, 429U, &lpass1) == 0 && lpass1.bytes == 344U);
    assert(sdm710_smem_lpass_get_or_allocate(&s, 429U, &lpass2) == 0 && lpass2.physical == lpass1.physical);
    assert(sdm710_smem_lpass_get_or_allocate(&s, 999U, &lpass2) == -22);

    /* Spinlock contention returns -16 without corrupting lock. */
    bus.spinlock = 2U;
    assert(sdm710_smem_find(&s, 1U, 428U, 0U, &tx) == -16);
    bus.spinlock = 0U;
    std::puts("PASS: test_smem");
}

/* --- 3. RFSA tests --- */
void test_rfsa()
{
    const Sdm710RfsaWindows win{42U, {0x90000000U, 0x90300000U}};
    assert(sdm710_rfsa_windows_valid(win, 42U));
    assert(!sdm710_rfsa_windows_valid(win, 41U));
    const Sdm710RfsaWindows overlap{42U, {0x90000000U, 0x90100000U}};
    assert(!sdm710_rfsa_windows_valid(overlap, 42U));

    uint8_t req[21]{};
    req[0] = 0; put_u16(req + 1, 7); put_u16(req + 3, 0x23U); put_u16(req + 5, 14U);
    req[7] = 1; put_u16(req + 8, 4); put_u32(req + 10, 1U);        /* client 1 */
    req[14] = 2; put_u16(req + 15, 4); put_u32(req + 17, 0x4000U); /* size 16 KiB */
    Sdm710RfsaReply rep{};
    assert(sdm710_rfsa_reply(win, req, sizeof(req), rep) == 0);
    assert(rep.result == 0 && rep.error == 0 && rep.length == 25U);
    assert(rep.physical == 0x90000000U && get_u64(rep.wire + 17) == 0x90000000ULL);

    /* Oversized request returns NoMemory (2). */
    put_u32(req + 17, Sdm710RfsaBytes[0] + 1U);
    assert(sdm710_rfsa_reply(win, req, sizeof(req), rep) == 0);
    assert(rep.result == 1U && rep.error == 2U && rep.length == 14U);
    std::puts("PASS: test_rfsa");
}

/* --- 4. RMTFS tests --- */
struct FakeRmtfsCtx {
    uint8_t window_buf[2][4096]{};
};

int32_t fake_rmtfs_transfer(void *ctx, unsigned window, uint32_t offset, uint8_t *storage,
    uint32_t bytes, bool write_partition)
{
    auto *c = static_cast<FakeRmtfsCtx *>(ctx);
    if (window >= 2U || offset + bytes > sizeof(c->window_buf[0])) return -34;
    if (write_partition) std::memcpy(storage, c->window_buf[window] + offset, bytes);
    else std::memcpy(c->window_buf[window] + offset, storage, bytes);
    return 0;
}

void test_rmtfs()
{
    const Sdm710RfsaWindows win{9U, {0x90000000U, 0x90300000U}};
    uint8_t parts[5][1024]{};
    std::memset(parts[0], 0x5a, sizeof(parts[0]));
    std::memset(parts[4], 0xa5, sizeof(parts[4]));
    FakeRmtfsCtx fctx{};
    Sdm710RmtfsStorage st{
        &win,
        9U,
        {{parts[0], 1024U}, {parts[1], 1024U}, {parts[2], 1024U}, {parts[3], 1024U},
         {parts[4], 1024U}, {nullptr, 0U}},
        {"/vendor/custom_nv", nullptr},
        &fctx,
        fake_rmtfs_transfer,
    };
    assert(sdm710_rmtfs_storage_valid(st, &win, 9U));

    Sdm710Rmtfs state{};
    Sdm710RmtfsReply rep{};

    /* Open /boot/modem_fs1 */
    const char *p0 = "/boot/modem_fs1";
    std::vector<uint8_t> open_req(7 + 3 + std::strlen(p0), 0);
    open_req[0] = 0; put_u16(&open_req[1], 1); put_u16(&open_req[3], 1);
    put_u16(&open_req[5], uint16_t(open_req.size() - 7));
    open_req[7] = 1; put_u16(&open_req[8], uint16_t(std::strlen(p0)));
    std::memcpy(&open_req[10], p0, std::strlen(p0));
    assert(sdm710_rmtfs_reply(state, st, 5U, open_req.data(), open_req.size(), rep) == 0);
    assert(rep.error == 0 && rep.value == 1U);

    /* Allocate window 0 */
    uint8_t alloc_req[7 + 7 + 7]{};
    alloc_req[0] = 0; put_u16(alloc_req + 1, 2); put_u16(alloc_req + 3, 4); put_u16(alloc_req + 5, 14);
    alloc_req[7] = 1; put_u16(alloc_req + 8, 4); put_u32(alloc_req + 10, 1U);
    alloc_req[14] = 2; put_u16(alloc_req + 15, 4); put_u32(alloc_req + 17, 1024U);
    assert(sdm710_rmtfs_reply(state, st, 5U, alloc_req, sizeof(alloc_req), rep) == 0);
    assert(rep.error == 0 && rep.value == 0x90000000U);

    /* Read 1 sector (512 B) from partition 0 into window 0 */
    uint8_t rw_req[7 + 7 + 4 + 16 + 4]{};
    rw_req[0] = 0; put_u16(rw_req + 1, 3); put_u16(rw_req + 3, 3); put_u16(rw_req + 5, sizeof(rw_req) - 7);
    size_t pos = 7;
    rw_req[pos] = 1; put_u16(rw_req + pos + 1, 4); put_u32(rw_req + pos + 3, 1U); pos += 7;
    rw_req[pos] = 2; put_u16(rw_req + pos + 1, 1); rw_req[pos + 3] = 0; pos += 4; /* read */
    rw_req[pos] = 3; put_u16(rw_req + pos + 1, 13); rw_req[pos + 3] = 1; /* 1 vector */
    put_u32(rw_req + pos + 4, 0U); put_u32(rw_req + pos + 8, 0U); put_u32(rw_req + pos + 12, 1U); pos += 16;
    rw_req[pos] = 4; put_u16(rw_req + pos + 1, 1); rw_req[pos + 3] = 0;
    assert(sdm710_rmtfs_reply(state, st, 5U, rw_req, sizeof(rw_req), rep) == 0);
    assert(rep.error == 0 && rep.transferred == 512U && fctx.window_buf[0][0] == 0x5a);

    /* Open optional board-configured slot 4 (/vendor/custom_nv) */
    const char *p4 = "/vendor/custom_nv";
    std::vector<uint8_t> open4(7 + 3 + std::strlen(p4), 0);
    open4[0] = 0; put_u16(&open4[1], 4); put_u16(&open4[3], 1);
    put_u16(&open4[5], uint16_t(open4.size() - 7));
    open4[7] = 1; put_u16(&open4[8], uint16_t(std::strlen(p4)));
    std::memcpy(&open4[10], p4, std::strlen(p4));
    assert(sdm710_rmtfs_reply(state, st, 5U, open4.data(), open4.size(), rep) == 0);
    assert(rep.error == 0 && rep.file == 5U && rep.value == 2U);

    /* Close handle 1 */
    uint8_t close_req[7 + 7]{};
    close_req[0] = 0; put_u16(close_req + 1, 5); put_u16(close_req + 3, 2); put_u16(close_req + 5, 7);
    close_req[7] = 1; put_u16(close_req + 8, 4); put_u32(close_req + 10, 1U);
    assert(sdm710_rmtfs_reply(state, st, 5U, close_req, sizeof(close_req), rep) == 0);
    assert(rep.error == 0);
    std::puts("PASS: test_rmtfs");
}

/* --- 5. SERVREG tests --- */
void test_servreg()
{
    auto build_req = [](const char *svc, uint16_t tx) {
        const size_t n = std::strlen(svc);
        std::vector<uint8_t> req(7 + 3 + n, 0);
        req[0] = 0; put_u16(&req[1], tx); put_u16(&req[3], 0x21U);
        put_u16(&req[5], uint16_t(3 + n));
        req[7] = 1; put_u16(&req[8], uint16_t(n));
        std::memcpy(&req[10], svc, n);
        return req;
    };
    Sdm710ServregReply rep{};
    auto r1 = build_req("tms/servreg", 10);
    assert(sdm710_servreg_reply(r1.data(), r1.size(), &rep) == 0);
    assert(rep.result == 0 && rep.error == 0 && get_u16(rep.bytes + 17) == 2U);

    auto r2 = build_req("wlan/fw", 11);
    assert(sdm710_servreg_reply(r2.data(), r2.size(), &rep) == 0);
    assert(rep.result == 0 && rep.error == 0 && get_u16(rep.bytes + 17) == 1U);

    auto r3 = build_req("unknown/service", 12);
    assert(sdm710_servreg_reply(r3.data(), r3.size(), &rep) == 0);
    assert(rep.result == 0 && rep.error == 0 && get_u16(rep.bytes + 17) == 0U);
    std::puts("PASS: test_servreg");
}

} /* namespace */

int main()
{
    test_qmp();
    test_smem();
    test_rfsa();
    test_rmtfs();
    test_servreg();
    std::puts("ALL SDM710 IPC TESTS PASS");
    return 0;
}
