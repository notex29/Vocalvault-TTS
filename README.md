# Vocal Vault — Retro TTS Museum for NVDA

A curated 64-bit NVDA (2026.1+) speech synthesizer add-on bundling **15 classic and discontinued free & open-source text-to-speech engines (57 voices)** spanning 1981 to 2014.

All third-party binaries and voice databases are excluded from Git so you can fetch upstream sources cleanly, inspect every bridge/patch, compile the 64-bit Windows DLLs yourself, and package the `.nvda-addon`.

## Repository Layout

```text
vocalVault/
├── addon/                      # NVDA add-on Python driver & manifest
│   ├── manifest.ini
│   └── synthDrivers/
│       ├── vocalVault.py
│       └── vocalVault_engines/
│           └── nvsp/           # NV Speech Player Python IPA/data modules
├── engines/
│   ├── bridges/                # Custom C/C++ DLL bridge & wrapper sources
│   └── patches/                # Minimal bugfix/portability patches for upstream C/C++
├── scripts/
│   ├── fetch_sources.py        # Clones upstream engines & voice packs into third_party/
│   ├── build_engines.sh        # Cross-compiles all x64 Windows DLLs & stages voice data
│   └── package_addon.py        # Builds dist/vocalVault-<version>.nvda-addon
├── SOURCES.md                  # Full list of engines, developers, dates, licenses, URLs
└── LICENSE
```

## Quick Start (Build from Source)

### Prerequisites (Linux / WSL2)

- Python 3.10+
- `git`, `curl`, `make`, `tar`
- MinGW-w64 64-bit cross-compiler (`sudo apt-get install mingw-w64`)

### 1. Fetch Upstream Sources & Voice Data

```bash
python3 scripts/fetch_sources.py
```

This clones all 15 upstream repositories into `third_party/` and applies the portability/safety patches in `engines/patches/`.

### 2. Cross-Compile x64 Windows DLLs & Stage Data

```bash
bash scripts/build_engines.sh
```

This compiles all `*-x64.dll` libraries into `addon/synthDrivers/vocalVault_engines/` and copies the required voice/dictionary data folders (`svox-pico-data/`, `gnuspeech-data/`, `hts-data/`, `mbrola-voices/`, `milena-data/`, `openjtalk-data/`, `txt2pho-data/`, `dhvani-data/`, `ahotts-data/`).

### 3. Package the NVDA Add-on

```bash
python3 scripts/package_addon.py
```

The installable add-on is written to `dist/vocalVault-5.3.nvda-addon`.

## Included Engines (57 Voices)

See [`SOURCES.md`](SOURCES.md) for the complete chronological table, developers, licenses, and upstream URLs:

- **1981–1994**: SP0256-AL2, SAM, RuTTS (Phonemophone-5), RSynth, GnuspeechSA (NeXTSTEP)
- **1996–2001**: MBROLA, AhoTTS (Basque/Spanish), Hadifix `txt2pho` (German), CMU Flite, Dhvani (11 Indic/Pashto languages)
- **2008–2014**: Flite+HTS, Milena (Polish), SVOX Pico, Open JTalk (Japanese), NV Speech Player
