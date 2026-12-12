# VocalVault

**VocalVault** is an open-source 64-bit NVDA (2026.1+) synthesizer add-on that brings classic and legacy text-to-speech engines together into a single synthesizer.

## Motivation

Speech synthesis has nearly fifty years of history—from 1978 Speak & Spell hardware chips and 1980 arcade boards to 1982 home computers, 1990s physical vocal-tract models, university diphone systems, early mobile voices, and 32-bit Windows engines that generations of screen-reader users relied on.

Over time, old sites vanish, upstream code stops building on current compilers, and platform shifts leave older engines behind. When NVDA moved to 64-bit, 32-bit synthesizers stopped loading in-process, while many older hardware and research engines had never been available in NVDA at all.

VocalVault exists to keep these engines working as usable screen-reader voices on modern Windows. If a speech engine can be compiled for 64-bit Windows or bridged safely without breaking NVDA, it belongs here.

## What VocalVault Is

- **A living preservation project:** Old speech engines deserve more than an archived audio clip on a forgotten webpage. VocalVault treats them as working tools you can still navigate Windows with today.
- **Built for curiosity, nostalgia, and history:** Every engine here represents a milestone in how people taught machines to talk—from 1978 toy chips to 1990s university labs and early phone voices.
- **One home for legacy speech:** Open-source retro chips, installed 32-bit SAPI 4 engines, and commercial voices you already own all live inside a single NVDA voice list.
- **An independent community project:** Written in the open and welcoming to anyone who wants to audit the code, add translations, or preserve another forgotten voice.

## What VocalVault Is Not

- **Not an add-on where you are supposed to like every voice:** Some engines here are harsh, crunchy, robotic, or absurd by modern standards. History should be preserved as it actually sounded, not polished into something unrecognizable.
- **Not a replacement for modern neural TTS:** Modern neural voices already handle lifelike narration. VocalVault is about character, formant speed, linguistic preservation, and retro computing history.
- **Not a piracy distribution:** Commercial TTS engines and voices belong to their publishers. VocalVault never bundles paid DLLs, commercial voice packs, or license workarounds. The Bring Your Own Binaries (BYOB) directory exists strictly for files you already own.
- **Not a corporate product:** It is an independent project maintained for people who care about screen-reader culture and the history of speech synthesis.

## Supported Open-Source Engines (18 Engines, 63 Voices)

**SAM (Commodore 64)** is bundled in the core add-on for immediate speech on first launch. Currently 17 engines are available on demand (Dhvani is temporarily pulled for instability and coming back soon) through **NVDA Menu -> Tools -> VocalVault Resource Downloader**, hosted on Hugging Face at `https://huggingface.co/datasets/Notex29/vocalvault-engines`.

| Era | Engine | Synthesis Type | Languages / Voices |
|---|---|---|---|
| 1978 | **TI TMS5220** | 10-pole LPC-10 chirp chip | English (2 voices: Speak & Spell, TI-99/4A) |
| 1980 | **Votrax SC-01A** | Analog formant speech chip | English (3 voices: Classic, Arcade, Deep Robot) |
| 1981 | **SP0256-AL2** | 8-bit allophone LPC chip | English (3 voices) |
| 1982 | **SAM** | Commodore 64 formant | English (5 voices, built in) |
| 1991 | **RuTTS (Phonemophone-5)** | Formant | Russian (2 voices) |
| 1993 | **Recite 1.0** | Unix Klatt formant | English (1 voice) |
| 1994 | **RSynth** | Klatt formant | English (3 voices) |
| 1990s | **GnuspeechSA** | Articulatory vocal-tract model | English (3 voices) |
| 1996 | **MBROLA** | Diphone concatenation | English (3 voices) |
| 1997 | **AhoTTS** | Diphone / HTS | Basque, Spanish (2 voices) |
| 1998 | **Hadifix `txt2pho`** | German frontend + MBROLA | German (2 voices) |
| 1999 | **CMU Flite / Festival** | Diphone / ClusterGen | English (5 voices) |
| 2001 | **Dhvani** *(Pulled back for instability, coming back soon)* | Diphone | 11 Indic languages & Pashto (11 voices) |
| 2008 | **Flite+HTS** | HMM statistical | English (2 voices) |
| 2008 | **Milena** | Polish frontend + MBROLA | Polish (1 voice) |
| 2009 | **SVOX Pico** | Concatenative / HMM | EN-US, EN-GB, DE, ES, FR, IT (6 voices) |
| 2009 | **Open JTalk** | HMM statistical | Japanese (2 voices) |
| 2014 | **NV Speech Player** | Klatt formant + eSpeak-ng | English (4 voices) |

Original authors, licenses, and upstream repositories are documented in `SOURCES.md`.

## Architecture

- **Lazy-loaded 64-bit engines:** Each open-source engine is a standalone 64-bit DLL loaded only when selected. Speech is split into clauses, synthesized on a background thread, and streamed to NVDA's `WavePlayer` with a generation counter for instant interruption.
- **NV Speech Player + NVDA eSpeak-ng:** Detects installed and portable NVDA copies automatically and links directly to NVDA's bundled `espeak.dll` and `espeak-ng-data`.
- **32-bit Microsoft SAPI 4 bridge (`sapi4_bridge32.exe`):** Runs out-of-process under WOW64 with a Win32 COM STA message loop (`ITTSEnumW`, `ITTSCentralW`, `CLSID_MMAudioDest`), enumerates installed 32-bit SAPI 4 voices (L&H TruVoice, Microsoft Sam / Mike / Mary, Flextalk, Orpheus, Keynote Gold SAPI 4, DECtalk SAPI 4, and others), and lists them directly inside VocalVault labeled `(SAPI 4)`. Appends `\mrk=<id>\PAU=1\` bookmarks for NVDA "Say All" tracking and uses an immortal static notify sink to avoid over-release crashes in older engines. Exits immediately if SAPI 4 is not installed.
- **Dual-mode Voxygen / Baratinoo BYOB backend:** Supports both `voxygen.exe` + `voxygen.dll` pipe hosts and standalone 32-bit (`voxygen_bridge32.exe`) or 64-bit (`voxygen_byob-x64.dll`) `baratinoo.dll` / `voxygen.dll`. Strips Android `.obb@` config prefixes automatically when pairing a Windows DLL with Android voice packs you own; voice codec compatibility depends on your DLL version.
- **Resource Downloader (`globalPlugins/vocalVaultDownloader.py`):** Runs parallel engine transfers, splits packs over 1 MB into 4 HTTP `Range` segments with `.part` and `.state.json` resume checkpoints, verifies SHA-256 checksums, and checks archive paths before extracting.

## User Data Directory

Downloaded engines and BYOB files live in your Windows `Documents` folder so NVDA and add-on updates never touch them:

```text
Documents\VocalVault BYOB\
├── README.txt
├── Engines\                 # Open-source engines installed via Resource Downloader
├── SAPI4\
│   └── HOW_TO_INSTALL.txt   # Setup notes and optional spot for SAPI 4 installers
└── Voxygen\
    ├── HOW_TO_INSTALL.txt   # Plain-text setup guide
    ├── (your engine DLLs)   # voxygen.exe + voxygen.dll, or baratinoo.dll / voxygen.dll
    └── voices\
        └── <voice_folder>\  # data/, .cfg, .lic
```

## Translations & Contributing

The Resource Downloader uses GNU gettext (`locale/<lang>/LC_MESSAGES/vocalVault.po` and `.mo`, compatible with POEdit) and ships with English (`en`), Arabic (`ar`), Russian (`ru`), and French (`fr`).

- **Translations:** Copy `addon/locale/en/LC_MESSAGES/vocalVault.po`, translate in POEdit, compile `vocalVault.mo`, and open a Pull Request.
- **Bug reports:** Open an issue with the relevant section of your NVDA log (`NVDA + F1`).
- **New engines:** Open-source engines with clear redistribution terms or interoperability bridges for legacy TTS platforms are welcome.

## Building from Source

On Linux or WSL2 with `mingw-w64` installed:

```bash
# Retro speech chips (x64 DLLs) and 32-bit SAPI 4 bridge
x86_64-w64-mingw32-gcc -O2 -shared -Wall -Wextra -o votrax-x64.dll engines/retro_chips/votrax_museum.c -lm -static-libgcc
x86_64-w64-mingw32-gcc -O2 -shared -Wall -Wextra -o tms5220-x64.dll engines/retro_chips/tms5220_museum.c -lm -static-libgcc
i686-w64-mingw32-gcc -O2 -Wall -Wextra -o sapi4_bridge32.exe engines/retro_chips/sapi4_bridge32.c -lole32 -luuid -static-libgcc

# Fetch upstream open-source engines, compile all x64 DLLs, and package
python3 scripts/fetch_sources.py
bash scripts/build_engines.sh
python3 scripts/package_addon.py
```

## Author & License

Created and maintained by **Zakaria Belhadi (Notex29)**. See `LICENSE` and `SOURCES.md` for full licensing details.
