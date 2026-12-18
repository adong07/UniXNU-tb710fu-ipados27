// SPDX-License-Identifier: BSD-2-Clause-Patent
// 24A446 adapter for the TB710FU point-report firmware. One worker owns
// the mappings, SPI controller and contact state for the entire test.
#pragma once
#include <IOKit/IODeviceMemory.h>
extern "C" {
#include "Tb710fuGeni.h"
#include "Tb710fuHid.h"
#include "Tb710fuInputHardware.h"
#include "Tb710fuMem.h"
#include "Tb710fuNvt.h"
}

namespace touch27 {
struct Region {
    IOMemoryMap *mapping;
    void *base;
    bool open(uint64_t addr, uint32_t length) {
        IODeviceMemory *mem = IODeviceMemory::withRange(addr, length);
        if (!mem) return false;
        mapping = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
        mem->release();
        base = mapping ? reinterpret_cast<void *>(mapping->getVirtualAddress()) : nullptr;
        return base != nullptr;
    }
    uint32_t read(unsigned off) const { return tb710fu_mmio_read32(base, off); }
    bool set(unsigned off, uint32_t value) {
        tb710fu_mmio_write32(base, off, value);
        tb710fu_mmio_fence();
        return read(off) == value;
    }
    void close() {
        if (mapping) mapping->release();
        mapping = nullptr;
        base = nullptr;
    }
};
static Region wrapClock, seClock, pins, wrap, se, vote;
static constexpr unsigned voteOff = TB710FU_GCC_QUP1_VOTE_OFF;
static constexpr uint32_t wanted = TB710FU_GCC_WRAP1_COMMON | TB710FU_GCC_SE4_VOTE_MASK;
static constexpr uint32_t pinCfg = (TB710FU_FUNC_QUP1_SE4 << TB710FU_TLMM_MUX_SHIFT) | (2u << 6);
static constexpr unsigned stride = TB710FU_TLMM_GPIO_STRIDE;
static uint32_t added;
static unsigned switched;
static tb710fu_geni_spi spi;
static tb710fu_nvt_bus bus;
static tb710fu_nvt_chip chip;
static uint8_t scratch[256], rx[256];
static tb710fu_hid_contact previous[TB710FU_NVT_MAX_CONTACTS];
static unsigned previousCount;
static unsigned samples, reports, errors;
static unsigned changes, blankFrames, candidates, restoreState;
static_assert(TB710FU_HID_TOUCH_MAX_CONTACTS == TB710FU_NVT_MAX_CONTACTS, "contact capacity");

static void close_all() {
    // Only undo changes owned by this single-shot worker. Leave unrelated
    // QUP1 clients' votes and externally changed pins alone.
    bool restored = true;
    while (switched) {
        unsigned off = --switched * stride;
        if (pins.read(off) != pinCfg || !pins.set(off, 1u)) restored = false;
    }
    if (added) {
        uint32_t v = vote.read(voteOff);
        if (v == UINT32_MAX || !vote.set(voteOff, v & ~added)) restored = false;
        added = 0;
    }
    if (vote.mapping) {
        __atomic_store_n(&restoreState, restored ? 1u : 2u, __ATOMIC_RELEASE);
        printf("TB710FU touch27: bus restored=%u\n", (unsigned)restored);
    }
    vote.close();
    se.close();
    wrap.close();
    pins.close();
    seClock.close();
    wrapClock.close();
}

static bool clocks() {
    const unsigned offsets[] = {0x154u, 0x144u, 0x13cu, 0x140u};
    for (unsigned off : offsets) {
        uint32_t v = wrapClock.read(off);
        // Same AHB hardware gating exception as the board's touch_vote_clocks.
        bool gated = (off == 0x13cu || off == 0x140u) && (v & 2u);
        if (v == UINT32_MAX || ((v & TB710FU_GCC_BRANCH_OFF) && !gated)) return false;
    }
    return !(seClock.read(TB710FU_GCC_SE4_CBCR & 0xfffu) & TB710FU_GCC_BRANCH_OFF);
}

static bool ready() {
    if (!clocks()) return false;
    for (unsigned i = 0; i < 4; ++i) {
        uint32_t cfg = pins.read(i * TB710FU_TLMM_GPIO_STRIDE);
        if (cfg != pinCfg) return false;
    }
    return true;
}

static bool held() {
    uint32_t v = vote.read(voteOff);
    return v != UINT32_MAX && (v & wanted) == wanted && clocks();
}

// Accept only the measured cold state. Do not take over a live serial engine.
static bool start_clocks() {
    if (seClock.read(TB710FU_GCC_SE4_CBCR & 0xfffu) != 0x80004000u) return false;
    for (unsigned i = 0; i < 4; ++i)
        if (pins.read(i * stride) != 1u) return false;
    if (!vote.open(TB710FU_GCC_QUP1_VOTE_BASE, 0x1000u)) return false;
    uint32_t before = vote.read(voteOff);
    if (before == UINT32_MAX || (before & TB710FU_GCC_SE4_VOTE_MASK) ||
        vote.read(voteOff) != before) return false;
    added = wanted & ~before;
    if (!vote.set(voteOff, before | wanted)) return false;
    for (unsigned i = 0; i < 25 && !held(); ++i) IOSleep(1);
    printf("TB710FU touch27: vote=%x->%x wrap=%x/%x/%x/%x se4=%x held=%u\n",
           before, vote.read(voteOff), wrapClock.read(0x154), wrapClock.read(0x144),
           wrapClock.read(0x13c), wrapClock.read(0x140),
           seClock.read(TB710FU_GCC_SE4_CBCR & 0xfffu), (unsigned)held());
    return held();
}

static int transfer(void *, const uint8_t *tx, uint8_t *data, size_t length) {
    if (!held() || !ready()) return -1;
    return tb710fu_geni_transfer(&spi, tx, data, length, 0) == TB710FU_GENI_OK ? 0 : -1;
}

// The trim ID confirms the controller, but does not prove a running
// application or the location of the point reports. Read only the two
// event windows supported by the board's NT36532 driver.
static bool select_events() {
    const uint32_t first = chip.event_buf;
    if (!chip.identified || (first != TB710FU_NVT_EVENT_BUF &&
                             first != TB710FU_NVT_EVENT_BUF_E)) return false;
    const uint32_t second = first == TB710FU_NVT_EVENT_BUF
                          ? TB710FU_NVT_EVENT_BUF_E : TB710FU_NVT_EVENT_BUF;
    for (unsigned i = 0; i < 2; ++i) {
        const uint32_t addr = i ? second : first;
        uint8_t state = 0;
        tb710fu_nvt_fw_info fw = {};
        int rc = tb710fu_nvt_read(&chip, addr + TB710FU_NVT_EVENT_RESET_COMP, &state, 1);
        if (rc == TB710FU_NVT_OK) rc = tb710fu_nvt_read_fw_info(&chip, addr, &fw);
        printf("TB710FU touch27: event=%x state=%x info=%d ver=%x/%x grid=%u/%u range=%u/%u proto=%x\n",
               addr, (unsigned)state, rc, (unsigned)fw.fw_ver, (unsigned)fw.fw_ver_bar,
               (unsigned)fw.x_num, (unsigned)fw.y_num, (unsigned)fw.abs_x_max,
               (unsigned)fw.abs_y_max, (unsigned)fw.proto);
        if (rc != TB710FU_NVT_OK && rc != TB710FU_NVT_ERR_FW) {
            __atomic_fetch_add(&errors, 1u, __ATOMIC_RELAXED);
            return false;
        }
        if (rc == TB710FU_NVT_OK && fw.valid && fw.x_num && fw.y_num &&
            state >= TB710FU_NVT_RESET_STATE_INIT && state <= TB710FU_NVT_RESET_STATE_MAX) {
            chip.event_buf = addr;
            return true;
        }
    }
    printf("TB710FU touch27: no verified live event window; polling disabled\n");
    return false;
}

// Stage 1 inspects clocks and pin mux only. No votes, pin changes or
// access to the serial engine unless the clocks are already running.
static bool prepare(int stage) {
    if (!wrapClock.open(TB710FU_GCC_WRAP1_CBCR_BASE, 0x1000u) ||
        !seClock.open(TB710FU_GCC_SE_CBCR_BASE, 0x1000u) ||
        !pins.open(TB710FU_TLMM_BASE + TB710FU_GPIO_SPI_MISO * TB710FU_TLMM_GPIO_STRIDE,
                   4 * TB710FU_TLMM_GPIO_STRIDE)) return false;
    const bool usable = ready();
    printf("TB710FU touch27: stage=%d se4=%x mux=%x/%x/%x/%x ready=%u\n",
           stage, seClock.read(TB710FU_GCC_SE4_CBCR & 0xfffu), pins.read(0),
           pins.read(TB710FU_TLMM_GPIO_STRIDE), pins.read(2 * TB710FU_TLMM_GPIO_STRIDE),
           pins.read(3 * TB710FU_TLMM_GPIO_STRIDE), (unsigned)usable);
    if (stage == 1) return true;
    if (stage < 2 || stage > 4 || !start_clocks()) return false;
    if (!wrap.open(TB710FU_QUP_WRAP1_BASE, TB710FU_QUP_WRAP1_BYTES) ||
        !se.open(TB710FU_SE4_BASE, TB710FU_SE4_BYTES) || !held()) return false;
    spi.io.read = [](void *, uint32_t off){ return se.read(off); };
    spi.io.read_wrapper = [](void *, uint32_t off){ return wrap.read(off); };
    spi.io.write = [](void *, uint32_t off, uint32_t value){
        tb710fu_mmio_write32(se.base, off, value);
        tb710fu_mmio_fence();
    };
    spi.io.delay_us = [](void *, unsigned usec){ IODelay(usec); };
    spi.poll_only = 1;
    spi.poll_limit = 10000;
    spi.state = TB710FU_GENI_RESET;
    // Never probe IF_DISABLE (0x64). See Tb710fuGeni.h for this SoC.
    int info = tb710fu_geni_read_info(&spi, 0);
    printf("TB710FU touch27: GENI rc=%d fw=%x proto=%u qup=%x fifo=%u/%u status=%x\n",
           info, spi.info.fw_revision, spi.info.protocol, spi.info.qup_hw_version,
           spi.info.tx_fifo_depth, spi.info.fifo_width_bits, spi.info.geni_status);
    if (info != TB710FU_GENI_OK || spi.info.protocol != TB710FU_GENI_PROTO_SPI ||
        !spi.info.qup_hw_version || spi.info.qup_hw_version == UINT32_MAX ||
        spi.info.tx_fifo_depth < 4u || spi.info.fifo_width_bits != 32u ||
        spi.info.geni_status != 0u || !held()) return false;
    for (unsigned i = 0; i < 4; ++i) {
        if (pins.read(i * stride) != 1u) return false;
        ++switched;
        if (!pins.set(i * stride, pinCfg)) return false;
    }
    if (!held() || !ready()) return false;
    printf("TB710FU touch27: bus ready=1 mux=%x/%x/%x/%x\n",
           pins.read(0), pins.read(stride), pins.read(2*stride), pins.read(3*stride));
    // Stage 4 verifies the bus only. No controller writes or SPI commands.
    if (stage == 4) return true;
    if (tb710fu_geni_init(&spi) != TB710FU_GENI_OK ||
        tb710fu_geni_setup(&spi, 0, TB710FU_TS_CS) != TB710FU_GENI_OK ||
        tb710fu_geni_set_clock(&spi, TB710FU_TOUCH_SPI_HZ, 19200000u, 0u) != TB710FU_GENI_OK)
        return false;
    bus.xfer = transfer;
    bus.delay_ms = [](void *, unsigned ms){ IOSleep(ms); };
    if (tb710fu_nvt_chip_init(&chip, &bus, scratch, sizeof(scratch), rx, sizeof(rx)) != TB710FU_NVT_OK)
        return false;
    const int rc = tb710fu_nvt_identify(&chip, 0);
    printf("TB710FU touch27: NT36532 identify=%d\n", rc);
    return rc == TB710FU_NVT_OK && (stage != 3 || select_events());
}

using Submit = IOReturn (*)(const uint8_t *, size_t);
static bool send(const tb710fu_hid_contact *contacts, unsigned n, Submit submit) {
    uint8_t bytes[TB710FU_HID_TOUCH_BYTES];
    if (tb710fu_hid_touch_report(contacts, n, bytes, sizeof(bytes)) != sizeof(bytes) ||
        submit(bytes, sizeof(bytes)) != kIOReturnSuccess) return false;
    __atomic_fetch_add(&reports, 1u, __ATOMIC_RELAXED);
    return true;
}

static bool update(const tb710fu_nvt_point *p, unsigned n, Submit submit) {
    tb710fu_hid_contact batch[TB710FU_NVT_MAX_CONTACTS] = {};
    unsigned kept = 0;
    for (unsigned i = 0; i < previousCount; ++i) {
        batch[i] = previous[i];
        batch[i].active = 0;
        for (unsigned j = 0; j < n; ++j) {
            if (p[j].id == previous[i].id) { batch[i].active = 1; ++kept; break; }
        }
    }
    // Deliver every lift before assigning the vacated slots to new fingers.
    if (kept < previousCount && !send(batch, previousCount, submit)) return false;
    for (unsigned i = 0; i < n; ++i) {
        batch[i].active = 1;
        batch[i].id = p[i].id;
        batch[i].x = (uint16_t)(p[i].x * TB710FU_HID_TOUCH_NORM_MAX / (TB710FU_PANEL_WIDTH - 1));
        batch[i].y = (uint16_t)(p[i].y * TB710FU_HID_TOUCH_NORM_MAX / (TB710FU_PANEL_HEIGHT - 1));
    }
    if (n && !send(batch, n, submit)) return false;
    for (unsigned i = 0; i < n; ++i) previous[i] = batch[i];
    previousCount = n;
    return true;
}

static void poll(Submit submit) {
    uint8_t packet[TB710FU_NVT_POINT_REPORT_BYTES];
    uint8_t last[6 * TB710FU_NVT_MAX_CONTACTS] = {};
    tb710fu_nvt_point points[TB710FU_NVT_MAX_CONTACTS];
    for (unsigned i = 0; i < 7500; ++i) {
        if (tb710fu_nvt_read(&chip, chip.event_buf, packet, sizeof(packet)) != TB710FU_NVT_OK) {
            __atomic_fetch_add(&errors, 1u, __ATOMIC_RELAXED);
            break;
        }
        // Aggregate only. Never log positions or the raw report.
        bool different = false, zero = true, ones = true, candidate = false;
        for (unsigned j = 0; j < sizeof(last); ++j) {
            const uint8_t v = packet[j];
            if (j % 6 == 0 && (v >> 3) && (v >> 3) <= TB710FU_NVT_MAX_CONTACTS &&
                ((v & 7u) == 1 || (v & 7u) == 2)) candidate = true;
            different |= v != last[j];
            zero &= v == 0;
            ones &= v == 0xff;
            last[j] = v;
        }
        if (different && i) __atomic_fetch_add(&changes, 1u, __ATOMIC_RELAXED);
        if (zero || ones) __atomic_fetch_add(&blankFrames, 1u, __ATOMIC_RELAXED);
        if (candidate) __atomic_fetch_add(&candidates, 1u, __ATOMIC_RELAXED);
        int n = tb710fu_nvt_decode_points(packet, sizeof(packet), TB710FU_PANEL_WIDTH,
                                        TB710FU_PANEL_HEIGHT, points, TB710FU_NVT_MAX_CONTACTS);
        if (n < 0 || !update(points, (unsigned)n, submit)) {
            __atomic_fetch_add(&errors, 1u, __ATOMIC_RELAXED);
            break;
        }
        __atomic_fetch_add(&samples, 1u, __ATOMIC_RELAXED);
        IOSleep(16);
    }
    if (!update(nullptr, 0, submit)) __atomic_fetch_add(&errors, 1u, __ATOMIC_RELAXED);
}
} // namespace touch27
