# Upstream Engine & Voice Sources

Vocal Vault does not check third-party compiled binaries or voice databases into Git. Run `python3 scripts/fetch_sources.py` to download all upstream sources into `third_party/`.

| # | Engine | Developer | Date | License | Source(s) |
|---|---|---|---|---|---|
| 1 | **SP0256-AL2** | General Instrument (chip), Memotech-Bill (`pico-speek`), John A. Wasser / NRL (1985 rules) | 1981 / 1985 | MIT + Public Domain | https://github.com/Memotech-Bill/pico-speek |
| 2 | **SAM (Software Automatic Mouth)** | Don't Ask Software (Mark Barton), Sebastian Macke (C port) | 1982 | Freeware / Reverse-engineered C port | https://github.com/s-macke/SAM |
| 3 | **RuTTS (Phonemophone-5)** | Igor Poretsky | 1991 | MIT | https://github.com/poretsky/ru_tts |
| 4 | **RSynth** | Nick Ing-Simmons, Reece H. Dunn (port) | 1994 | GNU LGPL v2+ | https://github.com/rhdunn/rsynth |
| 5 | **GnuspeechSA** | David R. Hill, Leonard Manzara, Craig Schock (Univ. of Calgary), fastfinge (NVDA port) | 1990s | GNU GPL v3 | https://github.com/fastfinge/GnuspeechSA-NVDA |
| 6 | **MBROLA** | Thierry Dutoit & Numediart (TCTS Lab, Faculté Polytechnique de Mons) | 1996 | GNU AGPL v3 + Free-to-redistribute voices | https://github.com/numediart/MBROLA, https://github.com/numediart/MBROLA-voices |
| 7 | **AhoTTS** | Aholab Signal Processing Laboratory (UPV/EHU) | 1997–2012 | GNU GPL v3+ + CC-BY-SA 3.0 voices | https://github.com/aholab/AhoTTS |
| 8 | **Hadifix `txt2pho`** | Thomas Portele (IKP, Univ. of Bonn) + MBROLA `de2`/`de3` | 1998 | GNU AGPL v3 | https://github.com/GHPS/txt2pho, https://github.com/numediart/MBROLA-voices |
| 9 | **CMU Flite (Festival Lite)** | Alan W. Black & Kevin A. Lenzo (Carnegie Mellon University) | 1999 | BSD | https://github.com/festvox/flite |
| 10 | **Dhvani** | Ramesh Hariharan, Prashant Verma, Santhosh Thottingal & Dhvani Team (+ TU Berlin `libgsm`) | 2001–2013 | GNU GPL v2 | https://github.com/dhvani-tts/dhvani-tts, https://github.com/pschatzmann/arduino-libgsm |
| 11 | **Flite+HTS** | HTS Working Group (Nagoya Inst. of Tech.) & CMU, Kyle Kastner | 2008 | BSD-3-Clause | https://github.com/kastnerkyle/hmm_tts_build |
| 12 | **Milena** | Bohdan R. Rau (ethanak) + MBROLA `pl1` | 2008–2017 | GNU LGPL v2.1+ | https://github.com/ethanak/MilenaTTS, https://github.com/numediart/MBROLA-voices |
| 13 | **SVOX Pico** | SVOX AG (AOSP), Jeremy Whiting (standalone port) | 2009 | Apache 2.0 | https://github.com/jpwhiting/svox-pico |
| 14 | **Open JTalk** | HTS Working Group (Nagoya Inst. of Tech.) + MMDAgent Mei voice | 2009–2018 | Modified BSD + CC-BY-3.0 | https://github.com/r9y9/open_jtalk |
| 15 | **NV Speech Player** | Michael Curran / NV Access | 2014 | GNU GPL v2 | https://github.com/nvaccess/NVSpeechPlayer |
