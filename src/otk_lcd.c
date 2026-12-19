/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: ST7789V 320x240 RGB565 panel on the JL_PAP 8-bit 8080 bus.
 * Register addresses and the init sequence come from Tank Pro v40 hardware research. */
#include "otk_priv.h"

#define PORTA_OUT_BSR PORTA_BSR
#define IOMC_PAP_CON  REG32(0x00FC701Cu)
#define PAP_CON       REG32(0x00FC3A00u)
#define PAP_BUF       REG32(0x00FC3A0Cu)
#define PAP_ADR       REG32(0x00FC3A10u)
#define PAP_CNT       REG32(0x00FC3A14u)

#define PAP_POLL_LIMIT 2000000u
#define STRIP_ROWS     8u

/* Framebuffer in cached SDRAM (natural RGB565), and a small SRAM strip the DMA reads from. */
static otk_color_t s_fb[OTK_LCD_W * OTK_LCD_H] __attribute__((section(".sdram_bss"), aligned(32)));
static uint16_t s_strip[OTK_LCD_W * STRIP_ROWS] __attribute__((aligned(32)));
static volatile uint8_t s_pap_failed;

otk_color_t *otk_fb(void) { return s_fb; }

/* ------------------------------------------------------------------ */
/* Panel bus                                                           */
/* ------------------------------------------------------------------ */
static inline void pap_send_byte(uint8_t b) {
    if (s_pap_failed) return;
    PAP_BUF = b;
    uint32_t guard = PAP_POLL_LIMIT;
    while ((PAP_CON & 0x80u) == 0u && --guard != 0u) {}
    if (guard == 0u) { s_pap_failed = 1u; return; }
    PAP_CON |= 0x40u;
}

static inline void lcd_cmd(uint8_t c) {
    PORTA_OUT_BSR = 0x20000000u; /* PA13 low = command */
    pap_send_byte(c);
}

static void lcd_cmd_seq(uint8_t cmd, const uint8_t *params, uint8_t len) {
    lcd_cmd(cmd);
    if (len > 0u) {
        PORTA_OUT_BSR = 0x00002000u; /* PA13 high = data */
        for (uint8_t i = 0; i < len; i++) pap_send_byte(params[i]);
    }
}

/* The two 74HC595s behind PE0..PE2 drive the LEDs and the panel reset/enable lines. */
void otk_hc595_write(uint16_t val) {
    PORTE_DIE |= 0x07u;
    PORTE_OUT |= 0x01u;
    PORTE_OUT &= ~0x06u;
    PORTE_DIR &= ~0x07u;
    PORTE_BSR = 0x00010000u; /* RCLK low */
    for (int i = 15; i >= 0; i--) {
        PORTE_BSR = 0x00020000u; /* CLK low */
        PORTE_BSR = ((val >> i) & 1u) ? 0x00000004u : 0x00040000u;
        for (volatile int d = 0; d < 64; d++) __asm__ volatile("nop");
        PORTE_BSR = 0x00000002u; /* CLK high */
        for (volatile int d = 0; d < 64; d++) __asm__ volatile("nop");
    }
    PORTE_BSR = 0x00000001u; /* RCLK high: latch */
}

void otk_backlight(int on) {
    PORTC_DIE |= 0x10u;
    if (on) PORTC_OUT &= ~0x10u; /* PC4 low = backlight on */
    else    PORTC_OUT |= 0x10u;
    PORTC_DIR &= ~0x10u;
}

static void set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    const uint8_t ca[4] = { (uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
    const uint8_t ra[4] = { (uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1 };
    lcd_cmd_seq(0x2Au, ca, 4u);
    lcd_cmd_seq(0x2Bu, ra, 4u);
    lcd_cmd(0x2Cu); /* RAMWR */
    PORTA_OUT_BSR = 0x00002000u; /* data mode for the pixel stream */
}

void otk_lcd_init(void) {
    s_pap_failed = 0u;

    PORTD_DIE |= 0x8000u;           /* PD15 = 595 output-enable#, high while shifting */
    PORTD_OUT |= 0x8000u;
    PORTD_DIR &= ~0x8000u;
    otk_hc595_write(0xFFFFu);
    PORTD_OUT_BSR = 0x80000000u;    /* enable 595 outputs */
    otk_delay_ms(30u);

    PORTB_DIE |= 0xFFu;             /* PB0..PB7 = 8-bit data bus */
    PORTB_OUT |= 0xFFu;
    PORTB_DIR &= ~0xFFu;

    PORTA_DIE |= 0x7000u;           /* PA12 WR#, PA13 D/C, PA14 CS# */
    PORTA_OUT |= 0x3000u;
    PORTA_OUT &= ~0x4000u;          /* CS# low */
    PORTA_DIR &= ~0x7000u;

    IOMC_PAP_CON |= 0x28u;          /* route the PAP bus and enable it */
    PAP_CON = 0xA32Du;
    __asm__ volatile("csync");

    lcd_cmd(0x11u);                 /* SLPOUT */
    otk_delay_ms(120u);

    static const uint8_t p_caset[] = { 0x00, 0x00, 0x00, 0xEF };
    static const uint8_t p_raset[] = { 0x00, 0x28, 0x01, 0x17 };
    static const uint8_t p_porch[] = { 0x0C, 0x0C, 0x0C, 0x00, 0x33 };
    static const uint8_t p_gctrl[] = { 0x56 };
    static const uint8_t p_vcoms[] = { 0x18 };
    static const uint8_t p_lcm[]   = { 0x2C };
    static const uint8_t p_vdv1[]  = { 0x01 };
    static const uint8_t p_vrhs[]  = { 0x1F };
    static const uint8_t p_vdvs[]  = { 0x20 };
    static const uint8_t p_fr[]    = { 0x0F };
    static const uint8_t p_pw1[]   = { 0xA6, 0xA1 };
    static const uint8_t p_gam[]   = { 0xD0,0x0D,0x14,0x0B,0x0B,0x07,0x3A,0x44,0x50,0x08,0x13,0x13,0x2D,0x32 };
    static const uint8_t p_mad[]   = { 0xB0 }; /* 320x240 landscape */
    static const uint8_t p_col[]   = { 0x55 }; /* RGB565 */
    static const uint8_t p_e7[]    = { 0x00 };
    static const uint8_t p_bri[]   = { 0xFF };

    lcd_cmd_seq(0x2Au, p_caset, sizeof(p_caset));
    lcd_cmd_seq(0x2Bu, p_raset, sizeof(p_raset));
    lcd_cmd_seq(0xB2u, p_porch, sizeof(p_porch));
    lcd_cmd(0x20u);
    lcd_cmd_seq(0xB7u, p_gctrl, sizeof(p_gctrl));
    lcd_cmd_seq(0xBBu, p_vcoms, sizeof(p_vcoms));
    lcd_cmd_seq(0xC0u, p_lcm,   sizeof(p_lcm));
    lcd_cmd_seq(0xC2u, p_vdv1,  sizeof(p_vdv1));
    lcd_cmd_seq(0xC3u, p_vrhs,  sizeof(p_vrhs));
    lcd_cmd_seq(0xC4u, p_vdvs,  sizeof(p_vdvs));
    lcd_cmd_seq(0xC6u, p_fr,    sizeof(p_fr));
    lcd_cmd_seq(0xD0u, p_pw1,   sizeof(p_pw1));
    lcd_cmd_seq(0xE0u, p_gam,   sizeof(p_gam));
    lcd_cmd_seq(0xE1u, p_gam,   sizeof(p_gam));
    lcd_cmd_seq(0x36u, p_mad,   sizeof(p_mad));
    lcd_cmd_seq(0x3Au, p_col,   sizeof(p_col));
    lcd_cmd_seq(0xE7u, p_e7,    sizeof(p_e7));
    lcd_cmd_seq(0x51u, p_bri,   sizeof(p_bri));
    lcd_cmd(0x20u);

    otk_clear(OTK_BLACK);
    otk_present();
    lcd_cmd(0x29u);                 /* DISPON */
    otk_backlight(1);
}

/* Push the whole framebuffer: copy 8 rows at a time into SRAM (byte-swapping to the panel's order), DMA out. */
void otk_present(void) {
    if (s_pap_failed) return;
    set_window(0u, 0u, OTK_LCD_W - 1u, OTK_LCD_H - 1u);
    for (uint32_t y = 0u; y < OTK_LCD_H; y += STRIP_ROWS) {
        const uint32_t *src = (const uint32_t *)(const void *)&s_fb[y * OTK_LCD_W];
        uint32_t *dst = (uint32_t *)(void *)s_strip;
        for (uint32_t i = 0u; i < (OTK_LCD_W * STRIP_ROWS) / 2u; i++) {
            const uint32_t w = src[i];
            dst[i] = ((w & 0x00FF00FFu) << 8) | ((w >> 8) & 0x00FF00FFu);
        }
        __asm__ volatile("csync" ::: "memory");
        PAP_CON |= 0x40u;
        PAP_ADR = (uint32_t)(uintptr_t)s_strip;
        PAP_CNT = STRIP_ROWS * OTK_LCD_W * 2u;
        uint32_t guard = PAP_POLL_LIMIT;
        while ((PAP_CON & 0x80u) == 0u && --guard > 0u) {}
        if (guard == 0u) { s_pap_failed = 1u; return; }
        PAP_CON |= 0x40u;
    }
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */
/* ------------------------------------------------------------------ */
void otk_pixel(int x, int y, otk_color_t c) {
    if ((unsigned)x < OTK_LCD_W && (unsigned)y < OTK_LCD_H) s_fb[y * OTK_LCD_W + x] = c;
}

void otk_fill_rect(int x, int y, int w, int h, otk_color_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)OTK_LCD_W) w = (int)OTK_LCD_W - x;
    if (y + h > (int)OTK_LCD_H) h = (int)OTK_LCD_H - y;
    if (w <= 0 || h <= 0) return;
    for (int r = 0; r < h; r++) {
        otk_color_t *row = &s_fb[(y + r) * OTK_LCD_W + x];
        for (int i = 0; i < w; i++) row[i] = c;
    }
}

void otk_clear(otk_color_t c) { otk_fill_rect(0, 0, (int)OTK_LCD_W, (int)OTK_LCD_H, c); }

void otk_rect(int x, int y, int w, int h, otk_color_t c) {
    if (w <= 0 || h <= 0) return;
    otk_fill_rect(x, y, w, 1, c);
    otk_fill_rect(x, y + h - 1, w, 1, c);
    otk_fill_rect(x, y, 1, h, c);
    otk_fill_rect(x + w - 1, y, 1, h, c);
}

/* 5x7 font: 5 column bytes per glyph, LSB = top row. */
static const uint8_t *glyph5x7(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    static const uint8_t g_space[5] = {0x00,0x00,0x00,0x00,0x00};
    static const uint8_t g_colon[5] = {0x00,0x36,0x36,0x00,0x00};
    static const uint8_t g_dot[5]   = {0x00,0x60,0x60,0x00,0x00};
    static const uint8_t g_comma[5] = {0x00,0x80,0x60,0x00,0x00};
    static const uint8_t g_slash[5] = {0x20,0x10,0x08,0x04,0x02};
    static const uint8_t g_dash[5]  = {0x08,0x08,0x08,0x08,0x08};
    static const uint8_t g_plus[5]  = {0x08,0x08,0x3E,0x08,0x08};
    static const uint8_t g_pct[5]   = {0x23,0x13,0x08,0x64,0x62};
    static const uint8_t g_lbr[5]   = {0x00,0x7F,0x41,0x41,0x00};
    static const uint8_t g_rbr[5]   = {0x00,0x41,0x41,0x7F,0x00};
    static const uint8_t g_ast[5]   = {0x14,0x08,0x3E,0x08,0x14};
    static const uint8_t g_q[5]     = {0x02,0x01,0x51,0x09,0x06};
    static const uint8_t g_pipe[5]  = {0x00,0x00,0x7F,0x00,0x00};
    static const uint8_t g_gt[5]    = {0x41,0x22,0x14,0x08,0x00};
    static const uint8_t g_eq[5]    = {0x14,0x14,0x14,0x14,0x14};
    static const uint8_t g_excl[5]  = {0x00,0x00,0x5F,0x00,0x00};
    static const uint8_t g_lt[5]    = {0x00,0x08,0x14,0x22,0x41};
    static const uint8_t g_us[5]    = {0x40,0x40,0x40,0x40,0x40};
    static const uint8_t g_digits[10][5] = {
        {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
        {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31},
        {0x18,0x14,0x12,0x7F,0x10}, {0x27,0x45,0x45,0x45,0x39},
        {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
        {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E},
    };
    static const uint8_t g_alpha[26][5] = {
        {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
        {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01},
        {0x3E,0x41,0x49,0x49,0x7A}, {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00},
        {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
        {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
        {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46},
        {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F},
        {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F}, {0x63,0x14,0x08,0x14,0x63},
        {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43},
    };
    if (c >= '0' && c <= '9') return g_digits[c - '0'];
    if (c >= 'A' && c <= 'Z') return g_alpha[c - 'A'];
    switch (c) {
    case ':': return g_colon;  case '.': return g_dot;   case ',': return g_comma;
    case '/': return g_slash;  case '-': return g_dash;  case '+': return g_plus;
    case '%': return g_pct;    case '[': return g_lbr;   case ']': return g_rbr;
    case '*': return g_ast;    case '?': return g_q;     case '|': return g_pipe;
    case '>': return g_gt;     case '=': return g_eq;    case '!': return g_excl;
    case '<': return g_lt;     case '_': return g_us;
    default:  return g_space;
    }
}

static void draw_char(int x, int y, char ch, otk_color_t fg, otk_color_t bg, int scale) {
    const uint8_t *g = glyph5x7(ch);
    for (int row = 0; row < 7; row++)
        for (int col = 0; col < 6; col++) {
            const otk_color_t px = (col < 5 && ((g[col] >> row) & 1u)) ? fg : bg;
            otk_fill_rect(x + col * scale, y + row * scale, scale, scale, px);
        }
}

void otk_text(int x, int y, const char *s, otk_color_t fg, otk_color_t bg, int scale) {
    if (scale < 1) scale = 1;
    for (; *s; s++) {
        if (*s == '\n') { y += 8 * scale; x = 0; continue; }
        draw_char(x, y, *s, fg, bg, scale);
        x += 6 * scale;
    }
}

int otk_text_width(const char *s, int scale) {
    int n = 0;
    while (*s++) n++;
    return n * 6 * (scale < 1 ? 1 : scale);
}

void otk_u32(int x, int y, uint32_t v, otk_color_t fg, otk_color_t bg, int scale) {
    char buf[11];
    int n = 0;
    do { buf[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    char out[11];
    for (int i = 0; i < n; i++) out[i] = buf[n - 1 - i];
    out[n] = '\0';
    otk_text(x, y, out, fg, bg, scale);
}

void otk_hex32(int x, int y, uint32_t v, otk_color_t fg, otk_color_t bg, int scale) {
    static const char hx[] = "0123456789ABCDEF";
    char out[9];
    for (int i = 0; i < 8; i++) out[i] = hx[(v >> (28 - 4 * i)) & 0xFu];
    out[8] = '\0';
    otk_text(x, y, out, fg, bg, scale);
}
