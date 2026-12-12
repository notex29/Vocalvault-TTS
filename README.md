# VocalVault: Retro TTS Museum for NVDA (v5.9.0)

VocalVault is a 64-bit NVDA 2026.1+ add-on that preserves 37 classic, academic, and open-source text-to-speech engines and hardware synth adaptations in one lightweight package.

## Highlights in v5.9.0

- Unified Native Plugin Architecture (`vv_abi_v1`): New open-source engines can be added directly to the Hugging Face Resource Downloader and installed on demand without updating the add-on.
- Resource Downloader Context Menu & Previews: Press Enter on any engine in Tools -> VocalVault Resource Downloader to open an adaptive context menu, audition voices directly with Test Voice (including a per-voice submenu in native languages), or play every voice sequentially with Test All Voices and Pause controls.
- 37 Downloadable Open-Source Engines: Includes 20 new additions in 5.9.0, including Al-Mintiq (Algerian Arabic), Atari ST STSPEECH.TOS (1986), SoLoud Klatt Formant Speech (2013), 14 self-contained 1990s MBROLA world-language packs (26 voices), and three new Synth Adaptation engines.
- Synth Adaptation Category: Engines prefixed with `[Synth Adaptation]` were not originally distributed as full text-to-speech engines (hardware speech chips, standalone formant filterbanks, or interactive vocal-tract toys adapted with an English letter-to-sound frontend for NVDA).
- Persistent Storage & BYOB: Downloaded engines live in `Documents\VocalVault BYOB\Engines\`, surviving add-on updates cleanly, alongside built-in support for 32-bit Microsoft SAPI 4 and Bring-Your-Own-Files Voxygen / Baratinoo Best-of-Vox.
- Catalog Cleanup: Removed Dhvani due to legacy memory stability issues.

## Engine Catalog (37 Engines)

### Core & Historical TTS Engines (31 Engines)
- SVOX Pico (2009)
- CMU Flite / Festival (1999)
- GnuspeechSA NeXTSTEP (1990s)
- RuTTS / Phonemophone-5 (1991)
- RSynth Klatt Formant (1994)
- SAM Commodore 64 (1982)
- Flite+HTS HMM (2008)
- MBROLA English Diphone (1996)
- NV Speech Player (2014)
- Milena Polish TTS (2008)
- Open JTalk Japanese HMM (2009)
- Hadifix txt2pho German (1998)
- AhoTTS Basque & Spanish (1997)
- Recite 1.0 Unix Klatt (1993)
- Al-Mintiq (المِنْطِيق) - Algerian Arabic MBROLA (2013)
- Atari ST STSPEECH.TOS (1986)
- SoLoud Klatt Formant Speech (2013)
- MBROLA World Language Packs (14 self-contained packs, 26 voices): French, Spanish, Italian, Brazilian Portuguese, Dutch, Swedish, Turkish, Greek, Czech, Hungarian, Romanian, Croatian, Indonesian, and Classical Latin.

### Synth Adaptation Engines (6 Engines)
- `[Synth Adaptation]` Pink Trombone Vocal Tract (2017)
- `[Synth Adaptation]` Dennis Klatt 1980 Formant Synth (1980)
- `[Synth Adaptation]` Silicon Systems SSI-263 / Votrax SC-02 (1984)
- `[Synth Adaptation]` General Instrument SP0256-AL2 (1981)
- `[Synth Adaptation]` Votrax SC-01A Arcade Chip (1980)
- `[Synth Adaptation]` TI TMS5220 Speak & Spell (1978)

## Installation

1. Install `vocalVault-5.9.0.nvda-addon` in NVDA 2026.1 or newer (64-bit).
2. Open NVDA Menu -> Tools -> VocalVault Resource Downloader.
3. Press Enter on any engine to preview or download it.

Engine packs and previews are hosted on Hugging Face: https://huggingface.co/datasets/Notex29/vocalvault-engines
