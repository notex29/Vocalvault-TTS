/*
 * tms5220_museum.c - Open-Source TI TMS5220 (1978 Speak & Spell / TI-99/4A) LPC-10 Speech Chip
 *
 * Implements a real 10-pole LPC-10 lattice filter at 8000 Hz using the iconic Texas Instruments
 * TMS5220 chirp excitation waveform, LFSR unvoiced noise generator, and formant-derived
 * 10th-order reflection coefficients (Levinson-Durbin) for authentic 1978 Speak & Spell audio.
 *
 * Build (Windows x64):
 *   x86_64-w64-mingw32-gcc -O2 -shared -Wall -Wextra -o tms5220-x64.dll tms5220_museum.c -lm -static-libgcc
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#ifdef _WIN32
#define API __declspec(dllexport)
#else
#define API
#endif

#define TMS_SR 8000

/* Classic TI TMS5220 41-sample chirp excitation table (normalized to [-1, 1]) */
static const int8_t TMS_CHIRP[41] = {
     0,  42,  68,  80,  64,  28, -22, -62, -74, -50,
    -6,  42,  68,  60,  22, -30, -64, -62, -26,  24,
    58,  58,  24, -22, -52, -48, -16,  22,  46,  40,
    12, -20, -36, -28,  -6,  18,  28,  20,   4, -10, -12
};

typedef struct {
    const char *sym;
    float f1, f2, f3;
    float b1, b2, b3;
    float energy;   /* 0..1 */
    int   voiced;
    float dur_ms;
    int   is_stop;
} TmsPhoneme;

static const TmsPhoneme TMS_TABLE[] = {
    {"PA",   500, 1500, 2500, 120, 150, 200, 0.00f, 0,  65.0f, 0},
    {"IY",   280, 2250, 2950,  70, 100, 150, 0.90f, 1, 100.0f, 0},
    {"IH",   400, 1950, 2550,  75, 110, 160, 0.85f, 1,  80.0f, 0},
    {"EH",   540, 1800, 2480,  80, 110, 160, 0.90f, 1,  90.0f, 0},
    {"AE",   670, 1700, 2400,  85, 115, 160, 0.95f, 1, 100.0f, 0},
    {"AA",   740, 1100, 2440,  90, 105, 160, 0.95f, 1, 105.0f, 0},
    {"AO",   560,  860, 2400,  80, 100, 160, 0.92f, 1, 100.0f, 0},
    {"UH",   450, 1040, 2250,  80, 105, 160, 0.85f, 1,  85.0f, 0},
    {"UW",   310,  880, 2240,  75,  95, 160, 0.88f, 1, 100.0f, 0},
    {"AH",   630, 1200, 2380,  85, 110, 160, 0.88f, 1,  80.0f, 0},
    {"ER",   490, 1340, 1690,  80, 110, 140, 0.88f, 1, 100.0f, 0},
    {"AY",   700, 1160, 2450,  85, 110, 160, 0.92f, 1,  75.0f, 0},
    {"EY",   470, 2050, 2680,  80, 110, 160, 0.90f, 1,  90.0f, 0},
    {"OW",   490,  920, 2350,  80, 100, 160, 0.90f, 1,  95.0f, 0},
    {"AW",   700, 1050, 2400,  85, 105, 160, 0.92f, 1,  80.0f, 0},
    {"OY",   540,  910, 2400,  80, 105, 160, 0.90f, 1,  80.0f, 0},
    {"L",    360, 1050, 2550,  80, 115, 170, 0.72f, 1,  70.0f, 0},
    {"R",    420, 1280, 1630,  80, 115, 145, 0.74f, 1,  70.0f, 0},
    {"W",    320,  780, 2200,  75, 100, 160, 0.74f, 1,  70.0f, 0},
    {"Y",    290, 2180, 2900,  70, 105, 160, 0.74f, 1,  65.0f, 0},
    {"M",    290, 1120, 2200, 100, 150, 190, 0.58f, 1,  72.0f, 0},
    {"N",    290, 1450, 2450, 100, 150, 190, 0.58f, 1,  68.0f, 0},
    {"NG",   290, 1920, 2500, 100, 150, 190, 0.58f, 1,  72.0f, 0},
    {"F",    450, 1450, 2850, 200, 260, 320, 0.35f, 0,  80.0f, 0},
    {"V",    330, 1300, 2600, 150, 210, 270, 0.50f, 1,  68.0f, 0},
    {"TH",   450, 1600, 2850, 200, 260, 320, 0.32f, 0,  76.0f, 0},
    {"DH",   330, 1480, 2550, 150, 210, 270, 0.50f, 1,  64.0f, 0},
    {"S",    420, 2200, 3300, 180, 240, 280, 0.55f, 0,  90.0f, 0},
    {"Z",    310, 1950, 3050, 140, 200, 260, 0.58f, 1,  75.0f, 0},
    {"SH",   420, 2050, 2750, 160, 210, 260, 0.55f, 0,  90.0f, 0},
    {"ZH",   310, 1950, 2650, 140, 200, 250, 0.56f, 1,  72.0f, 0},
    {"HH",   520, 1500, 2500, 190, 250, 300, 0.32f, 0,  65.0f, 0},
    {"P",    320, 1100, 2250, 160, 210, 260, 0.42f, 0,  62.0f, 1},
    {"B",    260, 1080, 2200, 120, 170, 220, 0.52f, 1,  56.0f, 1},
    {"T",    340, 1900, 2900, 160, 210, 260, 0.48f, 0,  58.0f, 1},
    {"D",    260, 1780, 2700, 120, 170, 220, 0.54f, 1,  54.0f, 1},
    {"K",    330, 1600, 2400, 160, 210, 260, 0.46f, 0,  64.0f, 1},
    {"G",    260, 1580, 2380, 120, 170, 220, 0.54f, 1,  58.0f, 1},
    {"CH",   360, 2050, 2800, 160, 210, 260, 0.54f, 0,  76.0f, 1},
    {"JH",   290, 1950, 2680, 130, 185, 240, 0.58f, 1,  70.0f, 1},
};

#define NUM_TMS ((int)(sizeof(TMS_TABLE) / sizeof(TMS_TABLE[0])))

/* Convert 3-formant all-pole polynomial (order 6 + 2 tilt poles = order 10 LPC) to reflection coeffs k[1..10] */
static void formants_to_lpc10(float f1, float b1, float f2, float b2, float f3, float b3, float k_out[10]) {
    /* Multiply 3 conjugate pole pairs + 1 gentle spectral tilt pair -> 8th order (padded to 10) */
    double a[11] = {1.0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    int deg = 0;

    float freqs[4] = { f1, f2, f3, 3550.0f };
    float bws[4]   = { b1, b2, b3,  380.0f };

    for (int p = 0; p < 4; p++) {
        float f = freqs[p];
        if (f > 3750.0f) f = 3750.0f;
        if (f < 120.0f) f = 120.0f;
        double r = exp(-M_PI * (double)bws[p] / (double)TMS_SR);
        double w = 2.0 * M_PI * (double)f / (double)TMS_SR;
        double c1 = -2.0 * r * cos(w);
        double c2 = r * r;
        double na[11] = {0};
        for (int i = 0; i <= deg; i++) {
            na[i]     += a[i];
            na[i + 1] += a[i] * c1;
            na[i + 2] += a[i] * c2;
        }
        deg += 2;
        for (int i = 0; i <= deg; i++) a[i] = na[i];
    }

    /* Step-down Schur/Levinson recursion: A(z) -> reflection coefficients k[0..9] */
    double cur[11], prev[11];
    for (int i = 0; i <= 10; i++) cur[i] = a[i];
    for (int m = 10; m >= 1; m--) {
        double km = cur[m];
        if (km > 0.96) km = 0.96;
        if (km < -0.96) km = -0.96;
        /* TMS5220 4-5 bit reflection coefficient quantization character */
        double q = (m <= 4) ? 16.0 : 8.0;
        km = floor(km * q + 0.5) / q;
        k_out[m - 1] = (float)km;
        double denom = 1.0 - km * km;
        if (denom < 1e-4) denom = 1e-4;
        for (int i = 1; i < m; i++) {
            prev[i] = (cur[i] - km * cur[m - i]) / denom;
        }
        cur[0] = 1.0;
        for (int i = 1; i < m; i++) cur[i] = prev[i];
    }
}

static int find_tms(const char *sym) {
    for (int i = 0; i < NUM_TMS; i++) {
        if (strcmp(TMS_TABLE[i].sym, sym) == 0) return i;
    }
    return 0;
}

typedef struct { int ids[2048]; int count; } TmsList;
static void tl_push(TmsList *l, const char *s) { if (l->count < 2046) l->ids[l->count++] = find_tms(s); }
static void tl_seq(TmsList *l, const char *seq) {
    char tok[8]; int ti = 0;
    for (const char *p = seq; ; p++) {
        if (*p == ' ' || *p == '\0') {
            if (ti > 0) { tok[ti] = '\0'; tl_push(l, tok); ti = 0; }
            if (*p == '\0') break;
        } else if (ti < 7) tok[ti++] = *p;
    }
}

static const struct { const char *w; const char *ph; } TMS_WORDS[] = {
    {"THE", "DH AH"}, {"AND", "AE N D"}, {"TO", "T UW"}, {"OF", "AH V"},
    {"IN", "IH N"}, {"IS", "IH Z"}, {"IT", "IH T"}, {"YOU", "Y UW"},
    {"SPEAK", "S P IY K"}, {"SPELL", "S P EH L"}, {"HELLO", "HH EH L OW"},
    {"WORLD", "W ER L D"}, {"TEXAS", "T EH K S AH S"}, {"READY", "R EH D IY"},
    {"ONE", "W AH N"}, {"TWO", "T UW"}, {"THREE", "TH R IY"}, {"FOUR", "F AO R"},
    {"FIVE", "F AY IH V"}, {"SIX", "S IH K S"}, {"SEVEN", "S EH V AH N"},
    {"EIGHT", "EY T"}, {"NINE", "N AY IH N"}, {"ZERO", "Z IY R OW"},
    {"NVDA", "EH N V IY D IY EY"}, {"VOCAL", "V OW K AH L"}, {"VAULT", "V AO L T"},
    {"WINDOWS", "W IH N D OW Z"}, {"COMPUTER", "K AH M P Y UW T ER"},
    {"YES", "Y EH S"}, {"NO", "N OW"}, {"OK", "OW K EY"},
    {NULL, NULL}
};

static void word_to_tms(const char *w, TmsList *out) {
    char up[64]; int n = 0;
    for (int i = 0; w[i] && n < 63; i++) up[n++] = (char)toupper((unsigned char)w[i]);
    up[n] = '\0';
    if (!n) return;
    for (int i = 0; TMS_WORDS[i].w; i++) {
        if (strcmp(up, TMS_WORDS[i].w) == 0) { tl_seq(out, TMS_WORDS[i].ph); return; }
    }
    int i = 0;
    while (i < n) {
        char c = up[i], nxt = (i + 1 < n) ? up[i + 1] : '\0', nxt2 = (i + 2 < n) ? up[i + 2] : '\0';
        if (c == 'T' && nxt == 'H') { tl_push(out, (i == 0 && (nxt2 == 'E' || nxt2 == 'A' || nxt2 == 'I')) ? "DH" : "TH"); i += 2; continue; }
        if (c == 'S' && nxt == 'H') { tl_push(out, "SH"); i += 2; continue; }
        if (c == 'C' && nxt == 'H') { tl_push(out, "CH"); i += 2; continue; }
        if (c == 'P' && nxt == 'H') { tl_push(out, "F"); i += 2; continue; }
        if (c == 'N' && nxt == 'G') { tl_push(out, "NG"); i += 2; continue; }
        if (c == 'C' && nxt == 'K') { tl_push(out, "K"); i += 2; continue; }
        if (c == 'E' && (nxt == 'E' || nxt == 'A')) { tl_push(out, "IY"); i += 2; continue; }
        if (c == 'O' && nxt == 'O') { tl_push(out, "UW"); i += 2; continue; }
        if (c == 'O' && nxt == 'W') { tl_push(out, "OW"); i += 2; continue; }
        if (c == 'O' && nxt == 'U') { tl_seq(out, "AW UH"); i += 2; continue; }
        if (c == 'A' && (nxt == 'I' || nxt == 'Y')) { tl_push(out, "EY"); i += 2; continue; }
        if (c == 'A' && (nxt == 'U' || nxt == 'W')) { tl_push(out, "AO"); i += 2; continue; }
        if ((c == 'E' || c == 'I' || c == 'U') && nxt == 'R') { tl_push(out, "ER"); i += 2; continue; }
        if (c == 'E' && i == n - 1 && n > 2) { i++; continue; }
        if (c == nxt && strchr("BCDFGLMNPQRSTVZ", c)) { i++; continue; }
        int se = (i + 2 < n && up[i + 2] == 'E' && i + 3 == n && strchr("BCDFGKLMNPRSTVZ", nxt));
        switch (c) {
            case 'A': tl_push(out, se ? "EY" : "AE"); break;
            case 'E': tl_push(out, se ? "IY" : "EH"); break;
            case 'I': if (se) tl_seq(out, "AY IH"); else tl_push(out, "IH"); break;
            case 'O': tl_push(out, se ? "OW" : "AA"); break;
            case 'U': tl_push(out, se ? "UW" : "AH"); break;
            case 'Y': tl_push(out, (i == 0) ? "Y" : "IY"); break;
            case 'B': tl_push(out, "B"); break;
            case 'C': tl_push(out, (nxt == 'E' || nxt == 'I' || nxt == 'Y') ? "S" : "K"); break;
            case 'D': tl_push(out, "D"); break;
            case 'F': tl_push(out, "F"); break;
            case 'G': tl_push(out, (nxt == 'E' || nxt == 'I' || nxt == 'Y') ? "JH" : "G"); break;
            case 'H': tl_push(out, "HH"); break;
            case 'J': tl_push(out, "JH"); break;
            case 'K': tl_push(out, "K"); break;
            case 'L': tl_push(out, "L"); break;
            case 'M': tl_push(out, "M"); break;
            case 'N': tl_push(out, "N"); break;
            case 'P': tl_push(out, "P"); break;
            case 'Q': tl_push(out, "K"); break;
            case 'R': tl_push(out, "R"); break;
            case 'S': tl_push(out, "S"); break;
            case 'T': tl_push(out, "T"); break;
            case 'V': tl_push(out, "V"); break;
            case 'W': tl_push(out, "W"); break;
            case 'X': tl_seq(out, "K S"); break;
            case 'Z': tl_push(out, "Z"); break;
            default: break;
        }
        i++;
    }
}

static void text_to_tms(const char *text, TmsList *out) {
    out->count = 0;
    const char *p = text;
    while (*p) {
        if (isalpha((unsigned char)*p)) {
            char w[64]; int n = 0;
            while (isalpha((unsigned char)*p) && n < 63) w[n++] = *p++;
            w[n] = '\0';
            word_to_tms(w, out);
        } else if (isdigit((unsigned char)*p)) {
            static const char *D[10] = {"ZERO","ONE","TWO","THREE","FOUR","FIVE","SIX","SEVEN","EIGHT","NINE"};
            word_to_tms(D[*p - '0'], out);
            p++;
        } else if (*p == '.' || *p == '!' || *p == '?' || *p == ',' || *p == ';' || *p == ':') {
            tl_push(out, "PA"); p++;
        } else { p++; }
    }
    tl_push(out, "PA");
}

API int tms5220_museum_synth(
    const char *text,
    float speed,
    float pitch_scale,
    int variant,
    int16_t **out_pcm,
    int *out_samples,
    int *out_sr
) {
    if (!text || !out_pcm || !out_samples || !out_sr) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_sr = TMS_SR;

    TmsList tl;
    text_to_tms(text, &tl);
    if (tl.count <= 0) return 0;

    if (speed < 0.35f) speed = 0.35f;
    if (speed > 3.5f) speed = 3.5f;
    if (pitch_scale < 0.45f) pitch_scale = 0.45f;
    if (pitch_scale > 2.2f) pitch_scale = 2.2f;

    float base_f0 = (variant == 1) ? 132.0f : 108.0f; /* TI-99/4A vs Speak & Spell */
    base_f0 *= pitch_scale;

    /* Precompute LPC-10 reflection coefficients for all phonemes */
    float k_table[NUM_TMS][10];
    for (int i = 0; i < NUM_TMS; i++) {
        formants_to_lpc10(
            TMS_TABLE[i].f1, TMS_TABLE[i].b1,
            TMS_TABLE[i].f2, TMS_TABLE[i].b2,
            TMS_TABLE[i].f3, TMS_TABLE[i].b3,
            k_table[i]
        );
    }

    int total_samp = 0;
    int ph_samps[2048];
    for (int i = 0; i < tl.count; i++) {
        int s = (int)((TMS_TABLE[tl.ids[i]].dur_ms / speed) * (TMS_SR / 1000.0f));
        if (s < 80) s = 80;
        ph_samps[i] = s;
        total_samp += s;
    }

    int16_t *pcm = (int16_t *)calloc((size_t)total_samp, sizeof(int16_t));
    if (!pcm) return -2;

    float x[11] = {0};
    float k_cur[10] = {0};
    float e_cur = 0.0f;
    int pitch_cnt = 0;
    uint16_t lfsr = 0x1FFFu; /* 13-bit TMS5220 PRNG */
    int pos = 0;

    for (int p = 0; p < tl.count; p++) {
        int id = tl.ids[p];
        const TmsPhoneme *ph = &TMS_TABLE[id];
        int ns = ph_samps[p];
        float prog = (float)pos / (float)(total_samp + 1);
        float f0 = base_f0 * (1.05f - 0.16f * prog);
        int period = (int)((float)TMS_SR / (f0 > 55.0f ? f0 : 55.0f));
        if (period < 28) period = 28;
        if (period > 150) period = 150;

        for (int s = 0; s < ns; s++) {
            float target_e = ph->energy;
            if (ph->is_stop) {
                float u = (float)s / (float)ns;
                if (u < 0.55f) target_e *= 0.15f;
                else if (u < 0.80f) target_e *= 1.30f;
            }
            /* TMS5220 interpolates parameters smoothly across 25ms frame intervals */
            e_cur += 0.04f * (target_e - e_cur);
            for (int m = 0; m < 10; m++) {
                k_cur[m] += 0.035f * (k_table[id][m] - k_cur[m]);
            }

            float exc = 0.0f;
            if (ph->voiced) {
                if (pitch_cnt < 41) {
                    exc = ((float)TMS_CHIRP[pitch_cnt] / 80.0f) * e_cur;
                }
                pitch_cnt++;
                if (pitch_cnt >= period) pitch_cnt = 0;
            } else {
                /* 13-bit TMS5220 LFSR unvoiced excitation */
                uint16_t bit = ((lfsr >> 0) ^ (lfsr >> 1) ^ (lfsr >> 2) ^ (lfsr >> 12)) & 1u;
                lfsr = (uint16_t)((lfsr >> 1) | (bit << 12));
                exc = ((lfsr & 1u) ? 0.45f : -0.45f) * e_cur;
            }

            /* 10-pole LPC lattice filter (direct TMS5220 architecture) */
            float u = exc * 0.45f;
            for (int m = 9; m >= 0; m--) {
                u -= k_cur[m] * x[m];
                x[m + 1] = x[m] + k_cur[m] * u;
            }
            x[0] = u;

            /* TMS5220 8-bit DAC clipping character */
            float y = tanhf(u * 1.4f) * 0.85f;
            int32_t samp = (int32_t)(y * 24000.0f);
            if (samp > 32767) samp = 32767;
            if (samp < -32768) samp = -32768;
            pcm[pos++] = (int16_t)samp;
        }
    }

    *out_pcm = pcm;
    *out_samples = pos;
    *out_sr = TMS_SR;
    return 0;
}

API void tms5220_museum_free(int16_t *pcm) {
    free(pcm);
}
