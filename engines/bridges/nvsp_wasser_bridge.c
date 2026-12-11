#include <stdlib.h>

#ifdef _WIN32
#define NVSP_EXPORT __declspec(dllexport)
#else
#define NVSP_EXPORT
#endif

extern int wasser_translate(const char *text, char *out, int out_max);

NVSP_EXPORT int nvsp_text_to_arpabet(const char *text, char *out, int out_max) {
    if (!text || !out || out_max <= 1) return -1;
    return wasser_translate(text, out, out_max);
}

int ttv_lexicon(const char *upper, char *out, int out_max) {
    (void)upper; (void)out; (void)out_max;
    return 0;
}
