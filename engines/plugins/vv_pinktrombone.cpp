/*
 * VocalVault vv_abi_v1 Plugin: Pink Trombone Articulatory Vocal Tract (2017)
 * Vocal Tract DSP: https://github.com/cutelabnyc/pink-trombone-cpp (MIT, after Neil Thapen)
 * English Rules:   Public Domain NRL-1976 / SoLoud tts.cpp (CC0 / Public Domain)
 */

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "vv_engine_abi.h"
#include "darray.h"
#include "tts.h"

#include "Biquad.hpp"
#include "Glottis.hpp"
#include "Tract.hpp"
#include "WhiteNoise.hpp"

struct PtHandle {
    int initialized;
};

struct ArtTarget {
    float tongue_idx;   /* 12.0 (back) .. 29.0 (front) */
    float tongue_diam;  /* 2.0 (close) .. 3.5 (open) */
    float const_idx;    /* constriction index 0..43 (0 = none) */
    float const_diam;   /* constriction diameter (0 = closure, 0.35 = fricative, 3.0 = open) */
    float fric;         /* fricative intensity 0..1 */
    float tenseness;    /* glottal tenseness (0 = unvoiced/whisper, 0.65 = voiced) */
    float dur_ms;       /* phoneme duration in ms */
    float voiced;       /* 1.0 = voiced, 0.0 = unvoiced */
};

static ArtTarget phoneme_to_art(char c) {
    ArtTarget t = {20.0f, 2.7f, 0.0f, 3.0f, 0.0f, 0.65f, 75.0f, 1.0f};
    switch (c) {
        case ' ': t = {20.0f, 2.7f, 0.0f, 3.0f, 0.0f, 0.0f, 85.0f, 0.0f}; break;
        /* Vowels (anatomical Pink Trombone tongue index & diameter) */
        case 'i': t = {27.5f, 2.10f, 0.0f, 3.0f, 0.0f, 0.68f, 95.0f, 1.0f}; break; /* /i:/ beat */
        case 'I': t = {25.0f, 2.35f, 0.0f, 3.0f, 0.0f, 0.66f, 75.0f, 1.0f}; break; /* /I/ bit */
        case 'e': t = {24.0f, 2.70f, 0.0f, 3.0f, 0.0f, 0.66f, 85.0f, 1.0f}; break; /* /E/ bet */
        case '&': t = {22.5f, 3.25f, 0.0f, 3.0f, 0.0f, 0.68f, 95.0f, 1.0f}; break; /* /ae/ bat */
        case 'a': case '0': t = {14.0f, 3.35f, 0.0f, 3.0f, 0.0f, 0.68f, 95.0f, 1.0f}; break; /* /a/ father */
        case 'O': t = {13.5f, 2.85f, 0.0f, 3.0f, 0.0f, 0.68f, 95.0f, 1.0f}; break; /* /O/ law */
        case 'o': t = {14.5f, 2.45f, 41.0f, 1.6f, 0.0f, 0.68f, 95.0f, 1.0f}; break; /* /o/ go */
        case 'u': t = {15.5f, 2.10f, 42.0f, 1.3f, 0.0f, 0.68f, 95.0f, 1.0f}; break; /* /u/ boot */
        case 'U': t = {17.0f, 2.35f, 41.0f, 1.7f, 0.0f, 0.66f, 75.0f, 1.0f}; break; /* /U/ book */
        case 'V': t = {17.5f, 2.95f, 0.0f, 3.0f, 0.0f, 0.66f, 80.0f, 1.0f}; break; /* /V/ but */
        case '@': t = {20.0f, 2.70f, 0.0f, 3.0f, 0.0f, 0.62f, 55.0f, 1.0f}; break; /* schwa */
        case '3': t = {21.0f, 2.30f, 29.0f, 1.3f, 0.0f, 0.66f, 95.0f, 1.0f}; break; /* /3r/ bird */
        /* Approximants */
        case 'r': t = {20.0f, 2.30f, 30.0f, 1.2f, 0.0f, 0.64f, 65.0f, 1.0f}; break;
        case 'l': t = {22.0f, 2.40f, 34.0f, 1.1f, 0.0f, 0.64f, 65.0f, 1.0f}; break;
        case 'w': t = {15.0f, 2.15f, 42.0f, 0.9f, 0.0f, 0.64f, 65.0f, 1.0f}; break;
        case 'j': t = {28.0f, 2.05f, 27.0f, 1.0f, 0.0f, 0.64f, 60.0f, 1.0f}; break;
        /* Nasals */
        case 'm': t = {20.0f, 2.60f, 41.5f, 0.0f, 0.0f, 0.62f, 70.0f, 1.0f}; break;
        case 'n': t = {22.0f, 2.50f, 35.0f, 0.0f, 0.0f, 0.62f, 65.0f, 1.0f}; break;
        case 'N': t = {16.0f, 2.20f, 21.0f, 0.0f, 0.0f, 0.62f, 70.0f, 1.0f}; break;
        /* Voiced stops */
        case 'b': t = {20.0f, 2.60f, 41.5f, 0.0f, 0.25f, 0.55f, 55.0f, 1.0f}; break;
        case 'd': t = {23.0f, 2.50f, 35.5f, 0.0f, 0.25f, 0.55f, 55.0f, 1.0f}; break;
        case 'g': t = {17.0f, 2.20f, 21.5f, 0.0f, 0.25f, 0.55f, 55.0f, 1.0f}; break;
        /* Unvoiced stops */
        case 'p': t = {20.0f, 2.60f, 41.5f, 0.0f, 0.45f, 0.05f, 60.0f, 0.0f}; break;
        case 't': t = {23.0f, 2.50f, 35.5f, 0.0f, 0.55f, 0.05f, 60.0f, 0.0f}; break;
        case 'k': t = {17.0f, 2.20f, 21.5f, 0.0f, 0.50f, 0.05f, 60.0f, 0.0f}; break;
        /* Fricatives */
        case 'h': t = {20.0f, 2.80f, 12.0f, 0.9f, 0.65f, 0.10f, 60.0f, 0.0f}; break;
        case 'f': t = {20.0f, 2.60f, 40.5f, 0.40f, 0.85f, 0.05f, 75.0f, 0.0f}; break;
        case 'v': t = {20.0f, 2.60f, 40.5f, 0.45f, 0.65f, 0.55f, 65.0f, 1.0f}; break;
        case 'T': t = {24.0f, 2.50f, 38.0f, 0.40f, 0.80f, 0.05f, 75.0f, 0.0f}; break;
        case 'D': t = {24.0f, 2.50f, 38.0f, 0.45f, 0.60f, 0.55f, 60.0f, 1.0f}; break;
        case 's': t = {25.0f, 2.30f, 35.5f, 0.35f, 0.95f, 0.05f, 80.0f, 0.0f}; break;
        case 'z': t = {25.0f, 2.30f, 35.5f, 0.40f, 0.70f, 0.55f, 70.0f, 1.0f}; break;
        case 'S': t = {24.0f, 2.25f, 31.5f, 0.38f, 0.95f, 0.05f, 80.0f, 0.0f}; break;
        case 'Z': t = {24.0f, 2.25f, 31.5f, 0.42f, 0.70f, 0.55f, 70.0f, 1.0f}; break;
        default:  t = {20.0f, 2.70f, 0.0f, 3.0f, 0.0f, 0.0f, 40.0f, 0.0f}; break;
    }
    return t;
}

extern "C" {

VV_API void *vv_init(const char *data_dir) {
    (void)data_dir;
    PtHandle *h = (PtHandle *)calloc(1, sizeof(PtHandle));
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
    const int sr = 44100;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = sr;

    float base_f0 = 135.0f;
    int tract_n = 44;
    int whisper_mode = 0;

    if (voice_key) {
        if (strcmp(voice_key, "deep") == 0) {
            base_f0 = 92.0f;
            tract_n = 50;
        } else if (strcmp(voice_key, "soprano") == 0) {
            base_f0 = 225.0f;
            tract_n = 36;
        } else if (strcmp(voice_key, "whisper") == 0) {
            base_f0 = 140.0f;
            tract_n = 44;
            whisper_mode = 1;
        }
    }

    if (rate < 0.4f) rate = 0.4f;
    if (rate > 2.5f) rate = 2.5f;
    if (pitch < 0.45f) pitch = 0.45f;
    if (pitch > 2.0f) pitch = 2.0f;

    float f0_base = base_f0 * pitch;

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

    int plen = phone.getSize();
    const char *pdata = phone.getData();

    if (plen <= 0) {
        int16_t *sil = (int16_t *)calloc(256, sizeof(int16_t));
        *out_pcm = sil;
        *out_samples = 256;
        *out_rate = sr;
        return 0;
    }

    /* Initialize Pink Trombone vocal tract + glottis */
    const int block_sz = 256;
    t_tractProps props;
    initializeTractProps(&props, tract_n);
    Tract tract((sample_t)sr, (sample_t)block_sz, &props);
    Glottis glottis((double)sr);
    WhiteNoise wnoise((long)(sr * 2));
    Biquad asp_filt((sample_t)sr);
    asp_filt.setFrequency(500.0f);
    asp_filt.setQ(0.5f);
    Biquad fric_filt((sample_t)sr);
    fric_filt.setFrequency(1000.0f);
    fric_filt.setQ(0.5f);

    float scale = (float)tract_n / 44.0f;
    std::vector<int16_t> pcm;
    pcm.reserve((size_t)(plen * (sr * 0.08)));

    for (int idx = 0; idx < plen; idx++) {
        ArtTarget art = phoneme_to_art(pdata[idx]);
        float frac = (plen > 1) ? ((float)idx / (float)(plen - 1)) : 0.0f;
        float cur_f0 = f0_base * (1.06f - 0.14f * frac);

        float tens = whisper_mode ? (art.voiced > 0.5f ? 0.12f : 0.04f) : art.tenseness;
        glottis.setTargetFrequency(cur_f0);
        glottis.setTargetTenseness(tens);

        tract.setRestDiameter(art.tongue_idx * scale, art.tongue_diam);
        if (art.const_idx > 0.5f) {
            tract.setConstriction(art.const_idx * scale, art.const_diam, art.fric);
        } else {
            tract.setConstriction(0.0f, 3.0f, 0.0f);
        }

        int total_samps = (int)lroundf((art.dur_ms / 1000.0f / rate) * (float)sr);
        if (total_samps < block_sz) total_samps = block_sz;
        int nblocks = (total_samps + block_sz - 1) / block_sz;

        for (int b = 0; b < nblocks; b++) {
            for (int k = 0; k < block_sz; k++) {
                sample_t lambda1 = (sample_t)k / (sample_t)block_sz;
                sample_t lambda2 = ((sample_t)k + 0.5f) / (sample_t)block_sz;
                sample_t raw_n = wnoise.runStep();
                sample_t asp_n = asp_filt.runStep(raw_n);
                sample_t fric_n = fric_filt.runStep(raw_n);

                sample_t glot = glottis.runStep(lambda1, asp_n);
                sample_t out_s = 0.0f;
                tract.runStep(glot, fric_n, lambda1, glottis.getNoiseModulator());
                out_s += tract.lipOutput + tract.noseOutput;
                tract.runStep(glot, fric_n, lambda2, glottis.getNoiseModulator());
                out_s += tract.lipOutput + tract.noseOutput;
                out_s *= 0.25f;

                if (art.voiced < 0.5f && art.fric < 0.05f) {
                    out_s *= 0.05f; /* quiet pause */
                }
                float gain = whisper_mode ? 28000.0f : 18000.0f;
                int v = (int)lroundf(out_s * gain);
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                pcm.push_back((int16_t)v);
            }
            glottis.finishBlock();
            tract.finishBlock();
        }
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
