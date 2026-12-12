#include <setjmp.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <english.h>
#include <phonemes.h>
#include <klatt.h>
#include <mem.h>

#ifdef _WIN32
#define REC_EXPORT __declspec(dllexport)
#else
#define REC_EXPORT __attribute__((visibility("default")))
#endif

static jmp_buf g_recite_jmp;
static volatile int g_recite_jmp_active = 0;

/* Safe non-exiting error/fatal stubs replacing common/error.c */
void error(char *s, ...) { (void)s; }
void nerror(char *s, ...) { (void)s; }
void fatal(char *s, ...) {
    (void)s;
    if (g_recite_jmp_active) longjmp(g_recite_jmp, 1);
}
void nfatal(char *s, ...) {
    (void)s;
    if (g_recite_jmp_active) longjmp(g_recite_jmp, 1);
}

/* Stubs for audio.c / arglex.c / trace.c symbols */
char *progname = "recite";
void audio_play(char *buf, long len, int vol) { (void)buf; (void)len; (void)vol; }

int trace_pretest(char *file, int *result) { (void)file; if (result) *result = 2; return 0; }
void trace_where(char *file, int line) { (void)file; (void)line; }
void trace_printf(char *s, ...) { (void)s; }
void trace_enable(char *s) { (void)s; }

/* Minimal G.711 u-law <-> linear 16-bit PCM */
static int16_t ulaw_to_s16(uint8_t uval) {
    uval = ~uval;
    int t = ((uval & 0x0F) << 3) + 0x84;
    t <<= ((unsigned)uval & 0x70) >> 4;
    return (uval & 0x80) ? (int16_t)(0x84 - t) : (int16_t)(t - 0x84);
}

unsigned char audio_s2u(int sample) {
    int sign = (sample >> 8) & 0x80;
    if (sign != 0) sample = -sample;
    if (sample > 32635) sample = 32635;
    sample += 0x84;
    int exponent = 7;
    for (int expMask = 0x4000; (sample & expMask) == 0 && exponent > 0; exponent--, expMask >>= 1) {}
    int mantissa = (sample >> (exponent + 3)) & 0x0F;
    return (unsigned char)(~(sign | (exponent << 4) | mantissa));
}

REC_EXPORT int recite_museum_synth(
    const char *text,
    int pitch_shift_hz,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!text || !out_pcm || !out_samples || !out_rate) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = 8000;
    if (!*text) return 0;

    char *pho = NULL;
    long pholen = 0;
    char *klatt = NULL;
    long klattlen = 0;
    char *ulaw = NULL;
    long ulawlen = 0;

    g_recite_jmp_active = 1;
    if (setjmp(g_recite_jmp) != 0) {
        g_recite_jmp_active = 0;
        if (pho) mem_free(pho);
        if (klatt) mem_free(klatt);
        if (ulaw) mem_free(ulaw);
        return -3;
    }

    english_to_phonemes((char *)text, (long)strlen(text), &pho, &pholen);
    if (!pho || pholen <= 0) {
        g_recite_jmp_active = 0;
        if (pho) mem_free(pho);
        return 0;
    }

    phonemes_to_klatt(pho, pholen, &klatt, &klattlen);
    mem_free(pho);
    pho = NULL;
    if (!klatt || klattlen <= 0) {
        g_recite_jmp_active = 0;
        if (klatt) mem_free(klatt);
        return 0;
    }

    klatt_to_ulaw(klatt, klattlen, &ulaw, &ulawlen);
    mem_free(klatt);
    klatt = NULL;
    g_recite_jmp_active = 0;

    if (!ulaw || ulawlen <= 0) {
        if (ulaw) mem_free(ulaw);
        return 0;
    }

    int16_t *pcm = (int16_t *)malloc((size_t)ulawlen * sizeof(int16_t));
    if (!pcm) {
        mem_free(ulaw);
        return -2;
    }
    for (long i = 0; i < ulawlen; i++) {
        pcm[i] = ulaw_to_s16((uint8_t)ulaw[i]);
    }
    mem_free(ulaw);

    *out_pcm = pcm;
    *out_samples = (int)ulawlen;
    *out_rate = 8000;
    (void)pitch_shift_hz;
    return 0;
}

REC_EXPORT void recite_museum_free(int16_t *pcm) {
    free(pcm);
}
