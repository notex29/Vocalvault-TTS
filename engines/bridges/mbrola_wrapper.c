/*
 * mbrola_wrapper.c -- Self-contained 64-bit C wrapper for
 * MBROLA (1996, Faculte Polytechnique de Mons, AGPL-3.0) paired with
 * John A. Wasser's 1985 Public Domain NRL Report 7948 English-to-Phoneme
 * frontend (+ BSD-3-Clause exceptions).
 */

#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#ifdef _WIN32
#define MBR_EXPORT __declspec(dllexport)
#else
#define MBR_EXPORT
#endif

#include "common.h"
#include "audio.h"
#include "parser.h"
#include "onechannel.h"

extern int wasser_translate(const char *text, char *out, int out_max);

static int g_mbr_loaded = 0;
static char g_mbr_voice_path[1024] = {0};

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} str_buf_t;

static void sb_append(str_buf_t *sb, const char *s) {
    size_t sl = strlen(s);
    if (sb->len + sl + 1 > sb->cap) {
        size_t ncap = sb->cap ? sb->cap * 2 : 4096;
        while (ncap < sb->len + sl + 1) ncap *= 2;
        char *nd = (char *)realloc(sb->data, ncap);
        if (!nd) return;
        sb->data = nd;
        sb->cap = ncap;
    }
    memcpy(sb->data + sb->len, s, sl);
    sb->len += sl;
    sb->data[sb->len] = '\0';
}

/* Convert Wasser NRL ARPAbet string into an MBROLA .pho script.
 * dialect: 0 = US English (us1/us2 SAMPA), 1 = British English (en1 SAMPA)
 */
static char *wasser_to_mbrola_pho(const char *ph, int dialect, float speed, float base_f0) {
    str_buf_t sb = {NULL, 0, 0};
    float dur_scale = 1.0f / speed;
    if (dur_scale < 0.35f) dur_scale = 0.35f;
    if (dur_scale > 2.5f) dur_scale = 2.5f;

    int f0_start = (int)(base_f0 * 1.10f);
    int f0_mid   = (int)(base_f0 * 1.00f);
    int f0_end   = (int)(base_f0 * 0.86f);

    sb_append(&sb, "_ 80\n");

    const char *p = ph;
    int idx = 0;
    while (*p) {
        char line[96];
        if (*p == ' ' || *p == '-') {
            int d = (int)(35 * dur_scale);
            snprintf(line, sizeof(line), "_ %d\n", d < 15 ? 15 : d);
            sb_append(&sb, line);
            p++;
            continue;
        }
        if (*p == ',') {
            int d = (int)(130 * dur_scale);
            snprintf(line, sizeof(line), "_ %d\n", d < 40 ? 40 : d);
            sb_append(&sb, line);
            p++;
            continue;
        }
        if (*p == '.') {
            int d = (int)(200 * dur_scale);
            snprintf(line, sizeof(line), "_ %d\n", d < 60 ? 60 : d);
            sb_append(&sb, line);
            p++;
            continue;
        }

        const char *sym = NULL;
        int base_ms = 75;
        int is_vowel = 0;

        if (p[0] && p[1] && isupper((unsigned char)p[0]) && isupper((unsigned char)p[1])) {
            char a = p[0], b = p[1];
            p += 2;
            if      (a == 'I' && b == 'Y') { sym = dialect ? "i:" : "i";   base_ms = 105; is_vowel = 1; }
            else if (a == 'I' && b == 'H') { sym = "I";                    base_ms = 75;  is_vowel = 1; }
            else if (a == 'E' && b == 'Y') { sym = dialect ? "eI" : "EI";  base_ms = 115; is_vowel = 1; }
            else if (a == 'E' && b == 'H') { sym = dialect ? "e"  : "E";   base_ms = 85;  is_vowel = 1; }
            else if (a == 'A' && b == 'E') { sym = "{";                    base_ms = 105; is_vowel = 1; }
            else if (a == 'A' && b == 'A') { sym = dialect ? "A:" : "A";   base_ms = 110; is_vowel = 1; }
            else if (a == 'A' && b == 'O') { sym = dialect ? "O:" : "O";   base_ms = 110; is_vowel = 1; }
            else if (a == 'O' && b == 'W') { sym = "@U";                   base_ms = 115; is_vowel = 1; }
            else if (a == 'U' && b == 'H') { sym = "U";                    base_ms = 80;  is_vowel = 1; }
            else if (a == 'U' && b == 'W') { sym = dialect ? "u:" : "u";   base_ms = 105; is_vowel = 1; }
            else if (a == 'E' && b == 'R') { sym = dialect ? "3:" : "r=";  base_ms = 100; is_vowel = 1; }
            else if (a == 'A' && b == 'X') { sym = "@";                    base_ms = 60;  is_vowel = 1; }
            else if (a == 'A' && b == 'H') { sym = "V";                    base_ms = 85;  is_vowel = 1; }
            else if (a == 'A' && b == 'Y') { sym = dialect ? "aI" : "AI";  base_ms = 120; is_vowel = 1; }
            else if (a == 'A' && b == 'W') { sym = "aU";                   base_ms = 120; is_vowel = 1; }
            else if (a == 'O' && b == 'Y') { sym = "OI";                   base_ms = 120; is_vowel = 1; }
            else if (a == 'T' && b == 'H') { sym = "T";                    base_ms = 75; }
            else if (a == 'D' && b == 'H') { sym = "D";                    base_ms = 55; }
            else if (a == 'S' && b == 'H') { sym = "S";                    base_ms = 90; }
            else if (a == 'Z' && b == 'H') { sym = "Z";                    base_ms = 75; }
            else if (a == 'H' && b == 'H') { sym = "h";                    base_ms = 65; }
            else if (a == 'N' && b == 'G') { sym = "N";                    base_ms = 75; }
            else if (a == 'C' && b == 'H') { sym = "tS";                   base_ms = 90; }
            else if (a == 'W' && b == 'H') { sym = "w";                    base_ms = 65; }
        } else {
            char c = *p++;
            switch (c) {
                case 'p': sym = "p";  base_ms = 70; break;
                case 'b': sym = "b";  base_ms = 60; break;
                case 't': sym = "t";  base_ms = 65; break;
                case 'd': sym = "d";  base_ms = 55; break;
                case 'k': sym = "k";  base_ms = 70; break;
                case 'g': sym = "g";  base_ms = 60; break;
                case 'f': sym = "f";  base_ms = 80; break;
                case 'v': sym = "v";  base_ms = 65; break;
                case 's': sym = "s";  base_ms = 90; break;
                case 'z': sym = "z";  base_ms = 75; break;
                case 'm': sym = "m";  base_ms = 65; break;
                case 'n': sym = "n";  base_ms = 60; break;
                case 'l': sym = "l";  base_ms = 65; break;
                case 'w': sym = "w";  base_ms = 60; break;
                case 'y': sym = "j";  base_ms = 60; break;
                case 'r': sym = "r";  base_ms = 60; break;
                case 'j': sym = "dZ"; base_ms = 85; break;
                case 'h': sym = "h";  base_ms = 65; break;
                default: break;
            }
        }

        if (sym) {
            int d = (int)(base_ms * dur_scale);
            if (d < 20) d = 20;
            if (is_vowel) {
                /* Gentle natural declination across utterance */
                int f = (idx < 6) ? f0_start : ((idx < 18) ? f0_mid : f0_end);
                snprintf(line, sizeof(line), "%s %d 20 %d 80 %d\n", sym, d, f, (int)(f * 0.96f));
            } else {
                snprintf(line, sizeof(line), "%s %d\n", sym, d);
            }
            sb_append(&sb, line);
            idx++;
        }
    }

    sb_append(&sb, "_ 60\n#\n");
    return sb.data;
}

MBR_EXPORT int mbrola_museum_init(const char *voice_path) {
    if (!voice_path) return -1;
    if (g_mbr_loaded && strcmp(g_mbr_voice_path, voice_path) == 0) {
        return 0;
    }
    if (g_mbr_loaded) {
        close_MBR();
        g_mbr_loaded = 0;
        g_mbr_voice_path[0] = '\0';
    }
    if (init_MBR((char *)voice_path) != 0) {
        return -2;
    }
    setNoError_MBR(1);
    setVolumeRatio_MBR(1.2f);
    strncpy(g_mbr_voice_path, voice_path, sizeof(g_mbr_voice_path) - 1);
    g_mbr_voice_path[sizeof(g_mbr_voice_path) - 1] = '\0';
    g_mbr_loaded = 1;
    return 0;
}

MBR_EXPORT int mbrola_museum_synth(
    const char *text,
    int dialect,
    float speed,
    float base_f0,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!g_mbr_loaded || !text || !out_pcm || !out_samples || !out_rate) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = getFreq_MBR();
    if (*out_rate <= 0) *out_rate = 16000;

    if (speed < 0.4f) speed = 0.4f;
    if (speed > 2.8f) speed = 2.8f;
    if (base_f0 < 60.0f) base_f0 = 60.0f;
    if (base_f0 > 350.0f) base_f0 = 350.0f;

    size_t tlen = strlen(text);
    int ph_cap = (int)(tlen * 16 + 256);
    if (ph_cap < 1024) ph_cap = 1024;
    if (ph_cap > 262144) ph_cap = 262144;

    char *ph = (char *)malloc((size_t)ph_cap);
    if (!ph) return -2;
    wasser_translate(text, ph, ph_cap);

    char *pho = wasser_to_mbrola_pho(ph, dialect, speed, base_f0);
    free(ph);
    if (!pho) return -3;

    reset_MBR();

    /* Feed pho string in chunks while draining generated PCM */
    size_t pho_len = strlen(pho);
    size_t pho_pos = 0;
    int16_t *pcm = NULL;
    size_t pcm_len = 0, pcm_cap = 0;
    int16_t tmp[4096];

    while (pho_pos < pho_len) {
        size_t chunk = pho_len - pho_pos;
        if (chunk > 2048) chunk = 2048;
        char piece[2049];
        memcpy(piece, pho + pho_pos, chunk);
        piece[chunk] = '\0';
        int written = write_MBR(piece);
        if (written > 0) {
            pho_pos += (size_t)written;
        }
        int got = read_MBR(tmp, 4096);
        while (got > 0) {
            if (pcm_len + (size_t)got > pcm_cap) {
                size_t ncap = pcm_cap ? pcm_cap * 2 : 32768;
                while (ncap < pcm_len + (size_t)got) ncap *= 2;
                int16_t *np = (int16_t *)realloc(pcm, ncap * sizeof(int16_t));
                if (!np) { free(pcm); free(pho); return -4; }
                pcm = np;
                pcm_cap = ncap;
            }
            memcpy(pcm + pcm_len, tmp, (size_t)got * sizeof(int16_t));
            pcm_len += (size_t)got;
            got = read_MBR(tmp, 4096);
        }
        if (written == 0 && got <= 0) break;
    }

    flush_MBR();
    for (int guard = 0; guard < 10000; guard++) {
        int got = read_MBR(tmp, 4096);
        if (got <= 0) break;
        if (pcm_len + (size_t)got > pcm_cap) {
            size_t ncap = pcm_cap ? pcm_cap * 2 : 32768;
            while (ncap < pcm_len + (size_t)got) ncap *= 2;
            int16_t *np = (int16_t *)realloc(pcm, ncap * sizeof(int16_t));
            if (!np) { free(pcm); free(pho); return -4; }
            pcm = np;
            pcm_cap = ncap;
        }
        memcpy(pcm + pcm_len, tmp, (size_t)got * sizeof(int16_t));
        pcm_len += (size_t)got;
    }

    free(pho);
    *out_pcm = pcm;
    *out_samples = (int)pcm_len;
    *out_rate = getFreq_MBR();
    return 0;
}


MBR_EXPORT int mbrola_museum_synth_pho(
    const char *pho,
    float speed,
    float pitch_ratio,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!g_mbr_loaded || !pho || !out_pcm || !out_samples || !out_rate) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = getFreq_MBR();
    if (*out_rate <= 0) *out_rate = 16000;

    if (speed < 0.4f) speed = 0.4f;
    if (speed > 2.8f) speed = 2.8f;
    if (pitch_ratio < 0.5f) pitch_ratio = 0.5f;
    if (pitch_ratio > 2.0f) pitch_ratio = 2.0f;

    reset_MBR();

    /* Scale durations (1/speed) and pitch targets (*pitch_ratio) per .pho line */
    size_t plen = strlen(pho);
    size_t wcap = plen * 2 + 256;
    char *wrapped = (char *)malloc(wcap);
    if (!wrapped) return -2;
    size_t wlen = (size_t)snprintf(wrapped, wcap, "_ 60\n");

    const char *p = pho;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t llen = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        if (llen >= sizeof(line)) llen = sizeof(line) - 1;
        memcpy(line, p, llen);
        line[llen] = '\0';
        p = eol ? (eol + 1) : (p + llen);

        /* Trim leading whitespace */
        char *s = line;
        while (*s == ' ' || *s == '\t' || *s == '\r') s++;
        if (*s == '\0' || *s == ';' || *s == '#') continue;

        /* Tokenize: phoneme dur [pos freq ...] */
        char sym[32];
        int nread = 0;
        if (sscanf(s, "%31s%n", sym, &nread) != 1) continue;
        s += nread;
        double dur = 0.0;
        if (sscanf(s, "%lf%n", &dur, &nread) != 1) continue;
        s += nread;
        int sdur = (int)(dur / (double)speed + 0.5);
        if (sdur < 10) sdur = 10;

        char out_line[512];
        int olen = snprintf(out_line, sizeof(out_line), "%s %d", sym, sdur);
        double pos = 0.0, freq = 0.0;
        while (sscanf(s, "%lf %lf%n", &pos, &freq, &nread) == 2) {
            s += nread;
            int ipos = (int)(pos + 0.5);
            int ifreq = (int)(freq * (double)pitch_ratio + 0.5);
            if (ifreq < 50) ifreq = 50;
            if (ifreq > 450) ifreq = 450;
            olen += snprintf(out_line + olen, sizeof(out_line) - (size_t)olen, " %d %d", ipos, ifreq);
            if (olen >= (int)sizeof(out_line) - 32) break;
        }
        olen += snprintf(out_line + olen, sizeof(out_line) - (size_t)olen, "\n");
        if (wlen + (size_t)olen + 32 > wcap) {
            wcap = (wlen + (size_t)olen + 256) * 2;
            char *nw = (char *)realloc(wrapped, wcap);
            if (!nw) { free(wrapped); return -2; }
            wrapped = nw;
        }
        memcpy(wrapped + wlen, out_line, (size_t)olen);
        wlen += (size_t)olen;
    }
    wlen += (size_t)snprintf(wrapped + wlen, wcap - wlen, "_ 60\n#\n");

    size_t pho_len = strlen(wrapped);
    size_t pho_pos = 0;
    int16_t *pcm = NULL;
    size_t pcm_len = 0, pcm_cap = 0;
    int16_t tmp[4096];

    while (pho_pos < pho_len) {
        size_t chunk = pho_len - pho_pos;
        if (chunk > 2048) chunk = 2048;
        char piece[2049];
        memcpy(piece, wrapped + pho_pos, chunk);
        piece[chunk] = '\0';
        int written = write_MBR(piece);
        if (written > 0) pho_pos += (size_t)written;
        int got = read_MBR(tmp, 4096);
        while (got > 0) {
            if (pcm_len + (size_t)got > pcm_cap) {
                size_t ncap = pcm_cap ? pcm_cap * 2 : 32768;
                while (ncap < pcm_len + (size_t)got) ncap *= 2;
                int16_t *np = (int16_t *)realloc(pcm, ncap * sizeof(int16_t));
                if (!np) { free(pcm); free(wrapped); return -4; }
                pcm = np;
                pcm_cap = ncap;
            }
            memcpy(pcm + pcm_len, tmp, (size_t)got * sizeof(int16_t));
            pcm_len += (size_t)got;
            got = read_MBR(tmp, 4096);
        }
        if (written == 0 && got <= 0) break;
    }

    flush_MBR();
    for (int guard = 0; guard < 10000; guard++) {
        int got = read_MBR(tmp, 4096);
        if (got <= 0) break;
        if (pcm_len + (size_t)got > pcm_cap) {
            size_t ncap = pcm_cap ? pcm_cap * 2 : 32768;
            while (ncap < pcm_len + (size_t)got) ncap *= 2;
            int16_t *np = (int16_t *)realloc(pcm, ncap * sizeof(int16_t));
            if (!np) { free(pcm); free(wrapped); return -4; }
            pcm = np;
            pcm_cap = ncap;
        }
        memcpy(pcm + pcm_len, tmp, (size_t)got * sizeof(int16_t));
        pcm_len += (size_t)got;
    }

    free(wrapped);
    *out_pcm = pcm;
    *out_samples = (int)pcm_len;
    *out_rate = getFreq_MBR();
    return 0;
}

MBR_EXPORT void mbrola_museum_free(int16_t *pcm) {
    free(pcm);
}

MBR_EXPORT void mbrola_museum_close(void) {
    if (g_mbr_loaded) {
        close_MBR();
        g_mbr_loaded = 0;
        g_mbr_voice_path[0] = '\0';
    }
}

int ttv_lexicon(const char *upper, char *out, int out_max) {
    if (!upper || !out || out_max < 32) return 0;
    const char *rep = NULL;
    if      (strcmp(upper, "MBROLA") == 0) rep = "EHmbrOWlAX";
    else if (strcmp(upper, "NVDA")   == 0) rep = "EHn vIY dIY EY";
    else if (strcmp(upper, "TTS")    == 0) rep = "tIY tIY EHs";
    else if (strcmp(upper, "US1")    == 0) rep = "yUW EHs wAHn";
    else if (strcmp(upper, "US2")    == 0) rep = "yUW EHs tUW";
    else if (strcmp(upper, "EN1")    == 0) rep = "IY EHn wAHn";
    if (!rep) return 0;
    strncpy(out, rep, (size_t)(out_max - 1));
    out[out_max - 1] = '\0';
    return 1;
}
