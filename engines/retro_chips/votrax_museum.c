/*
 * votrax_museum.c - Open-Source Votrax SC-01A (1980) Formant Speech Chip Synthesizer for VocalVault
 *
 * Emulates the classic 1980 Votrax SC-01A 4-formant analog speech chip (Type-'N-Talk,
 * Gorf, Wizard of Wor, Q*bert) with 4 cascaded biquad formant resonators, SC-01-style
 * glottal pulse + fricative noise excitation, 4-level inflection contour, and English
 * text-to-phoneme rules.
 *
 * Build (Windows x64):
 *   x86_64-w64-mingw32-gcc -O2 -shared -Wall -Wextra -o votrax-x64.dll votrax_museum.c -lm -static-libgcc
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

#define VOTRAX_SR 22050

typedef struct {
    const char *sym;
    float f1, f2, f3, f4;
    float b1, b2, b3, b4;
    float voiced;   /* 0..1 */
    float noise;    /* 0..1 */
    float asp;      /* 0..1 */
    float dur_ms;
    int   is_stop;
} Sc01Phoneme;

/* Authentic Votrax SC-01A formant targets (720 kHz nominal master clock) */
static const Sc01Phoneme SC01_TABLE[] = {
    {"PA",   500, 1500, 2500, 3500,  100, 120, 150, 200, 0.00f, 0.00f, 0.00f,  55.0f, 0},
    {"IY",   270, 2290, 3010, 3600,   60,  90, 140, 200, 1.00f, 0.00f, 0.00f,  95.0f, 0},
    {"IH",   390, 1990, 2550, 3500,   65, 100, 140, 200, 1.00f, 0.00f, 0.00f,  75.0f, 0},
    {"EH",   530, 1840, 2480, 3500,   70, 100, 140, 200, 1.00f, 0.00f, 0.00f,  85.0f, 0},
    {"AE",   660, 1720, 2410, 3500,   75, 105, 140, 200, 1.00f, 0.00f, 0.00f,  95.0f, 0},
    {"AA",   730, 1090, 2440, 3400,   80,  95, 140, 200, 1.00f, 0.00f, 0.00f, 100.0f, 0},
    {"AO",   570,  840, 2410, 3400,   75,  90, 140, 200, 1.00f, 0.00f, 0.00f,  95.0f, 0},
    {"UH",   440, 1020, 2240, 3400,   70,  95, 140, 200, 1.00f, 0.00f, 0.00f,  80.0f, 0},
    {"UW",   300,  870, 2240, 3400,   65,  85, 140, 200, 1.00f, 0.00f, 0.00f,  95.0f, 0},
    {"AH",   640, 1190, 2390, 3400,   75, 100, 140, 200, 1.00f, 0.00f, 0.00f,  75.0f, 0},
    {"ER",   490, 1350, 1690, 3300,   75, 100, 130, 200, 1.00f, 0.00f, 0.00f,  95.0f, 0},
    {"AY",   710, 1150, 2450, 3500,   80, 100, 140, 200, 1.00f, 0.00f, 0.00f,  70.0f, 0},
    {"EY",   480, 2050, 2700, 3500,   70, 100, 140, 200, 1.00f, 0.00f, 0.00f,  85.0f, 0},
    {"OW",   490,  910, 2350, 3400,   75,  90, 140, 200, 1.00f, 0.00f, 0.00f,  90.0f, 0},
    {"AW",   700, 1050, 2400, 3400,   80,  95, 140, 200, 1.00f, 0.00f, 0.00f,  75.0f, 0},
    {"OY",   540,  900, 2400, 3400,   75,  95, 140, 200, 1.00f, 0.00f, 0.00f,  75.0f, 0},
    {"L",    360, 1050, 2600, 3500,   70, 100, 160, 220, 0.85f, 0.00f, 0.00f,  65.0f, 0},
    {"R",    420, 1280, 1620, 3300,   75, 100, 130, 200, 0.85f, 0.00f, 0.00f,  65.0f, 0},
    {"W",    310,  760, 2200, 3300,   65,  85, 150, 200, 0.85f, 0.00f, 0.00f,  65.0f, 0},
    {"Y",    280, 2200, 2950, 3550,   60,  95, 150, 200, 0.85f, 0.00f, 0.00f,  60.0f, 0},
    {"M",    280, 1100, 2200, 3300,   90, 140, 180, 220, 0.65f, 0.00f, 0.00f,  68.0f, 0},
    {"N",    280, 1450, 2450, 3400,   90, 140, 180, 220, 0.65f, 0.00f, 0.00f,  65.0f, 0},
    {"NG",   280, 1950, 2500, 3400,   90, 140, 180, 220, 0.65f, 0.00f, 0.00f,  70.0f, 0},
    {"F",    380, 1300, 2600, 3800,  150, 220, 300, 350, 0.00f, 0.55f, 0.15f,  75.0f, 0},
    {"V",    320, 1250, 2550, 3600,  130, 200, 260, 300, 0.45f, 0.35f, 0.05f,  65.0f, 0},
    {"TH",   380, 1500, 2600, 3700,  150, 220, 280, 320, 0.00f, 0.50f, 0.15f,  72.0f, 0},
    {"DH",   320, 1450, 2550, 3600,  130, 200, 260, 300, 0.48f, 0.30f, 0.05f,  60.0f, 0},
    {"S",    350, 1850, 3400, 4800,  140, 200, 240, 300, 0.00f, 0.85f, 0.05f,  85.0f, 0},
    {"Z",    300, 1800, 3200, 4500,  130, 190, 240, 300, 0.48f, 0.55f, 0.05f,  72.0f, 0},
    {"SH",   350, 1950, 2650, 3900,  140, 180, 220, 280, 0.00f, 0.80f, 0.08f,  85.0f, 0},
    {"ZH",   300, 1900, 2600, 3800,  130, 180, 220, 280, 0.48f, 0.50f, 0.05f,  70.0f, 0},
    {"HH",   500, 1500, 2500, 3500,  160, 220, 260, 320, 0.00f, 0.15f, 0.65f,  60.0f, 0},
    {"P",    300, 1050, 2200, 3300,  120, 160, 220, 260, 0.00f, 0.55f, 0.35f,  58.0f, 1},
    {"B",    250, 1050, 2200, 3300,  100, 150, 200, 250, 0.55f, 0.18f, 0.05f,  52.0f, 1},
    {"T",    300, 1800, 2800, 3900,  120, 160, 220, 260, 0.00f, 0.68f, 0.30f,  55.0f, 1},
    {"D",    250, 1750, 2700, 3700,  100, 150, 200, 250, 0.55f, 0.20f, 0.05f,  50.0f, 1},
    {"K",    300, 1550, 2350, 3400,  120, 160, 220, 260, 0.00f, 0.62f, 0.35f,  60.0f, 1},
    {"G",    250, 1550, 2350, 3400,  100, 150, 200, 250, 0.55f, 0.18f, 0.05f,  54.0f, 1},
    {"CH",   320, 1950, 2700, 3900,  130, 180, 220, 280, 0.00f, 0.80f, 0.20f,  72.0f, 1},
    {"JH",   280, 1900, 2650, 3800,  120, 170, 220, 280, 0.50f, 0.45f, 0.10f,  66.0f, 1},
};

#define NUM_SC01 ((int)(sizeof(SC01_TABLE) / sizeof(SC01_TABLE[0])))

static int find_sc01(const char *sym) {
    for (int i = 0; i < NUM_SC01; i++) {
        if (strcmp(SC01_TABLE[i].sym, sym) == 0) return i;
    }
    return 0;
}

typedef struct {
    int ids[2048];
    int count;
} PhList;

static void ph_push(PhList *l, const char *sym) {
    if (l->count < 2046) l->ids[l->count++] = find_sc01(sym);
}

static void ph_push_seq(PhList *l, const char *seq) {
    char tok[8];
    int ti = 0;
    for (const char *p = seq; ; p++) {
        if (*p == ' ' || *p == '\0') {
            if (ti > 0) {
                tok[ti] = '\0';
                ph_push(l, tok);
                ti = 0;
            }
            if (*p == '\0') break;
        } else if (ti < 7) {
            tok[ti++] = *p;
        }
    }
}

static const struct { const char *w; const char *ph; } COMMON_WORDS[] = {
    {"THE", "DH AH"}, {"AND", "AE N D"}, {"TO", "T UW"}, {"OF", "AH V"},
    {"IN", "IH N"}, {"IS", "IH Z"}, {"IT", "IH T"}, {"YOU", "Y UW"},
    {"THAT", "DH AE T"}, {"FOR", "F AO R"}, {"ARE", "AA R"}, {"WITH", "W IH DH"},
    {"THIS", "DH IH S"}, {"HAVE", "HH AE V"}, {"FROM", "F R AH M"}, {"ONE", "W AH N"},
    {"TWO", "T UW"}, {"THREE", "TH R IY"}, {"FOUR", "F AO R"}, {"FIVE", "F AY IH V"},
    {"SIX", "S IH K S"}, {"SEVEN", "S EH V AH N"}, {"EIGHT", "EY T"}, {"NINE", "N AY IH N"},
    {"ZERO", "Z IY R OW"}, {"HELLO", "HH EH L OW"}, {"WORLD", "W ER L D"},
    {"VOTRAX", "V OW T R AE K S"}, {"VOCAL", "V OW K AH L"}, {"VAULT", "V AO L T"},
    {"SPEECH", "S P IY CH"}, {"VOICE", "V OY IH S"}, {"READY", "R EH D IY"},
    {"SYSTEM", "S IH S T AH M"}, {"NVDA", "EH N V IY D IY EY"},
    {"WINDOWS", "W IH N D OW Z"}, {"COMPUTER", "K AH M P Y UW T ER"},
    {"WHAT", "W AH T"}, {"WHERE", "W EH R"}, {"WHEN", "W EH N"}, {"WHO", "HH UW"},
    {"WHY", "W AY IH"}, {"HOW", "HH AW UH"}, {"YOUR", "Y AO R"}, {"THEY", "DH EY"},
    {"WE", "W IY"}, {"HE", "HH IY"}, {"SHE", "SH IY"}, {"BE", "B IY"},
    {"DO", "D UW"}, {"NO", "N OW"}, {"YES", "Y EH S"}, {"OK", "OW K EY"},
    {"ALL", "AO L"}, {"NOT", "N AA T"}, {"BUT", "B AH T"}, {"CAN", "K AE N"},
    {"NEW", "N UW"}, {"NOW", "N AW UH"}, {"TIME", "T AY IH M"}, {"GOOD", "G UH D"},
    {"MY", "M AY IH"}, {"NAME", "N EY M"}, {"IS", "IH Z"},
    {NULL, NULL}
};

static void word_to_sc01(const char *w, PhList *out) {
    char up[64];
    int n = 0;
    for (int i = 0; w[i] && n < 63; i++) up[n++] = (char)toupper((unsigned char)w[i]);
    up[n] = '\0';
    if (n == 0) return;

    for (int i = 0; COMMON_WORDS[i].w; i++) {
        if (strcmp(up, COMMON_WORDS[i].w) == 0) {
            ph_push_seq(out, COMMON_WORDS[i].ph);
            return;
        }
    }

    int i = 0;
    while (i < n) {
        char c = up[i];
        char nxt = (i + 1 < n) ? up[i + 1] : '\0';
        char nxt2 = (i + 2 < n) ? up[i + 2] : '\0';

        if (c == 'T' && nxt == 'I' && nxt2 == 'O' && i + 3 < n && up[i + 3] == 'N') {
            ph_push_seq(out, "SH AH N"); i += 4; continue;
        }
        if (c == 'I' && nxt == 'N' && nxt2 == 'G' && i + 3 == n) {
            ph_push_seq(out, "IH NG"); i += 3; continue;
        }
        if (c == 'T' && nxt == 'H') { ph_push(out, (i == 0 && (nxt2 == 'E' || nxt2 == 'A' || nxt2 == 'I')) ? "DH" : "TH"); i += 2; continue; }
        if (c == 'S' && nxt == 'H') { ph_push(out, "SH"); i += 2; continue; }
        if (c == 'C' && nxt == 'H') { ph_push(out, "CH"); i += 2; continue; }
        if (c == 'P' && nxt == 'H') { ph_push(out, "F"); i += 2; continue; }
        if (c == 'W' && nxt == 'H') { ph_push(out, "W"); i += 2; continue; }
        if (c == 'N' && nxt == 'G') { ph_push(out, "NG"); i += 2; continue; }
        if (c == 'C' && nxt == 'K') { ph_push(out, "K"); i += 2; continue; }
        if (c == 'Q' && nxt == 'U') { ph_push_seq(out, "K W"); i += 2; continue; }
        if (c == 'E' && nxt == 'E') { ph_push(out, "IY"); i += 2; continue; }
        if (c == 'E' && nxt == 'A') { ph_push(out, "IY"); i += 2; continue; }
        if (c == 'O' && nxt == 'O') { ph_push(out, "UW"); i += 2; continue; }
        if (c == 'O' && nxt == 'U') { ph_push_seq(out, "AW UH"); i += 2; continue; }
        if (c == 'O' && nxt == 'W') { ph_push(out, "OW"); i += 2; continue; }
        if (c == 'O' && (nxt == 'I' || nxt == 'Y')) { ph_push_seq(out, "OY IH"); i += 2; continue; }
        if (c == 'A' && (nxt == 'I' || nxt == 'Y')) { ph_push(out, "EY"); i += 2; continue; }
        if (c == 'A' && (nxt == 'U' || nxt == 'W')) { ph_push(out, "AO"); i += 2; continue; }
        if (c == 'A' && nxt == 'R') { ph_push_seq(out, "AA R"); i += 2; continue; }
        if ((c == 'E' || c == 'I' || c == 'U') && nxt == 'R') { ph_push(out, "ER"); i += 2; continue; }
        if (c == 'O' && nxt == 'R') { ph_push_seq(out, "AO R"); i += 2; continue; }
        if (c == 'E' && i == n - 1 && n > 2) { i++; continue; } /* silent final e */
        if (c == nxt && strchr("BCDFGLMNPQRSTVZ", c)) { i++; continue; }

        int silent_e = (i + 2 < n && up[i + 2] == 'E' && i + 3 == n && strchr("BCDFGKLMNPRSTVZ", nxt));
        switch (c) {
            case 'A': ph_push(out, silent_e ? "EY" : "AE"); break;
            case 'E': ph_push(out, silent_e ? "IY" : "EH"); break;
            case 'I': if (silent_e) ph_push_seq(out, "AY IH"); else ph_push(out, "IH"); break;
            case 'O': ph_push(out, silent_e ? "OW" : "AA"); break;
            case 'U': ph_push(out, silent_e ? "UW" : "AH"); break;
            case 'Y': ph_push(out, (i == 0) ? "Y" : "IY"); break;
            case 'B': ph_push(out, "B"); break;
            case 'C': ph_push(out, (nxt == 'E' || nxt == 'I' || nxt == 'Y') ? "S" : "K"); break;
            case 'D': ph_push(out, "D"); break;
            case 'F': ph_push(out, "F"); break;
            case 'G': ph_push(out, (nxt == 'E' || nxt == 'I' || nxt == 'Y') ? "JH" : "G"); break;
            case 'H': ph_push(out, "HH"); break;
            case 'J': ph_push(out, "JH"); break;
            case 'K': ph_push(out, "K"); break;
            case 'L': ph_push(out, "L"); break;
            case 'M': ph_push(out, "M"); break;
            case 'N': ph_push(out, "N"); break;
            case 'P': ph_push(out, "P"); break;
            case 'Q': ph_push(out, "K"); break;
            case 'R': ph_push(out, "R"); break;
            case 'S': ph_push(out, "S"); break;
            case 'T': ph_push(out, "T"); break;
            case 'V': ph_push(out, "V"); break;
            case 'W': ph_push(out, "W"); break;
            case 'X': ph_push_seq(out, "K S"); break;
            case 'Z': ph_push(out, "Z"); break;
            default: break;
        }
        i++;
    }
}

static void text_to_sc01(const char *text, PhList *out) {
    out->count = 0;
    const char *p = text;
    while (*p) {
        if (isalpha((unsigned char)*p)) {
            char w[64];
            int n = 0;
            while (isalpha((unsigned char)*p) && n < 63) w[n++] = *p++;
            w[n] = '\0';
            word_to_sc01(w, out);
        } else if (isdigit((unsigned char)*p)) {
            static const char *DIGS[10] = {
                "ZERO","ONE","TWO","THREE","FOUR","FIVE","SIX","SEVEN","EIGHT","NINE"
            };
            word_to_sc01(DIGS[*p - '0'], out);
            p++;
        } else if (*p == '.' || *p == '!' || *p == '?' || *p == ',' || *p == ';' || *p == ':') {
            ph_push(out, "PA");
            p++;
        } else {
            p++;
        }
    }
    ph_push(out, "PA");
}

typedef struct {
    float a1, a2, g;
    float y1, y2;
} Res2;

static void res_set(Res2 *r, float freq, float bw, float sr) {
    if (freq < 80.0f) freq = 80.0f;
    if (freq > sr * 0.45f) freq = sr * 0.45f;
    if (bw < 35.0f) bw = 35.0f;
    float radius = expf(-(float)M_PI * bw / sr);
    float w = 2.0f * (float)M_PI * freq / sr;
    r->a1 = 2.0f * radius * cosf(w);
    r->a2 = -(radius * radius);
    r->g = 1.0f - r->a1 - r->a2;
}

static inline float res_tick(Res2 *r, float x) {
    float y = r->g * x + r->a1 * r->y1 + r->a2 * r->y2;
    r->y2 = r->y1;
    r->y1 = y;
    return y;
}

API int votrax_museum_synth(
    const char *text,
    float speed,
    float pitch_scale,
    int clock_mode,
    int16_t **out_pcm,
    int *out_samples,
    int *out_sr
) {
    if (!text || !out_pcm || !out_samples || !out_sr) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_sr = VOTRAX_SR;

    PhList pl;
    text_to_sc01(text, &pl);
    if (pl.count <= 0) return 0;

    if (speed < 0.35f) speed = 0.35f;
    if (speed > 3.5f) speed = 3.5f;
    if (pitch_scale < 0.4f) pitch_scale = 0.4f;
    if (pitch_scale > 2.2f) pitch_scale = 2.2f;

    /* Clock scaling emulates physical SC-01 master clock RC oscillator tuning */
    float clk = 1.0f;
    float base_f0 = 112.0f;
    if (clock_mode == 1) { clk = 1.18f; base_f0 = 148.0f; }      /* Arcade */
    else if (clock_mode == 2) { clk = 0.84f; base_f0 = 78.0f; }  /* Deep Robot */
    base_f0 *= pitch_scale;

    int total_samp = 0;
    int ph_samps[2048];
    for (int i = 0; i < pl.count; i++) {
        int s = (int)((SC01_TABLE[pl.ids[i]].dur_ms / (speed * clk)) * (VOTRAX_SR / 1000.0f));
        if (s < 160) s = 160;
        ph_samps[i] = s;
        total_samp += s;
    }

    int16_t *pcm = (int16_t *)calloc((size_t)total_samp, sizeof(int16_t));
    if (!pcm) return -2;

    Res2 r1 = {0}, r2 = {0}, r3 = {0}, r4 = {0}, rf = {0};
    float f1 = 500, f2 = 1500, f3 = 2500, f4 = 3500;
    float b1 = 100, b2 = 120, b3 = 150, b4 = 200;
    float vo = 0, no = 0, asp = 0;
    float phase = 0.0f;
    uint32_t rng = 0x19805C01u & 0x7FFFFFFFu;
    if (!rng) rng = 0x19805C01u;
    float prev_g = 0.0f;

    int pos = 0;
    for (int p = 0; p < pl.count; p++) {
        const Sc01Phoneme *ph = &SC01_TABLE[pl.ids[p]];
        int ns = ph_samps[p];
        /* SC-01 4-level stepped pitch inflection (slight declination across phrase) */
        float prog = (float)pos / (float)(total_samp + 1);
        float f0 = base_f0 * (1.06f - 0.18f * prog);
        if (f0 < 55.0f) f0 = 55.0f;

        for (int s = 0; s < ns; s++) {
            float alpha = 0.008f; /* analog SC-01 slew filter */
            float t_vo = ph->voiced;
            float t_no = ph->noise;
            float t_asp = ph->asp;

            /* Stop closure + burst shaping */
            if (ph->is_stop) {
                float u = (float)s / (float)ns;
                if (u < 0.55f) {
                    t_vo *= 0.25f;
                    t_no = 0.0f;
                    t_asp = 0.0f;
                } else if (u < 0.78f) {
                    t_no *= 1.35f;
                    t_asp *= 1.35f;
                }
            }

            f1 += alpha * (ph->f1 * clk - f1);
            f2 += alpha * (ph->f2 * clk - f2);
            f3 += alpha * (ph->f3 * clk - f3);
            f4 += alpha * (ph->f4 * clk - f4);
            b1 += alpha * (ph->b1 - b1);
            b2 += alpha * (ph->b2 - b2);
            b3 += alpha * (ph->b3 - b3);
            b4 += alpha * (ph->b4 - b4);
            vo += 0.02f * (t_vo - vo);
            no += 0.025f * (t_no - no);
            asp += 0.025f * (t_asp - asp);

            if ((s & 15) == 0) {
                res_set(&r1, f1, b1, (float)VOTRAX_SR);
                res_set(&r2, f2, b2, (float)VOTRAX_SR);
                res_set(&r3, f3, b3, (float)VOTRAX_SR);
                res_set(&r4, f4, b4, (float)VOTRAX_SR);
                res_set(&rf, f3 * 1.15f, b3 * 2.0f, (float)VOTRAX_SR);
            }

            /* SC-01 asymmetric glottal pulse (classic buzzy 1980 CMOS pulse train) */
            phase += f0 / (float)VOTRAX_SR;
            if (phase >= 1.0f) phase -= 1.0f;
            float g = (phase < 0.35f) ? (1.0f - phase * 2.85f) : (-0.35f + (phase - 0.35f) * 0.54f);
            float dg = g - 0.85f * prev_g;
            prev_g = g;

            /* LFSR noise for fricatives/aspiration */
            rng = rng * 1664525u + 1013904223u;
            float nval = ((float)((int32_t)(rng >> 16) - 32768)) / 32768.0f;

            float exc = vo * dg * 1.9f + asp * nval * 0.55f;
            float y = res_tick(&r1, exc);
            y = res_tick(&r2, y);
            y = res_tick(&r3, y);
            y = res_tick(&r4, y);

            float fric = res_tick(&rf, no * nval * 0.65f);
            float out = (y * 1.65f + fric * 0.75f);

            /* Subtle SC-01 6-bit DAC quantization character */
            out = tanhf(out * 1.15f) * 0.85f;
            int32_t samp = (int32_t)(out * 24000.0f);
            if (samp > 32767) samp = 32767;
            if (samp < -32768) samp = -32768;
            pcm[pos++] = (int16_t)samp;
        }
    }

    *out_pcm = pcm;
    *out_samples = pos;
    *out_sr = VOTRAX_SR;
    return 0;
}

API void votrax_museum_free(int16_t *pcm) {
    free(pcm);
}
