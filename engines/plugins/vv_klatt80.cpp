/*
 * VocalVault vv_abi_v1 Plugin: Dennis Klatt 1980 Cascade/Parallel Formant Synth (parwave)
 * DSP Core:      https://github.com/espeak-ng/klatt (GPLv3, after Dennis Klatt 1980 / 1990)
 * Phonetics:     Holmes-Klatt Elements.def + NRL-1976 rules (CC0 / Public Domain)
 */

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "vv_engine_abi.h"
#include "darray.h"
#include "tts.h"

extern "C" {
#include "parwave.h"
}

namespace holmes {

struct Interp {
    float mSteady;
    float mFixed;
    char  mProportion;
    char  mExtDelay;
    char  mIntDelay;
};

enum Eparm_e {
    ELM_FN, ELM_F1, ELM_F2, ELM_F3,
    ELM_B1, ELM_B2, ELM_B3, ELM_AN,
    ELM_A1, ELM_A2, ELM_A3, ELM_A4,
    ELM_A5, ELM_A6, ELM_AB, ELM_AV,
    ELM_AVC, ELM_ASP, ELM_AF,
    ELM_COUNT
};

struct Element {
    const char *mName;
    const char mRK;
    const char mDU;
    const char mUD;
    unsigned char mFont;
    const char *mDict;
    const char *mIpa;
    int mFeat;
    Interp mInterpolator[ELM_COUNT];
};

enum ELEMENT_FEATURES {
    ELM_FEATURE_ALV = 0x00000001,
    ELM_FEATURE_APR = 0x00000002,
    ELM_FEATURE_BCK = 0x00000004,
    ELM_FEATURE_BLB = 0x00000008,
    ELM_FEATURE_CNT = 0x00000010,
    ELM_FEATURE_DNT = 0x00000020,
    ELM_FEATURE_FNT = 0x00000040,
    ELM_FEATURE_FRC = 0x00000080,
    ELM_FEATURE_GLT = 0x00000100,
    ELM_FEATURE_HGH = 0x00000200,
    ELM_FEATURE_LAT = 0x00000400,
    ELM_FEATURE_LBD = 0x00000800,
    ELM_FEATURE_LBV = 0x00001000,
    ELM_FEATURE_LMD = 0x00002000,
    ELM_FEATURE_LOW = 0x00004000,
    ELM_FEATURE_MDL = 0x00008000,
    ELM_FEATURE_NAS = 0x00010000,
    ELM_FEATURE_PAL = 0x00020000,
    ELM_FEATURE_PLA = 0x00040000,
    ELM_FEATURE_RND = 0x00080000,
    ELM_FEATURE_RZD = 0x00100000,
    ELM_FEATURE_SMH = 0x00200000,
    ELM_FEATURE_STP = 0x00400000,
    ELM_FEATURE_UMD = 0x00800000,
    ELM_FEATURE_UNR = 0x01000000,
    ELM_FEATURE_VCD = 0x02000000,
    ELM_FEATURE_VEL = 0x04000000,
    ELM_FEATURE_VLS = 0x08000000,
    ELM_FEATURE_VWL = 0x10000000
};

enum ELEMENTS {
    ELM_END = 0,
    ELM_Q, ELM_P, ELM_PY, ELM_PZ, ELM_T, ELM_TY,
    ELM_TZ, ELM_K, ELM_KY, ELM_KZ, ELM_B, ELM_BY, ELM_BZ,
    ELM_D, ELM_DY, ELM_DZ, ELM_G, ELM_GY, ELM_GZ, ELM_M,
    ELM_N, ELM_NG, ELM_F, ELM_TH, ELM_S, ELM_SH, ELM_X,
    ELM_H, ELM_V, ELM_QQ, ELM_DH, ELM_DI, ELM_Z, ELM_ZZ,
    ELM_ZH, ELM_CH, ELM_CI, ELM_J, ELM_JY, ELM_L, ELM_LL,
    ELM_RX, ELM_R, ELM_W, ELM_Y, ELM_I, ELM_E, ELM_AA,
    ELM_U, ELM_O, ELM_OO, ELM_A, ELM_EE, ELM_ER, ELM_AR,
    ELM_AW, ELM_UU, ELM_AI, ELM_IE, ELM_OI, ELM_OU, ELM_OV,
    ELM_OA, ELM_IA, ELM_IB, ELM_AIR, ELM_OOR, ELM_OR
};

#define PHONEME_COUNT 53
#define AMP_ADJ 14

struct PhonemeToElements {
    int mKey;
    char mData[8];
};

static PhonemeToElements phoneme_to_elements[PHONEME_COUNT] = {
    /* tS */ {0x5374, {2, ELM_CH, ELM_CI, 0, 0, 0, 0, 0}},
    /* dZ */ {0x5a64, {4, ELM_J, ELM_JY, ELM_QQ, ELM_JY, 0, 0, 0}},
    /* rr */ {0x7272, {3, ELM_R, ELM_QQ, ELM_R, 0, 0, 0, 0}},
    /* eI */ {0x4965, {2, ELM_AI, ELM_I, 0, 0, 0, 0, 0}},
    /* aI */ {0x4961, {2, ELM_IE, ELM_I, 0, 0, 0, 0, 0}},
    /* oI */ {0x496f, {2, ELM_OI, ELM_I, 0, 0, 0, 0, 0}},
    /* aU */ {0x5561, {2, ELM_OU, ELM_OV, 0, 0, 0, 0, 0}},
    /* @U */ {0x5540, {2, ELM_OA, ELM_OV, 0, 0, 0, 0, 0}},
    /* I@ */ {0x4049, {2, ELM_IA, ELM_IB, 0, 0, 0, 0, 0}},
    /* e@ */ {0x4065, {2, ELM_AIR, ELM_IB, 0, 0, 0, 0, 0}},
    /* U@ */ {0x4055, {2, ELM_OOR, ELM_IB, 0, 0, 0, 0, 0}},
    /* O@ */ {0x404f, {2, ELM_OR, ELM_IB, 0, 0, 0, 0, 0}},
    /* oU */ {0x556f, {2, ELM_OI, ELM_OV, 0, 0, 0, 0, 0}},
    /*    */ {0x0020, {1, ELM_Q, 0, 0, 0, 0, 0, 0}},
    /* p  */ {0x0070, {3, ELM_P, ELM_PY, ELM_PZ, 0, 0, 0, 0}},
    /* t  */ {0x0074, {3, ELM_T, ELM_TY, ELM_TZ, 0, 0, 0, 0}},
    /* k  */ {0x006b, {3, ELM_K, ELM_KY, ELM_KZ, 0, 0, 0, 0}},
    /* b  */ {0x0062, {3, ELM_B, ELM_BY, ELM_BZ, 0, 0, 0, 0}},
    /* d  */ {0x0064, {3, ELM_D, ELM_DY, ELM_DZ, 0, 0, 0, 0}},
    /* g  */ {0x0067, {3, ELM_G, ELM_GY, ELM_GZ, 0, 0, 0, 0}},
    /* m  */ {0x006d, {1, ELM_M, 0, 0, 0, 0, 0, 0}},
    /* n  */ {0x006e, {1, ELM_N, 0, 0, 0, 0, 0, 0}},
    /* N  */ {0x004e, {1, ELM_NG, 0, 0, 0, 0, 0, 0}},
    /* f  */ {0x0066, {1, ELM_F, 0, 0, 0, 0, 0, 0}},
    /* T  */ {0x0054, {1, ELM_TH, 0, 0, 0, 0, 0, 0}},
    /* s  */ {0x0073, {1, ELM_S, 0, 0, 0, 0, 0, 0}},
    /* S  */ {0x0053, {1, ELM_SH, 0, 0, 0, 0, 0, 0}},
    /* h  */ {0x0068, {1, ELM_H, 0, 0, 0, 0, 0, 0}},
    /* v  */ {0x0076, {3, ELM_V, ELM_QQ, ELM_V, 0, 0, 0, 0}},
    /* D  */ {0x0044, {3, ELM_DH, ELM_QQ, ELM_DI, 0, 0, 0, 0}},
    /* z  */ {0x007a, {3, ELM_Z, ELM_QQ, ELM_ZZ, 0, 0, 0, 0}},
    /* Z  */ {0x005a, {3, ELM_ZH, ELM_QQ, ELM_ZH, 0, 0, 0, 0}},
    /* l  */ {0x006c, {1, ELM_L, 0, 0, 0, 0, 0, 0}},
    /* r  */ {0x0072, {1, ELM_R, 0, 0, 0, 0, 0, 0}},
    /* R  */ {0x0052, {1, ELM_RX, 0, 0, 0, 0, 0, 0}},
    /* w  */ {0x0077, {1, ELM_W, 0, 0, 0, 0, 0, 0}},
    /* x  */ {0x0078, {1, ELM_X, 0, 0, 0, 0, 0, 0}},
    /* %  */ {0x0025, {1, ELM_QQ, 0, 0, 0, 0, 0, 0}},
    /* j  */ {0x006a, {1, ELM_Y, 0, 0, 0, 0, 0, 0}},
    /* I  */ {0x0049, {1, ELM_I, 0, 0, 0, 0, 0, 0}},
    /* e  */ {0x0065, {1, ELM_E, 0, 0, 0, 0, 0, 0}},
    /* &  */ {0x0026, {1, ELM_AA, 0, 0, 0, 0, 0, 0}},
    /* V  */ {0x0056, {1, ELM_U, 0, 0, 0, 0, 0, 0}},
    /* 0  */ {0x0030, {1, ELM_O, 0, 0, 0, 0, 0, 0}},
    /* U  */ {0x0055, {1, ELM_OO, 0, 0, 0, 0, 0, 0}},
    /* @  */ {0x0040, {1, ELM_A, 0, 0, 0, 0, 0, 0}},
    /* i  */ {0x0069, {1, ELM_EE, 0, 0, 0, 0, 0, 0}},
    /* 3  */ {0x0033, {1, ELM_ER, 0, 0, 0, 0, 0, 0}},
    /* A  */ {0x0041, {1, ELM_AR, 0, 0, 0, 0, 0, 0}},
    /* O  */ {0x004f, {1, ELM_AW, 0, 0, 0, 0, 0, 0}},
    /* u  */ {0x0075, {1, ELM_UU, 0, 0, 0, 0, 0, 0}},
    /* o  */ {0x006f, {1, ELM_OI, 0, 0, 0, 0, 0, 0}},
    /* .  */ {0x002e, {1, ELM_END, 0, 0, 0, 0, 0, 0}},
};

static Element gElement[] = {
#include "Elements.def"
};

struct Slope {
    float mValue = 0.0f;
    int mTime = 0;
};

static const char *lookup_elm(const char *s, const char **out) {
    int key8 = (unsigned char)s[0];
    int key16 = key8 + ((s[0] && s[1]) ? ((unsigned char)s[1] << 8) : 0);
    for (int i = 0; i < PHONEME_COUNT; i++) {
        if (phoneme_to_elements[i].mKey == key16) {
            *out = phoneme_to_elements[i].mData;
            return s + 2;
        }
        if (phoneme_to_elements[i].mKey == key8) {
            *out = phoneme_to_elements[i].mData;
            return s + 1;
        }
    }
    *out = NULL;
    return s;
}

static void phone_to_elm(const char *phoneme, int count, std::vector<unsigned char> &elms) {
    int stress = 0;
    const char *s = phoneme;
    const char *limit = s + count;
    while (s < limit && *s) {
        const char *e = NULL;
        s = lookup_elm(s, &e);
        if (e) {
            int n = *e++;
            while (n-- > 0) {
                int x = (unsigned char)(*e++);
                const Element *p = &gElement[x];
                elms.push_back((unsigned char)x);
                if (!(p->mFeat & ELM_FEATURE_VWL)) stress = 0;
                int dur = (p->mDU + p->mUD) / 2;
                elms.push_back((unsigned char)dur);
                elms.push_back((unsigned char)stress);
            }
        } else {
            char ch = *s++;
            if (ch == '\'') stress = 3;
            else if (ch == ',') stress = 2;
            else if (ch == '+') stress = 1;
        }
    }
}

static void set_trans(Slope *t, const Element *a, const Element *b, int ext) {
    for (int i = 0; i < ELM_COUNT; i++) {
        t[i].mTime = ext ? a->mInterpolator[i].mExtDelay : a->mInterpolator[i].mIntDelay;
        if (t[i].mTime) {
            t[i].mValue = a->mInterpolator[i].mFixed +
                          (a->mInterpolator[i].mProportion * b->mInterpolator[i].mSteady) * 0.01f;
        } else {
            t[i].mValue = b->mInterpolator[i].mSteady;
        }
    }
}

static float lerp_f(float a, float b, int t, int d) {
    if (t <= 0) return a;
    if (t >= d) return b;
    return a + (b - a) * ((float)t / (float)d);
}

static float interpolate(const Slope *s, const Slope *e, float mid, int t, int dur) {
    int steady = dur - (s->mTime + e->mTime);
    if (steady >= 0) {
        if (t < s->mTime) return lerp_f(s->mValue, mid, t, s->mTime);
        t -= s->mTime;
        if (t <= steady) return mid;
        return lerp_f(mid, e->mValue, t - steady, e->mTime);
    } else {
        float f = 1.0f - ((float)t / (float)dur);
        float sp = lerp_f(s->mValue, mid, t, s->mTime);
        float ep = lerp_f(e->mValue, mid, dur - t, e->mTime);
        return f * sp + (1.0f - f) * ep;
    }
}

} /* namespace holmes */

struct Klatt80Handle {
    int initialized;
};

static inline long clamp_l(long v, long lo, long hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

extern "C" {

VV_API void *vv_init(const char *data_dir) {
    (void)data_dir;
    Klatt80Handle *h = (Klatt80Handle *)calloc(1, sizeof(Klatt80Handle));
    if (h) h->initialized = 1;
    return h;
}

VV_API int vv_synth(
    void *handle,
    const char *voice_key,
    const char *utf8_text,
    float rate,
    float pitch,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!handle || !utf8_text || !out_pcm || !out_samples || !out_rate) return -1;
    const int sr = 16000;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = sr;

    float base_f0_hz10 = 1220.0f; /* 122.0 Hz in tenths of Hz */
    float formant_scale = 1.0f;
    klatt_voicing_source_t glsrc = NATURAL;
    int flutter = 12;
    int breathiness = 0;
    int tilt_db = 4;
    int whisper_mode = 0;

    if (voice_key) {
        if (strcmp(voice_key, "female") == 0) {
            base_f0_hz10 = 2100.0f;
            formant_scale = 1.16f;
            breathiness = 22;
            tilt_db = 9;
            flutter = 16;
        } else if (strcmp(voice_key, "vintage_impulse") == 0) {
            base_f0_hz10 = 1120.0f;
            formant_scale = 0.96f;
            glsrc = IMPULSIVE;
            tilt_db = 2;
            flutter = 0;
        } else if (strcmp(voice_key, "whisper") == 0) {
            base_f0_hz10 = 1300.0f;
            whisper_mode = 1;
            flutter = 8;
        }
    }

    if (rate < 0.4f) rate = 0.4f;
    if (rate > 2.8f) rate = 2.8f;
    if (pitch < 0.45f) pitch = 0.45f;
    if (pitch > 2.2f) pitch = 2.2f;

    /* Clean ASCII text & convert via NRL-1976 */
    size_t tlen = strlen(utf8_text);
    char *clean = (char *)malloc(tlen + 4);
    if (!clean) return -1;
    size_t j = 0;
    for (size_t i = 0; i < tlen; i++) {
        unsigned char c = (unsigned char)utf8_text[i];
        if (c >= 32 && c < 127) clean[j++] = (char)c;
        else if (c == '\n' || c == '\r' || c == '\t') clean[j++] = ' ';
    }
    clean[j] = '\0';

    darray phone;
    xlate_string(clean, &phone);
    free(clean);

    std::vector<unsigned char> elms;
    holmes::phone_to_elm(phone.getData(), phone.getSize(), elms);

    if (elms.empty()) {
        int16_t *sil = (int16_t *)calloc(256, sizeof(int16_t));
        *out_pcm = sil;
        *out_samples = 256;
        *out_rate = sr;
        return 0;
    }

    klatt_global_t globals;
    memset(&globals, 0, sizeof(globals));
    globals.synthesis_model = CASCADE_PARALLEL;
    globals.samrate = sr;
    globals.FLPhz = 950;
    globals.BLPhz = 630;
    globals.nfcascade = 5;
    globals.glsource = glsrc;
    globals.f0_flutter = flutter;
    globals.quiet_flag = TRUE;
    /* Scale samples-per-frame inversely with rate so every element keeps full Holmes interpolation */
    long nspfr = (long)lroundf((sr * 0.010f) / rate);
    if (nspfr < 55) nspfr = 55;
    if (nspfr > 360) nspfr = 360;
    globals.nspfr = nspfr;
    parwave_init(&globals);

    std::vector<int16_t> pcm;
    pcm.reserve(elms.size() * (size_t)nspfr * 2);
    std::vector<int> frame_out((size_t)nspfr + 16);

    const holmes::Element *last_elm = &holmes::gElement[0];
    float f0_base = base_f0_hz10 * pitch;
    float f0_top = 1.12f * f0_base;
    float f0_decl = 0.35f;
    holmes::Slope stress_s, stress_e;
    int t_stress = 0, nt_stress = 0;

    size_t idx = 0;
    while (idx + 2 < elms.size()) {
        const holmes::Element *cur = &holmes::gElement[elms[idx++]];
        int dur = (int)elms[idx++];
        idx++; /* stress byte */

        if (cur->mRK == 31) {
            f0_top = 1.12f * f0_base;
        }

        if (dur > 0) {
            const holmes::Element *ne = (idx < elms.size()) ? &holmes::gElement[elms[idx]] : &holmes::gElement[0];
            holmes::Slope start[holmes::ELM_COUNT];
            holmes::Slope end[holmes::ELM_COUNT];

            if (cur->mRK > last_elm->mRK) holmes::set_trans(start, cur, last_elm, 0);
            else holmes::set_trans(start, last_elm, cur, 1);

            if (ne->mRK > cur->mRK) holmes::set_trans(end, ne, cur, 1);
            else holmes::set_trans(end, cur, ne, 0);

            for (int t = 0; t < dur; t++, t_stress++) {
                float base = f0_top * 0.80f;
                if (t_stress == nt_stress) {
                    size_t k = idx;
                    stress_s = stress_e;
                    t_stress = 0;
                    nt_stress = dur;
                    while (k + 2 < elms.size()) {
                        const holmes::Element *e = &holmes::gElement[elms[k++]];
                        int du = (int)elms[k++];
                        int s = (int)elms[k++];
                        if (s || (e->mFeat & holmes::ELM_FEATURE_VWL)) {
                            int d = 0;
                            stress_e.mValue = s ? ((float)s / 3.0f) : 0.1f;
                            do {
                                d += du;
                                if (k + 2 >= elms.size()) break;
                                e = &holmes::gElement[elms[k++]];
                                du = (int)elms[k++];
                                if (k >= elms.size()) break;
                            } while ((e->mFeat & holmes::ELM_FEATURE_VWL) && elms[k++] == s);
                            nt_stress += d / 2;
                            break;
                        }
                        nt_stress += du;
                    }
                    if (nt_stress < 1) nt_stress = 1;
                }

                float tp[holmes::ELM_COUNT];
                for (int p = 0; p < holmes::ELM_COUNT; p++) {
                    tp[p] = holmes::interpolate(&start[p], &end[p], cur->mInterpolator[p].mSteady, t, dur);
                }

                klatt_frame_t fr;
                memset(&fr, 0, sizeof(fr));

                float f0_val = base + (f0_top - base) * holmes::interpolate(&stress_s, &stress_e, 0.0f, t_stress, nt_stress);
                fr.F0hz10 = clamp_l((long)lroundf(f0_val), 500, 4500);

                fr.F1hz = clamp_l((long)lroundf(tp[holmes::ELM_F1] * formant_scale), 180, 1280);
                fr.B1hz = clamp_l((long)lroundf(tp[holmes::ELM_B1]), 40, 900);
                fr.F2hz = clamp_l((long)lroundf(tp[holmes::ELM_F2] * formant_scale), 550, 2950);
                fr.B2hz = clamp_l((long)lroundf(tp[holmes::ELM_B2]), 50, 1000);
                fr.F3hz = clamp_l((long)lroundf(tp[holmes::ELM_F3] * formant_scale), 1200, 4600);
                fr.B3hz = clamp_l((long)lroundf(tp[holmes::ELM_B3]), 60, 1000);
                fr.F4hz = clamp_l((long)lroundf(3300.0f * formant_scale), 2500, 4900);
                fr.B4hz = 250;
                fr.F5hz = clamp_l((long)lroundf(3750.0f * formant_scale), 2800, 4950);
                fr.B5hz = 300;
                fr.F6hz = 4900;
                fr.B6hz = 1000;

                fr.FNZhz = clamp_l((long)lroundf(tp[holmes::ELM_FN]), 248, 528);
                fr.BNZhz = 100;
                fr.FNPhz = 270;
                fr.BNPhz = 100;

                long av = clamp_l((long)lroundf(tp[holmes::ELM_AV]), 0, 68);
                long asp = clamp_l((long)lroundf(tp[holmes::ELM_ASP]), 0, 65);
                if (whisper_mode) {
                    fr.AVdb = 0;
                    fr.ASP = (av > 25) ? 54 : asp;
                } else {
                    fr.AVdb = av;
                    fr.ASP = asp;
                }

                fr.Kopen = 40;
                fr.Aturb = clamp_l((long)lroundf(tp[holmes::ELM_AVC]) + breathiness, 0, 70);
                fr.TLTdb = tilt_db;
                fr.AF = clamp_l((long)lroundf(tp[holmes::ELM_AF]), 0, 75);
                fr.Kskew = 0;

                fr.A1 = clamp_l((long)lroundf(tp[holmes::ELM_A1]) + AMP_ADJ, 0, 75);
                fr.B1phz = fr.B1hz;
                fr.A2 = clamp_l((long)lroundf(tp[holmes::ELM_A2]) + AMP_ADJ, 0, 75);
                fr.B2phz = fr.B2hz;
                fr.A3 = clamp_l((long)lroundf(tp[holmes::ELM_A3]) + AMP_ADJ, 0, 75);
                fr.B3phz = fr.B3hz;
                fr.A4 = clamp_l((long)lroundf(tp[holmes::ELM_A4]) + AMP_ADJ, 0, 75);
                fr.B4phz = 250;
                fr.A5 = clamp_l((long)lroundf(tp[holmes::ELM_A5]) + AMP_ADJ, 0, 75);
                fr.B5phz = 300;
                fr.A6 = clamp_l((long)lroundf(tp[holmes::ELM_A6]) + AMP_ADJ, 0, 75);
                fr.B6phz = 1000;
                fr.ANP = clamp_l((long)lroundf(tp[holmes::ELM_AN]), 0, 60);
                fr.AB = clamp_l((long)lroundf(tp[holmes::ELM_AB]) + AMP_ADJ, 0, 75);
                fr.AVpdb = 0;
                fr.Gain0 = 56;

                parwave(&globals, &fr, frame_out.data());
                for (long k = 0; k < globals.nspfr; k++) {
                    float v = (float)frame_out[k];
                    /* Gentle soft limiter above 28000 to prevent harsh digital clipping */
                    if (v > 28000.0f) v = 28000.0f + 4000.0f * tanhf((v - 28000.0f) / 6000.0f);
                    else if (v < -28000.0f) v = -28000.0f + 4000.0f * tanhf((v + 28000.0f) / 6000.0f);
                    int iv = (int)lroundf(v);
                    if (iv > 32767) iv = 32767;
                    if (iv < -32768) iv = -32768;
                    pcm.push_back((int16_t)iv);
                }

                f0_top -= f0_decl;
                if (f0_top < f0_base * 0.72f) f0_top = f0_base * 0.72f;
            }
        }
        last_elm = cur;
    }

    int out_n = (int)pcm.size();
    int16_t *res = (int16_t *)malloc((size_t)(out_n > 0 ? out_n : 256) * sizeof(int16_t));
    if (!res) return -1;
    memcpy(res, pcm.data(), (size_t)out_n * sizeof(int16_t));
    *out_pcm = res;
    *out_samples = out_n;
    *out_rate = sr;
    return 0;
}

VV_API void vv_free(int16_t *pcm) { free(pcm); }
VV_API void vv_close(void *handle) { free(handle); }

} /* extern "C" */
