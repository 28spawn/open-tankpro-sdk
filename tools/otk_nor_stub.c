/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: tiny SRAM SPI0 NOR reader/writer stub loaded by otk.py under WL83 UBOOT1.00.
 *
 * Linked at 0x00110000 (max 0xF00 bytes). Control block at 0x00110F00, data buffer at 0x00111000.
 * Modes:
 *   0: probe JEDEC ID and read 256 B from flash_addr -> status 0x600D0001
 *   1: erase 4 KiB + program + verify from BUF       -> status 0x600D0000 (or 0xBAD00002 on mismatch)
 *   2: program (no erase) + verify from BUF          -> status 0x600D0000 (or 0xBAD00002 on mismatch)
 *   3: read `arg` bytes (<= 32768) into BUF          -> status 0x600D0003
 *   4: clear UBOOT soft-key and warm-reset into app  (never returns)
 *
 * Safety: refuses writes below 0x005000 unless flash_addr == 0x004000, mode == 1, and unlock matches.
 */
#include <stdint.h>

#define REG32(a) (*(volatile uint32_t *)(a))

#define SFCTZ_CON  REG32(0x00FE0200u)
#define FSPG_CON   REG32(0x00FE021Cu)
#define PFTZ_OUT   REG32(0x00FE0228u)
#define PFTZ_DIR   REG32(0x00FE022Cu)
#define PFTZ_DIE   REG32(0x00FE0230u)
#define PFTZ_PU0   REG32(0x00FE0238u)
#define SPITZ_CON  REG32(0x00FE0280u)
#define SPITZ_BAUD REG32(0x00FE0284u)
#define SPITZ_BUF  REG32(0x00FE0288u)

#define ALLOW_CONFIG_SECTOR_KEY 0x4C5A3443u
#define PRCT_LIMIT              0x0013C000u

typedef struct {
    uint32_t flash_addr;
    uint32_t mode;
    uint32_t status;
    uint32_t jedec_id;
    uint32_t verify_err;
    uint32_t unlock;
    uint32_t arg;
    uint32_t got0;
} otk_stub_ctrl_t;

#define CTRL ((volatile otk_stub_ctrl_t *)0x00110F00u)
#define BUF  ((volatile uint8_t *)0x00111000u)

static void pause_short(void) {
    for (volatile int i = 0; i < 16; i++) __asm__ volatile("nop");
}

static void cs_set(int high) {
    if (high) PFTZ_OUT |= 1u;
    else      PFTZ_OUT &= ~1u;
    PFTZ_DIR &= ~1u;
    pause_short();
}

static void spi_wait(void) {
    __asm__ volatile("csync");
    for (uint32_t t = 0; t < 2000000u; t++) {
        if ((SPITZ_CON & 0x8000u) != 0u) break;
    }
    SPITZ_CON |= 0x4000u;
}

static void spi_tx(uint8_t b) {
    SPITZ_CON &= ~0x1000u;
    SPITZ_BUF = b;
    spi_wait();
}

static uint8_t spi_rx(void) {
    SPITZ_CON |= 0x1000u;
    SPITZ_BUF = 0xFFu;
    spi_wait();
    return (uint8_t)(SPITZ_BUF & 0xFFu);
}

static void spi_init(void) {
    FSPG_CON &= ~0x20u;
    FSPG_CON |= 0x4Fu;
    for (volatile int i = 0; i < 200000; i++) __asm__ volatile("nop");

    while ((int32_t)SFCTZ_CON < 0) {}
    SFCTZ_CON &= ~1u;
    __asm__ volatile("csync");

    PFTZ_DIE |= 0x3Fu;
    PFTZ_OUT |= 0x31u;
    PFTZ_DIR = (PFTZ_DIR & ~0x37u) | 0x08u;
    PFTZ_PU0 = (PFTZ_PU0 & ~0x01u) | 0x38u;

    SPITZ_BAUD = 7u;
    SPITZ_CON = 0x1029u;
    __asm__ volatile("csync");
}

static uint32_t nor_read_jedec(void) {
    cs_set(0);
    spi_tx(0x9Fu);
    uint32_t id = ((uint32_t)spi_rx() << 16) | ((uint32_t)spi_rx() << 8) | spi_rx();
    cs_set(1);
    return id;
}

static uint8_t nor_read_sr(uint8_t cmd) {
    cs_set(0);
    spi_tx(cmd);
    uint8_t v = spi_rx();
    cs_set(1);
    return v;
}

static void nor_wren(void) {
    cs_set(0);
    spi_tx(0x06u);
    cs_set(1);
}

static uint32_t nor_wait_busy(void) {
    uint32_t polls = 0u;
    for (volatile int d = 0; d < 2000; d++) __asm__ volatile("nop");
    for (uint32_t t = 0; t < 5000000u; t++) {
        polls++;
        if ((nor_read_sr(0x05u) & 1u) == 0u) break;
    }
    return polls;
}

static void nor_unlock(void) {
    uint8_t new_sr2 = (uint8_t)(nor_read_sr(0x35u) & ~0x41u);
    cs_set(0); spi_tx(0x50u); cs_set(1);
    cs_set(0); spi_tx(0x01u); spi_tx(0x00u); spi_tx(new_sr2); cs_set(1);
    nor_wait_busy();

    if ((nor_read_sr(0x05u) & 0x7Cu) != 0u) {
        nor_wren();
        cs_set(0); spi_tx(0x01u); spi_tx(0x00u); spi_tx(new_sr2); cs_set(1);
        nor_wait_busy();
    }
}

static void nor_erase_4k(uint32_t addr) {
    nor_wren();
    cs_set(0);
    spi_tx(0x20u);
    spi_tx((uint8_t)(addr >> 16));
    spi_tx((uint8_t)(addr >> 8));
    spi_tx((uint8_t)addr);
    cs_set(1);
    nor_wait_busy();
}

static void nor_prog_256(uint32_t addr, const volatile uint8_t *src) {
    nor_wren();
    cs_set(0);
    spi_tx(0x02u);
    spi_tx((uint8_t)(addr >> 16));
    spi_tx((uint8_t)(addr >> 8));
    spi_tx((uint8_t)addr);
    for (uint32_t i = 0; i < 256u; i++) spi_tx(src[i]);
    cs_set(1);
    nor_wait_busy();
}

static void nor_read_cmd(uint32_t addr) {
    cs_set(0);
    spi_tx(0x03u);
    spi_tx((uint8_t)(addr >> 16));
    spi_tx((uint8_t)(addr >> 8));
    spi_tx((uint8_t)addr);
}

void __attribute__((section(".text.entry"))) _entry(uint32_t arg) {
    (void)arg;
    spi_init();
    CTRL->jedec_id = nor_read_jedec();
    CTRL->verify_err = 0xFFFFFFFFu;

    uint32_t addr = CTRL->flash_addr;
    uint32_t mode = CTRL->mode;

    if (mode == 0u) {
        nor_read_cmd(addr);
        for (uint32_t i = 0; i < 256u; i++) BUF[i] = spi_rx();
        cs_set(1);
        CTRL->status = 0x600D0001u;
        return;
    }

    if (mode == 1u || mode == 2u) {
        int allow_cfg = (addr == 0x004000u && mode == 1u && CTRL->unlock == ALLOW_CONFIG_SECTOR_KEY);
        if ((addr < 0x005000u && !allow_cfg) || (addr & 0xFFFu) != 0u || addr >= PRCT_LIMIT) {
            CTRL->status = 0xBAD00001u;
            return;
        }
        uint32_t sr1_i = nor_read_sr(0x05u);
        uint32_t sr2_i = nor_read_sr(0x35u);
        if ((sr1_i & 0x7Cu) != 0u || (sr2_i & 0x41u) != 0u) nor_unlock();
        if (mode == 1u) nor_erase_4k(addr);

        nor_wren();
        uint32_t sr1_w = nor_read_sr(0x05u);
        for (uint32_t off = 0; off < 4096u; off += 256u) nor_prog_256(addr + off, &BUF[off]);
        uint32_t sr1_e = nor_read_sr(0x05u);

        CTRL->unlock = sr1_i | (sr2_i << 8) | (sr1_w << 16) | (sr1_e << 24);
        CTRL->arg = 0u;

        nor_read_cmd(addr);
        uint32_t ok = 1u;
        uint32_t got0 = 0u;
        for (uint32_t i = 0; i < 4096u; i++) {
            uint8_t v = spi_rx();
            if (i < 4u) got0 |= (uint32_t)v << (i * 8u);
            if (v != BUF[i] && ok) {
                ok = 0u;
                CTRL->verify_err = i;
            }
        }
        cs_set(1);
        CTRL->got0 = got0;
        CTRL->status = ok ? 0x600D0000u : 0xBAD00002u;
        return;
    }

    if (mode == 3u) {
        uint32_t len = CTRL->arg;
        if (len == 0u || len > 32768u) len = 4096u;
        nor_read_cmd(addr);
        for (uint32_t i = 0; i < len; i++) BUF[i] = spi_rx();
        cs_set(1);
        CTRL->status = 0x600D0003u;
        return;
    }

    if (mode == 4u) {
        REG32(0x0011F110u) = 0u;
        REG32(0x0011F114u) = 0u;
        __asm__ volatile("csync");
        REG32(0x00FE0404u) |= 0x800u;
        REG32(0x00FE0404u) |= 0x10u;
        for (;;) {}
    }

    CTRL->status = 0xBAD000FFu;
}
