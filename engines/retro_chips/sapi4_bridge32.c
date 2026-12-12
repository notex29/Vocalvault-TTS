/*
 * sapi4_bridge32.c - 32-bit SAPI 4 COM Bridge for 64-bit NVDA 2026.1+ (VocalVault)
 *
 * Runs as a 32-bit helper process on 64-bit Windows, enumerating and speaking through
 * ALL installed 32-bit Microsoft Speech API 4.0 voices (L&H TruVoice, Microsoft Sam/Mike/Mary,
 * Flextalk, Orpheus, Keynote Gold SAPI4, DECtalk SAPI4, etc.) using official SAPI 4 COM
 * interfaces (CLSID_TTSEnumerator, ITTSEnumW, ITTSCentralW, ITTSAttributesW, CLSID_MMAudioDest).
 *
 * Build (32-bit Windows EXE):
 *   i686-w64-mingw32-gcc -O2 -Wall -Wextra -o sapi4_bridge32.exe sapi4_bridge32.c -lole32 -luuid -static-libgcc
 */

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <io.h>

/* ---- Official SAPI 4.0 GUIDs (verified from NVDA _sapi4.py / Microsoft Speech SDK 4.0) ---- */
static const GUID CLSID_TTSEnumerator_V = {0xD67C0280, 0xC743, 0x11cd, {0x80,0xE5,0x00,0xAA,0x00,0x3E,0x4B,0x50}};
static const GUID CLSID_MMAudioDest_V   = {0xCB96B400, 0xC743, 0x11cd, {0x80,0xE5,0x00,0xAA,0x00,0x3E,0x4B,0x50}};
static const GUID IID_ITTSEnumW_V       = {0x6B837B20, 0x4A47, 0x101B, {0x93,0x1A,0x00,0xAA,0x00,0x47,0xBA,0x4F}};
static const GUID IID_ITTSCentralW_V    = {0x28016060, 0x4A47, 0x101B, {0x93,0x1A,0x00,0xAA,0x00,0x47,0xBA,0x4F}};
static const GUID IID_ITTSAttributesW_V = {0x1287A280, 0x4A47, 0x101B, {0x93,0x1A,0x00,0xAA,0x00,0x47,0xBA,0x4F}};
static const GUID IID_ITTSBufNotifySink_V = {0xE4963D40, 0xC743, 0x11cd, {0x80,0xE5,0x00,0xAA,0x00,0x3E,0x4B,0x50}};

#define TTSI_NAMELEN 262
#define LANG_LEN 64
#define TTSDATAFLAG_TAGGED 1
#define TTSFEATURE_VOLUME 2
#define TTSFEATURE_SPEED  4
#define TTSFEATURE_PITCH  8
#define TTSATTR_MINPITCH  0
#define TTSATTR_MAXPITCH  0xFFFFu
#define TTSATTR_MINSPEED  0u
#define TTSATTR_MAXSPEED  0xFFFFFFFFu
#define TTSATTR_MINVOLUME 0u
#define TTSATTR_MAXVOLUME 0xFFFFFFFFu

typedef struct {
    WORD LanguageID;
    WCHAR szDialect[LANG_LEN];
} S4_LANGUAGEW;

typedef struct {
    GUID gEngine;
    WCHAR szMfgName[TTSI_NAMELEN];
    WCHAR szProductName[TTSI_NAMELEN];
    GUID gModeID;
    WCHAR szModeName[TTSI_NAMELEN];
    S4_LANGUAGEW language;
    WCHAR szSpeaker[TTSI_NAMELEN];
    WCHAR szStyle[TTSI_NAMELEN];
    WORD wGender;
    WORD wAge;
    DWORD dwFeatures;
    DWORD dwInterfaces;
    DWORD dwEngineFeatures;
} S4_TTSMODEINFOW;

typedef struct {
    void *pData;
    DWORD dwSize;
} S4_SDATA;

/* ---- COM Vtable Definitions ---- */
typedef struct S4_ITTSEnumW S4_ITTSEnumW;
typedef struct S4_ITTSCentralW S4_ITTSCentralW;
typedef struct S4_ITTSAttributesW S4_ITTSAttributesW;

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(S4_ITTSEnumW *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(S4_ITTSEnumW *);
    ULONG   (STDMETHODCALLTYPE *Release)(S4_ITTSEnumW *);
    HRESULT (STDMETHODCALLTYPE *Next)(S4_ITTSEnumW *, ULONG, S4_TTSMODEINFOW *, ULONG *);
    HRESULT (STDMETHODCALLTYPE *Skip)(S4_ITTSEnumW *, ULONG);
    HRESULT (STDMETHODCALLTYPE *Reset)(S4_ITTSEnumW *);
    HRESULT (STDMETHODCALLTYPE *Clone)(S4_ITTSEnumW *, S4_ITTSEnumW **);
    HRESULT (STDMETHODCALLTYPE *Select)(S4_ITTSEnumW *, GUID, S4_ITTSCentralW **, IUnknown *);
} S4_ITTSEnumWVtbl;
struct S4_ITTSEnumW { const S4_ITTSEnumWVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(S4_ITTSCentralW *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(S4_ITTSCentralW *);
    ULONG   (STDMETHODCALLTYPE *Release)(S4_ITTSCentralW *);
    HRESULT (STDMETHODCALLTYPE *Inject)(S4_ITTSCentralW *, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE *ModeGet)(S4_ITTSCentralW *, S4_TTSMODEINFOW *);
    HRESULT (STDMETHODCALLTYPE *Phoneme)(S4_ITTSCentralW *, int, DWORD, S4_SDATA, S4_SDATA *);
    HRESULT (STDMETHODCALLTYPE *PosnGet)(S4_ITTSCentralW *, uint64_t *);
    HRESULT (STDMETHODCALLTYPE *TextData)(S4_ITTSCentralW *, int, DWORD, S4_SDATA, void *, GUID);
    HRESULT (STDMETHODCALLTYPE *ToFileTime)(S4_ITTSCentralW *, uint64_t *, FILETIME *);
    HRESULT (STDMETHODCALLTYPE *AudioPause)(S4_ITTSCentralW *);
    HRESULT (STDMETHODCALLTYPE *AudioResume)(S4_ITTSCentralW *);
    HRESULT (STDMETHODCALLTYPE *AudioReset)(S4_ITTSCentralW *);
    HRESULT (STDMETHODCALLTYPE *Register)(S4_ITTSCentralW *, void *, GUID, DWORD *);
    HRESULT (STDMETHODCALLTYPE *UnRegister)(S4_ITTSCentralW *, DWORD);
} S4_ITTSCentralWVtbl;
struct S4_ITTSCentralW { const S4_ITTSCentralWVtbl *lpVtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(S4_ITTSAttributesW *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(S4_ITTSAttributesW *);
    ULONG   (STDMETHODCALLTYPE *Release)(S4_ITTSAttributesW *);
    HRESULT (STDMETHODCALLTYPE *PitchGet)(S4_ITTSAttributesW *, WORD *);
    HRESULT (STDMETHODCALLTYPE *PitchSet)(S4_ITTSAttributesW *, WORD);
    HRESULT (STDMETHODCALLTYPE *RealTimeGet)(S4_ITTSAttributesW *, DWORD *);
    HRESULT (STDMETHODCALLTYPE *RealTimeSet)(S4_ITTSAttributesW *, DWORD);
    HRESULT (STDMETHODCALLTYPE *SpeedGet)(S4_ITTSAttributesW *, DWORD *);
    HRESULT (STDMETHODCALLTYPE *SpeedSet)(S4_ITTSAttributesW *, DWORD);
    HRESULT (STDMETHODCALLTYPE *VolumeGet)(S4_ITTSAttributesW *, DWORD *);
    HRESULT (STDMETHODCALLTYPE *VolumeSet)(S4_ITTSAttributesW *, DWORD);
} S4_ITTSAttributesWVtbl;
struct S4_ITTSAttributesW { const S4_ITTSAttributesWVtbl *lpVtbl; };

/* ---- Static ITTSBufNotifySink COM Object (immortal to guard against buggy SAPI4 over-Release) ---- */
typedef struct S4_BufSink S4_BufSink;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(S4_BufSink *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(S4_BufSink *);
    ULONG   (STDMETHODCALLTYPE *Release)(S4_BufSink *);
    HRESULT (STDMETHODCALLTYPE *TextDataDone)(S4_BufSink *, uint64_t, DWORD);
    HRESULT (STDMETHODCALLTYPE *TextDataStarted)(S4_BufSink *, uint64_t);
    HRESULT (STDMETHODCALLTYPE *BookMark)(S4_BufSink *, uint64_t, DWORD);
    HRESULT (STDMETHODCALLTYPE *WordPosition)(S4_BufSink *, uint64_t, DWORD);
} S4_BufSinkVtbl;
struct S4_BufSink { const S4_BufSinkVtbl *lpVtbl; };

static volatile DWORD g_last_mark = 0;

static HRESULT STDMETHODCALLTYPE sink_qi(S4_BufSink *This, REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ITTSBufNotifySink_V)) {
        *ppv = This;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE sink_addref(S4_BufSink *This) { (void)This; return 1; }
static ULONG STDMETHODCALLTYPE sink_release(S4_BufSink *This) { (void)This; return 1; }
static HRESULT STDMETHODCALLTYPE sink_done(S4_BufSink *This, uint64_t ts, DWORD flags) {
    (void)This; (void)ts; (void)flags;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE sink_started(S4_BufSink *This, uint64_t ts) { (void)This; (void)ts; return S_OK; }
static HRESULT STDMETHODCALLTYPE sink_bookmark(S4_BufSink *This, uint64_t ts, DWORD mark) {
    (void)This; (void)ts;
    g_last_mark = mark;
    fprintf(stdout, "DONE %lu\n", (unsigned long)mark);
    fflush(stdout);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE sink_wordpos(S4_BufSink *This, uint64_t ts, DWORD off) { (void)This; (void)ts; (void)off; return S_OK; }

static const S4_BufSinkVtbl g_sink_vtbl = {
    sink_qi, sink_addref, sink_release, sink_done, sink_started, sink_bookmark, sink_wordpos
};
static S4_BufSink g_sink = { &g_sink_vtbl };

/* ---- Bridge State ---- */
#define MAX_S4_VOICES 256
static S4_ITTSEnumW *g_enum = NULL;
static S4_TTSMODEINFOW g_modes[MAX_S4_VOICES];
static int g_num_modes = 0;
static S4_ITTSCentralW *g_central = NULL;
static S4_ITTSAttributesW *g_attrs = NULL;
static IUnknown *g_audio = NULL;
static int g_cur_idx = -1;
static int g_has_rate = 0, g_has_pitch = 0, g_has_vol = 0;
static DWORD g_min_rate = 50, g_max_rate = 400;
static WORD g_min_pitch = 50, g_max_pitch = 400;
static DWORD g_min_vol = 0, g_max_vol = 0xFFFFu;

static void wide_to_utf8(const WCHAR *ws, char *out, int cap) {
    if (!ws || !out || cap <= 0) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, out, cap, NULL, NULL);
    if (n <= 0) out[0] = '\0';
    for (int i = 0; out[i]; i++) {
        if (out[i] == '\t' || out[i] == '\r' || out[i] == '\n') out[i] = ' ';
    }
}

static void release_current_voice(void) {
    if (g_attrs) { g_attrs->lpVtbl->Release(g_attrs); g_attrs = NULL; }
    if (g_central) {
        g_central->lpVtbl->AudioReset(g_central);
        g_central->lpVtbl->Release(g_central);
        g_central = NULL;
    }
    if (g_audio) { g_audio->lpVtbl->Release(g_audio); g_audio = NULL; }
    g_cur_idx = -1;
}

static int select_voice(int idx) {
    if (!g_enum || idx < 0 || idx >= g_num_modes) return -1;
    if (idx == g_cur_idx && g_central) return 0;

    release_current_voice();
    HRESULT hr = CoCreateInstance(&CLSID_MMAudioDest_V, NULL, CLSCTX_ALL, &IID_IUnknown, (void **)&g_audio);
    if (FAILED(hr) || !g_audio) return -2;

    hr = g_enum->lpVtbl->Select(g_enum, g_modes[idx].gModeID, &g_central, g_audio);
    if (FAILED(hr) || !g_central) {
        release_current_voice();
        return -3;
    }

    g_has_rate = (g_modes[idx].dwFeatures & TTSFEATURE_SPEED) != 0;
    g_has_pitch = (g_modes[idx].dwFeatures & TTSFEATURE_PITCH) != 0;
    g_has_vol = (g_modes[idx].dwFeatures & TTSFEATURE_VOLUME) != 0;

    if (SUCCEEDED(g_central->lpVtbl->QueryInterface(g_central, &IID_ITTSAttributesW_V, (void **)&g_attrs)) && g_attrs) {
        if (g_has_rate) {
            DWORD oldv = 180, mn = 50, mx = 400;
            g_attrs->lpVtbl->SpeedGet(g_attrs, &oldv);
            g_attrs->lpVtbl->SpeedSet(g_attrs, TTSATTR_MINSPEED);
            g_attrs->lpVtbl->SpeedGet(g_attrs, &mn);
            g_attrs->lpVtbl->SpeedSet(g_attrs, TTSATTR_MAXSPEED);
            g_attrs->lpVtbl->SpeedGet(g_attrs, &mx);
            g_attrs->lpVtbl->SpeedSet(g_attrs, oldv);
            if (mx > mn) { g_min_rate = mn; g_max_rate = mx; } else { g_has_rate = 0; }
        }
        if (g_has_pitch) {
            WORD oldv = 120, mn = 50, mx = 400;
            g_attrs->lpVtbl->PitchGet(g_attrs, &oldv);
            g_attrs->lpVtbl->PitchSet(g_attrs, TTSATTR_MINPITCH);
            g_attrs->lpVtbl->PitchGet(g_attrs, &mn);
            g_attrs->lpVtbl->PitchSet(g_attrs, TTSATTR_MAXPITCH);
            g_attrs->lpVtbl->PitchGet(g_attrs, &mx);
            g_attrs->lpVtbl->PitchSet(g_attrs, oldv);
            if (mx > mn) { g_min_pitch = mn; g_max_pitch = mx; } else { g_has_pitch = 0; }
        }
        if (g_has_vol) {
            DWORD oldv = 0xFFFFu, mn = 0, mx = 0xFFFFu;
            g_attrs->lpVtbl->VolumeGet(g_attrs, &oldv);
            g_attrs->lpVtbl->VolumeSet(g_attrs, TTSATTR_MINVOLUME);
            g_attrs->lpVtbl->VolumeGet(g_attrs, &mn);
            g_attrs->lpVtbl->VolumeSet(g_attrs, TTSATTR_MAXVOLUME);
            g_attrs->lpVtbl->VolumeGet(g_attrs, &mx);
            g_attrs->lpVtbl->VolumeSet(g_attrs, oldv);
            if ((mx & 0xFFFFu) > (mn & 0xFFFFu)) {
                g_min_vol = mn & 0xFFFFu;
                g_max_vol = mx & 0xFFFFu;
            } else { g_has_vol = 0; }
        }
    }

    g_cur_idx = idx;
    return 0;
}

static void speak_text(int idx, int rate, int pitch, int vol, DWORD mark_id, const char *utf8) {
    if (select_voice(idx) != 0 || !g_central) {
        fprintf(stdout, "DONE %lu\n", (unsigned long)mark_id);
        fflush(stdout);
        return;
    }

    if (rate < 0) rate = 0; else if (rate > 100) rate = 100;
    if (pitch < 0) pitch = 0; else if (pitch > 100) pitch = 100;
    if (vol < 0) vol = 0; else if (vol > 100) vol = 100;

    if (g_attrs) {
        if (g_has_rate) {
            DWORD v = g_min_rate + (DWORD)(((uint64_t)(g_max_rate - g_min_rate) * (uint64_t)rate) / 100u);
            g_attrs->lpVtbl->SpeedSet(g_attrs, v);
        }
        if (g_has_pitch) {
            WORD v = (WORD)(g_min_pitch + (((uint32_t)(g_max_pitch - g_min_pitch) * (uint32_t)pitch) / 100u));
            g_attrs->lpVtbl->PitchSet(g_attrs, v);
        }
        if (g_has_vol) {
            DWORD lv = g_min_vol + (DWORD)(((uint64_t)(g_max_vol - g_min_vol) * (uint64_t)vol) / 100u);
            DWORD stereo = (lv & 0xFFFFu) | ((lv & 0xFFFFu) << 16);
            g_attrs->lpVtbl->VolumeSet(g_attrs, stereo);
        }
    }

    /* Escape backslashes and append bookmark + 1ms pause (NVDA sapi4.py convention) */
    size_t slen = strlen(utf8);
    char *esc = (char *)malloc(slen * 2 + 64);
    if (!esc) return;
    size_t pos = 0;
    for (size_t i = 0; i < slen; i++) {
        if (utf8[i] == '\\') { esc[pos++] = '\\'; esc[pos++] = '\\'; }
        else esc[pos++] = utf8[i];
    }
    pos += (size_t)snprintf(esc + pos, 60, "\\mrk=%lu\\\\PAU=1\\", (unsigned long)mark_id);
    esc[pos] = '\0';

    int wlen = MultiByteToWideChar(CP_UTF8, 0, esc, -1, NULL, 0);
    WCHAR *wtext = (WCHAR *)malloc((size_t)(wlen + 2) * sizeof(WCHAR));
    if (wtext) {
        MultiByteToWideChar(CP_UTF8, 0, esc, -1, wtext, wlen + 1);
        S4_SDATA sd;
        sd.pData = wtext;
        sd.dwSize = (DWORD)(wlen * sizeof(WCHAR));
        HRESULT hr = g_central->lpVtbl->TextData(
            g_central, 0, TTSDATAFLAG_TAGGED, sd, &g_sink, IID_ITTSBufNotifySink_V
        );
        free(wtext);
        if (FAILED(hr)) {
            fprintf(stdout, "DONE %lu\n", (unsigned long)mark_id);
            fflush(stdout);
        }
    }
    free(esc);
}

/* ---- Thread messaging so stdin commands never block the COM STA message loop ---- */
#define WM_S4_LIST   (WM_USER + 1)
#define WM_S4_SPEAK  (WM_USER + 2)
#define WM_S4_CANCEL (WM_USER + 3)
#define WM_S4_PAUSE  (WM_USER + 4)
#define WM_S4_QUIT   (WM_USER + 5)

typedef struct {
    int idx, rate, pitch, vol;
    DWORD mark_id;
    char *text;
} SpeakReq;

static DWORD g_main_tid = 0;

static int read_line(char *buf, int cap) {
    int n = 0;
    while (n < cap - 1) {
        int c = fgetc(stdin);
        if (c == EOF) return (n == 0) ? -1 : n;
        if (c == '\n') break;
        if (c != '\r') buf[n++] = (char)c;
    }
    buf[n] = '\0';
    return n;
}

static DWORD WINAPI stdin_thread(LPVOID arg) {
    (void)arg;
    char line[4096];
    while (read_line(line, (int)sizeof(line)) >= 0) {
        if (strcmp(line, "LIST") == 0) {
            PostThreadMessageA(g_main_tid, WM_S4_LIST, 0, 0);
        } else if (strcmp(line, "CANCEL") == 0) {
            PostThreadMessageA(g_main_tid, WM_S4_CANCEL, 0, 0);
        } else if (strncmp(line, "PAUSE ", 6) == 0) {
            int sw = atoi(line + 6);
            PostThreadMessageA(g_main_tid, WM_S4_PAUSE, (WPARAM)sw, 0);
        } else if (strncmp(line, "SPEAK ", 6) == 0) {
            int idx = 0, rate = 50, pitch = 50, vol = 100, blen = 0;
            unsigned long mark_id = 1;
            if (sscanf(line + 6, "%d %d %d %d %lu %d", &idx, &rate, &pitch, &vol, &mark_id, &blen) == 6 && blen >= 0 && blen <= 262144) {
                char *txt = (char *)malloc((size_t)blen + 1);
                if (txt) {
                    size_t got = (blen > 0) ? fread(txt, 1, (size_t)blen, stdin) : 0;
                    txt[got] = '\0';
                    SpeakReq *req = (SpeakReq *)malloc(sizeof(SpeakReq));
                    if (req) {
                        req->idx = idx; req->rate = rate; req->pitch = pitch; req->vol = vol;
                        req->mark_id = (DWORD)mark_id; req->text = txt;
                        PostThreadMessageA(g_main_tid, WM_S4_SPEAK, 0, (LPARAM)req);
                    } else { free(txt); }
                }
            }
        } else if (strcmp(line, "QUIT") == 0) {
            PostThreadMessageA(g_main_tid, WM_S4_QUIT, 0, 0);
            break;
        }
    }
    PostThreadMessageA(g_main_tid, WM_S4_QUIT, 0, 0);
    return 0;
}

static void handle_list(void) {
    g_num_modes = 0;
    if (g_enum) {
        g_enum->lpVtbl->Reset(g_enum);
        while (g_num_modes < MAX_S4_VOICES) {
            S4_TTSMODEINFOW m;
            memset(&m, 0, sizeof(m));
            ULONG fetched = 0;
            HRESULT hr = g_enum->lpVtbl->Next(g_enum, 1, &m, &fetched);
            if (FAILED(hr) || fetched == 0) break;
            g_modes[g_num_modes++] = m;
        }
    }
    fprintf(stdout, "VOICES %d\n", g_num_modes);
    for (int i = 0; i < g_num_modes; i++) {
        char name[512], prod[512];
        wide_to_utf8(g_modes[i].szModeName, name, sizeof(name));
        wide_to_utf8(g_modes[i].szProductName, prod, sizeof(prod));
        fprintf(stdout, "%d\t%s\t%s\t%u\n", i, name[0] ? name : prod, prod, (unsigned)g_modes[i].language.LanguageID);
    }
    fflush(stdout);
}

int main(void) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    g_main_tid = GetCurrentThreadId();
    MSG msg;
    PeekMessageA(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);

    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
        fprintf(stdout, "ERR CoInitializeEx failed\n");
        fflush(stdout);
        return 1;
    }

    HRESULT hr = CoCreateInstance(&CLSID_TTSEnumerator_V, NULL, CLSCTX_ALL, &IID_ITTSEnumW_V, (void **)&g_enum);
    if (FAILED(hr) || !g_enum) {
        fprintf(stdout, "OK 0\n");
        fflush(stdout);
        CoUninitialize();
        return 0;
    }

    fprintf(stdout, "OK 1\n");
    fflush(stdout);

    HANDLE hThread = CreateThread(NULL, 0, stdin_thread, NULL, 0, NULL);

    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_S4_LIST) {
            handle_list();
        } else if (msg.message == WM_S4_SPEAK) {
            SpeakReq *req = (SpeakReq *)msg.lParam;
            if (req) {
                speak_text(req->idx, req->rate, req->pitch, req->vol, req->mark_id, req->text);
                free(req->text);
                free(req);
            }
        } else if (msg.message == WM_S4_CANCEL) {
            if (g_central) g_central->lpVtbl->AudioReset(g_central);
        } else if (msg.message == WM_S4_PAUSE) {
            if (g_central) {
                if (msg.wParam) g_central->lpVtbl->AudioPause(g_central);
                else g_central->lpVtbl->AudioResume(g_central);
            }
        } else if (msg.message == WM_S4_QUIT) {
            break;
        } else {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    release_current_voice();
    if (g_enum) { g_enum->lpVtbl->Release(g_enum); g_enum = NULL; }
    if (hThread) CloseHandle(hThread);
    CoUninitialize();
    return 0;
}
