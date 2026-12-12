/*
 * VocalVault vv_abi_v1 Plugin: SoLoud Klatt Speech Synthesizer (2013)
 * Upstream: https://github.com/jarikomppa/soloud (Public Domain / CC0 + ZLib)
 * Author: Jari Komppa (based on public-domain rsynth Klatt engine)
 */

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "vv_engine_abi.h"
#include "darray.h"
#include "klatt.h"
#include "tts.h"

struct SoLoudHandle {
    int initialized;
};

static void append_pcm(int16_t **buf, int *len, int *cap, const short *src, int n) {
    if (n <= 0) return;
    if (*len + n > *cap) {
        int ncap = (*cap == 0) ? 8192 : *cap * 2;
        while (ncap < *len + n) ncap *= 2;
        int16_t *nb = (int16_t *)realloc(*buf, (size_t)ncap * sizeof(int16_t));
        if (!nb) return;
        *buf = nb;
        *cap = ncap;
    }
    memcpy(*buf + *len, src, (size_t)n * sizeof(int16_t));
    *len += n;
}

extern "C" {

VV_API void *vv_init(const char *data_dir) {
    (void)data_dir;
    SoLoudHandle *h = (SoLoudHandle *)calloc(1, sizeof(SoLoudHandle));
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
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = 11025;

    int waveform = KW_SAW;
    int base_freq = 1330;
    float base_decl = 0.5f;

    if (voice_key) {
        if (strcmp(voice_key, "saw") == 0) {
            waveform = KW_SAW;
            base_freq = 1330;
        } else if (strcmp(voice_key, "triangle") == 0) {
            waveform = KW_TRIANGLE;
            base_freq = 1450;
        } else if (strcmp(voice_key, "sin") == 0) {
            waveform = KW_SIN;
            base_freq = 1550;
        } else if (strcmp(voice_key, "square") == 0) {
            waveform = KW_SQUARE;
            base_freq = 1250;
        } else if (strcmp(voice_key, "pulse") == 0) {
            waveform = KW_PULSE;
            base_freq = 1180;
        } else if (strcmp(voice_key, "noise") == 0) {
            waveform = KW_NOISE;
            base_freq = 1330;
        } else if (strcmp(voice_key, "warble") == 0) {
            waveform = KW_WARBLE;
            base_freq = 1200;
            base_decl = 0.1f;
        }
    }

    if (rate < 0.4f) rate = 0.4f;
    if (rate > 3.0f) rate = 3.0f;
    if (pitch < 0.4f) pitch = 0.4f;
    if (pitch > 2.2f) pitch = 2.2f;

    int freq = (int)lroundf((float)base_freq * pitch);
    if (freq < 500) freq = 500;
    if (freq > 3200) freq = 3200;

    float speed = 10.0f / rate;
    if (speed < 3.0f) speed = 3.0f;
    if (speed > 25.0f) speed = 25.0f;

    /* Clean UTF-8 to printable ASCII */
    size_t tlen = strlen(utf8_text);
    char *clean = (char *)malloc(tlen + 4);
    if (!clean) return -1;
    size_t j = 0;
    for (size_t i = 0; i < tlen; i++) {
        unsigned char c = (unsigned char)utf8_text[i];
        if (c >= 32 && c < 127) {
            clean[j++] = (char)c;
        } else if (c == '\n' || c == '\r' || c == '\t') {
            clean[j++] = ' ';
        }
    }
    clean[j] = '\0';

    darray phone;
    xlate_string(clean, &phone);
    free(clean);

    darray element;
    klatt::phone_to_elm(phone.getData(), phone.getSize(), &element);

    int16_t *pcm = NULL;
    int len = 0;
    int cap = 0;

    if (element.getSize() > 0) {
        klatt synth;
        synth.init(freq, speed, base_decl, waveform);
        synth.initsynth(element.getSize(), (unsigned char *)element.getData());

        int buf_sz = synth.mNspFr * 100;
        if (buf_sz < 4096) buf_sz = 4096;
        short *tmp = (short *)malloc((size_t)buf_sz * sizeof(short));
        if (tmp) {
            int safety = 0;
            while (safety++ < 50000) {
                int got = synth.synth(synth.mNspFr, tmp);
                if (got < 0) break;
                if (got > 0) {
                    append_pcm(&pcm, &len, &cap, tmp, got);
                }
            }
            free(tmp);
        }
    }

    if (!pcm || len == 0) {
        pcm = (int16_t *)calloc(256, sizeof(int16_t));
        len = 256;
    }

    *out_pcm = pcm;
    *out_samples = len;
    *out_rate = 11025;
    return 0;
}

VV_API void vv_free(int16_t *pcm) {
    free(pcm);
}

VV_API void vv_close(void *handle) {
    free(handle);
}

} /* extern "C" */
