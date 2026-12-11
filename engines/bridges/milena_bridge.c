/*
 * milena_bridge.c - Clean C DLL bridge for Milena Polish TTS (LGPL v2.1+)
 * Converts UTF-8 Polish text into MBROLA .pho phoneme/prosody commands.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "milena.h"
#include "milena_mbrola.h"

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif

typedef struct {
    struct milena *milena;
    struct milena_mbrola_cfg *mbrola;
} MilenaHandle;

static void join_path(char *out, size_t cap, const char *dir, const char *name) {
    snprintf(out, cap, "%s/%s", dir, name);
}

EXPORT void *milena_bridge_init(const char *data_dir) {
    if (!data_dir || !*data_dir) return NULL;
    MilenaHandle *h = (MilenaHandle *)calloc(1, sizeof(MilenaHandle));
    if (!h) return NULL;

    char p_pho[1024], p_dict[1024], p_stress[1024], p_tmp[1024];
    join_path(p_pho, sizeof(p_pho), data_dir, "pl_pho.dat");
    join_path(p_dict, sizeof(p_dict), data_dir, "pl_dict.dat");
    join_path(p_stress, sizeof(p_stress), data_dir, "pl_stress.dat");

    h->milena = milena_Init(p_pho, p_dict, p_stress);
    if (!h->milena) {
        free(h);
        return NULL;
    }

    join_path(p_tmp, sizeof(p_tmp), data_dir, "pl_phraser.dat");
    if (!milena_ReadPhraser(h->milena, p_tmp)) {
        milena_Close(h->milena);
        free(h);
        return NULL;
    }

    join_path(p_tmp, sizeof(p_tmp), data_dir, "pl_mbrola.dat");
    h->mbrola = milena_InitModMbrola(p_tmp);
    if (!h->mbrola) {
        milena_Close(h->milena);
        free(h);
        return NULL;
    }

    join_path(p_tmp, sizeof(p_tmp), data_dir, "pl_udict.dat");
    milena_ReadUserDic(h->milena, p_tmp);

    join_path(p_tmp, sizeof(p_tmp), data_dir, "pl_intona.dat");
    milena_ReadInton(h->mbrola, p_tmp);

    return (void *)h;
}

EXPORT int milena_bridge_text_to_pho(void *handle, const char *utf8_text, char *out_buf, int out_len) {
    if (!handle || !utf8_text || !out_buf || out_len <= 1) return 0;
    MilenaHandle *h = (MilenaHandle *)handle;

    size_t in_len = strlen(utf8_text);
    if (in_len == 0) {
        out_buf[0] = '\0';
        return 0;
    }

    char *iso_buf = (char *)malloc(in_len * 2 + 64);
    if (!iso_buf) return 0;
    int bad = 0;
    milena_utf2iso((char *)utf8_text, iso_buf, 1, &bad);

    struct phone_buffer phb;
    phb.buf_len = 8192;
    phb.str_len = 0;
    phb.str = (char *)malloc((size_t)phb.buf_len);
    if (!phb.str) {
        free(iso_buf);
        return 0;
    }
    phb.str[0] = '\0';

    char ibuf[8192];
    char obuf[8192];
    char *par = iso_buf;
    int ptype = 0;
    int guard = 0;

    while (*par && guard < 256) {
        guard++;
        int n = milena_GetPhrase(h->milena, &par, ibuf, (int)sizeof(ibuf), &ptype);
        if (n) break;
        if ((ptype & 7) == 7) ptype = (ptype & 0xf8) | 4;
        milena_Prestresser(h->milena, ibuf, obuf, (int)sizeof(obuf));
        milena_TranslatePhrase(h->milena, (unsigned char *)obuf, ibuf, (int)sizeof(ibuf), 0);
        milena_Poststresser(ibuf, obuf, (int)sizeof(obuf));
        milena_ModMbrolaGenPhraseP(h->mbrola, obuf, &phb, ptype);
    }

    int written = phb.str_len;
    if (written >= out_len) written = out_len - 1;
    if (written > 0) {
        memcpy(out_buf, phb.str, (size_t)written);
    }
    out_buf[written] = '\0';

    free(phb.str);
    free(iso_buf);
    return written;
}

EXPORT void milena_bridge_close(void *handle) {
    if (!handle) return;
    MilenaHandle *h = (MilenaHandle *)handle;
    if (h->mbrola) milena_CloseModMbrola(h->mbrola);
    if (h->milena) milena_Close(h->milena);
    free(h);
}
