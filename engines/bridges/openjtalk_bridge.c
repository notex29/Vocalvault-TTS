/*
 * openjtalk_bridge.c - Clean C DLL bridge for Open JTalk 1.11 + hts_engine_API
 * Modified BSD License.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "mecab.h"
#include "njd.h"
#include "jpcommon.h"
#include "HTS_engine.h"
#include "text2mecab.h"
#include "mecab2njd.h"
#include "njd_set_pronunciation.h"
#include "njd_set_digit.h"
#include "njd_set_accent_phrase.h"
#include "njd_set_accent_type.h"
#include "njd_set_unvoiced_vowel.h"
#include "njd_set_long_vowel.h"
#include "njd2jpcommon.h"

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif

typedef struct {
    Mecab mecab;
    NJD njd;
    JPCommon jpcommon;
    HTS_Engine engine;
    double default_alpha;
} OJTalkHandle;

EXPORT void *ojtalk_init(const char *dic_dir, const char *voice_path) {
    if (!dic_dir || !voice_path) return NULL;
    OJTalkHandle *h = (OJTalkHandle *)calloc(1, sizeof(OJTalkHandle));
    if (!h) return NULL;

    Mecab_initialize(&h->mecab);
    NJD_initialize(&h->njd);
    JPCommon_initialize(&h->jpcommon);
    HTS_Engine_initialize(&h->engine);

    if (Mecab_load(&h->mecab, dic_dir) != TRUE) {
        HTS_Engine_clear(&h->engine);
        JPCommon_clear(&h->jpcommon);
        NJD_clear(&h->njd);
        Mecab_clear(&h->mecab);
        free(h);
        return NULL;
    }

    char *voices[1] = { (char *)voice_path };
    if (HTS_Engine_load(&h->engine, voices, 1) != TRUE) {
        HTS_Engine_clear(&h->engine);
        JPCommon_clear(&h->jpcommon);
        NJD_clear(&h->njd);
        Mecab_clear(&h->mecab);
        free(h);
        return NULL;
    }

    h->default_alpha = HTS_Engine_get_alpha(&h->engine);
    HTS_Engine_set_audio_buff_size(&h->engine, 0);
    /* Disable iterative Global Variance (GV) on MCP (0) and LF0 (1):
     * cuts synthesis latency significantly and eliminates the wild LF0 vibrato/warble. */
    HTS_Engine_set_gv_weight(&h->engine, 0, 1.0);
    HTS_Engine_set_gv_weight(&h->engine, 1, 0.3);
    HTS_Engine_set_beta(&h->engine, 0.0);
    return (void *)h;
}

EXPORT int16_t *ojtalk_synth(
    void *handle,
    const char *utf8_text,
    double speed,
    double half_tone,
    double alpha,
    int *out_samples,
    int *out_rate
) {
    if (out_samples) *out_samples = 0;
    if (out_rate) *out_rate = 48000;
    if (!handle || !utf8_text || !*utf8_text) return NULL;

    OJTalkHandle *h = (OJTalkHandle *)handle;

    if (speed < 0.25) speed = 0.25;
    if (speed > 4.0) speed = 4.0;
    HTS_Engine_set_speed(&h->engine, speed);
    HTS_Engine_add_half_tone(&h->engine, half_tone);
    if (alpha > 0.0 && alpha < 1.0) {
        HTS_Engine_set_alpha(&h->engine, alpha);
    } else {
        HTS_Engine_set_alpha(&h->engine, h->default_alpha);
    }

    char buff[16384];
    text2mecab(buff, utf8_text);
    Mecab_analysis(&h->mecab, buff);
    mecab2njd(&h->njd, Mecab_get_feature(&h->mecab), Mecab_get_size(&h->mecab));
    njd_set_pronunciation(&h->njd);
    njd_set_digit(&h->njd);
    njd_set_accent_phrase(&h->njd);
    njd_set_accent_type(&h->njd);
    njd_set_unvoiced_vowel(&h->njd);
    njd_set_long_vowel(&h->njd);
    njd2jpcommon(&h->jpcommon, &h->njd);
    JPCommon_make_label(&h->jpcommon);

    int16_t *pcm = NULL;
    int nsamples = 0;
    if (out_rate) *out_rate = (int)HTS_Engine_get_sampling_frequency(&h->engine);

    if (JPCommon_get_label_size(&h->jpcommon) > 2) {
        if (HTS_Engine_synthesize_from_strings(
                &h->engine,
                JPCommon_get_label_feature(&h->jpcommon),
                JPCommon_get_label_size(&h->jpcommon)) == TRUE) {
            nsamples = (int)HTS_Engine_get_nsamples(&h->engine);
            if (nsamples > 0) {
                int sr_hz = (int)HTS_Engine_get_sampling_frequency(&h->engine);
                if (sr_hz <= 0) sr_hz = 48000;
                /* Trim dead leading/trailing HTS sil frames down to 15ms lead / 20ms tail */
                int first = 0, last = nsamples - 1;
                while (first < nsamples) {
                    double x = HTS_Engine_get_generated_speech(&h->engine, (size_t)first);
                    if (x > 80.0 || x < -80.0) break;
                    first++;
                }
                while (last > first) {
                    double x = HTS_Engine_get_generated_speech(&h->engine, (size_t)last);
                    if (x > 80.0 || x < -80.0) break;
                    last--;
                }
                if (first < last) {
                    int lead = sr_hz * 15 / 1000;
                    int tail = sr_hz * 20 / 1000;
                    int start = (first > lead) ? (first - lead) : 0;
                    int stop = (last + tail < nsamples) ? (last + tail) : nsamples;
                    int trimmed = stop - start;
                    pcm = (int16_t *)malloc((size_t)trimmed * sizeof(int16_t));
                    if (pcm) {
                        int fade = sr_hz * 5 / 1000;
                        for (int i = 0; i < trimmed; i++) {
                            double x = HTS_Engine_get_generated_speech(&h->engine, (size_t)(start + i));
                            if (i < fade) x *= (double)i / (double)fade;
                            else if (i >= trimmed - fade) x *= (double)(trimmed - 1 - i) / (double)fade;
                            if (x > 32767.0) x = 32767.0;
                            else if (x < -32768.0) x = -32768.0;
                            pcm[i] = (int16_t)x;
                        }
                        if (out_samples) *out_samples = trimmed;
                    }
                }
            }
        }
        HTS_Engine_refresh(&h->engine);
    }

    JPCommon_refresh(&h->jpcommon);
    NJD_refresh(&h->njd);
    Mecab_refresh(&h->mecab);
    return pcm;
}

EXPORT void ojtalk_free_audio(int16_t *buf) {
    if (buf) free(buf);
}

EXPORT void ojtalk_close(void *handle) {
    if (!handle) return;
    OJTalkHandle *h = (OJTalkHandle *)handle;
    HTS_Engine_clear(&h->engine);
    JPCommon_clear(&h->jpcommon);
    NJD_clear(&h->njd);
    Mecab_clear(&h->mecab);
    free(h);
}
