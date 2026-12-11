/*
 * txt2pho_bridge.cc - Clean C DLL bridge for Hadifix txt2pho (1998, AGPL-3.0)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "synthese.h"

#ifdef _WIN32
#include <process.h>
#define T2P_EXPORT extern "C" __declspec(dllexport)
#else
#include <unistd.h>
#define T2P_EXPORT extern "C" __attribute__((visibility("default")))
#endif

typedef struct {
    Synthese *synth;
    char tmp_dir[512];
    int cur_female;
    unsigned int seq;
} T2PHandle;

T2P_EXPORT void *txt2pho_bridge_init(const char *data_dir) {
    if (!data_dir || !*data_dir) return NULL;
    T2PHandle *h = (T2PHandle *)calloc(1, sizeof(T2PHandle));
    if (!h) return NULL;

    char dpath[1024];
    size_t dlen = strlen(data_dir);
    if (dlen >= sizeof(dpath) - 2) dlen = sizeof(dpath) - 2;
    memcpy(dpath, data_dir, dlen);
    if (dlen > 0 && dpath[dlen - 1] != '/' && dpath[dlen - 1] != '\\') {
        dpath[dlen++] = '/';
    }
    dpath[dlen] = '\0';

#ifdef _WIN32
    const char *td = getenv("TEMP");
    if (!td || !*td) td = getenv("TMP");
    if (!td || !*td) td = ".";
    size_t tlen = strlen(td);
    if (tlen >= sizeof(h->tmp_dir) - 2) tlen = sizeof(h->tmp_dir) - 2;
    memcpy(h->tmp_dir, td, tlen);
    if (tlen > 0 && h->tmp_dir[tlen - 1] != '/' && h->tmp_dir[tlen - 1] != '\\') {
        h->tmp_dir[tlen++] = '\\';
    }
    h->tmp_dir[tlen] = '\0';
    char pid[64];
    snprintf(pid, sizeof(pid), "%d", (int)_getpid());
#else
    strcpy(h->tmp_dir, "/tmp/");
    char pid[64];
    snprintf(pid, sizeof(pid), "%d", (int)getpid());
#endif

    h->synth = new Synthese(pid, dpath, h->tmp_dir, 0, 0);
    if (!h->synth) {
        free(h);
        return NULL;
    }
    h->cur_female = -1;
    h->seq = 0;
    return (void *)h;
}

T2P_EXPORT int txt2pho_bridge_text_to_pho(
    void *handle,
    const char *latin1_text,
    int female,
    char *out_buf,
    int out_len
) {
    if (!handle || !latin1_text || !out_buf || out_len < 64) return -1;
    out_buf[0] = '\0';
    if (!*latin1_text) return 0;

    T2PHandle *h = (T2PHandle *)handle;
    if (h->cur_female != (female ? 1 : 0)) {
        h->synth->change_voice(NULL, female ? "female" : "male");
        h->cur_female = female ? 1 : 0;
    }

    h->seq++;
    char in_file[768], out_file[768];
    snprintf(in_file, sizeof(in_file), "%svv_t2p_in_%u.txt", h->tmp_dir, h->seq);
    snprintf(out_file, sizeof(out_file), "%svv_t2p_out_%u.pho", h->tmp_dir, h->seq);

    FILE *fi = fopen(in_file, "wb");
    if (!fi) return -2;
    fputs(latin1_text, fi);
    fputc('\n', fi);
    fclose(fi);

    h->synth->talk(out_file, 8, in_file);

    int total = 0;
    FILE *fo = fopen(out_file, "rb");
    if (fo) {
        total = (int)fread(out_buf, 1, (size_t)(out_len - 1), fo);
        out_buf[total] = '\0';
        fclose(fo);
    }

    remove(in_file);
    remove(out_file);
    return total;
}

T2P_EXPORT void txt2pho_bridge_close(void *handle) {
    if (!handle) return;
    T2PHandle *h = (T2PHandle *)handle;
    if (h->synth) delete h->synth;
    free(h);
}
