#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "dhvani_lib.h"

#ifdef _WIN32
#define DHV_EXPORT __declspec(dllexport)
#else
#define DHV_EXPORT __attribute__((visibility("default")))
#endif

extern char pathname[1024];

typedef struct {
    int16_t *data;
    size_t len;
    size_t cap;
} dhv_buf_t;

static dhv_buf_t *g_buf = NULL;
static dhvani_options *g_opts = NULL;

static int dhv_audio_cb(short *wav, int numsamples) {
    if (!g_buf || !wav || numsamples <= 0) return 0;
    size_t need = g_buf->len + (size_t)numsamples;
    if (need > g_buf->cap) {
        size_t ncap = g_buf->cap ? g_buf->cap * 2 : 32768;
        while (ncap < need) ncap *= 2;
        int16_t *np = (int16_t *)realloc(g_buf->data, ncap * sizeof(int16_t));
        if (!np) return 1;
        g_buf->data = np;
        g_buf->cap = ncap;
    }
    memcpy(g_buf->data + g_buf->len, wav, (size_t)numsamples * sizeof(int16_t));
    g_buf->len += (size_t)numsamples;
    return 0;
}

DHV_EXPORT int dhvani_museum_init(const char *db_dir) {
    if (!db_dir || !*db_dir) return -1;
    strncpy(pathname, db_dir, sizeof(pathname) - 1);
    pathname[sizeof(pathname) - 1] = '\0';
    size_t l = strlen(pathname);
    if (l > 0 && pathname[l - 1] != '/' && pathname[l - 1] != '\\' && l < sizeof(pathname) - 2) {
        pathname[l++] = '/';
        pathname[l] = '\0';
    }
    if (!g_opts) {
        g_opts = dhvani_init();
        if (!g_opts) return -2;
        dhvani_set_audio_callback(dhv_audio_cb, g_opts);
    }
    return 0;
}

DHV_EXPORT int dhvani_museum_synth(
    const char *utf8_text,
    int lang_id,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
) {
    if (!g_opts || !utf8_text || !out_pcm || !out_samples || !out_rate) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = 16000;
    if (!*utf8_text) return 0;

    dhv_buf_t buf = {NULL, 0, 0};
    g_buf = &buf;
    g_opts->language = (dhvani_Languages)lang_id;
    g_opts->speech_to_file = 0;
    g_opts->isPhonetic = 0;

    size_t tlen = strlen(utf8_text);
    char *copy = (char *)calloc(tlen + 8, 1);
    if (copy) memcpy(copy, utf8_text, tlen);
    if (!copy) { g_buf = NULL; return -2; }
    dhvani_say(copy, g_opts);
    free(copy);
    g_buf = NULL;

    *out_pcm = buf.data;
    *out_samples = (int)buf.len;
    *out_rate = 16000;
    return 0;
}

DHV_EXPORT void dhvani_museum_free(int16_t *pcm) {
    free(pcm);
}

DHV_EXPORT void dhvani_museum_close(void) {
    if (g_opts) {
        dhvani_close();
        g_opts = NULL;
    }
}

/* Stubs for alsa_player.h symbols (never called when audio_callback_fn is set) */
void *alsa_init(void) { return NULL; }
void *alsa_close(void) { return NULL; }
int alsa_play(void *a, short *b, int c) { (void)a; (void)b; (void)c; return 0; }
