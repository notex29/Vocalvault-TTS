#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include "sam.h"
#include "reciter.h"

#ifdef _WIN32
#define SAM_EXPORT __declspec(dllexport)
#else
#define SAM_EXPORT
#endif

/* External global in sam.c that needs clean reset if needed */
int debug = 0;

SAM_EXPORT int sam_synthesize(
    const char *text,
    unsigned char speed,
    unsigned char pitch,
    unsigned char mouth,
    unsigned char throat,
    int16_t **out_pcm,
    int *out_samples
) {
    if (!text || !out_pcm || !out_samples) return -1;
    *out_pcm = NULL;
    *out_samples = 0;

    unsigned char input[256];
    memset(input, 0, sizeof(input));

    /* Copy and sanitize up to 200 ASCII chars for SAM's reciter */
    size_t len = strlen(text);
    if (len > 200) len = 200;
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c >= 32 && c < 127) {
            input[j++] = (unsigned char)toupper(c);
        } else if (c == '\n' || c == '\r' || c == '\t') {
            input[j++] = ' ';
        }
    }
    if (j == 0) return 0;
    input[j++] = '[';
    input[j] = '\0';

    debug = 0;
    SetSpeed(speed);
    SetPitch(pitch);
    SetMouth(mouth);
    SetThroat(throat);

    if (!TextToPhonemes(input)) {
        return -2;
    }
    SetInput((char *)input);
    if (!SAMMain()) {
        return -3;
    }

    int samples = GetBufferLength() / 50;
    char *raw = GetBuffer();
    if (samples <= 0 || !raw) {
        return 0;
    }

    int16_t *pcm = (int16_t *)malloc((size_t)samples * sizeof(int16_t));
    if (!pcm) return -4;

    for (int i = 0; i < samples; i++) {
        int s = ((int)(unsigned char)raw[i] - 128) * 256;
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        pcm[i] = (int16_t)s;
    }

    *out_pcm = pcm;
    *out_samples = samples;
    return 0;
}

SAM_EXPORT void sam_free(int16_t *pcm) {
    free(pcm);
}
