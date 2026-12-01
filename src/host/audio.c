/*
 * audio.c - sound for the Traders host: the AdLib (OPL2) behind its ports,
 * rendered in step with guest time and sent to SDL and/or a WAV file.
 *
 * The guest writes registers whenever its code runs; audio_pump() renders the
 * chip up to "now" before the next batch of writes lands, so a write takes
 * effect at the right point in the sample stream to within one pump.
 *
 *   TRAD_WAV=path   also record everything to a 16-bit mono WAV at 49716 Hz
 *   TRAD_MUTE=1     no audio device (WAV recording still works)
 */
#include "host.h"
#include "opl2.h"

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>

static SDL_AudioDeviceID g_dev;
static FILE *g_wav;
static uint32_t g_wav_samples;
static uint64_t g_rendered;            /* samples rendered since audio_init */
static uint64_t g_t0_us;
static uint64_t g_port_us;             /* guest time spent on AdLib port cycles */
static int g_ready;

/* PC speaker: PIT channel 2 square wave, gated by port 61h bits 0 (timer gate)
 * and 1 (speaker data). Traders plays its BEEPER-mode music and effects here. */
static uint8_t  g_p61;
static unsigned g_spk_div = 0x10000;
static int      g_spk_phase_byte;     /* 0: next 42h write is the low byte */
static uint8_t  g_spk_lo;
static double   g_spk_phase;

static void speaker_mix(int16_t *buf, int n)
{
    if ((g_p61 & 3) != 3) return;
    double f = 1193182.0 / g_spk_div;
    if (f < 20 || f > 20000) return;
    double inc = f / OPL2_RATE;
    for (int i = 0; i < n; i++) {
        g_spk_phase += inc;
        if (g_spk_phase >= 1) g_spk_phase -= 1;
        int v = buf[i] + (g_spk_phase < 0.5 ? 6000 : -6000);
        buf[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
}

static uint64_t now_us(void) { return host_us(); }

static void wav_header(FILE *f, uint32_t samples)
{
    uint32_t data = samples * 2, riff = 36 + data, rate = OPL2_RATE, brate = OPL2_RATE * 2;
    uint16_t fmt = 1, chans = 1, align = 2, bits = 16;
    uint32_t sz16 = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&sz16, 4, 1, f); fwrite(&fmt, 2, 1, f); fwrite(&chans, 2, 1, f);
    fwrite(&rate, 4, 1, f); fwrite(&brate, 4, 1, f); fwrite(&align, 2, 1, f);
    fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    fseek(f, 0, SEEK_END);
}

static unsigned long g_writes, g_status_reads;

void audio_close(void)
{
    if (getenv("TRAD_VERBOSE"))
        fprintf(stderr, "[audio] %llu samples (%.1f s) for %.1f s of host time; %lu OPL writes, %lu status reads\n",
                (unsigned long long)g_rendered, g_rendered / (double)OPL2_RATE,
                (now_us() - g_t0_us) / 1e6, g_writes, g_status_reads);
    if (g_wav) { wav_header(g_wav, g_wav_samples); fclose(g_wav); g_wav = NULL; }
    if (g_dev) { SDL_CloseAudioDevice(g_dev); g_dev = 0; }
}

void audio_init(int want_device)
{
    opl2_reset();
    g_t0_us = now_us();
    g_ready = 1;
    const char *wav = getenv("TRAD_WAV");
    if (wav && (g_wav = fopen(wav, "wb")) != NULL) wav_header(g_wav, 0);
    if (!want_device || getenv("TRAD_MUTE")) return;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "[audio] %s\n", SDL_GetError());
        return;
    }
    SDL_AudioSpec want = {0}, have;
    want.freq = OPL2_RATE; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 1024;
    g_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);   /* SDL resamples for us */
    if (!g_dev) { fprintf(stderr, "[audio] %s\n", SDL_GetError()); return; }
    SDL_PauseAudioDevice(g_dev, 0);
}

/* Render up to the present. Called from the host's pump and before each
 * register write, so writes land at the right sample. */
/* the output silenced (the chips still run, so the music carries on in
 * time underneath); the WAV recording is left as the game sounds */
static int g_mute;
void audio_set_mute(int on) { g_mute = on; }

void audio_pump(void)
{
    if (!g_ready) return;
    uint64_t t = now_us() - g_t0_us;
    uint64_t target = t * OPL2_RATE / 1000000ull;
    if (target <= g_rendered) return;
    uint64_t n = target - g_rendered;
    if (n > OPL2_RATE / 4) {                    /* stalled (debugger, slow path): skip */
        g_rendered = target - OPL2_RATE / 50;
        n = OPL2_RATE / 50;
    }
    static int16_t buf[OPL2_RATE / 4];
    opl2_render(buf, (int)n);
    speaker_mix(buf, (int)n);
    g_rendered += n;
    if (g_wav) { fwrite(buf, 2, (size_t)n, g_wav); g_wav_samples += (uint32_t)n; }
    if (g_mute) memset(buf, 0, (size_t)n * 2);
    if (g_dev) {
        /* keep latency bounded: drop if more than 150 ms is already queued */
        if (SDL_GetQueuedAudioSize(g_dev) < OPL2_RATE * 2 * 15 / 100)
            SDL_QueueAudio(g_dev, buf, (Uint32)(n * 2));
    }
    /* the chip's timers run on real time too */
    static uint64_t last_t;
    opl2_tick_us((double)(t - last_t));
    last_t = t;
}

/* Ports. 388h/389h is the AdLib; 228h/229h the same chip on a Sound Blaster
 * at 220h. Each access costs about a microsecond on the ISA bus, and the
 * delay loops programs use between writes (and AdLib detection's wait for
 * timer 1) count on that, so every access advances the timers by 1 us. */
int audio_port_out(uint16_t port, uint8_t val)
{
    /* the speaker: render up to now first so the change lands in time */
    if (port == 0x61) { audio_pump(); g_p61 = val; return 0; }      /* others want 61h too */
    if (port == 0x43 && (val & 0xC0) == 0x80) { g_spk_phase_byte = 0; return 0; }
    if (port == 0x42) {
        if (g_spk_phase_byte == 0) { g_spk_lo = val; g_spk_phase_byte = 1; }
        else { audio_pump(); unsigned d = g_spk_lo | (val << 8); g_spk_div = d ? d : 0x10000; g_spk_phase_byte = 0; }
        return 1;
    }
    if (port == 0x388 || port == 0x228) { opl2_tick_us(1); g_port_us++; opl2_write_index(val); return 1; }
    if (port == 0x389 || port == 0x229) { opl2_tick_us(1); g_port_us++; audio_pump(); g_writes++; opl2_write_data(val); return 1; }
    return 0;
}

int audio_port_in(uint16_t port, uint8_t *val)
{
    if (port == 0x61) { *val = g_p61; return 1; }
    if (port == 0x388 || port == 0x228) { opl2_tick_us(1); g_port_us++; *val = opl2_read_status(); g_status_reads++; return 1; }
    if (port == 0x389 || port == 0x229) { opl2_tick_us(1); g_port_us++; *val = 0xFF; return 1; }
    return 0;
}
