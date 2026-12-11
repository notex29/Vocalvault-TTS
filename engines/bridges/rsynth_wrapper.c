#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "rsynth.h"
#include "say.h"
#include "lang.h"
#include "english.h"
#include "deutsch.h"

#ifdef _WIN32
#define RSYNTH_EXPORT __declspec(dllexport)
#else
#define RSYNTH_EXPORT
#endif

#define RSYNTH_SAMPLE_RATE 22050

lang_t *lang = &English;

typedef struct {
    int16_t *data;
    size_t len;
    size_t cap;
} pcm_buf_t;

static int g_elements_tuned = 0;

/*
 * Classic 1994 RSynth Elements.def came from an 8 kHz Holmes/JSRU table
 * where parallel formants a5, a6, and ab were left at 0 dB, making /s/
 * (a2=25.5, a3=17.6, a4=26.2) acoustically almost identical to /th/
 * (a2=23.8, a3=17.6, a4=8.8). At 22050 Hz, populating F5/F6/bypass
 * restores proper Klatt alveolar sibilance for /s/ and /z/.
 */
static void tune_rsynth_sibilants(void) {
    if (g_elements_tuned) return;
    g_elements_tuned = 1;
    for (unsigned i = 0; i < num_Elements; i++) {
        const char *nm = Elements[i].name;
        if (!nm) continue;
        if (strcmp(nm, "S") == 0) {
            Elements[i].p[a2].stdy = 0.0f;
            Elements[i].p[a3].stdy = 4.0f;
            Elements[i].p[a4].stdy = 20.0f;
            Elements[i].p[a5].stdy = 30.0f;
            Elements[i].p[a6].stdy = 40.0f;
            Elements[i].p[ab].stdy = 9.0f;
            Elements[i].p[asp].stdy = 0.0f;
        } else if (strcmp(nm, "Z") == 0) {
            Elements[i].p[a2].stdy = 0.0f;
            Elements[i].p[a3].stdy = 4.0f;
            Elements[i].p[a4].stdy = 18.0f;
            Elements[i].p[a5].stdy = 27.0f;
            Elements[i].p[a6].stdy = 36.0f;
            Elements[i].p[ab].stdy = 7.0f;
        } else if (strcmp(nm, "SH") == 0 || strcmp(nm, "CH") == 0) {
            Elements[i].p[a4].stdy = 24.0f;
            Elements[i].p[a5].stdy = 18.0f;
        }
    }
}

static void *museum_save_sample(void *user_data, float sample, unsigned nsamp, rsynth_t *rsynth) {
    (void)nsamp; (void)rsynth;
    pcm_buf_t *buf = (pcm_buf_t *)user_data;
    if (buf->len >= buf->cap) {
        size_t new_cap = buf->cap ? buf->cap * 2 : 32768;
        int16_t *nd = (int16_t *)realloc(buf->data, new_cap * sizeof(int16_t));
        if (!nd) return user_data;
        buf->data = nd;
        buf->cap = new_cap;
    }
    long v = (long)sample;
    if (v > 32767) v = 32767;
    if (v < -32767) v = -32767;
    buf->data[buf->len++] = (int16_t)v;
    return user_data;
}

static void *museum_flush_samples(void *user_data, unsigned nsamp, rsynth_t *rsynth) {
    (void)nsamp; (void)rsynth;
    return user_data;
}

RSYNTH_EXPORT int rsynth_museum_synth(
    const char *text,
    int lang_id,
    float f0_hz,
    float speed,
    int monotone,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!text || !out_pcm || !out_samples || !out_rate) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = RSYNTH_SAMPLE_RATE;

    tune_rsynth_sibilants();

    lang = (lang_id == 1) ? &Deutsch : &English;
    lang->lookup = NULL;

    if (f0_hz < 50.0f) f0_hz = 50.0f;
    if (f0_hz > 350.0f) f0_hz = 350.0f;
    if (speed < 0.25f) speed = 0.25f;
    if (speed > 3.0f) speed = 3.0f;

    pcm_buf_t buf = {NULL, 0, 0};
    speaker_t *spk = rsynth_speaker(f0_hz, 57.0f, Elements);
    spk->F5hz = 4700;
    spk->B5phz = 600;
    spk->F6hz = 5600;
    spk->B6phz = 900;

    rsynth_t *rs = rsynth_init(RSYNTH_SAMPLE_RATE, 10.0f, spk, museum_save_sample, museum_flush_samples, &buf);
    if (!rs) {
        free(buf.data);
        return -2;
    }
    rs->speed = speed;
    rs->smooth = 0.72f;
    if (monotone) {
        rs->flags |= RSYNTH_MONOTONE;
    }

    char *copy = strdup(text);
    if (copy) {
        say_string(rs, copy);
        free(copy);
    }
    rsynth_term(rs);

    *out_pcm = buf.data;
    *out_samples = (int)buf.len;
    *out_rate = RSYNTH_SAMPLE_RATE;
    return 0;
}

RSYNTH_EXPORT void rsynth_museum_free(int16_t *pcm) {
    free(pcm);
}
