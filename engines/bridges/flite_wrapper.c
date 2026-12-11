#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "flite.h"

#ifdef _WIN32
#define FLITE_EXPORT __declspec(dllexport)
#else
#define FLITE_EXPORT
#endif

extern cst_voice *register_cmu_us_kal16(const char *voxdir);
extern cst_voice *register_cmu_us_slt(const char *voxdir);
extern cst_voice *register_cmu_us_rms(const char *voxdir);
extern cst_voice *register_cmu_us_awb(const char *voxdir);

static cst_voice *g_voices[4] = {NULL, NULL, NULL, NULL};
static int g_initialized = 0;

FLITE_EXPORT int flite_museum_init(void) {
    if (g_initialized) return 0;
    flite_init();
    g_voices[0] = register_cmu_us_kal16(NULL);
    g_voices[1] = register_cmu_us_slt(NULL);
    g_voices[2] = register_cmu_us_rms(NULL);
    g_voices[3] = register_cmu_us_awb(NULL);
    g_initialized = 1;
    return 0;
}

FLITE_EXPORT int flite_museum_synth(
    int voice_id,
    const char *text,
    float duration_stretch,
    float f0_shift,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!g_initialized) flite_museum_init();
    if (!text || !out_pcm || !out_samples || !out_rate) return -1;
    if (voice_id < 0 || voice_id >= 4 || !g_voices[voice_id]) return -2;

    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = 16000;

    cst_voice *v = g_voices[voice_id];
    if (duration_stretch < 0.25f) duration_stretch = 0.25f;
    if (duration_stretch > 2.5f) duration_stretch = 2.5f;
    feat_set_float(v->features, "duration_stretch", duration_stretch);

    if (f0_shift < 0.5f) f0_shift = 0.5f;
    if (f0_shift > 2.0f) f0_shift = 2.0f;
    feat_set_float(v->features, "f0_shift", f0_shift);

    cst_wave *w = flite_text_to_wave(text, v);
    if (!w) return -3;

    int n = w->num_samples;
    int sr = w->sample_rate;
    if (n <= 0 || !w->samples) {
        delete_wave(w);
        return 0;
    }

    int16_t *pcm = (int16_t *)malloc((size_t)n * sizeof(int16_t));
    if (!pcm) {
        delete_wave(w);
        return -4;
    }
    memcpy(pcm, w->samples, (size_t)n * sizeof(int16_t));
    delete_wave(w);

    *out_pcm = pcm;
    *out_samples = n;
    *out_rate = sr;
    return 0;
}

FLITE_EXPORT void flite_museum_free(int16_t *pcm) {
    free(pcm);
}
