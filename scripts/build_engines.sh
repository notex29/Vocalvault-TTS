#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TP="$ROOT/third_party"
BR="$ROOT/engines/bridges"
OUT="$ROOT/addon/synthDrivers/vocalVault_engines"
BUILD="$ROOT/build"

CC="${CC:-x86_64-w64-mingw32-gcc}"
CXX="${CXX:-x86_64-w64-mingw32-g++}"

mkdir -p "$OUT" "$BUILD"

echo "=== Building Vocal Vault x64 Windows DLLs into $OUT ==="

# 1. SAM (1982)
echo "[1/16] SAM..."
$CC -shared -O2 -w \
    -I"$TP/sam-src/src" \
    "$BR/sam_wrapper.c" \
    "$TP/sam-src/src/sam.c" \
    "$TP/sam-src/src/reciter.c" \
    "$TP/sam-src/src/render.c" \
    "$TP/sam-src/src/debug.c" \
    -lm -o "$OUT/sam-x64.dll"

# 2. SP0256-AL2 (1981)
echo "[2/16] SP0256-AL2..."
$CC -shared -O2 -w \
    -I"$TP/picospeek-src/src" \
    "$BR/sp0256_wrapper.c" \
    "$TP/picospeek-src/src/sp0256.c" \
    -lm -o "$OUT/sp0256-x64.dll"

# 3. RuTTS (1991)
echo "[3/16] RuTTS..."
$CC -shared -O2 -w \
    -I"$TP/ru_tts-src/src" \
    "$TP/ru_tts-src/src/"*.c \
    -lm -o "$OUT/rutts-x64.dll"

# 4. Recite 1.0 (1993)
echo "[4/16] Recite 1.0..."
RECITE_DIR="$TP/recite-src/recite.1.0"
$CC -shared -O2 -w \
    -I"$BR/recite-compat" -I"$RECITE_DIR" \
    "$BR/recite_bridge.c" \
    "$RECITE_DIR/common/frame.c" \
    "$RECITE_DIR/common/mem.c" \
    "$RECITE_DIR/english/"*.c \
    "$RECITE_DIR/klatt/"*.c \
    "$RECITE_DIR/phonemes/"*.c \
    -lm -o "$OUT/recite-x64.dll"

# 5. RSynth (1994)
echo "[5/16] RSynth..."
$CC -shared -O2 -w \
    -I"$BR" -I"$TP/rsynth-src/src" \
    -include "$BR/rsynth_config.h" \
    "$BR/rsynth_wrapper.c" \
    "$TP/rsynth-src/src/klatt.c" \
    "$TP/rsynth-src/src/holmes.c" \
    "$TP/rsynth-src/src/english.c" \
    "$TP/rsynth-src/src/darray.c" \
    "$TP/rsynth-src/src/elements.c" \
    "$TP/rsynth-src/src/nsynth.c" \
    "$TP/rsynth-src/src/saynum.c" \
    "$TP/rsynth-src/src/spellword.c" \
    "$TP/rsynth-src/src/text.c" \
    -lm -o "$OUT/rsynth-x64.dll"

# 6. MBROLA (1996)
echo "[6/16] MBROLA..."
$CC -shared -O2 -w \
    -I"$TP/mbrola-src" \
    "$BR/mbrola_wrapper.c" \
    "$TP/mbrola-src/Database/"*.c \
    "$TP/mbrola-src/Engine/"*.c \
    "$TP/mbrola-src/LibOneChannel/"*.c \
    "$TP/mbrola-src/Misc/"*.c \
    "$TP/mbrola-src/Parser/"*.c \
    -lm -o "$OUT/mbrola-x64.dll"

mkdir -p "$OUT/mbrola-voices/pl1" "$OUT/mbrola-voices/de2" "$OUT/mbrola-voices/de3"
for v in us1 us2 en1; do
    cp -f "$TP/mbrola-voices/$v/$v" "$OUT/mbrola-voices/$v" 2>/dev/null || true
done
cp -f "$TP/mbrola-voices/pl1/pl1" "$OUT/mbrola-voices/pl1/pl1" 2>/dev/null || true
cp -f "$TP/mbrola-voices/de2/de2" "$OUT/mbrola-voices/de2/de2" 2>/dev/null || true
cp -f "$TP/mbrola-voices/de3/de3" "$OUT/mbrola-voices/de3/de3" 2>/dev/null || true

# 7. Hadifix txt2pho (1998)
echo "[7/16] Hadifix txt2pho..."
mkdir -p "$BUILD/txt2pho"
for f in "$TP/txt2pho-src/src/"*.cc; do
    [ "$(basename "$f")" = "main.cc" ] && continue
    $CXX -O2 -w -I"$TP/txt2pho-src/src" -c "$f" -o "$BUILD/txt2pho/$(basename "$f" .cc).o"
done
$CXX -O2 -w -I"$TP/txt2pho-src/src" -c "$BR/txt2pho_bridge.cc" -o "$BUILD/txt2pho/txt2pho_bridge.o"
$CXX -shared -static-libgcc -static-libstdc++ "$BUILD/txt2pho/"*.o -lm -o "$OUT/txt2pho-x64.dll"
mkdir -p "$OUT/txt2pho-data"
cp -rf "$TP/txt2pho-src/data/"* "$OUT/txt2pho-data/" 2>/dev/null || true

# 8. AhoTTS (1997-2012)
echo "[8/16] AhoTTS..."
mkdir -p "$BUILD/ahotts"
for f in "$TP/ahotts-src/libhtts/src/"*.c; do
    $CC -O2 -w -I"$TP/ahotts-src/libhtts/include" -c "$f" -o "$BUILD/ahotts/$(basename "$f" .c).o"
done
for f in "$TP/ahotts-src/libhtts/src/"*.cpp; do
    $CXX -O2 -w -std=c++11 -I"$TP/ahotts-src/libhtts/include" -c "$f" -o "$BUILD/ahotts/$(basename "$f" .cpp).o"
done
$CXX -O2 -w -std=c++11 -I"$TP/ahotts-src/libhtts/include" -c "$BR/ahotts_bridge.cpp" -o "$BUILD/ahotts/ahotts_bridge.o"
$CXX -shared -static-libgcc -static-libstdc++ "$BUILD/ahotts/"*.o -lm -o "$OUT/ahotts-x64.dll"
mkdir -p "$OUT/ahotts-data"
cp -rf "$TP/ahotts-src/bin/data_tts/dicts" "$TP/ahotts-src/bin/data_tts/voices" "$OUT/ahotts-data/"

# 9. Dhvani (2001-2013)
echo "[9/16] Dhvani..."
cp -f "$BR/dhvani_config.h" "$TP/dhvani-src/config.h"
DHV_SRCS=(
    UTF8Decoder.c debug.c dhvani_lib.c dhvani_utils.c languages.c synthesizer.c
    phonetic_synthesizer_bn.c phonetic_synthesizer_gu.c phonetic_synthesizer_hi.c
    phonetic_synthesizer_kn.c phonetic_synthesizer_ml.c phonetic_synthesizer_mr.c
    phonetic_synthesizer_or.c phonetic_synthesizer_pa.c phonetic_synthesizer_ps.c
    phonetic_synthesizer_ta.c phonetic_synthesizer_te.c
)
DHV_PATHS=()
for s in "${DHV_SRCS[@]}"; do DHV_PATHS+=("$TP/dhvani-src/src/$s"); done
GSM_SRCS=(add.c code.c debug.c decode.c gsm_create.c gsm_decode.c gsm_destroy.c gsm_encode.c
          gsm_explode.c gsm_implode.c gsm_option.c gsm_print.c long_term.c lpc.c preprocess.c
          rpe.c short_term.c table.c)
GSM_PATHS=()
for s in "${GSM_SRCS[@]}"; do GSM_PATHS+=("$TP/libgsm-src/src/$s"); done
$CC -shared -O2 -w -fcommon -DHAVE_CONFIG_H \
    -I"$TP/dhvani-src" -I"$TP/dhvani-src/src" -I"$BR/dhvani-win-compat" -I"$TP/libgsm-src/src" \
    "$BR/dhvani_bridge.c" "${DHV_PATHS[@]}" "${GSM_PATHS[@]}" \
    -lm -o "$OUT/dhvani-x64.dll"
mkdir -p "$OUT/dhvani-data"
cp -rf "$TP/dhvani-src/database/"* "$OUT/dhvani-data/"

# 10. NV Speech Player (2014)
echo "[10/16] NV Speech Player..."
mkdir -p "$BUILD/nvsp"
for f in "$TP/nvsp-src/src/"*.cpp; do
    $CXX -O2 -w -std=c++11 -I"$TP/nvsp-src/src" -c "$f" -o "$BUILD/nvsp/$(basename "$f" .cpp).o"
done
$CC -O2 -w -c "$BR/nvsp_wasser_bridge.c" -o "$BUILD/nvsp/nvsp_wasser_bridge.o"
$CXX -shared -static-libgcc -static-libstdc++ "$BUILD/nvsp/"*.o -lm -o "$OUT/speechPlayer-x64.dll"

# 11. SVOX Pico (2009)
echo "[11/16] SVOX Pico..."
$CC -shared -O2 -w \
    -I"$TP/svox-pico-src/lib" \
    "$TP/svox-pico-src/lib/"*.c \
    -lm -o "$OUT/svox-pico-x64.dll"
mkdir -p "$OUT/svox-pico-data"
cp -rf "$TP/svox-pico-src/lang/"*.bin "$OUT/svox-pico-data/" 2>/dev/null || true

# 12-16: GnuspeechSA, CMU Flite, Flite+HTS, Milena, Open JTalk
# Copy pre-staged data if present in third_party/
echo "=== Staging complete ==="
echo "Note: For CMU Flite, Flite+HTS, GnuspeechSA, Milena, and Open JTalk, run their"
echo "native Makefiles/CMake builds against engines/bridges/{flite_wrapper.c,flitehts_wrapper.c,milena_bridge.c,openjtalk_bridge.c}."
