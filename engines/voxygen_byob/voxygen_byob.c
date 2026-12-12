/*
 * voxygen_byob.c - Bring-Your-Own-Files (BYOB) Voxygen / Baratinoo Bridge for VocalVault (NVDA 2026.1+)
 *
 * Strictly open-source wrapper: contains ZERO proprietary Voxygen/Baratinoo binaries or voice data.
 * Dynamically loads a user-supplied Windows baratinoo.dll / libbaratinoo.dll (64-bit or 32-bit)
 * and auto-discovers Best-of-Vox / Baratinoo voice configs (baratinoo.cfg + baratinoo.lic + data/).
 *
 * Build targets:
 *   64-bit native DLL:  x86_64-w64-mingw32-gcc -O2 -shared -DVOX_BUILD_DLL -Wall -Wextra -o voxygen_byob-x64.dll voxygen_byob.c -static-libgcc
 *   32-bit IPC bridge:  i686-w64-mingw32-gcc   -O2 -DVOX_BUILD_EXE -Wall -Wextra -o voxygen_bridge32.exe voxygen_byob.c -static-libgcc
 *
 * Public Baratinoo C API reference: brailcom/speechd (src/modules/baratinoo.c, baratinoo_compat.h).
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <fcntl.h>
#include <io.h>

/* ---- Baratinoo C API Definitions (8.1 / 8.4 / 8.6 ABI-compatible) ---- */

typedef enum {
    BARATINOO_ALL_PARSING = 0,
    BARATINOO_NO_PARSING = 1,
    BARATINOO_PROPRIETARY_PARSING = 2,
    BARATINOO_XML_PARSING = 3
} BARATINOO_PARSING;

typedef enum {
    BARATINOO_UTF8_V8_1 = 11,
    BARATINOO_UTF8_V8_4 = 13
} BARATINOO_TEXT_ENCODING;

typedef enum {
    BARATINOO_UNINITIALIZED = 0,
    BARATINOO_INITIALIZED = 1,
    BARATINOO_READY = 2,
    BARATINOO_RUNNING = 3,
    BARATINOO_EVENT = 4,
    BARATINOO_INPUT_ERROR = 5,
    BARATINOO_ENGINE_ERROR = 6
} BARATINOOC_STATE;

typedef enum {
    BARATINOO_INIT_OK = 0,
    BARATINOO_INIT_ERROR = 1
} BARATINOO_INIT_RETURN;

typedef enum {
    BARATINOO_PCM = 0
} BARATINOO_SIGNAL_CODING;

typedef void *BCengine;
typedef void *BCinputTextBuffer;
typedef void (*BaratinooTraceCB)(int level, int engineNumber, const char *source, const void *priv, const char *fmt, va_list args);
typedef int  (*BaratinooOutputSignalCB)(void *privateData, const void *address, int length);

typedef struct {
    int major;
    int minor;
    int patch;
    int extra[4];
} BaratinooVersionStruct;

typedef struct {
    const char *name;
    const char *language;
    const char *iso639;
    const char *iso3166;
    const char *variant;
    const char *accent;
    const char *gender;
    const char *version;
    const char *speech_modes; /* present in 8.4+; padded safely for 8.1 */
    const char *modules;
    int         age;
    int         expire_days;
    char        pad[64];
} BaratinooVoiceInfo;

/* Function pointer types */
typedef BARATINOO_INIT_RETURN (*pfn_BCinitlib)(BaratinooTraceCB);
typedef void (*pfn_BCterminatelib)(void);
typedef const char *(*pfn_BCgetBaratinooVersion)(void);
typedef const BaratinooVersionStruct *(*pfn_BCgetBaratinooVersionStruct)(void);
typedef BCengine (*pfn_BCnew)(const void *);
typedef void (*pfn_BCinit)(BCengine, const char *);
typedef void (*pfn_BCdelete)(BCengine);
typedef BARATINOOC_STATE (*pfn_BCgetState)(BCengine);
typedef BARATINOOC_STATE (*pfn_BCprocessLoop)(BCengine, int);
typedef BARATINOOC_STATE (*pfn_BCpurge)(BCengine);
typedef int (*pfn_BCgetNumberOfVoices)(BCengine);
typedef BaratinooVoiceInfo (*pfn_BCgetVoiceInfo)(BCengine, int);
typedef void (*pfn_BCsetOutputSignal)(BCengine, BaratinooOutputSignalCB, void *, BARATINOO_SIGNAL_CODING, int);
typedef BCinputTextBuffer (*pfn_BCinputTextBufferNew4)(BARATINOO_PARSING, int, int, char *);
typedef BCinputTextBuffer (*pfn_BCinputTextBufferNew5)(BARATINOO_PARSING, int, int, char *, const char *);
typedef void (*pfn_BCinputTextBufferDelete)(BCinputTextBuffer);
typedef int (*pfn_BCinputTextBufferInit)(BCinputTextBuffer, const char *);
typedef BARATINOOC_STATE (*pfn_BCinputTextBufferSetInEngine)(BCinputTextBuffer, BCengine);

typedef struct {
    HMODULE hDll;
    int lib_inited;
    int ver_major;
    int ver_minor;
    int utf8_enum;
    int is_v8_6_plus;
    char version_str[64];

    pfn_BCinitlib BCinitlib;
    pfn_BCterminatelib BCterminatelib;
    pfn_BCgetBaratinooVersion BCgetBaratinooVersion;
    pfn_BCgetBaratinooVersionStruct BCgetBaratinooVersionStruct;
    pfn_BCnew BCnew;
    pfn_BCinit BCinit;
    pfn_BCdelete BCdelete;
    pfn_BCgetState BCgetState;
    pfn_BCprocessLoop BCprocessLoop;
    pfn_BCpurge BCpurge;
    pfn_BCgetNumberOfVoices BCgetNumberOfVoices;
    pfn_BCgetVoiceInfo BCgetVoiceInfo;
    pfn_BCsetOutputSignal BCsetOutputSignal;
    pfn_BCinputTextBufferNew4 BCinputTextBufferNew4;
    pfn_BCinputTextBufferNew5 BCinputTextBufferNew5;
    pfn_BCinputTextBufferDelete BCinputTextBufferDelete;
    pfn_BCinputTextBufferInit BCinputTextBufferInit;
    pfn_BCinputTextBufferSetInEngine BCinputTextBufferSetInEngine;
} BaratinooApi;

#define MAX_CONFIGS 64
#define MAX_VOICES  256
#define VOX_SR      16000

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    volatile int cancel;
} PcmAccum;

typedef struct {
    BCengine eng;
    PcmAccum accum;
    char cfg_dir[MAX_PATH * 2];
} VoxEngineSlot;

typedef struct {
    int slot_idx;
    int voice_idx;
    char name[96];
    char lang[32];
    char gender[24];
} VoxVoiceEntry;

static BaratinooApi g_api;
static VoxEngineSlot g_slots[MAX_CONFIGS];
static int g_num_slots = 0;
static VoxVoiceEntry g_voices[MAX_VOICES];
static int g_num_voices = 0;
static char g_last_err[256] = {0};

static void set_err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_err, sizeof(g_last_err) - 1, fmt, ap);
    va_end(ap);
}

static void noop_trace_cb(int level, int engineNumber, const char *source, const void *priv, const char *fmt, va_list args) {
    (void)level; (void)engineNumber; (void)source; (void)priv; (void)fmt; (void)args;
}

static int out_signal_cb(void *privateData, const void *address, int length) {
    PcmAccum *a = (PcmAccum *)privateData;
    if (!a || a->cancel || length <= 0 || !address) return 0;
    /* Cap single utterance at 12 MB (~6.2 minutes @ 16kHz 16-bit) */
    if (a->len + (size_t)length > 12u * 1024u * 1024u) return 0;
    if (a->len + (size_t)length > a->cap) {
        size_t ncap = a->cap ? a->cap * 2 : 65536;
        while (ncap < a->len + (size_t)length) ncap *= 2;
        uint8_t *nb = (uint8_t *)realloc(a->buf, ncap);
        if (!nb) return 0;
        a->buf = nb;
        a->cap = ncap;
    }
    memcpy(a->buf + a->len, address, (size_t)length);
    a->len += (size_t)length;
    return 1;
}

static int utf8_to_wide(const char *s, wchar_t *out, int out_cap) {
    if (!s || !out || out_cap <= 0) return 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, out_cap);
    if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, s, -1, out, out_cap);
    return n > 0;
}

#ifdef VOX_BUILD_DLL
#define VOX_EXPORT __declspec(dllexport)
#else
#define VOX_EXPORT static
#endif

VOX_EXPORT const char *vox_last_error(void) {
    return g_last_err;
}

VOX_EXPORT void vox_shutdown(void) {
    for (int i = 0; i < g_num_slots; i++) {
        if (g_slots[i].eng && g_api.BCdelete) {
            g_api.BCdelete(g_slots[i].eng);
        }
        free(g_slots[i].accum.buf);
    }
    memset(g_slots, 0, sizeof(g_slots));
    g_num_slots = 0;
    g_num_voices = 0;
    if (g_api.lib_inited && g_api.BCterminatelib) {
        g_api.BCterminatelib();
    }
    if (g_api.hDll) {
        FreeLibrary(g_api.hDll);
    }
    memset(&g_api, 0, sizeof(g_api));
}

VOX_EXPORT int vox_init(const char *dll_path_utf8) {
    vox_shutdown();
    if (!dll_path_utf8 || !*dll_path_utf8) {
        set_err("Empty DLL path");
        return -1;
    }

    wchar_t wpath[MAX_PATH * 2];
    if (!utf8_to_wide(dll_path_utf8, wpath, (int)(sizeof(wpath) / sizeof(wpath[0])))) {
        set_err("Failed to convert DLL path to UTF-16");
        return -1;
    }

    /* Add DLL directory to search order so dependent runtime DLLs next to baratinoo.dll resolve */
    g_api.hDll = LoadLibraryExW(wpath, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_api.hDll) {
        g_api.hDll = LoadLibraryW(wpath);
    }
    if (!g_api.hDll) {
        set_err("LoadLibrary failed (Win32 error %lu)", (unsigned long)GetLastError());
        return -2;
    }

#define LOAD_SYM(name) do { \
    g_api.name = (pfn_##name)GetProcAddress(g_api.hDll, #name); \
    if (!g_api.name) { set_err("Missing symbol: " #name); vox_shutdown(); return -3; } \
} while (0)

    LOAD_SYM(BCinitlib);
    LOAD_SYM(BCterminatelib);
    LOAD_SYM(BCnew);
    LOAD_SYM(BCinit);
    LOAD_SYM(BCdelete);
    LOAD_SYM(BCgetState);
    LOAD_SYM(BCprocessLoop);
    LOAD_SYM(BCpurge);
    LOAD_SYM(BCgetNumberOfVoices);
    LOAD_SYM(BCgetVoiceInfo);
    LOAD_SYM(BCsetOutputSignal);
    LOAD_SYM(BCinputTextBufferDelete);
    LOAD_SYM(BCinputTextBufferInit);
    LOAD_SYM(BCinputTextBufferSetInEngine);
#undef LOAD_SYM

    g_api.BCgetBaratinooVersion = (pfn_BCgetBaratinooVersion)GetProcAddress(g_api.hDll, "BCgetBaratinooVersion");
    g_api.BCgetBaratinooVersionStruct = (pfn_BCgetBaratinooVersionStruct)GetProcAddress(g_api.hDll, "BCgetBaratinooVersionStruct");
    void *pNewBuf = (void *)GetProcAddress(g_api.hDll, "BCinputTextBufferNew");
    if (!pNewBuf) {
        set_err("Missing symbol: BCinputTextBufferNew");
        vox_shutdown();
        return -3;
    }
    g_api.BCinputTextBufferNew4 = (pfn_BCinputTextBufferNew4)pNewBuf;
    g_api.BCinputTextBufferNew5 = (pfn_BCinputTextBufferNew5)pNewBuf;

    if (g_api.BCinitlib(noop_trace_cb) != BARATINOO_INIT_OK) {
        set_err("BCinitlib returned BARATINOO_INIT_ERROR");
        vox_shutdown();
        return -4;
    }
    g_api.lib_inited = 1;

    /* Detect Baratinoo version for ABI selection (8.1 vs 8.4 vs 8.6+) */
    g_api.ver_major = 8;
    g_api.ver_minor = 4;
    if (g_api.BCgetBaratinooVersionStruct) {
        const BaratinooVersionStruct *vs = g_api.BCgetBaratinooVersionStruct();
        if (vs && vs->major > 0) {
            g_api.ver_major = vs->major;
            g_api.ver_minor = vs->minor;
        }
    }
    if (g_api.BCgetBaratinooVersion) {
        const char *vstr = g_api.BCgetBaratinooVersion();
        if (vstr) snprintf(g_api.version_str, sizeof(g_api.version_str), "%s", vstr);
    }
    if (!g_api.version_str[0]) {
        snprintf(g_api.version_str, sizeof(g_api.version_str), "%d.%d", g_api.ver_major, g_api.ver_minor);
    }

    if (g_api.ver_major < 8 || (g_api.ver_major == 8 && g_api.ver_minor <= 1)) {
        g_api.utf8_enum = BARATINOO_UTF8_V8_1;
        g_api.is_v8_6_plus = 0;
    } else if (g_api.ver_major == 8 && g_api.ver_minor < 6) {
        g_api.utf8_enum = BARATINOO_UTF8_V8_4;
        g_api.is_v8_6_plus = 0;
    } else {
        g_api.utf8_enum = BARATINOO_UTF8_V8_4;
        g_api.is_v8_6_plus = 1;
    }

    return 0;
}

VOX_EXPORT const char *vox_version(void) {
    return g_api.version_str;
}

VOX_EXPORT int vox_add_config(const char *cfg_dir_utf8, const char *cfg_file_utf8) {
    if (!g_api.lib_inited || g_num_slots >= MAX_CONFIGS) {
        set_err("Engine not initialized or max configs reached");
        return -1;
    }

    wchar_t prev_cwd[MAX_PATH * 2];
    DWORD prev_len = GetCurrentDirectoryW((DWORD)(sizeof(prev_cwd) / sizeof(prev_cwd[0])), prev_cwd);

    wchar_t wdir[MAX_PATH * 2];
    if (cfg_dir_utf8 && *cfg_dir_utf8 && utf8_to_wide(cfg_dir_utf8, wdir, (int)(sizeof(wdir) / sizeof(wdir[0])))) {
        SetCurrentDirectoryW(wdir);
    }

    BCengine eng = g_api.BCnew(NULL);
    if (!eng) {
        if (prev_len > 0) SetCurrentDirectoryW(prev_cwd);
        set_err("BCnew returned NULL");
        return -2;
    }

    const char *cfg_name = (cfg_file_utf8 && *cfg_file_utf8) ? cfg_file_utf8 : "baratinoo.cfg";
    g_api.BCinit(eng, cfg_name);
    BARATINOOC_STATE st = g_api.BCgetState(eng);
    if (st != BARATINOO_INITIALIZED && st != BARATINOO_READY) {
        g_api.BCdelete(eng);
        if (prev_len > 0) SetCurrentDirectoryW(prev_cwd);
        set_err("BCinit failed for %s (state=%d)", cfg_name, (int)st);
        return -3;
    }

    int slot_idx = g_num_slots;
    VoxEngineSlot *slot = &g_slots[slot_idx];
    memset(slot, 0, sizeof(*slot));
    slot->eng = eng;
    if (cfg_dir_utf8) snprintf(slot->cfg_dir, sizeof(slot->cfg_dir), "%s", cfg_dir_utf8);

    g_api.BCsetOutputSignal(eng, out_signal_cb, &slot->accum, BARATINOO_PCM, VOX_SR);
    if (prev_len > 0) SetCurrentDirectoryW(prev_cwd);

    int nv = g_api.BCgetNumberOfVoices(eng);
    if (nv <= 0) {
        g_api.BCdelete(eng);
        memset(slot, 0, sizeof(*slot));
        set_err("No licensed voices loaded from %s", cfg_name);
        return 0;
    }

    g_num_slots++;
    int added = 0;
    for (int i = 0; i < nv && g_num_voices < MAX_VOICES; i++) {
        BaratinooVoiceInfo vi = g_api.BCgetVoiceInfo(eng, i);
        VoxVoiceEntry *ve = &g_voices[g_num_voices++];
        ve->slot_idx = slot_idx;
        ve->voice_idx = i;
        snprintf(ve->name, sizeof(ve->name), "%s", (vi.name && *vi.name) ? vi.name : "Voxygen");
        if (vi.iso639 && *vi.iso639 && vi.iso3166 && *vi.iso3166) {
            snprintf(ve->lang, sizeof(ve->lang), "%s-%s", vi.iso639, vi.iso3166);
        } else if (vi.language && *vi.language) {
            snprintf(ve->lang, sizeof(ve->lang), "%s", vi.language);
        } else {
            snprintf(ve->lang, sizeof(ve->lang), "en-US");
        }
        snprintf(ve->gender, sizeof(ve->gender), "%s", (vi.gender && *vi.gender) ? vi.gender : "");
        added++;
    }
    return added;
}

VOX_EXPORT int vox_voice_count(void) {
    return g_num_voices;
}

VOX_EXPORT int vox_voice_info(int idx, char *name_out, int name_cap, char *lang_out, int lang_cap) {
    if (idx < 0 || idx >= g_num_voices) return -1;
    if (name_out && name_cap > 0) snprintf(name_out, (size_t)name_cap, "%s", g_voices[idx].name);
    if (lang_out && lang_cap > 0) snprintf(lang_out, (size_t)lang_cap, "%s", g_voices[idx].lang);
    return 0;
}

VOX_EXPORT void vox_cancel(void) {
    for (int i = 0; i < g_num_slots; i++) {
        g_slots[i].accum.cancel = 1;
    }
}

VOX_EXPORT int vox_synth(
    int global_voice_id,
    const char *text_utf8,
    int rate_nvda,
    int pitch_nvda,
    int infl_nvda,
    int vol_nvda,
    int16_t **out_pcm,
    int *out_samples,
    int *out_sr
) {
    if (!out_pcm || !out_samples || !out_sr) return -1;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_sr = VOX_SR;

    if (!g_api.lib_inited || global_voice_id < 0 || global_voice_id >= g_num_voices || !text_utf8 || !*text_utf8) {
        return -1;
    }

    VoxVoiceEntry *ve = &g_voices[global_voice_id];
    VoxEngineSlot *slot = &g_slots[ve->slot_idx];
    if (!slot->eng) return -2;

    if (rate_nvda < 0) rate_nvda = 0; else if (rate_nvda > 100) rate_nvda = 100;
    if (pitch_nvda < 0) pitch_nvda = 0; else if (pitch_nvda > 100) pitch_nvda = 100;
    if (infl_nvda < 0) infl_nvda = 0; else if (infl_nvda > 100) infl_nvda = 100;
    if (vol_nvda < 0) vol_nvda = 0; else if (vol_nvda > 100) vol_nvda = 100;

    /* Map NVDA 0..100 sliders to Baratinoo proprietary tag percentages */
    int b_rate  = (rate_nvda <= 50) ? ((rate_nvda - 50) * 50 / 50) : ((rate_nvda - 50) * 150 / 50);
    int b_pitch = (pitch_nvda - 50) * 60 / 50;
    int b_infl  = (infl_nvda - 50) * 80 / 50;
    int b_vol   = (vol_nvda - 100) * 80 / 100;

    size_t tlen = strlen(text_utf8);
    char *tagged = (char *)malloc(tlen * 2 + 256);
    if (!tagged) return -3;

    int pos = 0;
    if (b_rate != 0) pos += snprintf(tagged + pos, 64, "\\rate{%+d%%}", b_rate);
    if (b_pitch != 0 || b_infl != 0) pos += snprintf(tagged + pos, 64, "\\pitch{%+d%% %+d%%}", b_pitch, b_infl);
    if (b_vol != 0) pos += snprintf(tagged + pos, 64, "\\volume{%+d%%}", b_vol);

    for (size_t i = 0; i < tlen; i++) {
        char c = text_utf8[i];
        if (c == '\\') {
            tagged[pos++] = '\\';
            tagged[pos++] = '\\';
        } else {
            tagged[pos++] = c;
        }
    }
    tagged[pos] = '\0';

    slot->accum.len = 0;
    slot->accum.cancel = 0;

    BCinputTextBuffer in_buf = g_api.is_v8_6_plus
        ? g_api.BCinputTextBufferNew5(BARATINOO_PROPRIETARY_PARSING, g_api.utf8_enum, ve->voice_idx, NULL, NULL)
        : g_api.BCinputTextBufferNew4(BARATINOO_PROPRIETARY_PARSING, g_api.utf8_enum, ve->voice_idx, NULL);

    if (!in_buf) {
        free(tagged);
        set_err("BCinputTextBufferNew returned NULL");
        return -4;
    }

    if (!g_api.BCinputTextBufferInit(in_buf, tagged)) {
        g_api.BCinputTextBufferDelete(in_buf);
        free(tagged);
        set_err("BCinputTextBufferInit failed");
        return -5;
    }
    free(tagged);

    BARATINOOC_STATE st = g_api.BCinputTextBufferSetInEngine(in_buf, slot->eng);
    while (st == BARATINOO_READY || st == BARATINOO_RUNNING || st == BARATINOO_EVENT) {
        if (slot->accum.cancel) {
            g_api.BCpurge(slot->eng);
            break;
        }
        st = g_api.BCprocessLoop(slot->eng, 16);
    }

    g_api.BCinputTextBufferDelete(in_buf);

    if (slot->accum.cancel || slot->accum.len < 2) {
        return 0;
    }

    int nsamp = (int)(slot->accum.len / 2);
    int16_t *pcm = (int16_t *)malloc((size_t)nsamp * sizeof(int16_t));
    if (!pcm) return -6;
    memcpy(pcm, slot->accum.buf, (size_t)nsamp * sizeof(int16_t));
    *out_pcm = pcm;
    *out_samples = nsamp;
    *out_sr = VOX_SR;
    return 0;
}

VOX_EXPORT void vox_free(int16_t *pcm) {
    free(pcm);
}

/* ---- 32-bit IPC Executable Entrypoint (for running 32-bit baratinoo.dll from 64-bit NVDA) ---- */
#ifdef VOX_BUILD_EXE
static int read_line(char *buf, int cap) {
    int n = 0;
    while (n < cap - 1) {
        int c = fgetc(stdin);
        if (c == EOF) {
            if (n == 0) return -1;
            break;
        }
        if (c == '\n') break;
        if (c != '\r') buf[n++] = (char)c;
    }
    buf[n] = '\0';
    return n;
}

int main(void) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    char line[4096];
    while (read_line(line, (int)sizeof(line)) >= 0) {
        if (strncmp(line, "INIT ", 5) == 0) {
            int rc = vox_init(line + 5);
            if (rc == 0) {
                fprintf(stdout, "OK %s\n", vox_version());
            } else {
                fprintf(stdout, "ERR %s\n", vox_last_error());
            }
            fflush(stdout);
        } else if (strncmp(line, "ADD_CFG ", 8) == 0) {
            char *tab = strchr(line + 8, '\t');
            const char *dir = line + 8;
            const char *cfg = "baratinoo.cfg";
            if (tab) {
                *tab = '\0';
                cfg = tab + 1;
            }
            int before = vox_voice_count();
            int added = vox_add_config(dir, cfg);
            if (added < 0) {
                fprintf(stdout, "ERR %s\n", vox_last_error());
            } else {
                fprintf(stdout, "VOICES %d\n", added);
                for (int i = before; i < before + added; i++) {
                    char nm[96], lg[32];
                    vox_voice_info(i, nm, sizeof(nm), lg, sizeof(lg));
                    fprintf(stdout, "%d\t%s\t%s\n", i, nm, lg);
                }
            }
            fflush(stdout);
        } else if (strncmp(line, "SYNTH ", 6) == 0) {
            int vid = 0, rate = 50, pitch = 50, infl = 50, vol = 100, blen = 0;
            if (sscanf(line + 6, "%d %d %d %d %d %d", &vid, &rate, &pitch, &infl, &vol, &blen) != 6 || blen < 0 || blen > 262144) {
                fprintf(stdout, "ERR bad SYNTH args\n");
                fflush(stdout);
                continue;
            }
            char *txt = (char *)malloc((size_t)blen + 1);
            if (!txt) {
                fprintf(stdout, "ERR OOM\n");
                fflush(stdout);
                continue;
            }
            size_t got = (blen > 0) ? fread(txt, 1, (size_t)blen, stdin) : 0;
            txt[got] = '\0';

            int16_t *pcm = NULL;
            int nsamp = 0, sr = VOX_SR;
            int rc = vox_synth(vid, txt, rate, pitch, infl, vol, &pcm, &nsamp, &sr);
            free(txt);
            if (rc != 0) {
                fprintf(stdout, "ERR %s\n", vox_last_error());
            } else {
                int nbytes = nsamp * 2;
                fprintf(stdout, "PCM %d %d\n", sr, nbytes);
                if (nbytes > 0 && pcm) {
                    fwrite(pcm, 1, (size_t)nbytes, stdout);
                }
            }
            vox_free(pcm);
            fflush(stdout);
        } else if (strcmp(line, "QUIT") == 0) {
            fprintf(stdout, "BYE\n");
            fflush(stdout);
            break;
        }
    }
    vox_shutdown();
    return 0;
}
#endif
