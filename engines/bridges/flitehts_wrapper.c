/*
 * flitehts_wrapper.c -- Self-contained 64-bit C wrapper for
 * Flite+hts_engine (2008-2014 Nagoya Institute of Technology, BSD-3-Clause)
 * HMM statistical parametric speech synthesizer.
 */

#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#define FHTS_EXPORT __declspec(dllexport)
#else
#define FHTS_EXPORT
#endif

#include "flite_hts_engine.c"

static Flite_HTS_Engine g_fhts;
static int g_fhts_loaded = 0;

FHTS_EXPORT int flitehts_init(const char *voice_path) {
    if (!voice_path) return -1;
    if (g_fhts_loaded) {
        Flite_HTS_Engine_clear(&g_fhts);
        g_fhts_loaded = 0;
    }
    Flite_HTS_Engine_initialize(&g_fhts);
    if (Flite_HTS_Engine_load(&g_fhts, voice_path) != TRUE) {
        Flite_HTS_Engine_clear(&g_fhts);
        return -2;
    }
    g_fhts_loaded = 1;
    return 0;
}

FHTS_EXPORT int flitehts_synth(
    const char *text,
    double speed,
    double half_tone,
    double alpha,
    double beta,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!g_fhts_loaded || !text || !out_pcm || !out_samples || !out_rate) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = (int)HTS_Engine_get_sampling_frequency(&g_fhts.engine);

    if (speed < 0.3) speed = 0.3;
    if (speed > 3.5) speed = 3.5;
    if (half_tone < -18.0) half_tone = -18.0;
    if (half_tone > 18.0) half_tone = 18.0;
    if (alpha < 0.25) alpha = 0.25;
    if (alpha > 0.78) alpha = 0.78;
    if (beta < 0.0) beta = 0.0;
    if (beta > 0.8) beta = 0.8;

    Flite_HTS_Engine_set_speed(&g_fhts, speed);
    Flite_HTS_Engine_add_half_tone(&g_fhts, half_tone);
    Flite_HTS_Engine_set_alpha(&g_fhts, alpha);
    Flite_HTS_Engine_set_beta(&g_fhts, beta);

    cst_voice *v = REGISTER_VOX(NULL);
    if (!v) return -2;
    cst_utterance *u = flite_synth_text(text, v);
    if (!u) {
        UNREGISTER_VOX(v);
        return -3;
    }

    int label_size = 0;
    cst_item *s = NULL;
    for (s = relation_head(utt_relation(u, "Segment")); s; s = item_next(s)) {
        label_size++;
    }
    if (label_size <= 0) {
        delete_utterance(u);
        UNREGISTER_VOX(v);
        return 0;
    }

    char **label_data = (char **)calloc((size_t)label_size, sizeof(char *));
    if (!label_data) {
        delete_utterance(u);
        UNREGISTER_VOX(v);
        return -4;
    }

    int i = 0;
    for (s = relation_head(utt_relation(u, "Segment")); s; s = item_next(s), i++) {
        label_data[i] = (char *)calloc(MAXBUFLEN, sizeof(char));
        if (label_data[i]) {
            Flite_HTS_Engine_create_label(&g_fhts, s, label_data[i]);
        }
    }

    HTS_Engine_synthesize_from_strings(&g_fhts.engine, label_data, (size_t)label_size);

    size_t nsamp = HTS_Engine_get_nsamples(&g_fhts.engine);
    int sr = (int)HTS_Engine_get_sampling_frequency(&g_fhts.engine);

    if (nsamp > 0) {
        int sr_hz = (sr > 0) ? sr : 48000;
        size_t first = 0, last = nsamp - 1;
        while (first < nsamp) {
            double x = HTS_Engine_get_generated_speech(&g_fhts.engine, first);
            if (x > 80.0 || x < -80.0) break;
            first++;
        }
        while (last > first) {
            double x = HTS_Engine_get_generated_speech(&g_fhts.engine, last);
            if (x > 80.0 || x < -80.0) break;
            last--;
        }
        if (first < last) {
            size_t lead = (size_t)(sr_hz * 15 / 1000);
            size_t tail = (size_t)(sr_hz * 20 / 1000);
            size_t start = (first > lead) ? (first - lead) : 0;
            size_t stop = (last + tail < nsamp) ? (last + tail) : nsamp;
            size_t trimmed = stop - start;
            int16_t *pcm = (int16_t *)malloc(trimmed * sizeof(int16_t));
            if (pcm) {
                size_t fade = (size_t)(sr_hz * 5 / 1000);
                for (size_t k = 0; k < trimmed; k++) {
                    double x = HTS_Engine_get_generated_speech(&g_fhts.engine, start + k);
                    if (k < fade) x *= (double)k / (double)fade;
                    else if (k >= trimmed - fade) x *= (double)(trimmed - 1 - k) / (double)fade;
                    if (x > 32767.0) x = 32767.0;
                    else if (x < -32768.0) x = -32768.0;
                    pcm[k] = (int16_t)x;
                }
                *out_pcm = pcm;
                *out_samples = (int)trimmed;
                *out_rate = sr_hz;
            }
        }
    }

    HTS_Engine_refresh(&g_fhts.engine);
    for (i = 0; i < label_size; i++) free(label_data[i]);
    free(label_data);
    delete_utterance(u);
    UNREGISTER_VOX(v);
    return 0;
}

FHTS_EXPORT void flitehts_free(int16_t *pcm) {
    free(pcm);
}

FHTS_EXPORT void flitehts_close(void) {
    if (g_fhts_loaded) {
        Flite_HTS_Engine_clear(&g_fhts);
        g_fhts_loaded = 0;
    }
}
