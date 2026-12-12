# Upstream Engine, Voice & Bridge Sources

VocalVault keeps its Git repository clean and lightweight: compiled third-party engine packs and voice databases are hosted publicly on Hugging Face ([Notex29/vocalvault-engines](https://www.google.com/search?q=https%3A%2F%2Fhuggingface.co%2Fdatasets%2FNotex29%2Fvocalvault-engines)) for the in-NVDA Resource Downloader, and upstream sources can be fetched cleanly with `python3 scripts/fetch_sources.py`.

## Open-Source Speech Engines (18 Engines, 63 Voices)

| # | Engine | Developer | Date | License | Source(s) |
|---|---|---|---|---|---|
| 1 | **TI TMS5220 (Speak & Spell / TI-99/4A)** | Texas Instruments (chip architecture), VocalVault clean-room LPC-10 C emulation (`engines/retro_chips/tms5220_museum.c`) | 1978 | Open Source (this repo) | `engines/retro_chips/tms5220_museum.c` |
| 2 | **Votrax SC-01A** | Votrax / Federal Screw Works (chip architecture), VocalVault clean-room formant C emulation (`engines/retro_chips/votrax_museum.c`) | 1980 | Open Source (this repo) | `engines/retro_chips/votrax_museum.c` |
| 3 | **SP0256-AL2** | General Instrument (chip), Memotech-Bill (`pico-speek`), John A. Wasser / NRL (1985 rules) | 1981 / 1985 | MIT + Public Domain | https://github.com/Memotech-Bill/pico-speek |
| 4 | **SAM (Software Automatic Mouth)** | Don't Ask Software (Mark Barton), Sebastian Macke (C port) | 1982 | Freeware / Reverse-engineered C port | https://github.com/s-macke/SAM |
| 5 | **RuTTS (Phonemophone-5)** | Igor Poretsky | 1991 | MIT | https://github.com/poretsky/ru_tts |
| 6 | **Recite 1.0** | Peter Miller (based on John A. Wasser 1985 SPEAK + Klatt `parwave`) | 1993 | GNU GPL v1 | https://snapshot.debian.org/archive/debian/20080101T000000Z/pool/main/r/recite/recite_1.0.orig.tar.gz |
| 7 | **RSynth** | Nick Ing-Simmons, Reece H. Dunn (port) | 1994 | GNU LGPL v2+ | https://github.com/rhdunn/rsynth |
| 8 | **GnuspeechSA** | David R. Hill, Leonard Manzara, Craig Schock (Univ. of Calgary), fastfinge (NVDA port) | 1990s | GNU GPL v3 | https://github.com/fastfinge/GnuspeechSA-NVDA |
| 9 | **MBROLA** | Thierry Dutoit & Numediart (TCTS Lab, Faculté Polytechnique de Mons) | 1996 | GNU AGPL v3 + Free-to-redistribute voices | https://github.com/numediart/MBROLA, https://github.com/numediart/MBROLA-voices |
| 10 | **AhoTTS** | Aholab Signal Processing Laboratory (UPV/EHU) | 1997–2012 | GNU GPL v3+ + CC-BY-SA 3.0 voices | https://github.com/aholab/AhoTTS |
| 11 | **Hadifix `txt2pho`** | Thomas Portele (IKP, Univ. of Bonn) + MBROLA `de2`/`de3` | 1998 | GNU AGPL v3 | https://github.com/GHPS/txt2pho, https://github.com/numediart/MBROLA-voices |
| 12 | **CMU Flite (Festival Lite)** | Alan W. Black & Kevin A. Lenzo (Carnegie Mellon University) | 1999 | BSD | https://github.com/festvox/flite |
| 13 | **Dhvani** *(Pulled back for instability, coming back soon)* | Ramesh Hariharan, Prashant Verma, Santhosh Thottingal & Dhvani Team (+ TU Berlin `libgsm`) | 2001–2013 | GNU GPL v2 | https://github.com/dhvani-tts/dhvani-tts, https://github.com/pschatzmann/arduino-libgsm |
| 14 | **Flite+HTS** | HTS Working Group (Nagoya Inst. of Tech.) & CMU, Kyle Kastner | 2008 | BSD-3-Clause | https://github.com/kastnerkyle/hmm_tts_build |
| 15 | **Milena** | Bohdan R. Rau (ethanak) + MBROLA `pl1` | 2008–2017 | GNU LGPL v2.1+ | https://github.com/ethanak/MilenaTTS, https://github.com/numediart/MBROLA-voices |
| 16 | **SVOX Pico** | SVOX AG (AOSP), Jeremy Whiting (standalone port) | 2009 | Apache 2.0 | https://github.com/jpwhiting/svox-pico |
| 17 | **Open JTalk** | HTS Working Group (Nagoya Inst. of Tech.) + MMDAgent Mei voice | 2009–2018 | Modified BSD + CC-BY-3.0 | https://github.com/r9y9/open_jtalk |
| 18 | **NV Speech Player** | Michael Curran / NV Access (connected at runtime to NVDA's own bundled eSpeak-ng) | 2014 | GNU GPL v2 | https://github.com/nvaccess/NVSpeechPlayer |

## Open-Source Interoperability Bridges (Zero Commercial Binaries Bundled)

- **32-bit Microsoft SAPI 4 COM Bridge (`engines/retro_chips/sapi4_bridge32.c`)** — Out-of-process 32-bit COM STA host using standard public Microsoft Speech API 4.0 interfaces (`CLSID_TTSEnumerator`, `ITTSEnumW`, `ITTSCentralW`, `ITTSAttributesW`, `ITTSBufNotifySink`, `CLSID_MMAudioDest`). Requires the user's own installed SAPI 4 runtime and voices.
- **Voxygen / Baratinoo BYOB Loaders (`engines/bridges/`)** — Clean-room loader bridges for user-supplied Voxygen / Baratinoo engine files placed in `Documents\VocalVault BYOB\Voxygen\`. No proprietary DLLs, licenses, or voices are included in this repository.
