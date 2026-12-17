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
    void close() {
        if (mapping) mapping->release();
        mapping = nullptr;
        base = nullptr;
    }
};
static Region wrapClock, seClock, pins, wrap, se;
static tb710fu_geni_spi spi;
static tb710fu_nvt_bus bus;
static tb710fu_nvt_chip chip;
static uint8_t scratch[256], rx[256];
static tb710fu_hid_contact previous[TB710FU_NVT_MAX_CONTACTS];
static unsigned previousCount;
static unsigned samples, reports, errors;
static_assert(TB710FU_HID_TOUCH_MAX_CONTACTS == TB710FU_NVT_MAX_CONTACTS, "contact capacity");

static void close_all() {
    se.close();
    wrap.close();
    pins.close();
    seClock.close();
    wrapClock.close();
}

static bool ready() {
    const unsigned offsets[] = {0x154u, 0x144u, 0x13cu, 0x140u};
    for (unsigned off : offsets) {
        uint32_t v = wrapClock.read(off);
        if (v == UINT32_MAX || (v & TB710FU_GCC_BRANCH_OFF)) return false;
    }
    if (seClock.read(TB710FU_GCC_SE4_CBCR & 0xfffu) & TB710FU_GCC_BRANCH_OFF) return false;
    for (unsigned i = 0; i < 4; ++i) {
        uint32_t cfg = pins.read(i * TB710FU_TLMM_GPIO_STRIDE);
        if (((cfg >> TB710FU_TLMM_MUX_SHIFT) & TB710FU_TLMM_MUX_MASK) != TB710FU_FUNC_QUP1_SE4)
            return false;
    }
    return true;
}

static int transfer(void *, const uint8_t *tx, uint8_t *data, size_t length) {
    if (!ready()) return -1;
    return tb710fu_geni_transfer(&spi, tx, data, length, 0) == TB710FU_GENI_OK ? 0 : -1;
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
    if (stage == 1 || !usable) return stage == 1;
    if (!wrap.open(TB710FU_QUP_WRAP1_BASE, TB710FU_QUP_WRAP1_BYTES) ||
        !se.open(TB710FU_SE4_BASE, TB710FU_SE4_BYTES) || !ready()) return false;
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
    if (tb710fu_geni_read_info(&spi, 1) != TB710FU_GENI_OK || spi.info.fifo_disabled ||
        (spi.info.geni_status & TB710FU_GENI_STATUS_M_ACTIVE) ||
        tb710fu_geni_init(&spi) != TB710FU_GENI_OK ||
        tb710fu_geni_setup(&spi, 0, TB710FU_TS_CS) != TB710FU_GENI_OK ||
        tb710fu_geni_set_clock(&spi, TB710FU_TOUCH_SPI_HZ, 19200000u, 0u) != TB710FU_GENI_OK)
        return false;
    bus.xfer = transfer;
    bus.delay_ms = [](void *, unsigned ms){ IOSleep(ms); };
    if (tb710fu_nvt_chip_init(&chip, &bus, scratch, sizeof(scratch), rx, sizeof(rx)) != TB710FU_NVT_OK)
        return false;
    const int rc = tb710fu_nvt_identify(&chip, 0);
    printf("TB710FU touch27: NT36532 identify=%d\n", rc);
    return rc == TB710FU_NVT_OK;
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
    tb710fu_nvt_point points[TB710FU_NVT_MAX_CONTACTS];
    for (unsigned i = 0; i < 7500; ++i) {
        if (tb710fu_nvt_read(&chip, chip.event_buf, packet, sizeof(packet)) != TB710FU_NVT_OK) {
            __atomic_fetch_add(&errors, 1u, __ATOMIC_RELAXED);
            break;
        }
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
