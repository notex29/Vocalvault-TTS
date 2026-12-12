/*
 * VocalVault vv_abi_v1 Universal World-Language MBROLA Diphone Plugin
 * Engine: MBROLA (1996, Faculte Polytechnique de Mons, AGPL-3.0)
 * Native UTF-8 Grapheme-to-Phoneme frontends for 14 languages:
 *   fr, es, it, br, nl, sw, tr, gr, cz, hu, ro, cr, id, la
 */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "vv_engine_abi.h"

extern "C" {
#include "common.h"
#include "audio.h"
#include "parser.h"
#include "onechannel.h"
}
extern "C" {
FILE *output_file = NULL;
}


struct MbrWorldHandle {
    std::string data_dir;
    std::string loaded_voice;
    int loaded;
};

/* Decode UTF-8 string into lowercase Unicode codepoints (Latin/Greek/Turkish/etc.) */
static std::vector<uint32_t> utf8_to_lower_cps(const char *s) {
    std::vector<uint32_t> out;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = 0;
        if (*p < 0x80) {
            cp = *p++;
        } else if ((*p & 0xE0) == 0xC0 && p[1]) {
            cp = ((*p & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = ((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            p += 3;
        } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = ((*p & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
            p += 4;
        } else {
            p++;
            continue;
        }
        /* ASCII uppercase -> lowercase */
        if (cp >= 'A' && cp <= 'Z') cp += 32;
        /* Latin-1 Supplement uppercase (À-Ö, Ø-Þ) */
        else if ((cp >= 0xC0 && cp <= 0xD6) || (cp >= 0xD8 && cp <= 0xDE)) cp += 32;
        /* Turkish İ (0x130 -> 'i'), I handled per-language if needed */
        else if (cp == 0x130) cp = 'i';
        /* Latin Extended-A uppercase pairs (0x100..0x17E even -> +1, except 0x130, 0x178) */
        else if (cp == 0x178) cp = 0xFF;
        else if (cp >= 0x100 && cp <= 0x17E) {
            if (cp == 0x11E) cp = 0x11F;      /* Ğ -> ğ */
            else if (cp == 0x15E) cp = 0x15F; /* Ş -> ş */
            else if (cp == 0x152) cp = 0x153; /* Œ -> œ */
            else if (cp == 0x10C) cp = 0x10D; /* Č -> č */
            else if (cp == 0x106) cp = 0x107; /* Ć -> ć */
            else if (cp == 0x10E) cp = 0x10F; /* Ď -> ď */
            else if (cp == 0x11A) cp = 0x11B; /* Ě -> ě */
            else if (cp == 0x147) cp = 0x148; /* Ň -> ň */
            else if (cp == 0x158) cp = 0x159; /* Ř -> ř */
            else if (cp == 0x160) cp = 0x161; /* Š -> š */
            else if (cp == 0x164) cp = 0x165; /* Ť -> ť */
            else if (cp == 0x16E) cp = 0x16F; /* Ů -> ů */
            else if (cp == 0x17D) cp = 0x17E; /* Ž -> ž */
            else if (cp == 0x102) cp = 0x103; /* Ă -> ă */
            else if (cp == 0x110) cp = 0x111; /* Đ -> đ */
            else if (cp == 0x150) cp = 0x151; /* Ő -> ő */
            else if (cp == 0x170) cp = 0x171; /* Ű -> ű */
            else if (cp == 0x162) cp = 0x163; /* Ţ -> ţ */
        }
        /* Romanian Ș/Ț */
        else if (cp == 0x218) cp = 0x219;
        else if (cp == 0x21A) cp = 0x21B;
        /* Greek uppercase Α-Ω (0x391..0x3A9) -> α-ω (0x3B1..0x3C9) + accented */
        else if (cp >= 0x391 && cp <= 0x3A9) cp += 32;
        else if (cp == 0x386) cp = 0x3AC; /* Ά -> ά */
        else if (cp == 0x388) cp = 0x3AD; /* Έ -> έ */
        else if (cp == 0x389) cp = 0x3AE; /* Ή -> ή */
        else if (cp == 0x38A) cp = 0x3AF; /* Ί -> ί */
        else if (cp == 0x38C) cp = 0x3CC; /* Ό -> ό */
        else if (cp == 0x38E) cp = 0x3CD; /* Ύ -> ύ */
        else if (cp == 0x38F) cp = 0x3CE; /* Ώ -> ώ */
        out.push_back(cp);
    }
    return out;
}

struct PhoItem {
    std::string sym;
    int dur_ms;
    bool is_vowel;
};

static bool is_punct(uint32_t c) {
    return c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?' || c == '\n';
}

static void add_ph(std::vector<PhoItem> &out, const char *sym, int dur, bool vow = false) {
    out.push_back({sym, dur, vow});
}

/* =========================================================================
 * 1. FRENCH (fr1..fr4): 2 9 9~ @ E H N O R S Z _ a a~ b d e e~ f g i j k l m n o o~ p s t u v w y z
 * ========================================================================= */
static void g2p_fr(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    auto is_v = [](uint32_t c) {
        return c=='a'||c=='e'||c=='i'||c=='o'||c=='u'||c=='y'||
               c==0xE0||c==0xE2||c==0xE9||c==0xE8||c==0xEA||c==0xEB||
               c==0xEE||c==0xEF||c==0xF4||c==0xF9||c==0xFB||c==0xFC||c==0x153;
    };
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        uint32_t c2 = (i + 2 < n) ? cp[i + 2] : 0;
        bool word_end = (i + 1 >= n || cp[i + 1] == ' ' || is_punct(cp[i + 1]));
        bool c1_end = (i + 2 >= n || cp[i + 2] == ' ' || is_punct(cp[i + 2]));

        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }

        /* Trigraphs */
        if (c=='e' && c1=='a' && c2=='u') { add_ph(out, "o", 95, true); i += 3; continue; }
        if (c=='a' && c1=='i' && c2=='n' && (i+3>=n || !is_v(cp[i+3]))) { add_ph(out, "e~", 105, true); i += 3; continue; }
        if (c=='e' && c1=='i' && c2=='n' && (i+3>=n || !is_v(cp[i+3]))) { add_ph(out, "e~", 105, true); i += 3; continue; }
        if (c=='o' && c1=='i' && c2=='n' && (i+3>=n || !is_v(cp[i+3]))) { add_ph(out, "w", 55); add_ph(out, "e~", 95, true); i += 3; continue; }

        /* Digraphs */
        if (c=='o' && c1=='u') { add_ph(out, "u", 90, true); i += 2; continue; }
        if (c=='o' && c1=='i') { add_ph(out, "w", 55); add_ph(out, "a", 85, true); i += 2; continue; }
        if ((c=='a' && c1=='u') || (c=='o' && c1=='t' && c1_end)) { add_ph(out, "o", 90, true); i += 2; continue; }
        if ((c=='a' && c1=='i') || (c=='e' && c1=='i')) { add_ph(out, "E", 90, true); i += 2; continue; }
        if (c=='e' && (c1=='u' || c1==0x153)) { add_ph(out, "2", 90, true); i += 2; continue; }
        if (c=='c' && c1=='h') { add_ph(out, "S", 85); i += 2; continue; }
        if (c=='p' && c1=='h') { add_ph(out, "f", 80); i += 2; continue; }
        if (c=='g' && c1=='n') { add_ph(out, "n", 60); add_ph(out, "j", 50); i += 2; continue; }
        if (c=='q' && c1=='u') { add_ph(out, "k", 70); i += 2; continue; }
        if (c=='e' && c1=='r' && c1_end && i > 1) { add_ph(out, "e", 90, true); i += 2; continue; }
        if (c=='e' && c1=='z' && c1_end) { add_ph(out, "e", 90, true); i += 2; continue; }
        if (c=='e' && c1=='t' && c1_end) { add_ph(out, "E", 85, true); i += 2; continue; }

        /* Nasal vowels before n/m + non-vowel */
        if ((c=='a' || c=='e') && (c1=='n' || c1=='m') && (i+2>=n || (!is_v(c2) && c2!=c1))) {
            add_ph(out, "a~", 105, true); i += 2; continue;
        }
        if ((c=='i' || c=='y') && (c1=='n' || c1=='m') && (i+2>=n || (!is_v(c2) && c2!=c1))) {
            add_ph(out, "e~", 105, true); i += 2; continue;
        }
        if (c=='o' && (c1=='n' || c1=='m') && (i+2>=n || (!is_v(c2) && c2!=c1))) {
            add_ph(out, "o~", 105, true); i += 2; continue;
        }
        if (c=='u' && (c1=='n' || c1=='m') && (i+2>=n || (!is_v(c2) && c2!=c1))) {
            add_ph(out, "9~", 105, true); i += 2; continue;
        }

        /* Double consonants -> single */
        if (c == c1 && !is_v(c) && c != 'c') { i++; continue; }

        /* Silent final consonants (t, s, d, p, x, z, e) */
        if (word_end && (c=='s'||c=='t'||c=='d'||c=='p'||c=='x'||c=='z')) { i++; continue; }
        if (word_end && c=='e' && i > 1 && !is_v(cp[i-1])) { i++; continue; }

        switch (c) {
            case 'a': case 0xE0: case 0xE2: add_ph(out, "a", 85, true); break;
            case 0xE9: add_ph(out, "e", 85, true); break;
            case 0xE8: case 0xEA: case 0xEB: add_ph(out, "E", 85, true); break;
            case 'e': add_ph(out, "@", 70, true); break;
            case 'i': case 0xEE: case 0xEF: case 'y': add_ph(out, "i", 85, true); break;
            case 'o': case 0xF4: add_ph(out, "o", 85, true); break;
            case 'u': case 0xF9: case 0xFB: case 0xFC: add_ph(out, "y", 85, true); break;
            case 0xE7: add_ph(out, "s", 80); break;
            case 'c': add_ph(out, (c1=='e'||c1=='i'||c1=='y'||c1==0xE9||c1==0xE8) ? "s" : "k", 75); break;
            case 'g': add_ph(out, (c1=='e'||c1=='i'||c1=='y'||c1==0xE9||c1==0xE8) ? "Z" : "g", 70); break;
            case 'j': add_ph(out, "Z", 75); break;
            case 'r': add_ph(out, "R", 65); break;
            case 's': add_ph(out, (i>0 && is_v(cp[i-1]) && is_v(c1)) ? "z" : "s", 80); break;
            case 'x': add_ph(out, "k", 60); add_ph(out, "s", 70); break;
            case 'h': break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'k': case 'q': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': add_ph(out, "v", 70); break;
            case 'w': add_ph(out, "w", 60); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 2. SPANISH (es1, es2, es4): J L T _ a b d e f g i jj k l m n o p r rr s t tS u w x
 * ========================================================================= */
static void g2p_es(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }

        if (c=='c' && c1=='h') { add_ph(out, "tS", 85); i += 2; continue; }
        if (c=='l' && c1=='l') { add_ph(out, "L", 70); i += 2; continue; }
        if (c=='r' && c1=='r') { add_ph(out, "rr", 85); i += 2; continue; }
        if (c=='q' && c1=='u') { add_ph(out, "k", 70); i += 2; continue; }
        if (c=='g' && c1=='u' && (i+2<n && (cp[i+2]=='e'||cp[i+2]=='i'||cp[i+2]==0xE9||cp[i+2]==0xED))) {
            add_ph(out, "g", 65); i += 2; continue;
        }
        switch (c) {
            case 'a': case 0xE1: add_ph(out, "a", 85, true); break;
            case 'e': case 0xE9: add_ph(out, "e", 85, true); break;
            case 'i': case 0xED: case 'y': add_ph(out, "i", 85, true); break;
            case 'o': case 0xF3: add_ph(out, "o", 85, true); break;
            case 'u': case 0xFA: case 0xFC: add_ph(out, "u", 85, true); break;
            case 0xF1: add_ph(out, "J", 75); break; /* ñ */
            case 'c': add_ph(out, (c1=='e'||c1=='i'||c1==0xE9||c1==0xED) ? "T" : "k", 75); break;
            case 'z': add_ph(out, "T", 80); break;
            case 'g': add_ph(out, (c1=='e'||c1=='i'||c1==0xE9||c1==0xED) ? "x" : "g", 70); break;
            case 'j': add_ph(out, "x", 80); break;
            case 'v': case 'b': add_ph(out, "b", 65); break;
            case 'h': break;
            case 'r': add_ph(out, (i==0 || cp[i-1]==' ') ? "rr" : "r", 65); break;
            case 'x': add_ph(out, "k", 55); add_ph(out, "s", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'k': case 'q': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'w': add_ph(out, "w", 60); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 3. ITALIAN (it3, it4): E E1 J L O O1 S Z _ a a1 b d dZ dz e e1 f g i i1 j k l m n o o1 p r s t tS ts u u1 v w z
 * ========================================================================= */
static void g2p_it(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        uint32_t c2 = (i + 2 < n) ? cp[i + 2] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }

        if (c=='g' && c1=='l' && c2=='i') { add_ph(out, "L", 75); add_ph(out, "i", 75, true); i += 3; continue; }
        if (c=='s' && c1=='c' && (c2=='e'||c2=='i')) { add_ph(out, "S", 85); i += 2; continue; }
        if (c=='c' && c1=='h') { add_ph(out, "k", 70); i += 2; continue; }
        if (c=='g' && c1=='h') { add_ph(out, "g", 70); i += 2; continue; }
        if (c=='g' && c1=='n') { add_ph(out, "J", 75); i += 2; continue; }
        if (c=='q' && c1=='u') { add_ph(out, "k", 65); add_ph(out, "w", 55); i += 2; continue; }

        switch (c) {
            case 'a': case 0xE0: case 0xE1: add_ph(out, "a", 85, true); break;
            case 'e': case 0xE9: add_ph(out, "e", 85, true); break;
            case 0xE8: add_ph(out, "E", 85, true); break;
            case 'i': case 0xEC: case 0xED: case 'y': add_ph(out, "i", 85, true); break;
            case 'o': case 0xF3: add_ph(out, "o", 85, true); break;
            case 0xF2: add_ph(out, "O", 85, true); break;
            case 'u': case 0xF9: case 0xFA: add_ph(out, "u", 85, true); break;
            case 'c': add_ph(out, (c1=='e'||c1=='i'||c1==0xE8||c1==0xE9) ? "tS" : "k", 75); break;
            case 'g': add_ph(out, (c1=='e'||c1=='i'||c1==0xE8||c1==0xE9) ? "dZ" : "g", 70); break;
            case 'z': add_ph(out, "ts", 80); break;
            case 'h': break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'j': add_ph(out, "j", 60); break;
            case 'k': case 'q': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': add_ph(out, "v", 70); break;
            case 'w': add_ph(out, "w", 60); break;
            case 'x': add_ph(out, "k", 55); add_ph(out, "s", 65); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 4. BRAZILIAN PORTUGUESE (br1..br3): @ _ a am b d e ee em f g h i im j k l m n nh o om oo p r r2 rr s s2 t u um v w x y z
 * ========================================================================= */
static void g2p_br(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    auto is_v = [](uint32_t c) {
        return c=='a'||c=='e'||c=='i'||c=='o'||c=='u'||c==0xE1||c==0xE2||c==0xE3||c==0xE9||c==0xEA||c==0xED||c==0xF3||c==0xF4||c==0xF5||c==0xFA;
    };
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        uint32_t c2 = (i + 2 < n) ? cp[i + 2] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }

        if (c=='n' && c1=='h') { add_ph(out, "nh", 75); i += 2; continue; }
        if (c=='l' && c1=='h') { add_ph(out, "l", 55); add_ph(out, "j", 45); i += 2; continue; }
        if (c=='c' && c1=='h') { add_ph(out, "x", 85); i += 2; continue; }
        if (c=='r' && c1=='r') { add_ph(out, "rr", 85); i += 2; continue; }
        if (c=='s' && c1=='s') { add_ph(out, "s", 80); i += 2; continue; }
        if (c=='q' && c1=='u' && (c2=='e'||c2=='i')) { add_ph(out, "k", 70); i += 2; continue; }
        if (c=='a' && (c1=='n'||c1=='m') && (i+2>=n || !is_v(c2))) { add_ph(out, "am", 95, true); i += 2; continue; }
        if (c=='e' && (c1=='n'||c1=='m') && (i+2>=n || !is_v(c2))) { add_ph(out, "em", 95, true); i += 2; continue; }
        if (c=='i' && (c1=='n'||c1=='m') && (i+2>=n || !is_v(c2))) { add_ph(out, "im", 95, true); i += 2; continue; }
        if (c=='o' && (c1=='n'||c1=='m') && (i+2>=n || !is_v(c2))) { add_ph(out, "om", 95, true); i += 2; continue; }
        if (c=='u' && (c1=='n'||c1=='m') && (i+2>=n || !is_v(c2))) { add_ph(out, "um", 95, true); i += 2; continue; }

        switch (c) {
            case 'a': case 0xE1: case 0xE2: case 0xE0: add_ph(out, "a", 85, true); break;
            case 0xE3: add_ph(out, "am", 95, true); break;
            case 'e': case 0xEA: add_ph(out, "e", 85, true); break;
            case 0xE9: add_ph(out, "ee", 85, true); break;
            case 'i': case 0xED: case 'y': add_ph(out, "i", 85, true); break;
            case 'o': case 0xF4: add_ph(out, "o", 85, true); break;
            case 0xF3: add_ph(out, "oo", 85, true); break;
            case 0xF5: add_ph(out, "om", 95, true); break;
            case 'u': case 0xFA: add_ph(out, "u", 85, true); break;
            case 0xE7: add_ph(out, "s", 80); break;
            case 'c': add_ph(out, (c1=='e'||c1=='i'||c1==0xE9||c1==0xED) ? "s" : "k", 75); break;
            case 'g': add_ph(out, (c1=='e'||c1=='i'||c1==0xE9||c1==0xED) ? "j" : "g", 70); break;
            case 'j': add_ph(out, "j", 75); break;
            case 'x': add_ph(out, "x", 80); break;
            case 's': add_ph(out, (i>0 && is_v(cp[i-1]) && is_v(c1)) ? "z" : "s", 80); break;
            case 'r': add_ph(out, (i==0 || cp[i-1]==' ') ? "rr" : "r", 65); break;
            case 'h': break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'k': case 'q': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': add_ph(out, "v", 70); break;
            case 'w': add_ph(out, "w", 60); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 5. TURKISH (tr1, tr2): @ @' G I L S Z _ a b d dZ e f g h j k l m n o p r s t tS u v y z
 * ========================================================================= */
static void g2p_tr(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    for (uint32_t c : cp) {
        if (c == ' ') { add_ph(out, "_", 35); continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); continue; }
        switch (c) {
            case 'a': case 0xE2: add_ph(out, "a", 85, true); break;
            case 'e': add_ph(out, "e", 85, true); break;
            case 0x131: add_ph(out, "I", 85, true); break; /* ı dotless */
            case 'i': case 0xEE: add_ph(out, "I", 85, true); break;
            case 'o': add_ph(out, "o", 85, true); break;
            case 0xF6: add_ph(out, "@", 85, true); break; /* ö */
            case 'u': case 0xFB: add_ph(out, "u", 85, true); break;
            case 0xFC: add_ph(out, "y", 85, true); break; /* ü */
            case 'c': add_ph(out, "dZ", 80); break;
            case 0xE7: add_ph(out, "tS", 85); break; /* ç */
            case 0x11F: add_ph(out, "G", 60); break; /* ğ */
            case 0x15F: add_ph(out, "S", 85); break; /* ş */
            case 'j': add_ph(out, "Z", 75); break;
            case 'y': add_ph(out, "j", 60); break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'g': add_ph(out, "g", 65); break;
            case 'h': add_ph(out, "h", 70); break;
            case 'k': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': add_ph(out, "v", 70); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
    }
}

/* =========================================================================
 * 6. GREEK (gr1, gr2): C D G T _ a b c d e f g gj i j jj k l m n o p r s t ts tz u v x z
 * ========================================================================= */
static void g2p_gr(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }

        /* Greek digraphs */
        if ((c==0x3BF || c==0x3CC) && (c1==0x3C5 || c1==0x3CD)) { add_ph(out, "u", 85, true); i += 2; continue; } /* ου */
        if ((c==0x3B1 || c==0x3AC) && (c1==0x3B9 || c1==0x3AF)) { add_ph(out, "e", 85, true); i += 2; continue; } /* αι */
        if ((c==0x3B5 || c==0x3AD) && (c1==0x3B9 || c1==0x3AF)) { add_ph(out, "i", 85, true); i += 2; continue; } /* ει */
        if ((c==0x3BF || c==0x3CC) && (c1==0x3B9 || c1==0x3AF)) { add_ph(out, "i", 85, true); i += 2; continue; } /* οι */
        if (c==0x3BC && c1==0x3C0) { add_ph(out, "b", 65); i += 2; continue; } /* μπ */
        if (c==0x3BD && c1==0x3C4) { add_ph(out, "d", 65); i += 2; continue; } /* ντ */
        if (c==0x3B3 && (c1==0x3BA || c1==0x3B3)) { add_ph(out, "g", 65); i += 2; continue; } /* γκ/γγ */
        if (c==0x3C4 && c1==0x3C3) { add_ph(out, "ts", 80); i += 2; continue; } /* τσ */
        if (c==0x3C4 && c1==0x3B6) { add_ph(out, "tz", 80); i += 2; continue; } /* τζ */
        if ((c==0x3B1 || c==0x3AC) && (c1==0x3C5 || c1==0x3CD)) { add_ph(out, "a", 80, true); add_ph(out, "v", 65); i += 2; continue; } /* αυ */
        if ((c==0x3B5 || c==0x3AD) && (c1==0x3C5 || c1==0x3CD)) { add_ph(out, "e", 80, true); add_ph(out, "v", 65); i += 2; continue; } /* ευ */

        switch (c) {
            case 0x3B1: case 0x3AC: case 'a': add_ph(out, "a", 85, true); break; /* α */
            case 0x3B5: case 0x3AD: case 'e': add_ph(out, "e", 85, true); break; /* ε */
            case 0x3B7: case 0x3AE: case 0x3B9: case 0x3AF: case 0x3C5: case 0x3CD: case 'i': add_ph(out, "i", 85, true); break; /* η ι υ */
            case 0x3BF: case 0x3CC: case 0x3C9: case 0x3CE: case 'o': add_ph(out, "o", 85, true); break; /* ο ω */
            case 'u': add_ph(out, "u", 85, true); break;
            case 0x3B2: case 'v': add_ph(out, "v", 70); break; /* β */
            case 0x3B3: add_ph(out, "G", 70); break; /* γ */
            case 0x3B4: add_ph(out, "D", 70); break; /* δ */
            case 0x3B6: case 'z': add_ph(out, "z", 75); break; /* ζ */
            case 0x3B8: add_ph(out, "T", 80); break; /* θ */
            case 0x3BA: case 'k': add_ph(out, "k", 70); break; /* κ */
            case 0x3BB: case 'l': add_ph(out, "l", 65); break; /* λ */
            case 0x3BC: case 'm': add_ph(out, "m", 65); break; /* μ */
            case 0x3BD: case 'n': add_ph(out, "n", 65); break; /* ν */
            case 0x3BE: add_ph(out, "k", 55); add_ph(out, "s", 65); break; /* ξ */
            case 0x3C0: case 'p': add_ph(out, "p", 70); break; /* π */
            case 0x3C1: case 'r': add_ph(out, "r", 65); break; /* ρ */
            case 0x3C3: case 0x3C2: case 's': add_ph(out, "s", 80); break; /* σ ς */
            case 0x3C4: case 't': add_ph(out, "t", 70); break; /* τ */
            case 0x3C6: case 'f': add_ph(out, "f", 80); break; /* φ */
            case 0x3C7: add_ph(out, "x", 80); break; /* χ */
            case 0x3C8: add_ph(out, "p", 55); add_ph(out, "s", 65); break; /* ψ */
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'g': add_ph(out, "g", 65); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 7. DUTCH (nl2, nl3): 2 9y @ A Au E Ei G I N O R S Z _ a b d e f g h i j k l m n o p r s t u v w y z
 * ========================================================================= */
static void g2p_nl(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }

        if (c=='a' && c1=='a') { add_ph(out, "a", 100, true); i += 2; continue; }
        if (c=='e' && c1=='e') { add_ph(out, "e", 100, true); i += 2; continue; }
        if (c=='o' && c1=='o') { add_ph(out, "o", 100, true); i += 2; continue; }
        if (c=='u' && c1=='u') { add_ph(out, "y", 100, true); i += 2; continue; }
        if (c=='i' && c1=='e') { add_ph(out, "i", 90, true); i += 2; continue; }
        if (c=='o' && c1=='e') { add_ph(out, "u", 90, true); i += 2; continue; }
        if (c=='e' && c1=='u') { add_ph(out, "2", 95, true); i += 2; continue; }
        if ((c=='i' && c1=='j') || (c=='e' && c1=='i')) { add_ph(out, "Ei", 100, true); i += 2; continue; }
        if (c=='u' && c1=='i') { add_ph(out, "9y", 100, true); i += 2; continue; }
        if ((c=='a' && c1=='u') || (c=='o' && c1=='u')) { add_ph(out, "Au", 100, true); i += 2; continue; }
        if (c=='c' && c1=='h') { add_ph(out, "G", 80); i += 2; continue; }
        if (c=='n' && c1=='g') { add_ph(out, "N", 75); i += 2; continue; }
        if (c=='s' && c1=='j') { add_ph(out, "S", 85); i += 2; continue; }

        switch (c) {
            case 'a': add_ph(out, "A", 80, true); break;
            case 'e': add_ph(out, "E", 80, true); break;
            case 'i': add_ph(out, "I", 80, true); break;
            case 'o': add_ph(out, "O", 80, true); break;
            case 'u': add_ph(out, "@", 80, true); break;
            case 'g': add_ph(out, "G", 75); break;
            case 'c': add_ph(out, (c1=='e'||c1=='i') ? "s" : "k", 75); break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'h': add_ph(out, "h", 70); break;
            case 'j': add_ph(out, "j", 60); break;
            case 'k': case 'q': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': add_ph(out, "v", 70); break;
            case 'w': add_ph(out, "w", 65); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 8. SWEDISH (sw1, sw2): 2 2: 9 @ A: C E: I N O S U Y _ a b d e e: f g h i: j k l m n o: p r s t u: v y:
 * ========================================================================= */
static void g2p_sw(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }

        if ((c=='s' && c1=='j') || (c=='s' && c1=='k' && i+2<n && (cp[i+2]=='e'||cp[i+2]=='i'||cp[i+2]=='y'||cp[i+2]==0xE4||cp[i+2]==0xF6))) {
            add_ph(out, "S", 85); i += 2; continue;
        }
        if (c=='t' && c1=='j') { add_ph(out, "C", 85); i += 2; continue; }
        if (c=='n' && c1=='g') { add_ph(out, "N", 75); i += 2; continue; }

        switch (c) {
            case 'a': add_ph(out, "a", 85, true); break;
            case 0xE5: add_ph(out, "o:", 95, true); break; /* å */
            case 0xE4: add_ph(out, "E:", 95, true); break; /* ä */
            case 0xF6: add_ph(out, "2:", 95, true); break; /* ö */
            case 'e': case 0xE9: add_ph(out, "e", 85, true); break;
            case 'i': add_ph(out, "I", 85, true); break;
            case 'o': add_ph(out, "O", 85, true); break;
            case 'u': add_ph(out, "u:", 90, true); break;
            case 'y': add_ph(out, "Y", 85, true); break;
            case 'c': add_ph(out, (c1=='e'||c1=='i') ? "s" : "k", 75); break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'g': add_ph(out, "g", 65); break;
            case 'h': add_ph(out, "h", 70); break;
            case 'j': add_ph(out, "j", 60); break;
            case 'k': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': case 'w': add_ph(out, "v", 70); break;
            case 'z': add_ph(out, "s", 80); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 9. CZECH (cz1): D N S T Z _ a a: b c d e e: f g h i i: j k l m n o o: p r r\ s t tS u u: v x y: z
 * ========================================================================= */
static void g2p_cz(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }
        if (c=='c' && c1=='h') { add_ph(out, "x", 80); i += 2; continue; }
        switch (c) {
            case 'a': add_ph(out, "a", 80, true); break;
            case 0xE1: add_ph(out, "a:", 110, true); break;
            case 'e': add_ph(out, "e", 80, true); break;
            case 0xE9: add_ph(out, "e:", 110, true); break;
            case 0x11B: add_ph(out, "j", 45); add_ph(out, "e", 80, true); break; /* ě */
            case 'i': case 'y': add_ph(out, "i", 80, true); break;
            case 0xED: case 0xFD: add_ph(out, "i:", 110, true); break;
            case 'o': add_ph(out, "o", 80, true); break;
            case 0xF3: add_ph(out, "o:", 110, true); break;
            case 'u': add_ph(out, "u", 80, true); break;
            case 0xFA: case 0x16F: add_ph(out, "u:", 110, true); break;
            case 'c': add_ph(out, "c", 80); break;
            case 0x10D: add_ph(out, "tS", 85); break; /* č */
            case 0x10F: add_ph(out, "D", 70); break;  /* ď */
            case 0x148: add_ph(out, "N", 70); break;  /* ň */
            case 0x159: add_ph(out, "r\\", 75); break;/* ř */
            case 0x161: add_ph(out, "S", 85); break;  /* š */
            case 0x165: add_ph(out, "T", 75); break;  /* ť */
            case 0x17E: add_ph(out, "Z", 80); break;  /* ž */
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'g': add_ph(out, "g", 65); break;
            case 'h': add_ph(out, "h", 70); break;
            case 'j': add_ph(out, "j", 60); break;
            case 'k': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': case 'w': add_ph(out, "v", 70); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 10. HUNGARIAN (hu1): 2 2: E J O S Z _ a: b d d' dZ dz e: f g h i i: j k l m n o o: p r s t t' tS ts u u: v y y: z
 * ========================================================================= */
static void g2p_hu(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }
        if (c=='c' && c1=='s') { add_ph(out, "tS", 85); i += 2; continue; }
        if (c=='s' && c1=='z') { add_ph(out, "s", 80); i += 2; continue; }
        if (c=='z' && c1=='s') { add_ph(out, "Z", 80); i += 2; continue; }
        if (c=='g' && c1=='y') { add_ph(out, "d'", 70); i += 2; continue; }
        if (c=='n' && c1=='y') { add_ph(out, "J", 75); i += 2; continue; }
        if (c=='t' && c1=='y') { add_ph(out, "t'", 75); i += 2; continue; }
        if (c=='l' && c1=='y') { add_ph(out, "j", 60); i += 2; continue; }
        switch (c) {
            case 'a': add_ph(out, "O", 80, true); break;
            case 0xE1: add_ph(out, "a:", 110, true); break;
            case 'e': add_ph(out, "E", 80, true); break;
            case 0xE9: add_ph(out, "e:", 110, true); break;
            case 'i': add_ph(out, "i", 80, true); break;
            case 0xED: add_ph(out, "i:", 110, true); break;
            case 'o': add_ph(out, "o", 80, true); break;
            case 0xF3: add_ph(out, "o:", 110, true); break;
            case 0xF6: add_ph(out, "2", 80, true); break;
            case 0x151: add_ph(out, "2:", 110, true); break;
            case 'u': add_ph(out, "u", 80, true); break;
            case 0xFA: add_ph(out, "u:", 110, true); break;
            case 0xFC: add_ph(out, "y", 80, true); break;
            case 0x171: add_ph(out, "y:", 110, true); break;
            case 's': add_ph(out, "S", 85); break;
            case 'c': add_ph(out, "ts", 80); break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'g': add_ph(out, "g", 65); break;
            case 'h': add_ph(out, "h", 70); break;
            case 'j': add_ph(out, "j", 60); break;
            case 'k': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': case 'w': add_ph(out, "v", 70); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 11. ROMANIAN (ro1): 1 @ C E G I J O S T _ a b d e f g h i j k l m n o p r s t u v w z
 * ========================================================================= */
static void g2p_ro(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }
        if (c=='c' && c1=='h') { add_ph(out, "k", 70); i += 2; continue; }
        if (c=='g' && c1=='h') { add_ph(out, "g", 65); i += 2; continue; }
        switch (c) {
            case 'a': add_ph(out, "a", 85, true); break;
            case 0x103: add_ph(out, "@", 80, true); break; /* ă */
            case 0xE2: case 0xEE: add_ph(out, "1", 85, true); break; /* â î */
            case 'e': add_ph(out, "e", 85, true); break;
            case 'i': add_ph(out, "i", 85, true); break;
            case 'o': add_ph(out, "o", 85, true); break;
            case 'u': add_ph(out, "u", 85, true); break;
            case 'c': add_ph(out, (c1=='e'||c1=='i') ? "C" : "k", 75); break;
            case 'g': add_ph(out, (c1=='e'||c1=='i') ? "G" : "g", 70); break;
            case 0x15F: case 0x219: add_ph(out, "S", 85); break; /* ş ș */
            case 0x163: case 0x21B: add_ph(out, "T", 80); break; /* ţ ț */
            case 'j': add_ph(out, "J", 75); break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'h': add_ph(out, "h", 70); break;
            case 'k': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': add_ph(out, "v", 70); break;
            case 'w': add_ph(out, "w", 60); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 12. CROATIAN (cr1): J L S Z _ a b d dZ dZ' e f g i j k l m n o p r s t tS tS' ts u v x z
 * ========================================================================= */
static void g2p_cr(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }
        if (c=='l' && c1=='j') { add_ph(out, "L", 75); i += 2; continue; }
        if (c=='n' && c1=='j') { add_ph(out, "J", 75); i += 2; continue; }
        if (c=='d' && c1==0x17E) { add_ph(out, "dZ", 80); i += 2; continue; }
        switch (c) {
            case 'a': add_ph(out, "a", 85, true); break;
            case 'e': add_ph(out, "e", 85, true); break;
            case 'i': add_ph(out, "i", 85, true); break;
            case 'o': add_ph(out, "o", 85, true); break;
            case 'u': add_ph(out, "u", 85, true); break;
            case 'c': add_ph(out, "ts", 80); break;
            case 0x10D: add_ph(out, "tS", 85); break;  /* č */
            case 0x107: add_ph(out, "tS'", 85); break; /* ć */
            case 0x111: add_ph(out, "dZ'", 80); break; /* đ */
            case 0x161: add_ph(out, "S", 85); break;   /* š */
            case 0x17E: add_ph(out, "Z", 80); break;   /* ž */
            case 'h': add_ph(out, "x", 75); break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'g': add_ph(out, "g", 65); break;
            case 'j': add_ph(out, "j", 60); break;
            case 'k': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'v': add_ph(out, "v", 70); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 13. INDONESIAN (id1): @ I N OI Q U V _ aI aU b d dZ e f g h j k l m n nY p r s t tS w z
 * ========================================================================= */
static void g2p_id(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }
        if (c=='n' && c1=='g') { add_ph(out, "N", 75); i += 2; continue; }
        if (c=='n' && c1=='y') { add_ph(out, "nY", 75); i += 2; continue; }
        if (c=='a' && c1=='i') { add_ph(out, "aI", 95, true); i += 2; continue; }
        if (c=='a' && c1=='u') { add_ph(out, "aU", 95, true); i += 2; continue; }
        if (c=='o' && c1=='i') { add_ph(out, "OI", 95, true); i += 2; continue; }
        if (c=='s' && c1=='y') { add_ph(out, "s", 80); i += 2; continue; }
        switch (c) {
            case 'a': add_ph(out, "V", 85, true); break;
            case 'e': add_ph(out, "e", 85, true); break;
            case 'i': add_ph(out, "I", 85, true); break;
            case 'o': add_ph(out, "Q", 85, true); break;
            case 'u': add_ph(out, "U", 85, true); break;
            case 'c': add_ph(out, "tS", 85); break;
            case 'j': add_ph(out, "dZ", 80); break;
            case 'y': add_ph(out, "j", 60); break;
            case 'v': case 'f': add_ph(out, "f", 80); break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'g': add_ph(out, "g", 65); break;
            case 'h': add_ph(out, "h", 70); break;
            case 'k': case 'q': add_ph(out, "k", 70); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'w': add_ph(out, "w", 60); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
        i++;
    }
}

/* =========================================================================
 * 14. CLASSICAL LATIN (la1): E I N O OE U _ a a: aE aU b d e: f g h i: j k l m n o: p r s t u: w y z
 * ========================================================================= */
static void g2p_la(const std::vector<uint32_t> &cp, std::vector<PhoItem> &out) {
    size_t n = cp.size();
    for (size_t i = 0; i < n; ) {
        uint32_t c = cp[i];
        uint32_t c1 = (i + 1 < n) ? cp[i + 1] : 0;
        if (c == ' ') { add_ph(out, "_", 35); i++; continue; }
        if (is_punct(c)) { add_ph(out, "_", (c==','||c==';') ? 140 : 210); i++; continue; }
        if (c=='a' && c1=='e') { add_ph(out, "aE", 100, true); i += 2; continue; }
        if (c=='a' && c1=='u') { add_ph(out, "aU", 100, true); i += 2; continue; }
        if (c=='o' && c1=='e') { add_ph(out, "OE", 100, true); i += 2; continue; }
        if (c=='q' && c1=='u') { add_ph(out, "k", 65); add_ph(out, "w", 55); i += 2; continue; }
        if (c=='p' && c1=='h') { add_ph(out, "p_h", 75); i += 2; continue; }
        if (c=='t' && c1=='h') { add_ph(out, "t_h", 75); i += 2; continue; }
        if (c=='c' && c1=='h') { add_ph(out, "k_h", 75); i += 2; continue; }
        switch (c) {
            case 'a': add_ph(out, "a", 85, true); break;
            case 0x101: add_ph(out, "a:", 115, true); break;
            case 'e': add_ph(out, "E", 85, true); break;
            case 0x113: add_ph(out, "e:", 115, true); break;
            case 'i': add_ph(out, "I", 85, true); break;
            case 0x12B: add_ph(out, "i:", 115, true); break;
            case 'o': add_ph(out, "O", 85, true); break;
            case 0x14D: add_ph(out, "o:", 115, true); break;
            case 'u': add_ph(out, "U", 85, true); break;
            case 0x16B: add_ph(out, "u:", 115, true); break;
            case 'y': add_ph(out, "y", 85, true); break;
            case 'c': case 'k': case 'q': add_ph(out, "k", 70); break;
            case 'v': case 'w': add_ph(out, "w", 65); break;
            case 'x': add_ph(out, "k", 55); add_ph(out, "s", 65); break;
            case 'b': add_ph(out, "b", 65); break;
            case 'd': add_ph(out, "d", 65); break;
            case 'f': add_ph(out, "f", 80); break;
            case 'g': add_ph(out, "g", 65); break;
            case 'h': add_ph(out, "h", 65); break;
            case 'j': add_ph(out, "j", 60); break;
            case 'l': add_ph(out, "l", 65); break;
            case 'm': add_ph(out, "m", 65); break;
            case 'n': add_ph(out, "n", 65); break;
            case 'p': add_ph(out, "p", 70); break;
            case 'r': add_ph(out, "r", 65); break;
            case 's': add_ph(out, "s", 80); break;
            case 't': add_ph(out, "t", 70); break;
            case 'z': add_ph(out, "z", 75); break;
            default: break;
        }
        i++;
    }
}

static bool is_female_voice(const char *vk) {
    return (strcmp(vk, "fr2") == 0 || strcmp(vk, "fr4") == 0 ||
            strcmp(vk, "it4") == 0 || strcmp(vk, "nl3") == 0 ||
            strcmp(vk, "sw2") == 0 || strcmp(vk, "tr2") == 0 ||
            strcmp(vk, "cz1") == 0 || strcmp(vk, "hu1") == 0);
}

extern "C" {

VV_API void *vv_init(const char *data_dir) {
    MbrWorldHandle *h = new MbrWorldHandle();
    h->data_dir = data_dir ? data_dir : "";
    h->loaded = 0;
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
    if (!handle || !voice_key || !utf8_text || !out_pcm || !out_samples || !out_rate) return -1;
    MbrWorldHandle *h = (MbrWorldHandle *)handle;
    *out_pcm = NULL;
    *out_samples = 0;
    *out_rate = 16000;

    /* Load requested MBROLA voice file from data_dir/<voice_key> */
    if (!h->loaded || h->loaded_voice != voice_key) {
        if (h->loaded) {
            close_MBR();
            h->loaded = 0;
        }
        std::string vpath = h->data_dir;
        if (!vpath.empty() && vpath.back() != '/' && vpath.back() != '\\') vpath += "/";
        vpath += voice_key;
        if (init_MBR((char *)vpath.c_str()) != 0) {
            return -2;
        }
        setNoError_MBR(1);
        h->loaded = 1;
        h->loaded_voice = voice_key;
    }

    if (rate < 0.4f) rate = 0.4f;
    if (rate > 2.8f) rate = 2.8f;
    if (pitch < 0.5f) pitch = 0.5f;
    if (pitch > 2.0f) pitch = 2.0f;

    std::vector<uint32_t> cps = utf8_to_lower_cps(utf8_text);
    std::vector<PhoItem> items;
    items.reserve(cps.size() * 2 + 8);
    add_ph(items, "_", 60);

    /* Dispatch to native G2P by 2-letter voice prefix */
    if (strncmp(voice_key, "fr", 2) == 0) g2p_fr(cps, items);
    else if (strncmp(voice_key, "es", 2) == 0) g2p_es(cps, items);
    else if (strncmp(voice_key, "it", 2) == 0) g2p_it(cps, items);
    else if (strncmp(voice_key, "br", 2) == 0) g2p_br(cps, items);
    else if (strncmp(voice_key, "nl", 2) == 0) g2p_nl(cps, items);
    else if (strncmp(voice_key, "sw", 2) == 0) g2p_sw(cps, items);
    else if (strncmp(voice_key, "tr", 2) == 0) g2p_tr(cps, items);
    else if (strncmp(voice_key, "gr", 2) == 0) g2p_gr(cps, items);
    else if (strncmp(voice_key, "cz", 2) == 0) g2p_cz(cps, items);
    else if (strncmp(voice_key, "hu", 2) == 0) g2p_hu(cps, items);
    else if (strncmp(voice_key, "ro", 2) == 0) g2p_ro(cps, items);
    else if (strncmp(voice_key, "cr", 2) == 0) g2p_cr(cps, items);
    else if (strncmp(voice_key, "id", 2) == 0) g2p_id(cps, items);
    else if (strncmp(voice_key, "la", 2) == 0) g2p_la(cps, items);
    else g2p_es(cps, items);

    add_ph(items, "_", 80);

    float base_f0 = (is_female_voice(voice_key) ? 205.0f : 118.0f) * pitch;
    float dur_scale = 1.0f / rate;

    std::string pho_script;
    pho_script.reserve(items.size() * 24);
    size_t total = items.size();
    char line[96];
    for (size_t i = 0; i < total; i++) {
        int d = (int)lroundf((float)items[i].dur_ms * dur_scale);
        if (d < 20) d = 20;
        if (items[i].is_vowel) {
            float frac = (total > 1) ? ((float)i / (float)(total - 1)) : 0.0f;
            int f0a = (int)lroundf(base_f0 * (1.10f - 0.16f * frac));
            int f0b = (int)lroundf(base_f0 * (1.02f - 0.16f * frac));
            snprintf(line, sizeof(line), "%s %d 20 %d 80 %d\n", items[i].sym.c_str(), d, f0a, f0b);
        } else {
            snprintf(line, sizeof(line), "%s %d\n", items[i].sym.c_str(), d);
        }
        pho_script += line;
    }
    pho_script += "#\n";

    reset_MBR();
    setVolumeRatio_MBR(1.0f);

    std::vector<int16_t> pcm;
    pcm.reserve(items.size() * 1200);
    int16_t tmp[4096];

    size_t pos = 0;
    size_t slen = pho_script.size();
    char chunk_buf[1025];
    while (pos < slen) {
        size_t take = slen - pos;
        if (take > 1024) take = 1024;
        memcpy(chunk_buf, pho_script.data() + pos, take);
        chunk_buf[take] = '\0';
        int w = write_MBR(chunk_buf);
        if (w > 0) pos += (size_t)w;
        int got = read_MBR(tmp, 4096);
        while (got > 0) {
            pcm.insert(pcm.end(), tmp, tmp + got);
            got = read_MBR(tmp, 4096);
        }
        if (w == 0 && got <= 0) break;
    }

    flush_MBR();
    for (int guard = 0; guard < 10000; guard++) {
        int got = read_MBR(tmp, 4096);
        if (got <= 0) break;
        pcm.insert(pcm.end(), tmp, tmp + got);
    }

    int out_n = (int)pcm.size();
    int16_t *res = (int16_t *)malloc((size_t)(out_n > 0 ? out_n : 256) * sizeof(int16_t));
    if (!res) return -3;
    if (out_n > 0) {
        memcpy(res, pcm.data(), (size_t)out_n * sizeof(int16_t));
    } else {
        memset(res, 0, 256 * sizeof(int16_t));
        out_n = 256;
    }

    *out_pcm = res;
    *out_samples = out_n;
    *out_rate = getFreq_MBR();
    return 0;
}

VV_API void vv_free(int16_t *pcm) { free(pcm); }

VV_API void vv_close(void *handle) {
    if (!handle) return;
    MbrWorldHandle *h = (MbrWorldHandle *)handle;
    if (h->loaded) {
        close_MBR();
        h->loaded = 0;
    }
    delete h;
}

} /* extern "C" */
