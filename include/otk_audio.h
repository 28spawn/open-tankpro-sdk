/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/*
 * Open TankPro SDK - audio I/O.
 *
 * The Tank Pro has an external stereo codec on I2S; the SoC is the I2S master. Guitar INPUT enters the codec
 * ADC, the XLR/headphone OUTPUT leaves the codec DAC. This module streams 64-frame stereo blocks at 44.1 kHz
 * (block rate ~689 Hz) through your callback, from the audio interrupt.
 *
 *     void otk_audio_process(const int32_t *in, int32_t *out, int frames) {
 *         for (int i = 0; i < frames; i++) { out[2*i] = in[2*i]; out[2*i+1] = in[2*i]; } // mono in -> both outs
 *     }
 *     int main(void) { otk_audio_start(); for (;;) otk_update(); }
 *
 * Sample format: interleaved L,R, signed 24-bit values sign-extended into int32_t (range -8388608..8388607).
 * Output values outside that range are clamped. Round-trip latency is 3 blocks (about 4.4 ms) plus converter delay.
 *
 * Rules for the callback (it runs in interrupt context on the 8 KiB supervisor stack):
 *   - finish within ~1.3 ms (see otk_audio_load()); no LCD drawing, no blocking waits, little stack;
 *   - prefer fixed-point maths; check otk_audio_load_percent() if you use floats.
 */
#ifndef OTK_AUDIO_H
#define OTK_AUDIO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTK_AUDIO_FRAMES      64u      /* frames per callback */
#define OTK_AUDIO_RATE_HZ     44100u   /* fixed: the SDK always runs the audio stream at 44.1 kHz */
#define OTK_AUDIO_FULL_SCALE  8388607  /* 24-bit */

/* Override this (strong definition) to process audio. Default: stereo passthrough. */
void otk_audio_process(const int32_t *in, int32_t *out, int frames);

/* Bring up the codec clocks, I2S and the audio interrupt, and start streaming. Call once from main().
 * Interrupts stay enabled afterwards. */
int  otk_audio_start(void);              /* returns 1 if the audio interrupt is running (0 = no blocks arrived in 60 ms) */
void otk_audio_stop(void);               /* silences and stops the stream and disables the interrupt */
void otk_audio_mute(int mute);           /* output zeros while muted (the callback keeps running) */

/* Statistics (read from your main loop). */
uint32_t otk_audio_rate_hz(void);        /* running sample rate (always 44100); 0 = no interrupts yet */
uint32_t otk_audio_blocks(void);         /* blocks processed since start */
uint32_t otk_audio_load_percent(void);   /* peak callback time since the last call, 0..100+ (100 = block deadline) */
uint32_t otk_audio_overruns(void);       /* blocks where the callback took longer than the block period */
int32_t  otk_audio_peak_in(void);        /* peak |input| since the last call (either channel), 24-bit scale */
int32_t  otk_audio_peak_out(void);       /* peak |output| since the last call */

#ifdef __cplusplus
}
#endif
#endif /* OTK_AUDIO_H */
