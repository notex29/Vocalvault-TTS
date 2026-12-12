#!/usr/bin/env python3
"""Fetch all upstream open-source TTS engine repositories and apply Vocal Vault patches."""

import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
THIRD_PARTY = os.path.join(ROOT, "third_party")
PATCHES = os.path.join(ROOT, "engines", "patches")

REPOS = [
    ("picospeek-src", "https://github.com/Memotech-Bill/pico-speek.git", None),
    ("sam-src", "https://github.com/s-macke/SAM.git", None),
    ("ru_tts-src", "https://github.com/poretsky/ru_tts.git", None),
    ("rsynth-src", "https://github.com/rhdunn/rsynth.git", None),
    ("gnuspeech-src", "https://github.com/fastfinge/GnuspeechSA-NVDA.git", None),
    ("mbrola-src", "https://github.com/numediart/MBROLA.git", "mbrola.patch"),
    ("mbrola-voices", "https://github.com/numediart/MBROLA-voices.git", None),
    ("ahotts-src", "https://github.com/aholab/AhoTTS.git", "ahotts.patch"),
    ("txt2pho-src", "https://github.com/GHPS/txt2pho.git", "txt2pho.patch"),
    ("flite-src", "https://github.com/festvox/flite.git", None),
    ("dhvani-src", "https://github.com/dhvani-tts/dhvani-tts.git", "dhvani.patch"),
    ("libgsm-src", "https://github.com/pschatzmann/arduino-libgsm.git", None),
    ("hts_build", "https://github.com/kastnerkyle/hmm_tts_build.git", None),
    ("milena-src", "https://github.com/ethanak/MilenaTTS.git", None),
    ("svox-pico-src", "https://github.com/jpwhiting/svox-pico.git", "svox-pico.patch"),
    ("openjtalk-src", "https://github.com/r9y9/open_jtalk.git", None),
    ("nvsp-src", "https://github.com/nvaccess/NVSpeechPlayer.git", "nvsp.patch"),
]

RECITE_URL = (
    "https://snapshot.debian.org/archive/debian/20080101T000000Z/"
    "pool/main/r/recite/recite_1.0.orig.tar.gz"
)


def run(cmd, cwd=None):
    print("+", " ".join(cmd))
    subprocess.run(cmd, cwd=cwd, check=True)


def fetch_recite():
    dest = os.path.join(THIRD_PARTY, "recite-src")
    src_dir = os.path.join(dest, "recite.1.0")
    tarball = os.path.join(dest, "recite_1.0.orig.tar.gz")
    if not os.path.exists(src_dir):
        os.makedirs(dest, exist_ok=True)
        run(["curl", "-fsSL", RECITE_URL, "-o", tarball])
        run(["tar", "-xzmf", tarball, "-C", dest])
        patch_path = os.path.join(PATCHES, "recite.patch")
        if os.path.exists(patch_path) and os.path.getsize(patch_path) > 0:
            run(["patch", "-p2", "-i", patch_path], cwd=src_dir)
    else:
        print("[skip] recite-src already exists")


def main():
    os.makedirs(THIRD_PARTY, exist_ok=True)
    for folder, url, patch_name in REPOS:
        dest = os.path.join(THIRD_PARTY, folder)
        if not os.path.exists(dest):
            run(["git", "clone", "--depth", "1", url, dest])
        else:
            print(f"[skip] {folder} already exists")

        if patch_name:
            patch_path = os.path.join(PATCHES, patch_name)
            if os.path.exists(patch_path) and os.path.getsize(patch_path) > 0:
                res = subprocess.run(
                    ["git", "apply", "--check", patch_path],
                    cwd=dest,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                if res.returncode == 0:
                    run(["git", "apply", patch_path], cwd=dest)
                else:
                    print(f"[info] {patch_name} already applied or skipped in {folder}")

    fetch_recite()

    print("\nAll upstream repositories fetched into third_party/.")
    print("Note: For Open JTalk, also place open_jtalk_dic_utf_8-1.11 and Mei HTS voice")
    print("into third_party/openjtalk-data/ before running scripts/build_engines.sh.")


if __name__ == "__main__":
    sys.exit(main())
