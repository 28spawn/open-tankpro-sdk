/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: polled full-speed USB-MIDI device on the AC792N USB controller
 * (Mentor-style core at 0x00FD1000 with a Jieli wrapper at 0x00FD2000 that DMAs endpoint 1 buffers). */
#include "otk_priv.h"
#include "otk_usb_midi.h"
#include <string.h>

#define REG16(a) (*(volatile uint16_t *)(a))
#define REG8(a)  (*(volatile uint8_t  *)(a))

/* ---- wrapper + PHY ---- */
#define HUSB_PHY0    REG32(0x00FD000Cu)
#define HUSB_PHY1    REG32(0x00FD0010u)
#define HUSB_PHY2    REG32(0x00FD0014u)
#define HUSB_PHY3    REG32(0x00FD0018u)
#define HUSB_CON0    REG32(0x00FD2000u)   /* bit 11: FIFO0 access window, bit 12: interrupt-flag latch mode */
#define PORTHUSB_CON REG32(0x00FC7D30u)
#define HUSB_EP1_TXLEN REG32(0x00FD2008u)
#define HUSB_EP1_TADR  REG32(0x00FD2020u) /* DMA source for EP1 IN */
#define HUSB_EP1_RADR  REG32(0x00FD2024u) /* DMA destination for EP1 OUT */

/* ---- MUSB core ---- */
#define MUSB_FADDR    REG8(0x00FD1000u)
#define MUSB_POWER    REG8(0x00FD1001u)   /* bit 6 SoftConn */
#define MUSB_INTRTX   REG16(0x00FD1002u)  /* read-to-clear; bit n = endpoint n */
#define MUSB_INTRRX   REG16(0x00FD1004u)
#define MUSB_INTRTXE  REG16(0x00FD1006u)
#define MUSB_INTRRXE  REG16(0x00FD1008u)
#define MUSB_INTRUSB  REG8(0x00FD100Au)   /* bit 2 = bus reset */
#define MUSB_INTRUSBE REG8(0x00FD100Bu)
#define MUSB_FIFO0    REG8(0x00FD1020u)
#define MUSB_EP0_CSR   REG16(0x00FD1102u)
#define MUSB_EP0_COUNT REG16(0x00FD1108u)
#define MUSB_EP1_TXMAXP  REG16(0x00FD1110u)
#define MUSB_EP1_TXCSR   REG16(0x00FD1112u) /* bit 0 TxPktRdy */
#define MUSB_EP1_RXMAXP  REG16(0x00FD1114u)
#define MUSB_EP1_RXCSR   REG16(0x00FD1116u) /* bit 0 RxPktRdy */
#define MUSB_EP1_RXCOUNT REG16(0x00FD1118u)

/* ---- descriptors ---- */
static const uint8_t DESC_DEV[18] = {
    18, 0x01, 0x10, 0x01,    /* USB 1.10 */
    0x00, 0x00, 0x00, 64,    /* class per interface, EP0 64 bytes */
    0x09, 0x12, 0x01, 0x00,  /* VID 0x1209 (pid.codes), PID 0x0001 (their shared test PID) - replace for products */
    0x00, 0x01,              /* device release 1.00 */
    1, 2, 0, 1               /* manufacturer, product, serial(none), 1 configuration */
};

static const uint8_t DESC_CFG[101] = {
    9, 0x02, 101, 0, 2, 1, 0, 0x80, 100,                           /* config: 2 interfaces, bus powered, 200 mA */
    9, 0x04, 0, 0, 0, 0x01, 0x01, 0x00, 0,                         /* IF0: Audio Control */
    9, 0x24, 0x01, 0x00, 0x01, 9, 0, 1, 1,                         /* AC header, MIDI streaming = IF1 */
    9, 0x04, 1, 0, 2, 0x01, 0x03, 0x00, 0,                         /* IF1: MIDI Streaming, 2 endpoints */
    7, 0x24, 0x01, 0x00, 0x01, 65, 0,                              /* MS header, total 65 */
    6, 0x24, 0x02, 0x01, 1, 0,                                     /* MIDI IN jack, embedded, id 1 */
    6, 0x24, 0x02, 0x02, 2, 0,                                     /* MIDI IN jack, external, id 2 */
    9, 0x24, 0x03, 0x01, 3, 1, 2, 1, 0,                            /* MIDI OUT jack, embedded, id 3 <- jack 2 */
    9, 0x24, 0x03, 0x02, 4, 1, 1, 1, 0,                            /* MIDI OUT jack, external, id 4 <- jack 1 */
    9, 0x05, 0x01, 0x02, 64, 0, 0, 0, 0,                           /* EP1 OUT bulk 64 (host -> pedal) */
    5, 0x25, 0x01, 1, 1,
    9, 0x05, 0x81, 0x02, 64, 0, 0, 0, 0,                           /* EP1 IN bulk 64 (pedal -> host) */
    5, 0x25, 0x01, 1, 3,
};

static const uint8_t STR0[] = { 4, 3, 0x09, 0x04 };
static const uint8_t STR1[] = { 34, 3, 'O',0,'p',0,'e',0,'n',0,' ',0,'T',0,'a',0,'n',0,'k',0,'P',0,'r',0,'o',0,' ',0,'S',0,'D',0,'K',0 };
static const uint8_t STR2[] = { 26, 3, 'T',0,'a',0,'n',0,'k',0,' ',0,'P',0,'r',0,'o',0,' ',0,'M',0,'I',0,'D',0,'I',0 };

/* ---- state ---- */
static uint8_t s_ep1_rx[68] __attribute__((aligned(16)));
static uint8_t s_ep1_tx[64] __attribute__((aligned(16)));

#define RX_RING 64u
#define TX_RING 64u
static uint8_t s_rxq[RX_RING][4], s_txq[TX_RING][4];
static volatile uint8_t s_rx_head, s_rx_tail, s_tx_head, s_tx_tail;

static struct {
    const uint8_t *src; uint16_t left; uint8_t tx, zlp;
    uint8_t pend_addr, has_addr;
} s_c;
static uint8_t s_inited, s_configured;
static uint32_t s_rx_packets, s_tx_packets, s_resets, s_setups;

/* ---- EP0 ---- */
static void ep0_fifo_read(uint8_t *dst, uint32_t n) {
    HUSB_CON0 &= ~0x800u;
    __asm__ volatile("csync" ::: "memory");
    for (uint32_t i = 0; i < n; i++) dst[i] = MUSB_FIFO0;
    HUSB_CON0 |= 0x800u;
}

static void ep0_send_next(void) {
    const uint32_t n = s_c.left > 64u ? 64u : s_c.left;
    for (uint32_t i = 0; i < n; i++) MUSB_FIFO0 = s_c.src[i];
    __asm__ volatile("csync" ::: "memory");
    s_c.src += n;
    s_c.left = (uint16_t)(s_c.left - n);
    if (s_c.left == 0u && !s_c.zlp) {
        s_c.tx = 0u;
        MUSB_EP0_CSR = 0x0Au;   /* TxPktRdy | DataEnd */
    } else {
        if (s_c.left == 0u) s_c.zlp = 0u;
        MUSB_EP0_CSR = 0x02u;   /* TxPktRdy */
    }
    __asm__ volatile("csync" ::: "memory");
}

static void ep0_start_in(const uint8_t *data, uint16_t len, uint16_t wlen) {
    if (len > wlen) len = wlen;
    s_c.src = data;
    s_c.left = len;
    s_c.zlp = (len < wlen && (len & 63u) == 0u) ? 1u : 0u;
    s_c.tx = 1u;
    ep0_send_next();
}

static void ep1_configure(void) {
    HUSB_EP1_TADR = (uint32_t)(uintptr_t)s_ep1_tx;
    HUSB_EP1_RADR = (uint32_t)(uintptr_t)s_ep1_rx;
    __asm__ volatile("csync" ::: "memory");
    MUSB_EP1_TXMAXP = 64u;
    MUSB_EP1_TXCSR = 0x0048u;  /* clear data toggle + flush */
    MUSB_EP1_RXMAXP = 64u;
    MUSB_EP1_RXCSR = 0x0090u;
    MUSB_INTRRXE |= 0x0002u;
    MUSB_INTRTXE |= 0x0002u;
    __asm__ volatile("csync" ::: "memory");
}

static void ep1_disable(void) {
    MUSB_EP1_TXCSR = 0x0048u;
    MUSB_EP1_RXCSR = 0x0090u;
    MUSB_INTRTXE &= (uint16_t)~0x0002u;
    MUSB_INTRRXE &= (uint16_t)~0x0002u;
}

static void ep0_service(void) {
    __asm__ volatile("ssync" ::: "memory");
    const uint16_t csr = MUSB_EP0_CSR;
    if (csr & 0x0004u) MUSB_EP0_CSR = 0x0000u;      /* SentStall */
    if (csr & 0x0010u) { MUSB_EP0_CSR = 0x0080u; s_c.tx = 0u; } /* SetupEnd */

    if (s_c.has_addr) { MUSB_FADDR = s_c.pend_addr; s_c.has_addr = 0u; }

    if (s_c.tx && !(csr & 0x0002u)) { ep0_send_next(); return; }
    if (!(csr & 0x0001u)) return;                    /* RxPktRdy */

    const uint32_t cnt = MUSB_EP0_COUNT & 0x7Fu;
    if (cnt < 8u) {
        uint8_t junk[8];
        if (cnt) ep0_fifo_read(junk, cnt);
        MUSB_EP0_CSR = 0x0048u;
        return;
    }
    uint8_t s[8];
    ep0_fifo_read(s, 8u);
    s_setups++;

    const uint8_t type = s[0], req = s[1];
    const uint16_t wval = (uint16_t)(s[2] | (s[3] << 8));
    const uint16_t wlen = (uint16_t)(s[6] | (s[7] << 8));

    if (type == 0x80u && req == 0x06u) {             /* GET_DESCRIPTOR */
        const uint8_t dt = (uint8_t)(wval >> 8), di = (uint8_t)wval;
        MUSB_EP0_CSR = 0x0040u;                      /* ServicedRxPktRdy */
        if (dt == 1u) { ep0_start_in(DESC_DEV, sizeof(DESC_DEV), wlen); return; }
        if (dt == 2u) { ep0_start_in(DESC_CFG, sizeof(DESC_CFG), wlen); return; }
        if (dt == 3u) {
            if (di == 0u) { ep0_start_in(STR0, sizeof(STR0), wlen); return; }
            if (di == 1u) { ep0_start_in(STR1, sizeof(STR1), wlen); return; }
            if (di == 2u) { ep0_start_in(STR2, sizeof(STR2), wlen); return; }
        }
        MUSB_EP0_CSR = 0x0060u;                      /* stall */
        return;
    }
    if (type == 0x00u && req == 0x05u) {             /* SET_ADDRESS (applied after the status stage) */
        s_c.pend_addr = (uint8_t)(wval & 0x7Fu);
        s_c.has_addr = 1u;
        MUSB_EP0_CSR = 0x0048u;
        return;
    }
    if (type == 0x00u && req == 0x09u) {             /* SET_CONFIGURATION */
        if (wval > 1u) { MUSB_EP0_CSR = 0x0060u; return; }
        if (wval) ep1_configure(); else ep1_disable();
        s_configured = (uint8_t)wval;
        s_rx_head = s_rx_tail = s_tx_head = s_tx_tail = 0u;
        MUSB_EP0_CSR = 0x0048u;
        return;
    }
    if (type == 0x80u && req == 0x00u) {             /* GET_STATUS */
        static const uint8_t z[2] = { 0, 0 };
        MUSB_EP0_CSR = 0x0040u;
        ep0_start_in(z, 2u, wlen);
        return;
    }
    if (type == 0x80u && req == 0x08u) {             /* GET_CONFIGURATION */
        static uint8_t c;
        c = s_configured;
        MUSB_EP0_CSR = 0x0040u;
        ep0_start_in(&c, 1u, wlen);
        return;
    }
    if (type == 0x01u && req == 0x0Bu) {             /* SET_INTERFACE: only alt 0 exists */
        MUSB_EP0_CSR = (wval == 0u) ? 0x0048u : 0x0060u;
        return;
    }
    if (type == 0x81u && req == 0x0Au) {             /* GET_INTERFACE */
        static const uint8_t alt0 = 0;
        MUSB_EP0_CSR = 0x0040u;
        ep0_start_in(&alt0, 1u, wlen);
        return;
    }
    MUSB_EP0_CSR = 0x0060u;                          /* everything else: stall */
}

/* ---- public API ---- */
void otk_usb_midi_init(void) {
    memset(&s_c, 0, sizeof(s_c));
    s_configured = 0u;
    s_rx_head = s_rx_tail = s_tx_head = s_tx_tail = 0u;

    MUSB_POWER = 0x00u;
    HUSB_CON0 = 0u;
    PORTHUSB_CON = 0u;
    __asm__ volatile("csync" ::: "memory");

    /* PHY bring-up (values as used by the stock firmware). */
    HUSB_PHY0 = 0u;
    uint32_t p0 = HUSB_PHY0;
    p0 = (p0 & ~0x00000007u) | 0x00000003u;
    p0 = (p0 & ~0x00000078u) | 0x00000040u;
    p0 |= 0x00004000u;
    p0 = (p0 & ~0x0C000000u) | 0x04000000u;
    p0 = (p0 & ~0xF0000000u) | 0x90000000u;
    HUSB_PHY0 = p0;
    uint32_t p1 = HUSB_PHY1;
    p1 = (p1 & ~0x0000F000u) | 0x0000A000u;
    p1 = (p1 & ~0x000000F0u) | 0x000000A0u;
    p1 = (p1 & ~0x00000F00u) | 0x00000300u;
    p1 = (p1 & ~0x0000000Fu) | 0x00000003u;
    HUSB_PHY1 = p1;
    HUSB_PHY2 |= 0x00000008u;
    HUSB_PHY2 &= ~0x00004000u;
    HUSB_PHY2 |= 0x00000007u;
    HUSB_PHY3 |= 0x00000001u;
    otk_delay_us(10);
    HUSB_PHY3 |= 0x00000002u;

    HUSB_CON0 |= 0x00000003u;
    for (uint32_t t = 0; t < 500000u; t++)
        if (HUSB_CON0 & 0x10u) break;                /* PHY PLL lock */
    HUSB_CON0 &= ~0x000C0000u;
    HUSB_CON0 |= 0x00031800u;
    REG16(0x00FD1342u) = 0xFFFFu;
    REG16(0x00FD1340u) = 0xFFFFu;
    __asm__ volatile("csync" ::: "memory");

    otk_delay_ms(1);                                 /* stay detached briefly so the host sees a fresh attach */
    MUSB_FADDR = 0u;
    MUSB_INTRUSBE = 0x07u;
    MUSB_INTRTXE = 0x0001u;
    MUSB_INTRRXE = 0x0000u;
    MUSB_POWER = 0x40u;                              /* SoftConn: attach as a full-speed device */
    __asm__ volatile("csync" ::: "memory");
    s_inited = 1u;
}

void otk_usb_midi_deinit(void) {
    if (!s_inited) return;
    ep1_disable();
    MUSB_POWER = 0x00u;                              /* detach */
    s_configured = 0u;
    s_inited = 0u;
}

int otk_usb_midi_connected(void) { return s_inited && s_configured; }

/* Remote recovery: the host sends SysEx  F0 22 24 35 7D F7 and
 * the pedal drops into the USB bootloader. Matched on the raw SysEx byte stream, across packets. */
static uint8_t s_boot_cmd_enabled = 1u;
static uint8_t s_sx_buf[8], s_sx_len, s_sx_active;

void otk_usb_midi_enable_bootloader_command(int enable) { s_boot_cmd_enabled = enable ? 1u : 0u; }

static void sysex_feed(uint8_t b) {
    if (b == 0xF0u) { s_sx_active = 1u; s_sx_len = 0u; return; }
    if (!s_sx_active) return;
    if (b == 0xF7u) {
        static const uint8_t cmd[4] = { 0x22u, 0x24u, 0x35u, 0x7Du };
        s_sx_active = 0u;
        if (s_boot_cmd_enabled && s_sx_len == 4u && memcmp(s_sx_buf, cmd, 4) == 0) {
            otk_usb_midi_deinit();      /* detach cleanly so the host sees the re-enumeration as UBOOT */
            otk_delay_ms(20);
            otk_reboot_to_bootloader();
        }
        return;
    }
    if (b & 0x80u) { s_sx_active = 0u; return; }   /* any other status byte aborts the message */
    if (s_sx_len < sizeof(s_sx_buf)) s_sx_buf[s_sx_len++] = b; else s_sx_active = 0u;
}

static void sysex_scan_packet(const uint8_t *p) {
    switch (p[0] & 0x0Fu) {
    case 0x04: case 0x07: sysex_feed(p[1]); sysex_feed(p[2]); sysex_feed(p[3]); break;
    case 0x06: sysex_feed(p[1]); sysex_feed(p[2]); break;
    case 0x05: if (p[1] == 0xF7u || s_sx_active) sysex_feed(p[1]); break;
    default: break;
    }
}

static void rx_push(const uint8_t *p) {
    sysex_scan_packet(p);
    const uint8_t n = (uint8_t)((s_rx_head + 1u) % RX_RING);
    if (n == s_rx_tail) return;                      /* full: drop */
    memcpy(s_rxq[s_rx_head], p, 4);
    s_rx_head = n;
}

void otk_usb_midi_poll(void) {
    if (!s_inited) return;

    /* The interrupt flags are read-to-clear; the wrapper latch must be released around the read. */
    HUSB_CON0 &= ~0x1000u;
    __asm__ volatile("csync" ::: "memory");
    const uint8_t iu = MUSB_INTRUSB;
    const uint16_t it = MUSB_INTRTX;
    (void)MUSB_INTRRX;
    HUSB_CON0 |= 0x1000u;

    if (iu & 0x04u) {                                /* bus reset */
        s_resets++;
        s_configured = 0u;
        memset(&s_c, 0, sizeof(s_c));
        MUSB_FADDR = 0u;
        MUSB_INTRUSBE = 0x07u;
        MUSB_INTRTXE = 0x0001u;
        MUSB_INTRRXE = 0x0000u;
        s_rx_head = s_rx_tail = s_tx_head = s_tx_tail = 0u;
    }
    if (it & 0x0001u) ep0_service();

    if (!s_configured) return;

    /* Receive: one DMA'd packet of up to 16 events. */
    __asm__ volatile("ssync" ::: "memory");
    uint16_t csr = MUSB_EP1_RXCSR;
    while (csr & 0x0001u) {
        uint32_t cnt = MUSB_EP1_RXCOUNT & 0x1FFFu;
        if (cnt > 64u) cnt = 64u;
        s_rx_packets++;
        for (uint32_t i = 0; i + 4u <= cnt; i += 4u) {
            if ((s_ep1_rx[i] & 0x0Fu) >= 0x04u) rx_push(&s_ep1_rx[i]);  /* ignore reserved CIN 0..3 */
        }
        HUSB_EP1_RADR = (uint32_t)(uintptr_t)s_ep1_rx;
        __asm__ volatile("csync" ::: "memory");
        MUSB_EP1_RXCSR = csr & ~0x0001u;             /* release the packet / re-arm */
        csr = MUSB_EP1_RXCSR;
    }

    /* Transmit: one event per EP1 DMA transfer. */
    if (s_tx_tail != s_tx_head && !(MUSB_EP1_TXCSR & 0x0001u)) {
        memcpy(s_ep1_tx, s_txq[s_tx_tail], 4);
        s_tx_tail = (uint8_t)((s_tx_tail + 1u) % TX_RING);
        HUSB_EP1_TADR = (uint32_t)(uintptr_t)s_ep1_tx;
        __asm__ volatile("csync" ::: "memory");
        HUSB_EP1_TXLEN = 4u;
        MUSB_EP1_TXCSR = (uint16_t)(MUSB_EP1_TXCSR | 0x0001u);
        __asm__ volatile("csync" ::: "memory");
        s_tx_packets++;
    }
}

int otk_usb_midi_send_packet(const uint8_t pkt[4]) {
    if (!otk_usb_midi_connected()) return 0;
    const uint8_t n = (uint8_t)((s_tx_head + 1u) % TX_RING);
    if (n == s_tx_tail) return 0;
    memcpy(s_txq[s_tx_head], pkt, 4);
    s_tx_head = n;
    return 1;
}

int otk_usb_midi_send(uint8_t status, uint8_t d1, uint8_t d2) {
    uint8_t p[4];
    if (status >= 0x80u && status < 0xF0u) {
        p[0] = (uint8_t)(status >> 4);               /* cable 0 | CIN = status nibble */
        p[1] = status; p[2] = d1 & 0x7Fu;
        p[3] = (status >= 0xC0u && status < 0xE0u) ? 0u : (d2 & 0x7Fu);
    } else if (status >= 0xF8u) {
        p[0] = 0x0Fu; p[1] = status; p[2] = 0u; p[3] = 0u;
    } else if (status == 0xF1u || status == 0xF3u) {
        p[0] = 0x02u; p[1] = status; p[2] = d1 & 0x7Fu; p[3] = 0u;
    } else if (status == 0xF2u) {
        p[0] = 0x03u; p[1] = status; p[2] = d1 & 0x7Fu; p[3] = d2 & 0x7Fu;
    } else if (status == 0xF6u) {
        p[0] = 0x05u; p[1] = status; p[2] = 0u; p[3] = 0u;
    } else {
        return 0;
    }
    return otk_usb_midi_send_packet(p);
}

int otk_usb_midi_read_packet(uint8_t pkt[4]) {
    if (s_rx_tail == s_rx_head) return 0;
    memcpy(pkt, s_rxq[s_rx_tail], 4);
    s_rx_tail = (uint8_t)((s_rx_tail + 1u) % RX_RING);
    return 1;
}

int otk_usb_midi_read(uint8_t *status, uint8_t *d1, uint8_t *d2) {
    uint8_t p[4];
    while (otk_usb_midi_read_packet(p)) {
        const uint8_t cin = p[0] & 0x0Fu;
        if (cin == 0x04u || cin == 0x06u || cin == 0x07u || (cin == 0x05u && p[1] == 0xF7u)) continue; /* SysEx data */
        *status = p[1]; *d1 = p[2]; *d2 = p[3];
        return 1;
    }
    return 0;
}

uint32_t otk_usb_midi_send_sysex(const uint8_t *msg, uint32_t len) {
    uint32_t i = 0;
    while (i < len) {
        const uint32_t rem = len - i;
        uint8_t p[4] = { 0, 0, 0, 0 };
        uint32_t used;
        if (rem > 3u) { p[0] = (msg[i + 2u] == 0xF7u) ? 0x07u : 0x04u; used = 3u; }
        else          { p[0] = (uint8_t)(0x04u + rem); used = rem; }
        for (uint32_t k = 0; k < used; k++) p[1 + k] = msg[i + k];
        /* Wait (bounded, ~50 ms) for room while the poll drains the queue. */
        const uint32_t t0 = otk_ticks();
        while (!otk_usb_midi_send_packet(p)) {
            otk_usb_midi_poll();
            if ((uint32_t)(otk_ticks() - t0) > 18000000u || !otk_usb_midi_connected()) return i;
        }
        i += used;
    }
    return i;
}

uint32_t otk_usb_midi_rx_packets(void) { return s_rx_packets; }
uint32_t otk_usb_midi_tx_packets(void) { return s_tx_packets; }
uint32_t otk_usb_midi_resets(void)     { return s_resets; }
uint32_t otk_usb_midi_setups(void)     { return s_setups; }
