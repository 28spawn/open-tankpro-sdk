/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: stereo 24-bit I2S audio via JL_ALNK0 with ping-pong DMA and a per-block interrupt. */
#include "otk_priv.h"
#include "otk_audio.h"

/* ---- registers ---- */
#define ALNK_CON0  REG32(0x00F20400u)
#define ALNK_CON1  REG32(0x00F20404u)
#define ALNK_CON2  REG32(0x00F20408u)
#define ALNK_CON3  REG32(0x00F2040Cu)
#define ALNK_ADR0  REG32(0x00F20410u)   /* RX ping-pong base */
#define ALNK_ADR1  REG32(0x00F20414u)   /* TX ping-pong base */
#define ALNK_LEN   REG32(0x00F20420u)   /* words per half buffer */

#define CLK_REF_CON0 REG32(0x00FE0424u)
#define CLK_PRP_CON0 REG32(0x00FE041Cu)
#define CLK_PRP_CON1 REG32(0x00FE042Cu)
#define CLK_PRP_CON2 REG32(0x00FE0430u)
#define CLK_EXTRA    REG32(0x00FE0504u)
#define WL_PLL       REG32(0x00F4C8C8u)

#define PORTC_PU0 REG32(0x00FC7314u)
#define PORTC_PD0 REG32(0x00FC731Cu)
#define OMAP(pin)  REG32(0x00FC6800u + (pin) * 4u) /* output crossbar, pin index: PA0..=0, PB0..=16, PC0..=32 */
#define IMAP(fi)   REG32(0x00FC6C00u + (fi) * 4u)  /* input crossbar */

#define IRQ_VEC_BASE  0x0011FE00u   /* vector table: 4 bytes per interrupt */
#define IRQ_ICFG_BASE 0x00FFE100u   /* 4 bits per interrupt: priority << 1 | enable */
#define IRQ_ALNK0     91u

#define WORDS_PER_BLOCK (OTK_AUDIO_FRAMES * 2u)
static const uint32_t s_block_ticks = (OTK_CPU_HZ / OTK_AUDIO_RATE_HZ) * OTK_AUDIO_FRAMES;

extern void otk_audio_isr(void);     /* asm stub in otk_audio_isr.S */
extern void otk_irq_enable(void);    /* asm: sets the global interrupt enable */
extern void otk_irq_disable(void);

/* DMA buffers must be in on-chip SRAM (not cached SDRAM). */
static int32_t s_rx[2][WORDS_PER_BLOCK] __attribute__((aligned(16)));
static int32_t s_tx[2][WORDS_PER_BLOCK] __attribute__((aligned(16)));
static int32_t s_in[WORDS_PER_BLOCK]    __attribute__((aligned(16)));  /* snapshot handed to the callback */
static int32_t s_out[WORDS_PER_BLOCK]   __attribute__((aligned(16)));  /* result, sent on the next block */

static volatile uint32_t s_blocks, s_overruns, s_peak_ticks;
static volatile int32_t  s_pk_in, s_pk_out;
static volatile uint8_t  s_mute, s_running;

/* Default callback: straight passthrough. */
__attribute__((weak)) void otk_audio_process(const int32_t *in, int32_t *out, int frames) {
    for (int i = 0; i < frames * 2; i++) out[i] = in[i];
}

static inline int32_t sx24(int32_t v) { return (v << 8) >> 8; }

void otk_audio_isr_c(void) {
    const uint32_t t0 = TTMR0_CNT;
    const uint32_t con0 = ALNK_CON0;
    ALNK_CON2 |= 0x01u; /* acknowledge immediately so a long block cannot swallow the next interrupt */

    /* Bit 12/13 of CON0 report the half the DMA is working on; we own the other one. */
    const uint32_t rx_half = ((con0 >> 12) & 1u) ^ 1u;
    const uint32_t tx_half = ((con0 >> 13) & 1u) ^ 1u;

    /* 1. Hand the previously computed block to the DMA first thing: the transmitter prefetches, so a late
     *    write would tear. */
    int32_t *tx = s_tx[tx_half];
    if (s_mute) {
        for (uint32_t i = 0; i < WORDS_PER_BLOCK; i++) tx[i] = 0;
    } else {
        int32_t pk = 0;
        for (uint32_t i = 0; i < WORDS_PER_BLOCK; i++) {
            int32_t v = s_out[i];
            if (v > OTK_AUDIO_FULL_SCALE) v = OTK_AUDIO_FULL_SCALE;
            if (v < -OTK_AUDIO_FULL_SCALE - 1) v = -OTK_AUDIO_FULL_SCALE - 1;
            tx[i] = v;
            const int32_t a = v < 0 ? -v : v;
            if (a > pk) pk = a;
        }
        if (pk > s_pk_out) s_pk_out = pk;
    }

    /* 2. Snapshot the received block and run the user's callback. */
    const int32_t *rx = s_rx[rx_half];
    int32_t pk = 0;
    for (uint32_t i = 0; i < WORDS_PER_BLOCK; i++) {
        const int32_t v = sx24(rx[i]);
        s_in[i] = v;
        const int32_t a = v < 0 ? -v : v;
        if (a > pk) pk = a;
    }
    if (pk > s_pk_in) s_pk_in = pk;

    otk_audio_process(s_in, s_out, (int)OTK_AUDIO_FRAMES);

    const uint32_t used = TTMR0_CNT - t0;
    if (used > s_peak_ticks) s_peak_ticks = used;
    if (used >= s_block_ticks) s_overruns++;
    s_blocks++;
}

static int wait_blocks(uint32_t ms) {
    const uint32_t t0 = otk_ticks(), span = ms * (OTK_CPU_HZ / 1000u);
    while (s_blocks == 0u) {
        if ((uint32_t)(otk_ticks() - t0) > span) return 0;
    }
    return 1;
}

uint32_t otk_audio_rate_hz(void) { return s_blocks ? OTK_AUDIO_RATE_HZ : 0u; }

int otk_audio_start(void) {
    if (s_running) return s_blocks != 0u;
    for (uint32_t h = 0; h < 2u; h++)
        for (uint32_t i = 0; i < WORDS_PER_BLOCK; i++) { s_rx[h][i] = 0; s_tx[h][i] = 0; }
    for (uint32_t i = 0; i < WORDS_PER_BLOCK; i++) { s_in[i] = 0; s_out[i] = 0; }
    s_blocks = s_overruns = s_peak_ticks = 0; s_pk_in = s_pk_out = 0; s_mute = 0;

    /* 1. Power the audio/analog block through the PMU. */
    otk_p33_and(0x00A0u, 0xF7u);
    otk_p33_write(0x0009u, 0xA5u);
    otk_p33_write(0x000Au, 0x96u);
    otk_p33_or(0x0000u, 0x04u);
    otk_delay_us(250);
    otk_p33_and(0x0000u, 0xFDu);
    otk_delay_us(250);

    /* 2. Clock taps and the audio PLL. */
    CLK_EXTRA |= 0x0005u;
    uint32_t pll = WL_PLL;
    pll = (pll & ~0x000000F0u) | 0x00000030u;
    pll = (pll & ~0x00000300u) | 0x00000100u;
    pll = (pll & ~0x00000C00u) | 0x00000400u;
    pll &= ~0x00007000u;
    pll = (pll & ~0x00038000u) | 0x00020000u;
    WL_PLL = pll;
    WL_PLL |= 0x01u;
    otk_delay_us(40);
    WL_PLL |= 0x02u;
    WL_PLL |= 0x04u;
    WL_PLL |= 0x08u;

    /* 3. Audio bus clocks and the 44.1 kHz sample-rate divider. Bit 11 of PRP_CON1 releases the audio block from
     *    reset. PRP0 source 2; PRP1 source 2 (192 MHz) / (DIV+1 = 17) / 256 = 44 117.6 Hz (+0.04 %).
     *    ALNK MCLK = 256 x Fs (CON3 = 0x83 below). */
#define OTK_PRP1_SEL 2u
#define OTK_PRP1_DIV 16u
    ALNK_CON0 = 0u;
    CLK_REF_CON0 = (CLK_REF_CON0 & ~0x00000F00u) | 0x00000300u;
    uint32_t p2 = CLK_PRP_CON2;
    p2 = (p2 & ~0x003u) | 0x001u;
    p2 = (p2 & ~0x00Cu) | 0x008u;
    p2 = (p2 & ~0x030u) | 0x020u;
    p2 = (p2 & ~0x0C0u) | 0x080u;
    p2 |= 0x100u;
    CLK_PRP_CON2 = p2;
    CLK_PRP_CON0 = (CLK_PRP_CON0 & ~0x00007000u) | (2u << 12);
    uint32_t p1 = CLK_PRP_CON1;
    p1 = (p1 & ~(0x00000300u | 0x00007000u | 0x003F0000u)) | 0x00000100u | (OTK_PRP1_SEL << 12) | (OTK_PRP1_DIV << 16);
    CLK_PRP_CON1 = p1;
    CLK_PRP_CON1 |= 0x00000800u;
    __asm__ volatile("csync");
    otk_delay_us(60);
    /* 4. Interrupt vector + priority (4), still masked globally. */
    REG32(IRQ_VEC_BASE + (IRQ_ALNK0 << 2)) = (uint32_t)(uintptr_t)otk_audio_isr;
    {
        volatile uint32_t *icfg = (volatile uint32_t *)(uintptr_t)(IRQ_ICFG_BASE + ((IRQ_ALNK0 >> 3) << 2));
        const uint32_t shift = (IRQ_ALNK0 & 7u) << 2;
        *icfg = (*icfg & ~(0xFu << shift)) | (((4u << 1) | 1u) << shift);
    }

    /* 5. I2S pins: PC9 MCLK, PC8 SCLK, PC7 LRCK out; PC6 DAC data out; PC5 ADC data in. */
    ALNK_CON1 = 0u; ALNK_CON2 = 0u; ALNK_CON3 = 0u;
    const uint32_t pins = (1u << 5) | (1u << 6) | (1u << 7) | (1u << 8) | (1u << 9);
    PORTC_DIE |= pins;
    PORTC_PU0 &= ~pins;
    PORTC_PD0 &= ~pins;
    PORTC_DIR |= (1u << 5);
    PORTC_DIR &= ~((1u << 6) | (1u << 7) | (1u << 8) | (1u << 9));
    OMAP(41) = (48u << 2) | 3u; /* PC9 <- ALNK0 MCLK */
    OMAP(39) = (49u << 2) | 3u; /* PC7 <- ALNK0 LRCK */
    OMAP(40) = (50u << 2) | 3u; /* PC8 <- ALNK0 SCLK */
    OMAP(38) = (52u << 2) | 3u; /* PC6 <- ALNK0 DAT1 */
    IMAP(42) = 38u;             /* ALNK0 DAT0 input <- PC5 */

    /* 6. I2S master, ping-pong DMA, one interrupt per half buffer. */
    ALNK_CON3 = 0x83u;          /* 32-bit slots, 256 x Fs MCLK */
    ALNK_CON0 |= 0x100u;        /* MCLK output enable */
    ALNK_CON0 |= 0x080u;        /* LRCK / SCLK output enable */
    ALNK_CON0 &= ~0x040u;
    ALNK_LEN = WORDS_PER_BLOCK;
    ALNK_CON0 &= ~0x600u;       /* ping-pong */
    ALNK_ADR0 = (uint32_t)(uintptr_t)s_rx;
    ALNK_CON1 |= 0x01u | 0x08u | 0x04u; /* channel 0: enable, receive, 24-bit */
    ALNK_ADR1 = (uint32_t)(uintptr_t)s_tx;
    ALNK_CON1 |= 0x10u | 0x40u;         /* channel 1: enable, 24-bit */
    ALNK_CON1 &= ~0x80u;                /* channel 1 transmits */
    ALNK_CON2 |= 0x1000u;               /* channel 0 interrupt enable */
    s_running = 1u;
    ALNK_CON0 |= 0x0800u;               /* go */
    __asm__ volatile("csync");

    otk_irq_enable();

    return wait_blocks(60u);
}


void otk_audio_stop(void) {
    if (!s_running) return;
    otk_irq_disable();
    ALNK_CON2 &= ~0x1000u;
    ALNK_CON0 &= ~0x0800u;
    s_running = 0u;
}

void otk_audio_mute(int mute) { s_mute = mute ? 1u : 0u; }
uint32_t otk_audio_blocks(void)   { return s_blocks; }
uint32_t otk_audio_overruns(void) { return s_overruns; }

uint32_t otk_audio_load_percent(void) {
    const uint32_t t = s_peak_ticks;
    s_peak_ticks = 0;
    return t / (s_block_ticks / 100u);
}
int32_t otk_audio_peak_in(void)  { const int32_t v = s_pk_in;  s_pk_in = 0;  return v; }
int32_t otk_audio_peak_out(void) { const int32_t v = s_pk_out; s_pk_out = 0; return v; }
