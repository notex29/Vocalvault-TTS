#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "htts.hpp"

#ifdef _WIN32
#define AHO_EXPORT extern "C" __declspec(dllexport)
#else
#define AHO_EXPORT extern "C" __attribute__((visibility("default")))
#endif

typedef struct {
    HTTS *tts;
    char lang[16];
    char data_dir[1024];
} aho_handle_t;

AHO_EXPORT void *ahotts_museum_init(const char *data_dir, const char *lang) {
    if (!data_dir || !lang) return NULL;
    aho_handle_t *h = (aho_handle_t *)calloc(1, sizeof(aho_handle_t));
    if (!h) return NULL;
    strncpy(h->lang, lang, sizeof(h->lang) - 1);
    strncpy(h->data_dir, data_dir, sizeof(h->data_dir) - 1);

    HTTS *tts = new HTTS;
    tts->set("PthModel", "Pth1");
    tts->set("Method", "HTS");
    tts->set("Lang", lang);

    char dic_path[1200];
    snprintf(dic_path, sizeof(dic_path), "%s/dicts/%s_dicc", data_dir, lang);
    tts->set("HDicDBName", dic_path);

    if (!tts->create()) {
        delete tts;
        free(h);
        return NULL;
    }

    char voice_path[1200];
    snprintf(voice_path, sizeof(voice_path), "%s/voices/aholab_%s_female/", data_dir, lang);
    tts->set("voice_path", voice_path);
    h->tts = tts;
    return h;
}

AHO_EXPORT int ahotts_museum_synth(
    void *handle,
    const char *win1252_text,
    float speed,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!handle || !win1252_text || !out_pcm || !out_samples || !out_rate) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = 16000;
    if (!*win1252_text) return 0;

    aho_handle_t *h = (aho_handle_t *)handle;
    if (speed < 0.25f) speed = 0.25f;
    if (speed > 3.0f) speed = 3.0f;
    char sp_buf[16];
    snprintf(sp_buf, sizeof(sp_buf), "%.2f", speed);
    h->tts->set("r", sp_buf);

    int16_t *pcm = NULL;
    size_t total = 0;
    size_t cap = 0;

    if (h->tts->input_multilingual(win1252_text, h->lang, h->data_dir, 0)) {
        short *samples = NULL;
        int len = 0;
        while ((len = h->tts->output_multilingual(h->lang, &samples)) != -1) {
            if (len > 0 && samples) {
                size_t need = total + (size_t)len;
                if (need > cap) {
                    size_t ncap = cap ? cap * 2 : 32768;
                    while (ncap < need) ncap *= 2;
                    int16_t *np = (int16_t *)realloc(pcm, ncap * sizeof(int16_t));
                    if (!np) { free(samples); free(pcm); return -2; }
                    pcm = np;
                    cap = ncap;
                }
                memcpy(pcm + total, samples, (size_t)len * sizeof(int16_t));
                total += (size_t)len;
            }
            if (samples) free(samples);
        }
    }

    *out_pcm = pcm;
    *out_samples = (int)total;
    *out_rate = 16000;
    return 0;
}

AHO_EXPORT void ahotts_museum_free(int16_t *pcm) {
    free(pcm);
}

AHO_EXPORT void ahotts_museum_close(void *handle) {
    if (!handle) return;
    aho_handle_t *h = (aho_handle_t *)handle;
    if (h->tts) delete h->tts;
    free(h);
}
