/*
 * VocalVault Universal Engine ABI v1 (vv_engine_abi.h)
 *
 * Any 64-bit TTS engine DLL exporting these 4 C functions and packaged with an
 * engine.json manifest under Documents\VocalVault BYOB\Engines\plugins\<id>\
 * is discovered and loaded automatically by VocalVault 5.9.0+ with zero add-on
 * updates required.
 */

#ifndef VV_ENGINE_ABI_H
#define VV_ENGINE_ABI_H

#include <stdint.h>

#ifdef _WIN32
#define VV_API __declspec(dllexport)
#else
#define VV_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Initialize the engine using data_dir (UTF-8 path to the plugin's data folder,
 * or empty string if the plugin has no external data files).
 * Return a non-NULL opaque handle on success, or NULL on failure.
 */
VV_API void *vv_init(const char *data_dir);

/*
 * Synthesize UTF-8 text into 16-bit signed mono PCM audio.
 *   handle      : opaque handle returned by vv_init()
 *   voice_key   : voice key string from engine.json
 *   utf8_text   : null-terminated UTF-8 text clause
 *   rate        : speech speed multiplier (0.5 = slow, 1.0 = normal, 2.5 = fast)
 *   pitch       : pitch multiplier (0.5 = low, 1.0 = normal, 1.5 = high)
 *   out_pcm     : receives malloc'd int16_t* buffer (freed via vv_free)
 *   out_samples : receives number of mono int16_t samples
 *   out_rate    : receives sample rate in Hz (e.g. 16000, 22050, 44100)
 * Return 0 on success, non-zero on error.
 */
VV_API int vv_synth(
    void *handle,
    const char *voice_key,
    const char *utf8_text,
    float rate,
    float pitch,
    int16_t **out_pcm,
    int *out_samples,
    int *out_rate
);

/* Free a PCM buffer returned by vv_synth(). */
VV_API void vv_free(int16_t *pcm);

/* Tear down an engine handle returned by vv_init(). */
VV_API void vv_close(void *handle);

#ifdef __cplusplus
}
#endif

#endif /* VV_ENGINE_ABI_H */
