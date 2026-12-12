/*
 * VocalVault vv_abi_v1 Plugin: Silicon Systems SSI-263 / Votrax SC-02 (1984)
 * Chip Emulation: https://github.com/tgeczy/ssi263-speech (MIT License)
 * English Rules:  Public Domain NRL-1976 / SoLoud tts.cpp (CC0 / Public Domain)
 */

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "vv_engine_abi.h"
#include "darray.h"
#include "tts.h"

extern "C" {
#include "ssi263.h"
}

/* SSI-263 64-phoneme hardware codes */
enum {
    PH_PA  = 0x00, PH_E   = 0x01, PH_E1  = 0x02, PH_Y   = 0x03,
    PH_YI  = 0x04, PH_AY  = 0x05, PH_IE  = 0x06, PH_I   = 0x07,
    PH_A   = 0x08, PH_AI  = 0x09, PH_EH  = 0x0A, PH_EH1 = 0x0B,
    PH_AE  = 0x0C, PH_AE1 = 0x0D, PH_AH  = 0x0E, PH_AH1 = 0x0F,
    PH_AW  = 0x10, PH_O   = 0x11, PH_OU  = 0x12, PH_OO  = 0x13,
    PH_IU  = 0x14, PH_IU1 = 0x15, PH_U   = 0x16, PH_U1  = 0x17,
    PH_UH  = 0x18, PH_UH1 = 0x19, PH_UH2 = 0x1A, PH_UH3 = 0x1B,
    PH_ER  = 0x1C, PH_R   = 0x1D, PH_R1  = 0x1E, PH_R2  = 0x1F,
    PH_L   = 0x20, PH_L1  = 0x21, PH_LF  = 0x22, PH_W   = 0x23,
    PH_B   = 0x24, PH_D   = 0x25, PH_KV  = 0x26, PH_P   = 0x27,
    PH_T   = 0x28, PH_K   = 0x29, PH_HV  = 0x2A, PH_HVC = 0x2B,
    PH_HF  = 0x2C, PH_HFC = 0x2D, PH_HN  = 0x2E, PH_Z   = 0x2F,
    PH_S   = 0x30, PH_J   = 0x31, PH_SCH = 0x32, PH_V   = 0x33,
    PH_F   = 0x34, PH_THV = 0x35, PH_TH  = 0x36, PH_M   = 0x37,
    PH_N   = 0x38, PH_NG  = 0x39
};

struct SsiHandle {
    int initialized;
};

static void map_nrl_to_ssi263(const char *pho, int len, std::vector<uint8_t> &out) {
    out.clear();
    int i = 0;
    while (i < len) {
        char c = pho[i];
        char n = (i + 1 < len) ? pho[i + 1] : '\0';

        /* Check 2-character diphthongs and affricates first */
        if (c == 'e' && n == 'I') { out.push_back(PH_A); out.push_back(PH_AY); i += 2; continue; }
        if (c == 'a' && n == 'I') { out.push_back(PH_AH); out.push_back(PH_YI); i += 2; continue; }
        if (c == 'a' && n == 'U') { out.push_back(PH_AH); out.push_back(PH_U); i += 2; continue; }
        if (c == 'O' && n == 'I') { out.push_back(PH_AW); out.push_back(PH_YI); i += 2; continue; }
        if ((c == '@' || c == 'o') && n == 'U') { out.push_back(PH_O); out.push_back(PH_U1); i += 2; continue; }
        if (c == 't' && n == 'S') { out.push_back(PH_T); out.push_back(PH_SCH); i += 2; continue; }
        if (c == 'd' && n == 'Z') { out.push_back(PH_D); out.push_back(PH_J); i += 2; continue; }

        switch (c) {
            case ' ':
                if (!out.empty() && out.back() != PH_PA) out.push_back(PH_PA);
                break;
            case 'i': out.push_back(PH_E); break;
            case 'I': out.push_back(PH_I); break;
            case 'e': out.push_back(PH_EH); break;
            case '&': out.push_back(PH_AE); break;
            case '0': case 'a': out.push_back(PH_AH); break;
            case 'O': out.push_back(PH_AW); break;
            case 'o': out.push_back(PH_O); break;
            case 'u': out.push_back(PH_OO); break;
            case 'U': out.push_back(PH_U); break;
            case 'V': out.push_back(PH_UH); break;
            case '@': out.push_back(PH_UH1); break;
            case '3': out.push_back(PH_ER); break;
            case 'r': out.push_back(PH_R); break;
            case 'l': out.push_back(PH_L); break;
            case 'w': out.push_back(PH_W); break;
            case 'j': out.push_back(PH_Y); break;
            case 'b': out.push_back(PH_B); break;
            case 'd': out.push_back(PH_D); break;
            case 'g': out.push_back(PH_KV); break;
            case 'p': out.push_back(PH_P); break;
            case 't': out.push_back(PH_T); break;
            case 'k': out.push_back(PH_K); break;
            case 'h': out.push_back(PH_HF); break;
            case 'z': out.push_back(PH_Z); break;
            case 's': out.push_back(PH_S); break;
            case 'Z': out.push_back(PH_J); break;
            case 'S': out.push_back(PH_SCH); break;
            case 'v': out.push_back(PH_V); break;
            case 'f': out.push_back(PH_F); break;
            case 'D': out.push_back(PH_THV); break;
            case 'T': out.push_back(PH_TH); break;
            case 'm': out.push_back(PH_M); break;
            case 'n': out.push_back(PH_N); break;
            case 'N': out.push_back(PH_NG); break;
            default: break;
        }
        i++;
    }
}

extern "C" {

VV_API void *vv_init(const char *data_dir) {
    (void)data_dir;
    SsiHandle *h = (SsiHandle *)calloc(1, sizeof(SsiHandle));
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
    const int sr = 22050;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = sr;

    int base_infl = 0x44;
    int filter_freq = 0xE7;
    int monotone = 0;

    if (voice_key) {
        if (strcmp(voice_key, "deep") == 0) {
            base_infl = 0x26;
            filter_freq = 0xD4;
        } else if (strcmp(voice_key, "bright") == 0) {
            base_infl = 0x62;
            filter_freq = 0xF3;
        } else if (strcmp(voice_key, "robot") == 0) {
            base_infl = 0x3A;
            filter_freq = 0xE2;
            monotone = 1;
        }
    }

    if (rate < 0.4f) rate = 0.4f;
    if (rate > 2.5f) rate = 2.5f;
    if (pitch < 0.45f) pitch = 0.45f;
    if (pitch > 2.0f) pitch = 2.0f;

    /* Scale inflection (pitch) */
    int infl = (int)lroundf((float)base_infl * pitch);
    if (infl < 0x10) infl = 0x10;
    if (infl > 0x7C) infl = 0x7C;

    /* Map rate (0.4..2.5) to SSI-263 R2 upper nibble (4..15) */
    int rate_nib = (int)lroundf(10.0f + (rate - 1.0f) * 5.0f);
    if (rate_nib < 3) rate_nib = 3;
    if (rate_nib > 15) rate_nib = 15;
    int r2_val = (rate_nib << 4) | 0x08;

    /* Clean ASCII text */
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

    std::vector<uint8_t> codes;
    map_nrl_to_ssi263(phone.getData(), phone.getSize(), codes);

    if (codes.empty()) {
        int16_t *sil = (int16_t *)calloc(256, sizeof(int16_t));
        *out_pcm = sil;
        *out_samples = 256;
        *out_rate = sr;
        return 0;
    }

    ssi263_params params;
    ssi263_default_params(&params);
    ssi263 *chip = ssi263_new(&params, ssi263_default_rom(), (double)sr);
    if (!chip) return -1;

    /* Program SSI-263 registers: phoneme timing, transitioned inflection, A/R enabled */
    ssi263_write(chip, 3, 0x80);
    ssi263_write(chip, 0, 0xC0);
    ssi263_write(chip, 1, infl);
    ssi263_write(chip, 2, r2_val);
    ssi263_write(chip, 4, filter_freq);
    ssi263_write(chip, 3, (7 << 4) | 0x0C);

    std::vector<int16_t> pcm;
    pcm.reserve(codes.size() * 1800);

    const long max_step = sr * 2;
    std::vector<double> fbuf((size_t)max_step + 4);
    std::vector<short> sbuf((size_t)max_step + 4);

    /* Warm up 1 silent pause so initial formants settle cleanly without startup chirp */
    ssi263_write(chip, 0, PH_PA);
    long wg = ssi263_run(chip, (long)(sr * 0.02), fbuf.data());
    (void)wg;

    size_t total = codes.size();
    for (size_t idx = 0; idx < total; idx++) {
        uint8_t code = codes[idx];
        if (!monotone) {
            /* Gentle natural declination across the utterance */
            float frac = (total > 1) ? ((float)idx / (float)(total - 1)) : 0.0f;
            int cur_infl = infl + (int)lroundf(4.0f - 10.0f * frac);
            if (cur_infl < 0x10) cur_infl = 0x10;
            if (cur_infl > 0x7E) cur_infl = 0x7E;
            ssi263_write(chip, 1, cur_infl);
        }

        /* Shorten duration slightly on pauses (duration bits = 1) */
        int dur = (code == PH_PA) ? 1 : 0;
        ssi263_write(chip, 0, ((dur & 3) << 6) | (code & 0x3F));

        long n1 = ssi263_run(chip, (long)(sr * 0.001), fbuf.data());
        if (n1 > 0) {
            ssi_pcm16(fbuf.data(), (int)n1, 2.2, sbuf.data());
            pcm.insert(pcm.end(), sbuf.data(), sbuf.data() + n1);
        }
        long n2 = ssi263_run_until_request(chip, max_step, fbuf.data());
        if (n2 > 0) {
            ssi_pcm16(fbuf.data(), (int)n2, 2.2, sbuf.data());
            pcm.insert(pcm.end(), sbuf.data(), sbuf.data() + n2);
        }
    }

    /* Trailing PA + short decay tail */
    ssi263_write(chip, 0, PH_PA);
    long nt = ssi263_run(chip, (long)(sr * 0.12), fbuf.data());
    if (nt > 0) {
        ssi_pcm16(fbuf.data(), (int)nt, 2.2, sbuf.data());
        pcm.insert(pcm.end(), sbuf.data(), sbuf.data() + nt);
    }

    ssi263_free(chip);

    int out_n = (int)pcm.size();
    int16_t *res = (int16_t *)malloc((size_t)(out_n > 0 ? out_n : 256) * sizeof(int16_t));
    if (!res) return -1;
    if (out_n > 0) {
        memcpy(res, pcm.data(), (size_t)out_n * sizeof(int16_t));
    } else {
        memset(res, 0, 256 * sizeof(int16_t));
        out_n = 256;
    }

    *out_pcm = res;
    *out_samples = out_n;
    *out_rate = sr;
    return 0;
}

VV_API void vv_free(int16_t *pcm) {
    free(pcm);
}

VV_API void vv_close(void *handle) {
    free(handle);
}

} /* extern "C" */
