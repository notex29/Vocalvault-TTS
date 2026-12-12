# VocalVault — Retro TTS Museum for NVDA (64-Bit)

Have you ever sat in front of a shiny Windows 11 PC, listened to a hyper-polished neural voice that sounds like it wants to sell you a meditation app, and thought: you know what this setup is really missing? A plastic 1978 Speak & Spell toy reading my emails. Or an angry 1980 arcade cabinet chip, a 1982 Commodore 64 with an attitude problem, or a bizarre 1990s university experiment that physically simulates a human throat from scratch.

Why on earth would anyone put those on a modern computer? Pure nostalgia, and the stubborn belief that weird, iconic, discontinued, and historically important voices deserve to live on instead of rotting in dusty ROM dumps. **VocalVault** is a 64-bit NVDA (2026.1+) synthesizer add-on built around one simple idea: if it speaks, and there is any way to wire it up, bring it to NVDA.

## Why v5.8.1 Is Lightweight (~524 KB)

Instead of forcing you to download a giant 96 MB add-on every time a tiny bug gets fixed, VocalVault itself is only about **524 KB**. It ships with **SAM (Commodore 64)** built in for instant speech out of the box, plus the lightweight **32-bit SAPI 4** and **Voxygen BYOB** bridges.

Everything else is available on demand through the built-in **Resource Downloader**:

1. Open **NVDA Menu → Tools → VocalVault Resource Downloader...**
2. Pick only the engines you actually want (or hit **Download All** if you want to hoard all 18 engines like a digital dragon).
3. Downloads run **multi-threaded** with real **HTTP Range pause/resume** and **SHA-256 checksum verification**, hosted publicly on [Hugging Face (`Notex29/vocalvault-engines`)](https://huggingface.co/datasets/Notex29/vocalvault-engines).
4. Downloaded engines are saved safely to `Documents\VocalVault BYOB\Engines\` so future NVDA or VocalVault updates **never** wipe your downloaded engines.

The Resource Downloader interface is translated via standard GNU gettext / POEdit `LC_MESSAGES` in **English (`en`)**, **Arabic (`ar`)**, **Russian (`ru`)**, and **French (`fr`)**.

## The 18 Open-Source Engines (63 Voices)

Every single open-source engine below is compiled natively for 64-bit Windows:

- **1978–1982 (Classic Speech Chips & 8-Bit Legends):**
  - **TI TMS5220 (1978)** — Speak & Spell and TI-99/4A 10-pole LPC-10 chirp synthesis (2 voices).
  - **Votrax SC-01A (1980)** — The arcade legend behind *Q\*bert* and *Gorf* in Classic, Arcade, and Deep Robot modes (3 voices).
  - **General Instrument SP0256-AL2 (1981)** — The classic 8-bit home-computer and RadioShack allophone chip (3 voices).
  - **SAM — Software Automatic Mouth (1982)** — Commodore 64 speech synthesis with more attitude than modern AI (5 voices, built right into the add-on).
- **1991–1999 (Workstations, Physical Vocal Tracts & Early Diphone Research):**
  - **RuTTS / Phonemophone-5 (1991)** — Classic Russian formant synthesis (2 voices).
  - **Recite 1.0 (1993)** — Old-school Unix workstation Klatt formant engine (1 voice).
  - **RSynth (1994)** — Classic open-source Klatt synthesis (3 voices).
  - **GnuspeechSA (1990s)** — NeXTSTEP articulatory synthesizer that physically simulates a human vocal tract instead of faking formants (3 voices).
  - **MBROLA (1996)** — Iconic diphone engine (3 English voices, plus diphone support for German and Polish).
  - **AhoTTS (1997)** — Basque and Spanish synthesis from Aholab (2 voices).
  - **Hadifix `txt2pho` (1998)** — University of Bonn German frontend paired with MBROLA DE2/DE3 (2 voices).
  - **CMU Flite / Festival (1999)** — The classic lightweight C engine from Carnegie Mellon (5 voices).
- **2001–2014 (Multilingual, HMM & Early Mobile Era):**
  - **Dhvani (2001)** — 11 Indic languages and Pashto preserved in one classic engine (11 voices).
  - **Flite+HTS (2008)** — Early statistical HMM synthesis before deep learning took over (2 voices).
  - **Milena (2008)** — Classic Polish diphone/MBROLA-era TTS (1 voice).
  - **SVOX Pico (2009)** — The crisp, unmistakable voices of early Android phones in 6 languages (6 voices).
  - **Open JTalk (2009)** — Classic Japanese HMM synthesis (2 voices).
  - **NV Speech Player (2014)** — Classic Klatt/eSpeak-powered NVDA synth, automatically wired straight into NVDA's own bundled `espeak.dll` whether you run installed or portable NVDA (4 voices).

See [`SOURCES.md`](SOURCES.md) for the complete list of upstream developers, dates, licenses, and source URLs.

## Built-In 32-Bit SAPI 4 Bridge (No Synth-Switching Dance)

When NVDA moved to 64-bit in 2026, 32-bit Microsoft SAPI 4 voices could no longer load inside NVDA's process. Even with a standalone SAPI 4 wrapper add-on, you still have to open NVDA's synthesizer dialog and switch back and forth to "SAPI 4" every time you want those voices.

VocalVault skips that entire dance. It includes a silent 32-bit COM bridge (`sapi4_bridge32.exe`) running under WOW64 that automatically detects every 32-bit SAPI 4 voice installed on your PC—such as **L&H TruVoice**, **Microsoft Sam / Mike / Mary**, **Flextalk**, **Orpheus**, **Keynote Gold SAPI 4**, or **DECtalk SAPI 4**—and drops them straight into VocalVault's single voice list labeled `(SAPI 4)`. If you don't have SAPI 4 installed, the bridge exits immediately and uses zero RAM.

**How to use SAPI 4 voices:**
1. Install the 32-bit Microsoft SAPI 4 runtime (`spchapi.exe`) if it isn't already installed on your PC.
2. Run the normal installer for any SAPI 4 voices you own.
3. Restart NVDA (or switch synthesizers and switch back to VocalVault). Your installed SAPI 4 voices appear automatically.

## Bring Your Own Binaries (BYOB) — Voxygen / Best-of-Vox

Commercial TTS engines and voices are copyrighted software. For legal reasons, VocalVault **never** bundles commercial DLLs, licenses, or paid voice packs. Instead, it provides an open-source, update-safe BYOB loader in `Documents\VocalVault BYOB\` so you can use commercial voices you already own (starting with **Voxygen / Baratinoo**, with room to support more engines in the future).

**How to set up Voxygen BYOB:**
1. Install VocalVault and select it once in NVDA so it creates `Documents\VocalVault BYOB\` automatically.
2. Open `Documents\VocalVault BYOB\Voxygen\` and drop your Voxygen engine files directly in that folder—either `voxygen.exe` + `voxygen.dll` together, or a standalone `baratinoo.dll` / `voxygen.dll` from your copy.
3. Open `Documents\VocalVault BYOB\Voxygen\voices\` and drop each voice's extracted folder in there (the folder containing its `data` directory, `.cfg`, and `.lic` files).
4. Restart NVDA (or switch synthesizers and switch back to VocalVault).

**Wait—Windows DLL and Android voices?**
Voxygen shipped on both Windows and Android using the same underlying voice format. If you own a Windows copy of Voxygen (with the engine DLL) and also own a voice released only on Android, you can mix and match them on Windows as long as your Windows DLL version supports that voice's encoding. VocalVault automatically strips Android `.obb@` config prefixes behind the scenes so you don't have to edit `.cfg` files by hand. Just keep one honest limitation in mind: your Windows DLL determines which voice era can load (for example, classic-era voices like Arabic **Adel** work smoothly on the classic Baratinoo DLL, while newer Android voices using newer Opus 24 kHz encodings require a newer DLL).

## Translations

VocalVault uses standard GNU gettext `locale/<lang>/LC_MESSAGES/vocalVault.po` and `.mo` files (compatible with POEdit). Currently included:
- English (`en`)
- Arabic (`ar`)
- Russian (`ru`)
- French (`fr`)

Contributions for additional languages are very welcome via Pull Request!

## Repository Layout & Building from Source

```text
vocalVault/
├── addon/
│   ├── manifest.ini
│   ├── globalPlugins/
│   │   └── vocalVaultDownloader.py   # Tools menu Resource Downloader (multi-threaded + resume)
│   ├── locale/                       # POEdit .po & compiled .mo translations (en, ar, ru, fr)
│   └── synthDrivers/
│       ├── vocalVault.py             # Main 64-bit NVDA SynthDriver
│       └── vocalVault_engines/       # Lightweight bridges, SAM fallback, and BYOB guides
├── engines/
│   ├── bridges/                      # Custom C/C++ DLL bridges & wrappers
│   ├── patches/                      # Portability patches for upstream C/C++ engines
│   └── retro_chips/                  # Open-source Votrax SC-01A, TI TMS5220, and 32-bit SAPI 4 bridge C sources
├── scripts/
│   ├── fetch_sources.py              # Fetches upstream open-source engine repos
│   ├── build_engines.sh              # Cross-compiles x64 Windows DLLs with MinGW-w64
│   └── package_addon.py              # Packages the .nvda-addon archive
├── SOURCES.md
└── LICENSE
```

### Cross-Compiling the Bridges & Retro Chips (Linux / WSL2)

```bash
# Install MinGW-w64 (64-bit & 32-bit)
sudo apt-get install mingw-w64

# Open-source retro chips (x64 DLLs)
x86_64-w64-mingw32-gcc -O2 -shared -Wall -Wextra -o votrax-x64.dll engines/retro_chips/votrax_museum.c -lm -static-libgcc
x86_64-w64-mingw32-gcc -O2 -shared -Wall -Wextra -o tms5220-x64.dll engines/retro_chips/tms5220_museum.c -lm -static-libgcc

# 32-bit SAPI 4 COM bridge (x86 EXE)
i686-w64-mingw32-gcc -O2 -Wall -Wextra -o sapi4_bridge32.exe engines/retro_chips/sapi4_bridge32.c -lole32 -luuid -static-libgcc
```

## Author & License

Created by **Zakaria Belhadi (Notex29)**. See [`LICENSE`](LICENSE) and [`SOURCES.md`](SOURCES.md) for licensing details of VocalVault and each bundled open-source engine.
