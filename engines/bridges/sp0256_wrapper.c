/*
 * sp0256_wrapper.c -- Self-contained 64-bit C wrapper for the
 * General Instrument SP0256-AL2 (1981) vocal-tract synthesizer
 * (MIT-licensed filter model from Memotech-Bill/pico-speek) paired
 * with John A. Wasser's 1985 Public Domain NRL Report 7948
 * English-to-Phoneme frontend.
 */

#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>

#ifdef _WIN32
#define SP_EXPORT __declspec(dllexport)
#else
#define SP_EXPORT
#endif

#include "sp0256.h"
#include "sp0256_al.c"

extern int wasser_translate(const char *text, char *out, int out_max);

typedef struct {
    int16_t *data;
    size_t len;
    size_t cap;
} sp_pcm_t;

static void sp_push(sp_pcm_t *buf, int16_t s) {
    if (buf->len >= buf->cap) {
        size_t ncap = buf->cap ? buf->cap * 2 : 16384;
        int16_t *nd = (int16_t *)realloc(buf->data, ncap * sizeof(int16_t));
        if (!nd) return;
        buf->data = nd;
        buf->cap = ncap;
    }
    buf->data[buf->len++] = s;
}

static void render_allophone(
    sp_pcm_t *buf,
    uint8_t al,
    float speed,
    float pitch_scale,
    int dly[2][NSPFLT],
    int *idl_ptr,
    uint32_t *rnd_ptr
) {
    size_t n_al = (sizeof(al_ptr) / sizeof(al_ptr[0])) - 1;
    if (al >= n_al) return;

    const voice_t *pv = &voice[al_ptr[al]];
    uint32_t stp = (uint32_t)(al_ptr[al + 1] - al_ptr[al]);
    int idl = *idl_ptr;
    uint32_t rnd = *rnd_ptr;

    /* Reset filter delay state on silence pauses to avoid clicks */
    if (al <= AL_PA5) {
        memset(dly, 0, sizeof(int) * 2 * NSPFLT);
    }

    for (uint32_t s = 0; s < stp; s++, pv++) {
        int cyc = (int)(pv->ncy / speed + 0.5f);
        if (cyc < 1) cyc = 1;

        int tim_eff;
        if (pv->tim == 0) {
            tim_eff = 0;
        } else {
            tim_eff = (int)(pv->tim * pitch_scale + 0.5f);
            if (tim_eff < 16) tim_eff = 16;
            if (tim_eff > 260) tim_eff = 260;
        }

        for (int c = 0; c < cyc; c++) {
            int n_samp = (tim_eff > 0) ? tim_eff : 64;
            for (int cnt = n_samp; cnt > 0; cnt--) {
                int vout;
                if (tim_eff == 0) {
                    vout = pv->vol;
                    uint32_t lsb = rnd & 1u;
                    rnd >>= 1;
                    if (lsb) {
                        rnd ^= 0x4001u;
                        vout = -vout;
                    }
                } else if (cnt == tim_eff) {
                    vout = pv->vol;
                } else {
                    vout = 0;
                }

                for (int i = 0; i < NSPFLT; ++i) {
                    vout += ((pv->fa[i] * dly[idl][i]) >> 8)
                          + ((pv->fb[i] * dly[1 - idl][i]) >> 9);
                    dly[1 - idl][i] = vout;
                }
                idl = 1 - idl;

                if (vout > 2047) vout = 2047;
                else if (vout < -2047) vout = -2047;

                /* Scale 12-bit chip output to comfortable 16-bit PCM */
                int32_t pcm = vout * 10;
                if (pcm > 32767) pcm = 32767;
                if (pcm < -32767) pcm = -32767;
                sp_push(buf, (int16_t)pcm);
            }
        }
    }

    *idl_ptr = idl;
    *rnd_ptr = rnd;
}

static int is_front_vowel_next(const char *p) {
    if (!p || !*p) return 0;
    return (p[0] == 'I' && (p[1] == 'Y' || p[1] == 'H'))
        || (p[0] == 'E' && (p[1] == 'Y' || p[1] == 'H'))
        || (p[0] == 'A' && p[1] == 'E');
}

static int translate_to_allophones(const char *ph, uint8_t *out, int max_out) {
    int n = 0;
    const char *p = ph;
    while (*p && n < max_out - 4) {
        if (*p == ' ' || *p == '-') {
            if (n > 0 && out[n - 1] > AL_PA5) out[n++] = AL_PA2;
            p++;
            continue;
        }
        if (*p == ',') {
            if (n > 0 && out[n - 1] > AL_PA5) out[n++] = AL_PA4;
            p++;
            continue;
        }
        if (*p == '.') {
            if (n > 0 && out[n - 1] > AL_PA5) out[n++] = AL_PA5;
            p++;
            continue;
        }

        /* Two-letter uppercase Wasser phonemes */
        if (p[0] && p[1] && isupper((unsigned char)p[0]) && isupper((unsigned char)p[1])) {
            char a = p[0], b = p[1];
            p += 2;
            if      (a == 'I' && b == 'Y') out[n++] = AL_IY;
            else if (a == 'I' && b == 'H') out[n++] = AL_IH;
            else if (a == 'E' && b == 'Y') out[n++] = AL_EY;
            else if (a == 'E' && b == 'H') out[n++] = AL_EH;
            else if (a == 'A' && b == 'E') out[n++] = AL_AE;
            else if (a == 'A' && b == 'A') out[n++] = AL_AA;
            else if (a == 'A' && b == 'O') out[n++] = AL_AO;
            else if (a == 'O' && b == 'W') out[n++] = AL_OW;
            else if (a == 'U' && b == 'H') out[n++] = AL_UH;
            else if (a == 'U' && b == 'W') out[n++] = AL_UW2;
            else if (a == 'E' && b == 'R') out[n++] = AL_ER1;
            else if (a == 'A' && b == 'X') out[n++] = AL_AX;
            else if (a == 'A' && b == 'H') out[n++] = AL_AX;
            else if (a == 'A' && b == 'Y') out[n++] = AL_AY;
            else if (a == 'A' && b == 'W') out[n++] = AL_AW;
            else if (a == 'O' && b == 'Y') out[n++] = AL_OY;
            else if (a == 'T' && b == 'H') out[n++] = AL_TH;
            else if (a == 'D' && b == 'H') out[n++] = AL_DH1;
            else if (a == 'S' && b == 'H') out[n++] = AL_SH;
            else if (a == 'Z' && b == 'H') out[n++] = AL_ZH;
            else if (a == 'H' && b == 'H') out[n++] = is_front_vowel_next(p) ? AL_HH1 : AL_HH2;
            else if (a == 'N' && b == 'G') out[n++] = AL_NG;
            else if (a == 'C' && b == 'H') { out[n++] = AL_PA1; out[n++] = AL_CH; }
            else if (a == 'W' && b == 'H') out[n++] = AL_WH;
            continue;
        }

        /* Single-letter lowercase Wasser consonants */
        char c = *p++;
        switch (c) {
            case 'p': out[n++] = AL_PA2; out[n++] = AL_PP; break;
            case 'b': out[n++] = AL_PA1; out[n++] = AL_BB2; break;
            case 't': out[n++] = AL_PA2; out[n++] = AL_TT2; break;
            case 'd': out[n++] = AL_PA1; out[n++] = AL_DD2; break;
            case 'k':
                out[n++] = AL_PA2;
                out[n++] = is_front_vowel_next(p) ? AL_KK1 : AL_KK3;
                break;
            case 'g':
                out[n++] = AL_PA1;
                out[n++] = is_front_vowel_next(p) ? AL_GG1 : AL_GG2;
                break;
            case 'f': out[n++] = AL_FF; break;
            case 'v': out[n++] = AL_VV; break;
            case 's': out[n++] = AL_SS; break;
            case 'z': out[n++] = AL_ZZ; break;
            case 'm': out[n++] = AL_MM; break;
            case 'n': out[n++] = is_front_vowel_next(p) ? AL_NN2 : AL_NN1; break;
            case 'l': out[n++] = (*p == ' ' || *p == '\0') ? AL_EL : AL_LL; break;
            case 'w': out[n++] = AL_WW; break;
            case 'y': out[n++] = AL_YY2; break;
            case 'r': out[n++] = AL_RR1; break;
            case 'j': out[n++] = AL_PA1; out[n++] = AL_JH; break;
            case 'h': out[n++] = is_front_vowel_next(p) ? AL_HH1 : AL_HH2; break;
            default: break;
        }
    }
    return n;
}

SP_EXPORT int sp0256_museum_synth(
    const char *text,
    float speed,
    float pitch_scale,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!text || !out_pcm || !out_samples || !out_rate) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = 10000;

    if (speed < 0.4f) speed = 0.4f;
    if (speed > 2.5f) speed = 2.5f;
    if (pitch_scale < 0.5f) pitch_scale = 0.5f;
    if (pitch_scale > 2.0f) pitch_scale = 2.0f;

    size_t tlen = strlen(text);
    int ph_cap = (int)(tlen * 16 + 256);
    if (ph_cap < 1024) ph_cap = 1024;
    if (ph_cap > 262144) ph_cap = 262144;

    char *ph = (char *)malloc((size_t)ph_cap);
    uint8_t *als = (uint8_t *)malloc((size_t)ph_cap);
    if (!ph || !als) {
        free(ph);
        free(als);
        return -2;
    }

    wasser_translate(text, ph, ph_cap);
    int n_al = translate_to_allophones(ph, als, ph_cap);
    free(ph);

    sp_pcm_t buf = {NULL, 0, 0};
    int dly[2][NSPFLT];
    memset(dly, 0, sizeof(dly));
    int idl = 0;
    uint32_t rnd = 1;

    for (int i = 0; i < n_al; i++) {
        render_allophone(&buf, als[i], speed, pitch_scale, dly, &idl, &rnd);
    }
    free(als);

    *out_pcm = buf.data;
    *out_samples = (int)buf.len;
    *out_rate = 10000;
    return 0;
}

SP_EXPORT void sp0256_museum_free(int16_t *pcm) {
    free(pcm);
}

int ttv_lexicon(const char *upper, char *out, int out_max) {
    (void)upper; (void)out; (void)out_max;
    return 0;
}
