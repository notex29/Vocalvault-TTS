# VocalVault

**VocalVault** is an independent, open-source 64-bit NVDA (2026.1+) speech synthesizer add-on built to preserve classic, discontinued, and legacy text-to-speech engines and keep them genuinely usable on modern Windows.

## Why VocalVault Exists

Speech synthesis has almost fifty years of strange, inventive, and deeply personal history. Long before modern neural voices made every computer sound like the same calm narrator, engineers were squeezing intelligible speech out of 1978 toy chips, 1980 arcade boards, 1982 home computers, 1990s university vocal-tract models, early diphone labs, and 32-bit Windows engines that shaped how generations of blind and visually impaired users experienced computing.

Most of that history is quietly fading away. Old websites disappear, source trees stop compiling on modern toolchains, and operating systems and screen readers move forward. When NVDA made the necessary move to 64-bit, an entire era of 32-bit synthesizers was left on the other side of the wall—and many of the older hardware and research engines were never even available in NVDA to begin with.

VocalVault started from a simple, stubborn idea: if a piece of software or hardware can speak, and there is a clean, honest way to bring it into NVDA, it deserves to live there. Not as a museum exhibit behind glass where you click a recorded MP3 sample and walk away, but as a real, responsive screen-reader synthesizer you can actually use to read your desktop, navigate your browser, and experience decades of speech engineering firsthand.

## The Aim of the Project

The goal of VocalVault is preservation without friction:

- **One synthesizer, one roof:** Instead of forcing you to install a dozen separate add-ons or constantly open NVDA's synthesizer dialog to jump between eras, VocalVault brings everything into one voice list—from a 1978 Speak & Spell chip and a 1982 Commodore 64 to early Android SVOX Pico, installed 32-bit SAPI 4 voices, and commercial voices you already own.
- **Built for modern 64-bit NVDA:** Every open-source engine in the catalog is compiled natively for 64-bit Windows, while legacy 32-bit Microsoft SAPI 4 voices run transparently through a built-in out-of-process 32-bit bridge—so you never have to switch synthesizers just to hear your SAPI 4 voices.
- **Lightweight and respectful of your setup:** The add-on itself stays tiny on purpose. You only download the engines you actually care about via the built-in Resource Downloader, and everything you download or configure lives safely inside your Windows `Documents` folder so future NVDA or VocalVault updates never wipe your collection.
- **Open, auditable, and community-friendly:** VocalVault is built by an independent developer, not a corporation. Every bridge, emulator, downloader, and translation file is open source so anyone can inspect how it works, verify that nothing shady is happening under the hood, and contribute new translations or improvements.

## What VocalVault Is Not

Clear expectations matter, so here is what VocalVault deliberately is **not**:

- **It is not a piracy hub or a crack.** Commercial TTS engines and voices are copyrighted work that belong to their respective developers and publishers. VocalVault never bundles paid DLLs, commercial voice packs, or bypassed licenses. The Bring Your Own Binaries (BYOB) system exists strictly as an open-source interoperability layer for voices and engines you already legitimately own.
- **It is not trying to replace modern neural TTS.** If you want ultra-realistic, human-like narration for long-form reading, modern neural engines do that far better. VocalVault is for people who care about classic formant responsiveness, historical preservation, regional and under-represented open-source engines, retro computing nostalgia, or simply refusing to let great old voices vanish.
- **It is not a closed-source black box.** An add-on that downloads native binaries and runs a 32-bit bridge should never ask for blind trust. Everything in this repository is open for inspection, and downloaded engine packs are verified with SHA-256 checksums before extraction.
- **It is not magic for incompatible commercial versions.** With BYOB engines like Voxygen / Baratinoo, VocalVault provides the bridge and handles config cleanup (including Android `.obb@` prefixes when pairing Windows DLLs with Android voice packs you own), but your own engine DLL version still determines which voice formats and codecs it can decode.
- **It is not an all-or-nothing bloated bundle.** You are never forced to download nearly 100 MB of voices you will never touch just to get a bugfix or try one engine.

## What Lives Inside the Vault

### 18 Open-Source Engines (63 Voices)
Available on demand through **NVDA Menu -> Tools -> VocalVault Resource Downloader** (with **SAM** built into the core add-on so NVDA speaks immediately on first launch):

- **1978–1982 (Hardware Chips & 8-Bit):** TI TMS5220 (Speak & Spell / TI-99/4A), Votrax SC-01A (Classic, Arcade, Deep Robot), General Instrument SP0256-AL2, SAM (Commodore 64).
- **1991–1999 (Workstations, Physical Vocal Tracts & Diphones):** RuTTS / Phonemophone-5 (Russian), Recite 1.0, RSynth, GnuspeechSA (NeXTSTEP), MBROLA, AhoTTS (Basque / Spanish), Hadifix `txt2pho` (German), CMU Flite / Festival.
- **2001–2014 (Multilingual, HMM & Early Mobile):** Dhvani (11 Indic languages and Pashto), Flite+HTS, Milena (Polish), SVOX Pico (6 languages), Open JTalk (Japanese), NV Speech Player (automatically connected to NVDA's own bundled `espeak.dll` on both installed and portable copies).

Full credits, original authors, licenses, and upstream repositories are documented in `SOURCES.md`. Engine packs for the Resource Downloader are hosted publicly on Hugging Face at `https://huggingface.co/datasets/Notex29/vocalvault-engines`.

### Built-In 32-Bit Microsoft SAPI 4 Bridge
VocalVault ships with a silent 32-bit COM bridge (`sapi4_bridge32.exe`) that automatically detects installed 32-bit SAPI 4 voices on your system (such as L&H TruVoice, Microsoft Sam, Mike, and Mary, Flextalk, Orpheus, Keynote Gold SAPI 4, or DECtalk SAPI 4) and places them directly inside VocalVault's voice list labeled `(SAPI 4)`. If SAPI 4 is not installed on your PC, the bridge exits immediately and stays out of your way.

### Update-Safe User Data & BYOB (`Documents\VocalVault BYOB\`)
All downloaded open-source engines (`Engines\`), SAPI 4 guides (`SAPI4\`), and user-supplied commercial Voxygen / Baratinoo files (`Voxygen\` and `Voxygen\voices\`) live in your Windows `Documents\VocalVault BYOB\` folder. Each BYOB folder includes a plain-text `HOW_TO_INSTALL.txt` guide written cleanly for screen readers.

## Translations

The Resource Downloader uses standard GNU gettext (`locale/<lang>/LC_MESSAGES/vocalVault.po` and `.mo`, compatible with POEdit) and currently includes English (`en`), Arabic (`ar`), Russian (`ru`), and French (`fr`). Pull requests for additional languages are always welcome.

## Building from Source

If you want to inspect, modify, or cross-compile the bridges and retro chips yourself on Linux or WSL2 (requires `mingw-w64`):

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

Created and maintained independently by **Zakaria Belhadi (Notex29)**. See `LICENSE` and `SOURCES.md` for full licensing details.

