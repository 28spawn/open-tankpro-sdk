/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: private hardware definitions shared by the OTK sources. */
#ifndef OTK_PRIV_H
#define OTK_PRIV_H

#include <stdint.h>
#include "otk.h"

#define REG32(a) (*(volatile uint32_t *)(a))

/* ---- GPIO ports (same layout per port: +0 IN, +4 OUT, +8 DIR(0=output), +C DIE, +14 PU0, +1C PD0) ---- */
#define PORTA_IN      REG32(0x00FC7100u)
#define PORTA_OUT     REG32(0x00FC7104u)
#define PORTA_DIR     REG32(0x00FC7108u)
#define PORTA_DIE     REG32(0x00FC710Cu)
#define PORTA_PU0     REG32(0x00FC7114u)
#define PORTA_PD0     REG32(0x00FC711Cu)
#define PORTA_BSR     REG32(0x00FC7134u) /* bit n set => OUT n high; bit (16+n) set => OUT n low */
#define PORTB_OUT     REG32(0x00FC7204u)
#define PORTB_DIR     REG32(0x00FC7208u)
#define PORTB_DIE     REG32(0x00FC720Cu)
#define PORTC_OUT     REG32(0x00FC7304u)
#define PORTC_DIR     REG32(0x00FC7308u)
#define PORTC_DIE     REG32(0x00FC730Cu)
#define PORTD_OUT     REG32(0x00FC7404u)
#define PORTD_DIR     REG32(0x00FC7408u)
#define PORTD_DIE     REG32(0x00FC740Cu)
#define PORTD_OUT_BSR REG32(0x00FC7434u)
#define PORTE_OUT     REG32(0x00FC7504u)
#define PORTE_DIR     REG32(0x00FC7508u)
#define PORTE_DIE     REG32(0x00FC750Cu)
#define PORTE_BSR     REG32(0x00FC7534u)
#define PFTZ_OUT      REG32(0x00FE0228u)
#define PFTZ_DIR      REG32(0x00FE022Cu)
#define PFTZ_DIE      REG32(0x00FE0230u)
#define PFTZ_BSR      REG32(0x00FE0254u)

/* ---- Core 0 tick timer ---- */
#define TTMR0_CON REG32(0x00FFE0ECu)
#define TTMR0_CNT REG32(0x00FFE0F0u)
#define TTMR0_PRD REG32(0x00FFE0F4u)

/* ---- P33 PMU SPI (power management chip registers: watchdog, extra GPIO) ---- */
#define PMU_SPI_CON REG32(0x00FC0104u)
#define PMU_SPI_DAT REG32(0x00FC0108u)

static inline void otk_p33_cs_assert(uint16_t addr) {
    if (addr & 0x8000u) {
        PMU_SPI_CON |= 0x101u;
    } else {
        PMU_SPI_CON &= ~0x100u;
        PMU_SPI_CON |= 0x001u;
    }
}
static inline void otk_p33_cs_deassert(void) { PMU_SPI_CON &= ~0x101u; }
static inline uint8_t otk_p33_xfer(uint8_t b) {
    PMU_SPI_DAT = (uint32_t)b;
    PMU_SPI_CON |= 0x04u;
    __asm__ volatile("csync");
    while ((PMU_SPI_CON & 0x02u) != 0u) {}
    return (uint8_t)(PMU_SPI_DAT & 0xFFu);
}
static inline void otk_p33_write(uint16_t addr, uint8_t val) {
    otk_p33_cs_assert(addr);
    otk_p33_xfer((uint8_t)((addr >> 8) & 0x03u));
    otk_p33_xfer((uint8_t)(addr & 0xFFu));
    otk_p33_xfer(val);
    otk_p33_cs_deassert();
}
static inline uint8_t otk_p33_read(uint16_t addr) {
    otk_p33_cs_assert(addr);
    otk_p33_xfer((uint8_t)(0x80u | ((addr >> 8) & 0x03u)));
    otk_p33_xfer((uint8_t)(addr & 0xFFu));
    const uint8_t v = otk_p33_xfer(0x5Eu);
    otk_p33_cs_deassert();
    return v;
}
static inline void otk_p33_or(uint16_t addr, uint8_t bits) {
    otk_p33_cs_assert(addr);
    otk_p33_xfer((uint8_t)(0x20u | ((addr >> 8) & 0x03u)));
    otk_p33_xfer((uint8_t)(addr & 0xFFu));
    otk_p33_xfer(bits);
    otk_p33_cs_deassert();
}
static inline void otk_p33_and(uint16_t addr, uint8_t mask) {
    otk_p33_cs_assert(addr);
    otk_p33_xfer((uint8_t)(0x40u | ((addr >> 8) & 0x03u)));
    otk_p33_xfer((uint8_t)(addr & 0xFFu));
    otk_p33_xfer(mask);
    otk_p33_cs_deassert();
}

/* Internal init steps (called once from otk_start). */
void otk_time_init(void);
void otk_keys_init(void);
int  otk_keys_boot_combo(void); /* nonzero if HOME+SAVE or FS1+FS4 is held */
void otk_lcd_init(void);
void otk_led_init(void);
void otk_adc_init(void);
void otk_adc_poll(void);   /* called by otk_update() */
void otk_hc595_write(uint16_t val); /* 16 bits into the 74HC595 chain (button LEDs), MSB first */

#endif /* OTK_PRIV_H */
