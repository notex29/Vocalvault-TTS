# synthDrivers/vocalVault.py
# Vocal Vault: Retro TTS Museum v5.1 for 64-bit NVDA 2026.1+ (Python 3.13)
# Bundles 13 classic / discontinued free & open-source TTS engines (44 voices):
#   - SVOX Pico (2009, Apache 2.0)
#   - CMU Flite / Festival (1999-2000s, BSD)
#   - GnuspeechSA (1990s NeXTSTEP Articulatory, GNU GPL v3)
#   - RSynth (1994 Klatt Formant, GNU LGPL v2+)
#   - RuTTS / Phonemophone-5 (1991 Russian, MIT)
#   - SAM - Software Automatic Mouth (1982 Commodore 64 / Apple II)
#   - General Instrument SP0256-AL2 (1981 Speech Chip, MIT + Public Domain NRL 7948)
#   - Flite+HTS (2008 HMM Statistical Parametric, BSD-3-Clause)
#   - MBROLA (1996 Diphone Concatenative, AGPL-3.0 + Free-to-Redistribute Voices)
#   - Milena Polish TTS (2008-2017, GNU LGPL v2.1+ with MBROLA PL1)
#   - Open JTalk (2009-2018 Japanese HMM, Modified BSD + Mei CC-BY-3.0)
#   - Hadifix txt2pho (1998 German Bonn Frontend, AGPL-3.0 with MBROLA DE2/DE3)
#   - Dhvani Indic TTS (2001-2013, GNU GPL v2, 11 Indian languages)
#   - AhoTTS (1997-2012 UPV/EHU Aholab, GPL-3.0+ & CC-BY-SA 3.0 Basque/Spanish)
#   - NV Speech Player (2014 NV Access Klatt Formant, GPL v2)
#
# Covered by the GNU General Public License.

import array
import ctypes
import math
import os
import struct
import subprocess
import queue
import re
import threading
import time
from collections import OrderedDict
from io import BytesIO
from xml.sax.saxutils import escape as xml_escape

import config
import nvwave
from logHandler import log
from synthDriverHandler import (
	SynthDriver as BaseSynthDriver,
	VoiceInfo,
	synthDoneSpeaking,
	synthIndexReached,
)

try:
	from speech.commands import IndexCommand
except ImportError:
	from speech import IndexCommand

BASE_PATH = os.path.dirname(os.path.abspath(__file__))
ENGINES_DIR = os.path.join(BASE_PATH, "vocalVault_engines")
PICO_DATA_DIR = os.path.join(ENGINES_DIR, "svox-pico-data")
GNUSPEECH_DATA_DIR = os.path.join(ENGINES_DIR, "gnuspeech-data", "en")
HTS_VOICE_FILE = os.path.join(ENGINES_DIR, "hts-data", "cmu_us_arctic_slt.htsvoice")
MBROLA_VOICES_DIR = os.path.join(ENGINES_DIR, "mbrola-voices")
MILENA_DATA_DIR = os.path.join(ENGINES_DIR, "milena-data")
TXT2PHO_DATA_DIR = os.path.join(ENGINES_DIR, "txt2pho-data")
DHVANI_DATA_DIR = os.path.join(ENGINES_DIR, "dhvani-data")
AHOTTS_DATA_DIR = os.path.join(ENGINES_DIR, "ahotts-data")
OPENJTALK_DIC_DIR = os.path.join(ENGINES_DIR, "openjtalk-data", "dic")
OPENJTALK_VOICE_FILE = os.path.join(ENGINES_DIR, "openjtalk-data", "mei_normal.htsvoice")

SVOX_MEMORY_SIZE = 4 * 1024 * 1024
OUT_BUFFER_SIZE = 4096
# Pre-buffer up to 32 KB (~1s at 16 kHz) before feeding WASAPI so CPU spikes
# during fast scrolling never cause mid-word underruns or syllable clipping.
PREBUFFER_BYTES = 32768
FEED_CHUNK_BYTES = 16384
MAX_PUT_TEXT_CHUNK = 32000
PICO_STEP_IDLE = 200
PICO_STEP_BUSY = 201
PICO_RESET_FULL = 0

_CLAUSE_SPLIT_RE = re.compile(r"(?<=[.!?;:\n])\s+")


def _get_output_device():
	if "audio" in config.conf and "outputDevice" in config.conf["audio"]:
		return config.conf["audio"]["outputDevice"]
	return config.conf["speech"]["outputDevice"]


def _split_clauses(text, max_chars=240):
	"""Split long text on sentence boundaries without breaking short phrases."""
	text = text.strip()
	if not text:
		return []
	if len(text) <= max_chars:
		return [text]
	raw_parts = _CLAUSE_SPLIT_RE.split(text)
	chunks = []
	for part in raw_parts:
		part = part.strip()
		if not part:
			continue
		while len(part) > max_chars:
			cut = part.rfind(" ", 0, max_chars)
			if cut <= 0:
				cut = max_chars
			chunks.append(part[:cut].strip())
			part = part[cut:].strip()
		if part:
			chunks.append(part)
	return chunks


def _scale_pcm16(pcm_bytes, volume):
	"""Scale signed 16-bit mono PCM bytes by volume [0..100] (Python 3.13 safe, no audioop)."""
	if volume >= 100 or not pcm_bytes:
		return pcm_bytes
	if volume <= 0:
		return b"\x00" * len(pcm_bytes)
	samples = array.array("h")
	samples.frombytes(pcm_bytes)
	scale = volume / 100.0
	for i in range(len(samples)):
		samples[i] = int(samples[i] * scale)
	return samples.tobytes()


def _s8_to_pcm16(s8_bytes, volume):
	"""Convert signed 8-bit PCM (RuTTS) to signed 16-bit PCM with volume scaling."""
	if not s8_bytes:
		return b""
	src = array.array("b")
	src.frombytes(s8_bytes)
	gain = int(256 * max(0, min(100, volume)) / 100.0)
	dst = array.array("h", (max(-32768, min(32767, s * gain)) for s in src))
	return dst.tobytes()


class _RuTTSConf(ctypes.Structure):
	_fields_ = [
		("speech_rate", ctypes.c_int),
		("voice_pitch", ctypes.c_int),
		("intonation", ctypes.c_int),
		("general_gap_factor", ctypes.c_int),
		("comma_gap_factor", ctypes.c_int),
		("dot_gap_factor", ctypes.c_int),
		("semicolon_gap_factor", ctypes.c_int),
		("colon_gap_factor", ctypes.c_int),
		("question_gap_factor", ctypes.c_int),
		("exclamation_gap_factor", ctypes.c_int),
		("intonational_gap_factor", ctypes.c_int),
		("flags", ctypes.c_int),
	]


_RUTTS_CB_TYPE = ctypes.CFUNCTYPE(
	ctypes.c_int,
	ctypes.c_void_p,
	ctypes.c_size_t,
	ctypes.c_void_p,
)



NVSP_VOICES = {
	"Adam": {"cb1_mul": 1.3, "pa6_mul": 1.3, "fricationAmplitude_mul": 0.85},
	"Benjamin": {
		"cf1_mul": 1.01, "cf2_mul": 1.02, "cf4": 3770, "cf5": 4100, "cf6": 5000,
		"cfNP_mul": 0.9, "cb1_mul": 1.3, "fricationAmplitude_mul": 0.7, "pa6_mul": 1.3,
	},
	"Caleb": {"aspirationAmplitude": 1.0, "voiceAmplitude": 0.0},
	"David": {
		"voicePitch_mul": 0.75, "endVoicePitch_mul": 0.75,
		"cf1_mul": 0.75, "cf2_mul": 0.85, "cf3_mul": 0.85,
	},
}

_WASSER_2_IPA = {
	"IY": "i", "IH": "ɪ", "EY": "eɪ", "EH": "ɛ", "AE": "æ",
	"AA": "ɑ", "AO": "ɔ", "OW": "oʊ", "UH": "ʊ", "UW": "u",
	"ER": "ɜɹ", "AX": "ə", "AH": "ʌ", "AY": "ɑj", "AW": "ɑw", "OY": "ɔj",
	"TH": "θ", "DH": "ð", "SH": "ʃ", "ZH": "ʒ", "HH": "h",
	"NG": "ŋ", "CH": "t͡ʃ", "WH": "ʍ",
}
_WASSER_1_IPA = {
	"p": "p", "b": "b", "t": "t", "d": "d", "k": "k", "g": "ɡ",
	"f": "f", "v": "v", "s": "s", "z": "z", "m": "m", "n": "n",
	"l": "l", "w": "w", "y": "j", "r": "ɹ", "j": "d͡ʒ", "h": "h",
}
_WASSER_VOWELS = {"IY", "IH", "EY", "EH", "AE", "AA", "AO", "OW", "UH", "UW", "ER", "AX", "AH", "AY", "AW", "OY"}


def _arpabet_to_nvsp_ipa(arpa):
	out = []
	i = 0
	n = len(arpa)
	word_stressed = False
	while i < n:
		ch = arpa[i]
		if ch in " -.,":
			out.append(" ")
			word_stressed = False
			i += 1
			continue
		if i + 1 < n and arpa[i].isupper() and arpa[i + 1].isupper():
			pair = arpa[i:i + 2]
			ipa_sym = _WASSER_2_IPA.get(pair)
			if ipa_sym:
				if pair in _WASSER_VOWELS and not word_stressed and pair != "AX":
					out.append("ˈ")
					word_stressed = True
				out.append(ipa_sym)
			i += 2
			continue
		ipa_sym = _WASSER_1_IPA.get(ch)
		if ipa_sym:
			out.append(ipa_sym)
		i += 1
	return "".join(out).strip()


def _apply_nvsp_voice(frame, voice_name):
	v = NVSP_VOICES.get(voice_name, {})
	for param_name, _ in frame._fields_:
		abs_val = v.get(param_name)
		if abs_val is not None:
			setattr(frame, param_name, abs_val)
		mul_val = v.get(param_name + "_mul")
		if mul_val is not None:
			setattr(frame, param_name, getattr(frame, param_name) * mul_val)

# Voice catalog: voice_id -> (display_name, language, engine, engine_voice_key, sample_rate)
VOICE_CATALOG = OrderedDict([
	# SVOX Pico (2009 — Apache 2.0)
	("pico:en-us", ("American English (SVOX Pico)", "en-US", "pico", "en-us", 16000)),
	("pico:en-gb", ("British English (SVOX Pico)", "en-GB", "pico", "en-gb", 16000)),
	("pico:es", ("Español - Spanish [Spanish Only] (SVOX Pico)", "es-ES", "pico", "es", 16000)),
	("pico:fr", ("Français - French [French Only] (SVOX Pico)", "fr-FR", "pico", "fr", 16000)),
	("pico:it", ("Italiano - Italian [Italian Only] (SVOX Pico)", "it-IT", "pico", "it", 16000)),
	("pico:de", ("Deutsch - German [German Only] (SVOX Pico)", "de-DE", "pico", "de", 16000)),
	# CMU Flite / Festival (1999-2000s — BSD)
	("flite:kal16", ("Kal - Classic Diphone (Festival / Flite)", "en-US", "flite", 0, 16000)),
	("flite:slt", ("SLT - US Female (Festival / Flite)", "en-US", "flite", 1, 16000)),
	("flite:rms", ("RMS - US Male (Festival / Flite)", "en-US", "flite", 2, 16000)),
	("flite:awb", ("AWB - Scottish Male (Festival / Flite)", "en-GB", "flite", 3, 16000)),
	# GnuspeechSA (1990s NeXTSTEP Articulatory — GNU GPL v3)
	("gnuspeech:male", ("Male (Gnuspeech NeXTSTEP)", "en-US", "gnuspeech", "male", 44100)),
	("gnuspeech:female", ("Female (Gnuspeech NeXTSTEP)", "en-US", "gnuspeech", "female", 44100)),
	("gnuspeech:large_child", ("Large Child (Gnuspeech NeXTSTEP)", "en-US", "gnuspeech", "large_child", 44100)),
	("gnuspeech:small_child", ("Small Child (Gnuspeech NeXTSTEP)", "en-US", "gnuspeech", "small_child", 44100)),
	("gnuspeech:baby", ("Baby (Gnuspeech NeXTSTEP)", "en-US", "gnuspeech", "baby", 44100)),
	# RSynth (1994 Klatt Formant — GNU LGPL v2+)
	("rsynth:klatt", ("Klatt Formant (RSynth 1994)", "en-US", "rsynth", (133.0, 0), 22050)),
	("rsynth:monotone", ("Klatt Monotone Robot (RSynth 1994)", "en-US", "rsynth", (110.0, 1), 22050)),
	# RuTTS / Phonemophone-5 (1991 — MIT)
	("rutts:male", ("Русский Мужской - Russian Male [Russian Only] (RuTTS)", "ru-RU", "rutts", 0, 10000)),
	("rutts:female", ("Русский Женский - Russian Female [Russian Only] (RuTTS)", "ru-RU", "rutts", 4, 10000)),
	# SAM - Software Automatic Mouth (1982)
	("sam:classic", ("SAM Classic (SAM 1982)", "en-US", "sam", (72, 64, 128, 128), 22050)),
	("sam:robot", ("Little Robot (SAM 1982)", "en-US", "sam", (92, 60, 190, 190), 22050)),
	("sam:elf", ("Elf (SAM 1982)", "en-US", "sam", (72, 64, 160, 110), 22050)),
	("sam:et", ("Extra-Terrestrial (SAM 1982)", "en-US", "sam", (100, 64, 200, 150), 22050)),
	("sam:stuffy", ("Stuffy Guy (SAM 1982)", "en-US", "sam", (82, 72, 105, 110), 22050)),
	("sam:oldlady", ("Little Old Lady (SAM 1982)", "en-US", "sam", (82, 32, 145, 145), 22050)),
	# General Instrument SP0256-AL2 (1981 — MIT + Public Domain NRL 7948)
	("sp0256:classic", ("Classic Chip (SP0256-AL2 1981)", "en-US", "sp0256", 1.0, 10000)),
	("sp0256:robot", ("Deep Robot (SP0256-AL2 1981)", "en-US", "sp0256", 1.45, 10000)),
	("sp0256:arcade", ("High Arcade (SP0256-AL2 1981)", "en-US", "sp0256", 0.72, 10000)),
	# Flite+HTS (2008 HMM Statistical Parametric — BSD-3-Clause)
	("flitehts:slt", ("SLT - 2008 HMM Female (Flite+HTS 2008)", "en-US", "flitehts", (0.0, 0.55, 0.0), 48000)),
	("flitehts:male", ("Deep Male - 2008 HMM (Flite+HTS 2008)", "en-US", "flitehts", (-8.0, 0.62, 0.0), 48000)),
	("flitehts:vocoder", ("Crisp Vocoder - 2008 HMM (Flite+HTS 2008)", "en-US", "flitehts", (-3.0, 0.50, 0.35), 48000)),
	# MBROLA (1996 Diphone Concatenative — AGPL-3.0 + Free-to-Redistribute Voices)
	("mbrola:us1", ("US1 Female (MBROLA 1996)", "en-US", "mbrola", ("us1", 0, 195.0), 16000)),
	("mbrola:us2", ("US2 Male (MBROLA 1996)", "en-US", "mbrola", ("us2", 0, 125.0), 16000)),
	("mbrola:en1", ("EN1 British Male (MBROLA 1996)", "en-GB", "mbrola", ("en1", 1, 118.0), 16000)),
	# Al-Mintiq (2013 Algerian Arabic eSpeak/MBROLA project by Taha Zerrouki — GPLv3 + Free MBROLA AR1/AR2)
	("almintiq:ar1", ("المِنْطِيق AR1 - Arabic Male 1 (Al-Mintiq 2013)", "ar-DZ", "almintiq", ("ar1", 115.0), 16000)),
	("almintiq:ar2", ("المِنْطِيق AR2 - Arabic Male 2 (Al-Mintiq 2013)", "ar-DZ", "almintiq", ("ar2", 118.0), 22050)),
	# NV Speech Player (2014 NV Access Klatt Formant — GNU GPL v2)
	("nvsp:adam", ("Adam (NV Speech Player 2014)", "en-US", "nvsp", "Adam", 16000)),
	("nvsp:benjamin", ("Benjamin (NV Speech Player 2014)", "en-US", "nvsp", "Benjamin", 16000)),
	("nvsp:caleb", ("Caleb - Whisper (NV Speech Player 2014)", "en-US", "nvsp", "Caleb", 16000)),
	("nvsp:david", ("David - Deep (NV Speech Player 2014)", "en-US", "nvsp", "David", 16000)),
	# Milena Polish TTS (2008-2017 — GNU LGPL v2.1+ with MBROLA PL1)
	("milena:pl1", ("Polski Żeński PL1 - Polish Female [Polish Only] (Milena 2008)", "pl-PL", "milena", ("pl1/pl1", 1.0), 16000)),
	("milena:pl1_deep", ("Polski Niski PL1 - Polish Deep [Polish Only] (Milena 2008)", "pl-PL", "milena", ("pl1/pl1", 0.78), 16000)),
	# Open JTalk Japanese HMM (2009-2018 — Modified BSD + Mei CC-BY-3.0)
	("ojtalk:mei", ("メイ 通常 - Mei Normal [Japanese] (Open JTalk 2009)", "ja-JP", "ojtalk", (0.0, 0.55), 48000)),
	("ojtalk:mei_deep", ("メイ 低音 - Mei Deep [Japanese] (Open JTalk 2009)", "ja-JP", "ojtalk", (-5.0, 0.62), 48000)),
	# Hadifix txt2pho (1998 University of Bonn German Frontend — AGPL-3.0 + MBROLA DE2/DE3)
	("txt2pho:de2", ("Deutsch Mann DE2 - German Male [German Only] (Hadifix txt2pho 1998)", "de-DE", "txt2pho", ("de2/de2", 0), 16000)),
	("txt2pho:de3", ("Deutsch Frau DE3 - German Female [German Only] (Hadifix txt2pho 1998)", "de-DE", "txt2pho", ("de3/de3", 1), 22050)),
	# Dhvani Indic TTS (2001-2013 — GNU GPL v2, 11 Indic languages)
	("dhvani:hi", ("हिन्दी - Hindi [Hindi Only] (Dhvani 2001)", "hi-IN", "dhvani", 1, 16000)),
	("dhvani:ml", ("മലയാളം - Malayalam [Malayalam Only] (Dhvani 2001)", "ml-IN", "dhvani", 2, 16000)),
	("dhvani:ta", ("தமிழ் - Tamil [Tamil Only] (Dhvani 2001)", "ta-IN", "dhvani", 3, 16000)),
	("dhvani:kn", ("ಕನ್ನಡ - Kannada [Kannada Only] (Dhvani 2001)", "kn-IN", "dhvani", 4, 16000)),
	("dhvani:or", ("ଓଡ଼ିଆ - Oriya [Oriya Only] (Dhvani 2001)", "or-IN", "dhvani", 5, 16000)),
	("dhvani:pa", ("ਪੰਜਾਬੀ - Punjabi [Punjabi Only] (Dhvani 2001)", "pa-IN", "dhvani", 6, 16000)),
	("dhvani:gu", ("ગુજરાતી - Gujarati [Gujarati Only] (Dhvani 2001)", "gu-IN", "dhvani", 7, 16000)),
	("dhvani:te", ("తెలుగు - Telugu [Telugu Only] (Dhvani 2001)", "te-IN", "dhvani", 8, 16000)),
	("dhvani:bn", ("বাংলা - Bengali [Bengali Only] (Dhvani 2001)", "bn-IN", "dhvani", 9, 16000)),
	("dhvani:mr", ("मराठी - Marathi [Marathi Only] (Dhvani 2001)", "mr-IN", "dhvani", 10, 16000)),
	("dhvani:ps", ("پښتو - Pashto [Pashto Only] (Dhvani 2001)", "ps-AF", "dhvani", 11, 16000)),
	# AhoTTS (1997-2012 Aholab UPV/EHU — GPL-3.0+ + CC-BY-SA 3.0 AhoCoder/HTS)
	("ahotts:es", ("Español Mujer - Spanish Female [Spanish Only] (AhoTTS 1997)", "es-ES", "ahotts", "es", 16000)),
	("ahotts:eu", ("Euskara Emakumea - Basque Female [Basque Only] (AhoTTS 1997)", "eu-ES", "ahotts", "eu", 16000)),
	# Recite 1.0 (1993 Peter Miller / John A. Wasser 1985 SPEAK + Klatt — GNU GPL v1)
	("recite:classic", ("Workstation Klatt (Recite 1993)", "en-US", "recite", 0, 8000)),
	# Votrax SC-01A (1980 Arcade & Home Computer Formant Speech Chip — Open-Source Emulation)
	("votrax:classic", ("Classic SC-01 (Votrax SC-01A 1980)", "en-US", "votrax", (0, 1.0), 22050)),
	("votrax:arcade", ("Arcade Chip - Q*bert / Gorf (Votrax SC-01A 1980)", "en-US", "votrax", (1, 1.15), 22050)),
	("votrax:deep", ("Deep Robot (Votrax SC-01A 1980)", "en-US", "votrax", (2, 0.78), 22050)),
	# Texas Instruments TMS5220 (1978 Speak & Spell / TI-99/4A LPC-10 Chip — Open-Source Emulation)
	("tms5220:classic", ("Speak & Spell 1978 (TI TMS5220)", "en-US", "tms5220", (0, 1.0), 8000)),
	("tms5220:ti99", ("TI-99/4A Speech Synth (TI TMS5220)", "en-US", "tms5220", (1, 0.90), 8000)),
])

PICO_VOICE_RESOURCES = {
	"en-us": (b"American English", "en-US_ta.bin", "en-US_lh0_sg.bin"),
	"en-gb": (b"British English", "en-GB_ta.bin", "en-GB_kh0_sg.bin"),
	"es": (b"Spanish", "es-ES_ta.bin", "es-ES_zl0_sg.bin"),
	"fr": (b"French", "fr-FR_ta.bin", "fr-FR_nk0_sg.bin"),
	"it": (b"Italian", "it-IT_ta.bin", "it-IT_cm0_sg.bin"),
	"de": (b"German", "de-DE_ta.bin", "de-DE_gl0_sg.bin"),
}

ENGINE_DLL_FILES = {
	"pico": "svox-pico-x64.dll",
	"flite": "flite-x64.dll",
	"gnuspeech": "gnuspeechsa.dll",
	"rutts": "rutts-x64.dll",
	"rsynth": "rsynth-x64.dll",
	"sam": "sam-x64.dll",
	"sp0256": "sp0256-x64.dll",
	"flitehts": "flitehts-x64.dll",
	"mbrola": "mbrola-x64.dll",
	"almintiq": "mbrola-x64.dll",
	"nvsp": "speechPlayer-x64.dll",
	"milena": "milena-x64.dll",
	"ojtalk": "openjtalk-x64.dll",
	"txt2pho": "txt2pho-x64.dll",
	"dhvani": "dhvani-x64.dll",
	"ahotts": "ahotts-x64.dll",
	"recite": "recite-x64.dll",
	"votrax": "votrax-x64.dll",
	"tms5220": "tms5220-x64.dll",
}







# ----------------------------------------------------------------------
# Al-Mintiq (المِنْطِيق) Arabic -> MBROLA ar1/ar2 Phonemizer
# ----------------------------------------------------------------------
_AR_EMPHATIC = {"s.", "d.", "t.", "z."}
_AR_SUN_LETTERS = set("تثدذرزسشصضطظلن")
_AR_CONSONANT_MAP = {
	"ء": "?", "أ": "?", "إ": "?", "ؤ": "?", "ئ": "?",
	"ب": "b", "ت": "t", "ث": "T", "ج": "Z", "ح": "X",
	"خ": "x", "د": "d", "ذ": "D", "ر": "r", "ز": "z",
	"س": "s", "ش": "S", "ص": "s.", "ض": "d.", "ط": "t.",
	"ظ": "z.", "ع": "H", "غ": "G", "ف": "f", "ق": "q",
	"ك": "k", "ل": "l", "م": "m", "ن": "n", "ه": "h",
	"و": "w", "ي": "j", "ة": "h",
}
_AR_DIACRITICS = {
	"\u064e": "a", "\u0650": "i", "\u064f": "u",
	"\u064b": "an", "\u064d": "in", "\u064c": "un",
	"\u0652": "", "\u0651": "SH",
}
_AR_LEXICON = {
	"السلام": "السَّلامُ", "عليكم": "عَلَيكُم", "ورحمة": "وَرَحمَةُ", "الله": "اللّاهِ",
	"وبركاته": "وَبَرَكاتُهُ", "مرحبا": "مَرحَباً", "أهلا": "أَهلاً", "بكم": "بِكُم",
	"في": "فِي", "من": "مِن", "إلى": "إِلى", "على": "عَلى", "عن": "عَن", "مع": "مَعَ",
	"هذا": "هاذا", "هذه": "هاذِهِ", "ذلك": "ذالِكَ", "تلك": "تِلكَ", "هو": "هُوَ", "هي": "هِيَ",
	"هم": "هُم", "نحن": "نَحنُ", "أنا": "أَنا", "أنت": "أَنتَ", "ما": "ما", "لا": "لا",
	"نعم": "نَعَم", "كل": "كُلُّ", "بين": "بَينَ", "بعد": "بَعدَ", "قبل": "قَبلَ",
	"الجزائر": "الجَزائِر", "جزائري": "جَزائِري", "جزائرية": "جَزائِريَّة",
	"العربية": "العَرَبيَّة", "عربي": "عَرَبي", "عربية": "عَرَبيَّة",
	"المنطيق": "المِنطيق", "الصوت": "الصَّوت", "صوت": "صَوت", "النطق": "النُّطق",
	"قائمة": "قائِمَة", "ملف": "مَلَفّ", "تحرير": "تَحرير", "عرض": "عَرض",
	"مساعدة": "مُساعَدَة", "إعدادات": "إِعدادات", "موافق": "مُوافِق", "إلغاء": "إِلغاء",
	"جديد": "جَديد", "فتح": "فَتح", "حفظ": "حِفظ", "إغلاق": "إِغلاق", "خروج": "خُروج",
	"بحث": "بَحث", "تحديث": "تَحديث", "تحميل": "تَحمِيل", "تثبيت": "تَثبيت", "إزالة": "إِزالَة",
	"نافذة": "نافِذَة", "زر": "زِرّ", "مربع": "مُرَبَّع", "نص": "نَصّ", "سطر": "سَطر",
	"صفحة": "صَفحَة", "برنامج": "بَرنامَج", "نظام": "نِظام", "حاسوب": "حاسوب",
	"مفتاح": "مِفتاح", "ساعة": "ساعَة", "تاريخ": "تاريخ", "اليوم": "اليَوم",
	"متصفح": "مُتَصَفِّح", "الإنترنت": "الإِنتِرنِت", "الشاشة": "الشّاشَة",
	"مجلد": "مُجَلَّد", "رابط": "رابِط", "عنوان": "عُنوان", "رسالة": "رِسالَة",
	"خطأ": "خَطَأ", "تحذير": "تَحذير", "معلومات": "مَعلومات", "تم": "تَمَّ",
	"نجاح": "نَجاح", "فشل": "فَشَل", "انتظار": "اِنتِظار", "جار": "جارٍ",
	"قراءة": "قِراءَة", "كتابة": "كِتابَة", "نسخ": "نَسخ", "لصق": "لَصق", "قص": "قَصّ",
	"حذف": "حَذف", "تراجع": "تَراجُع", "تحديد": "تَحديد", "الكل": "الكُلّ",
	"الأول": "الأَوَّل", "الثاني": "الثّاني", "مذكر": "مُذَكَّر", "رجل": "رَجُل",
	"واحد": "واحِد", "اثنان": "اِثنان", "ثلاثة": "ثَلاثَة", "أربعة": "أَربَعَة",
	"خمسة": "خَمسَة", "ستة": "سِتَّة", "سبعة": "سَبعَة", "ثمانية": "ثَمانِيَة",
	"تسعة": "تِسعَة", "عشرة": "عَشَرَة", "صفر": "صِفر", "مئة": "مِئَة", "ألف": "أَلف",
}
_AR_DIGIT_TRANS = str.maketrans("٠١٢٣٤٥٦٧٨٩", "0123456789")


def _int_to_arabic(n):
	ones = [
		"صِفر", "واحِد", "اِثنان", "ثَلاثَة", "أَربَعَة", "خَمسَة", "سِتَّة", "سَبعَة", "ثَمانِيَة", "تِسعَة",
		"عَشَرَة", "أَحَدَ عَشَر", "اِثنا عَشَر", "ثَلاثَةَ عَشَر", "أَربَعَةَ عَشَر", "خَمسَةَ عَشَر",
		"سِتَّةَ عَشَر", "سَبعَةَ عَشَر", "ثَمانِيَةَ عَشَر", "تِسعَةَ عَشَر",
	]
	tens = ["", "", "عِشرون", "ثَلاثون", "أَربَعون", "خَمسون", "سِتّون", "سَبعون", "ثَمانون", "تِسعون"]
	hundreds = ["", "مِئَة", "مِئَتان", "ثَلاثُمِئَة", "أَربَعُمِئَة", "خَمسُمِئَة", "سِتُّمِئَة", "سَبعُمِئَة", "ثَمانُمِئَة", "تِسعُمِئَة"]
	if n < 0:
		return "ناقِص " + _int_to_arabic(-n)
	if n < 20:
		return ones[n]
	if n < 100:
		t, o = divmod(n, 10)
		return f"{ones[o]} وَ{tens[t]}" if o else tens[t]
	if n < 1000:
		h, r = divmod(n, 100)
		return f"{hundreds[h]} وَ{_int_to_arabic(r)}" if r else hundreds[h]
	if n < 1000000:
		th, r = divmod(n, 1000)
		if th == 1:
			th_s = "أَلف"
		elif th == 2:
			th_s = "أَلفان"
		elif 3 <= th <= 10:
			th_s = f"{ones[th]} آلاف"
		else:
			th_s = f"{_int_to_arabic(th)} أَلف"
		return f"{th_s} وَ{_int_to_arabic(r)}" if r else th_s
	return " ".join(ones[int(d)] for d in str(n))


def _latin_word_to_ar_phones(word):
	w = word.lower()
	if w == "nvda":
		return [("?", 40), ("i", 55), ("n", 60), ("f", 60), ("i", 80), ("d", 60), ("i", 80), ("?", 40), ("a", 90)]
	if w == "ar":
		return [("?", 40), ("a", 90), ("r", 65)]
	if w == "mbrola":
		return [("?", 40), ("i", 55), ("m", 60), ("b", 60), ("r", 55), ("u", 90), ("l", 60), ("a", 85)]
	out = []
	i = 0
	while i < len(w):
		ch2 = w[i:i + 2]
		if ch2 == "sh":
			out.append(("S", 70)); i += 2; continue
		if ch2 == "th":
			out.append(("T", 65)); i += 2; continue
		if ch2 == "ch":
			out.append(("t", 45)); out.append(("S", 65)); i += 2; continue
		if ch2 == "ph":
			out.append(("f", 65)); i += 2; continue
		if ch2 in ("ee", "ea"):
			out.append(("i", 115)); i += 2; continue
		if ch2 in ("oo", "ou"):
			out.append(("u", 115)); i += 2; continue
		c = w[i]
		m = {
			"a": ("a", 80), "e": ("i", 70), "i": ("i", 70), "o": ("u", 80), "u": ("u", 75),
			"b": ("b", 65), "c": ("k", 65), "d": ("d", 65), "f": ("f", 65), "g": ("Z", 65),
			"h": ("h", 60), "j": ("Z", 65), "k": ("k", 65), "l": ("l", 60), "m": ("m", 65),
			"n": ("n", 65), "p": ("b", 65), "q": ("q", 65), "r": ("r", 60), "s": ("s", 70),
			"t": ("t", 65), "v": ("f", 65), "w": ("w", 60), "x": ("k", 50), "y": ("j", 60), "z": ("z", 65),
		}.get(c)
		if m:
			out.append(m)
			if c == "x":
				out.append(("s", 60))
		i += 1
	return out


def _ar_word_to_phones(word):
	w = word.replace("\u0640", "")
	plain = re.sub(r"[\u064b-\u065f\u0670]", "", w)
	if plain == w and plain in _AR_LEXICON:
		w = _AR_LEXICON[plain]
	has_diacritics = bool(re.search(r"[\u064b-\u0652]", w))
	units = []
	for ch in w:
		if ch in _AR_DIACRITICS or ch == "\u0670":
			if units:
				units[-1][1].append(ch)
		elif ch in _AR_CONSONANT_MAP or ch in ("ا", "آ", "ى"):
			units.append([ch, []])
	if not units:
		return []
	phones = []
	idx = 0
	if len(units) >= 3 and units[0][0] in ("ا", "أ", "إ") and units[1][0] == "ل" and not units[1][1]:
		nxt = units[2][0]
		phones.append(("?", 45))
		phones.append(("a", 65))
		if nxt in _AR_SUN_LETTERS:
			phones.append((_AR_CONSONANT_MAP[nxt], 65))
		else:
			phones.append(("l", 65))
		idx = 2
	while idx < len(units):
		ch, diacs = units[idx]
		shadda = "\u0651" in diacs
		vowel = None
		tanwin = None
		sukun = "\u0652" in diacs
		for d in diacs:
			if d == "\u064e": vowel = "a"
			elif d == "\u0650": vowel = "i"
			elif d == "\u064f": vowel = "u"
			elif d == "\u064b": vowel = "a"; tanwin = "n"
			elif d == "\u064d": vowel = "i"; tanwin = "n"
			elif d == "\u064c": vowel = "u"; tanwin = "n"
			elif d == "\u0670": vowel = "aa"
		if ch == "آ":
			phones.append(("?", 50))
			phones.append(("a", 135))
			idx += 1
			continue
		if ch in ("ا", "ى"):
			if idx == 0:
				phones.append(("?", 45))
				phones.append((vowel or "a", 75))
			elif phones and phones[-1][0] in ("a", "a."):
				phones[-1] = (phones[-1][0], 135)
			else:
				phones.append(("a", 130))
			if tanwin:
				phones.append(("n", 65))
			idx += 1
			continue
		if ch == "و" and idx > 0 and not vowel and not shadda and not sukun and phones:
			if phones[-1][0] in ("u", "u."):
				phones[-1] = (phones[-1][0], 135)
				idx += 1
				continue
			elif not has_diacritics and phones[-1][0] not in ("a", "i", "u", "a.", "i.", "u."):
				phones.append(("u", 130))
				idx += 1
				continue
		if ch == "ي" and idx > 0 and not vowel and not shadda and not sukun and phones:
			if phones[-1][0] in ("i", "i."):
				phones[-1] = (phones[-1][0], 135)
				idx += 1
				continue
			elif not has_diacritics and phones[-1][0] not in ("a", "i", "u", "a.", "i.", "u."):
				phones.append(("i", 130))
				idx += 1
				continue
		if ch == "ة":
			if vowel or tanwin:
				phones.append(("t", 65))
				if vowel:
					phones.append((vowel, 70))
				if tanwin:
					phones.append(("n", 65))
			else:
				phones.append(("a", 75))
				phones.append(("h", 55))
			idx += 1
			continue
		cons = _AR_CONSONANT_MAP.get(ch)
		if not cons:
			idx += 1
			continue
		phones.append((cons, 65))
		if shadda:
			phones.append((cons, 65))
		if vowel == "aa":
			phones.append(("a", 135))
		elif vowel:
			phones.append((vowel, 70))
		elif not has_diacritics and not sukun and idx < len(units) - 1:
			if units[idx + 1][0] not in ("ا", "ى", "و", "ي"):
				phones.append(("a", 65))
		if tanwin:
			phones.append(("n", 65))
		idx += 1
	colored = []
	for sym, dur in phones:
		if sym in ("a", "i", "u") and colored and colored[-1][0] in _AR_EMPHATIC:
			sym = sym + "."
		colored.append((sym, dur))
	return colored


def _arabic_to_mbrola_pho(text, base_f0=115.0):
	text = text.translate(_AR_DIGIT_TRANS)
	text = re.sub(r"\d+", lambda m: " " + _int_to_arabic(int(m.group(0))) + " ", text)
	tokens = re.findall(r"[\u0600-\u06FF]+|[A-Za-z]+|[.,!?;:،؛؟]", text)
	lines = ["_ 45"]
	for tok in tokens:
		if tok in ".,!?;:،؛؟":
			lines.append(f"_ {180 if tok in '.!?؟' else 110}")
			continue
		phs = _ar_word_to_phones(tok) if re.match(r"[\u0600-\u06FF]+", tok) else _latin_word_to_ar_phones(tok)
		if not phs:
			continue
		n = len(phs)
		for k, (sym, dur) in enumerate(phs):
			if sym in ("a", "i", "u", "a.", "i.", "u."):
				pitch_pt = int(max(70, base_f0 * (1.06 - 0.12 * (k / max(1, n)))))
				lines.append(f"{sym} {dur} 50 {pitch_pt}")
			else:
				lines.append(f"{sym} {dur}")
		lines.append("_ 45")
	lines.append("_ 60")
	return "\n".join(lines) + "\n"




# ----------------------------------------------------------------------
# Universal Plugin Engine Manager (VocalVault Engine ABI v1)
# Scans Documents\VocalVault BYOB\Engines\plugins\*\engine.json
# so new engines work without updating the NVDA add-on.
# ----------------------------------------------------------------------
class _PluginEngineManager:
	"""Dynamic loader for isolated vv_abi_v1 C engine plugins."""

	def __init__(self, extra_roots=None):
		self.extra_roots = list(extra_roots or [])
		self.voices = OrderedDict()   # voice_id -> (display_name, lang, "plugin", (plugin_id, voice_key), sample_rate)
		self._plugins = {}            # plugin_id -> {"dir", "dll_path", "data_dir"}
		self._loaded = {}             # plugin_id -> (ctypes.CDLL, handle)
		self.refresh()

	def _plugin_roots(self):
		roots = list(self.extra_roots)
		user_dir = _get_user_engines_dir()
		if user_dir:
			roots.append(os.path.join(user_dir, "plugins"))
		roots.append(os.path.join(ENGINES_DIR, "plugins"))
		return roots

	def refresh(self):
		import json as _json
		voices = OrderedDict()
		plugins = {}
		seen_ids = set()
		for root in self._plugin_roots():
			if not root or not os.path.isdir(root):
				continue
			try:
				entries = sorted(os.listdir(root))
			except OSError:
				continue
			for folder in entries:
				pdir = os.path.join(root, folder)
				if not os.path.isdir(pdir):
					continue
				manifest_file = os.path.join(pdir, "engine.json")
				if not os.path.isfile(manifest_file):
					continue
				try:
					with open(manifest_file, "r", encoding="utf-8") as f:
						meta = _json.load(f)
				except Exception as e:
					log.warning("Vocal Vault: invalid plugin manifest %s: %s" % (manifest_file, e))
					continue
				if meta.get("abi") != 1:
					continue
				pid = str(meta.get("id") or folder).strip()
				if not pid or pid in seen_ids:
					continue
				dll_rel = str(meta.get("dll") or "").strip()
				if not dll_rel:
					continue
				pdir_norm = os.path.normpath(os.path.abspath(pdir))
				dll_path = os.path.normpath(os.path.abspath(os.path.join(pdir_norm, dll_rel)))
				if not dll_path.startswith(pdir_norm + os.sep) or not os.path.isfile(dll_path):
					log.warning("Vocal Vault: skipping plugin %s (invalid or missing DLL)" % pid)
					continue
				data_rel = str(meta.get("data_dir") or "").strip()
				if data_rel:
					data_dir = os.path.normpath(os.path.abspath(os.path.join(pdir_norm, data_rel)))
					if not data_dir.startswith(pdir_norm + os.sep) and data_dir != pdir_norm:
						data_dir = pdir_norm
				else:
					data_dir = pdir_norm
				voice_list = meta.get("voices") or []
				if not isinstance(voice_list, list) or not voice_list:
					continue
				plugins[pid] = {
					"dir": pdir_norm,
					"dll_path": dll_path,
					"data_dir": data_dir,
				}
				seen_ids.add(pid)
				for v in voice_list:
					if not isinstance(v, dict):
						continue
					vid = str(v.get("id") or "").strip()
					vname = str(v.get("name") or vid).strip()
					vlang = str(v.get("lang") or "en-US").strip()
					vkey = str(v.get("key") or "default").strip()
					vsr = int(v.get("sample_rate") or 16000)
					if not vid:
						continue
					voices[vid] = (vname, vlang, "plugin", (pid, vkey), vsr)
		self._plugins = plugins
		self.voices = voices

	def ensure_loaded(self, plugin_id):
		if plugin_id in self._loaded:
			return self._loaded[plugin_id]
		info = self._plugins.get(plugin_id)
		if not info:
			self.refresh()
			info = self._plugins.get(plugin_id)
		if not info:
			raise RuntimeError(f"Plugin engine not found: {plugin_id}")
		dll = ctypes.CDLL(info["dll_path"])
		dll.vv_init.argtypes = [ctypes.c_char_p]
		dll.vv_init.restype = ctypes.c_void_p
		dll.vv_synth.argtypes = [
			ctypes.c_void_p,
			ctypes.c_char_p,
			ctypes.c_char_p,
			ctypes.c_float,
			ctypes.c_float,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.vv_synth.restype = ctypes.c_int
		dll.vv_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.vv_free.restype = None
		dll.vv_close.argtypes = [ctypes.c_void_p]
		dll.vv_close.restype = None
		handle = dll.vv_init(info["data_dir"].encode("utf-8"))
		if not handle:
			raise RuntimeError(f"Plugin engine {plugin_id} vv_init() failed")
		self._loaded[plugin_id] = (dll, handle)
		return dll, handle

	def close(self):
		for pid, (dll, handle) in list(self._loaded.items()):
			try:
				dll.vv_close(handle)
			except Exception:
				pass
		self._loaded.clear()


# ----------------------------------------------------------------------
# Bundled NVDA eSpeak-ng Locator & Phonemizer (Portable + Installed)
# ----------------------------------------------------------------------
ESPEAK_AUDIO_OUTPUT_RETRIEVAL = 1
ESPEAK_CHARS_UTF8 = 1
ESPEAK_INITIALIZE_DONT_EXIT = 0x8000
# bit 1 (0x02) = IPA UTF-8, bit 7 (0x80) = tie char in bits 8-23 (U+0361)
ESPEAK_PHONEMEMODE_IPA_TIED = 0x02 | 0x80 | (0x0361 << 8)


def _find_nvda_espeak():
	"""Detect portable vs. installed NVDA and locate its bundled espeak.dll and espeak-ng-data."""
	is_portable = False
	app_dirs = []
	try:
		import globalVars
		if getattr(globalVars, "appDir", None):
			app_dirs.append(globalVars.appDir)
	except Exception:
		pass
	try:
		if hasattr(config, "isInstalledCopy"):
			is_portable = not bool(config.isInstalledCopy())
	except Exception:
		pass
	try:
		import sys as _sys
		exe_dir = os.path.dirname(os.path.abspath(_sys.executable))
		if exe_dir not in app_dirs:
			app_dirs.append(exe_dir)
	except Exception:
		pass
	for env_var in ("PROGRAMFILES", "PROGRAMFILES(X86)"):
		base = os.environ.get(env_var, "")
		if base:
			cand = os.path.join(base, "NVDA")
			if cand not in app_dirs:
				app_dirs.append(cand)

	for app_dir in app_dirs:
		sd_dir = os.path.join(app_dir, "synthDrivers")
		dll_path = os.path.join(sd_dir, "espeak.dll")
		data_dir = os.path.join(sd_dir, "espeak-ng-data")
		if os.path.isfile(dll_path) and os.path.isdir(data_dir):
			return {
				"is_portable": is_portable,
				"app_dir": app_dir,
				"dll_path": dll_path,
				"data_parent_dir": sd_dir,
				"data_dir": data_dir,
			}
	return None


class _NvdaEspeakPhonemizer:
	"""Uses NVDA's own bundled espeak.dll + espeak-ng-data for full dictionary IPA phonemization."""

	def __init__(self):
		self.info = None
		self._dll = None
		self._inited = False
		self._voice = None

	def ensure_ready(self):
		if self._inited and self._dll is not None:
			return True
		info = _find_nvda_espeak()
		if not info:
			log.warning("Vocal Vault: Could not locate NVDA's bundled espeak.dll / espeak-ng-data")
			return False
		try:
			dll = ctypes.CDLL(info["dll_path"])
			dll.espeak_Initialize.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_char_p, ctypes.c_int]
			dll.espeak_Initialize.restype = ctypes.c_int
			dll.espeak_SetVoiceByName.argtypes = [ctypes.c_char_p]
			dll.espeak_SetVoiceByName.restype = ctypes.c_int
			dll.espeak_TextToPhonemes.argtypes = [
				ctypes.POINTER(ctypes.c_void_p),
				ctypes.c_int,
				ctypes.c_int,
			]
			dll.espeak_TextToPhonemes.restype = ctypes.c_char_p
			dll.espeak_Terminate.argtypes = []
			dll.espeak_Terminate.restype = ctypes.c_int

			sr = dll.espeak_Initialize(
				ESPEAK_AUDIO_OUTPUT_RETRIEVAL,
				0,
				os.fsencode(info["data_parent_dir"]),
				ESPEAK_INITIALIZE_DONT_EXIT,
			)
			if sr <= 0:
				log.warning("Vocal Vault: NVDA espeak_Initialize failed (rc=%s, path=%s)", sr, info["data_parent_dir"])
				return False
			self.info = info
			self._dll = dll
			self._inited = True
			self._voice = None
			mode = "portable" if info["is_portable"] else "installed"
			log.info("Vocal Vault: Connected to NVDA (%s) bundled eSpeak-ng at %s", mode, info["dll_path"])
			return True
		except Exception:
			log.warning("Vocal Vault: Failed to load NVDA's bundled espeak.dll", exc_info=True)
			return False

	def text_to_ipa(self, text, voice="en-us"):
		if not text or not self.ensure_ready():
			return ""
		if self._voice != voice:
			rc = self._dll.espeak_SetVoiceByName(voice.encode("utf-8"))
			if rc == 0:
				self._voice = voice
		raw_buf = ctypes.create_string_buffer(text.encode("utf-8", errors="ignore"))
		ptr = ctypes.c_void_p(ctypes.addressof(raw_buf))
		parts = []
		guard = 0
		while ptr.value and guard < 256:
			guard += 1
			prev = ptr.value
			res = self._dll.espeak_TextToPhonemes(
				ctypes.byref(ptr),
				ESPEAK_CHARS_UTF8,
				ESPEAK_PHONEMEMODE_IPA_TIED,
			)
			if res:
				chunk = res.decode("utf-8", errors="ignore").strip()
				if chunk:
					parts.append(chunk)
			if ptr.value == prev:
				break
		return " ".join(parts)

	def close(self):
		if self._inited and self._dll is not None:
			try:
				self._dll.espeak_Terminate()
			except Exception:
				pass
		self._inited = False
		self._dll = None
		self._voice = None


# ----------------------------------------------------------------------
# Voxygen / Baratinoo (Best-of-Vox) Bring-Your-Own-Files (BYOB) Backend
# ----------------------------------------------------------------------
VOXYGEN_DLL_CANDIDATES = (
	"voxygen.dll",
	"baratinoo.dll",
	"libbaratinoo.dll",
	"baratinoo64.dll",
	"BaratinooEngine.dll",
)
VOXYGEN_CFG_CANDIDATES = ("voxygen.cfg", "baratinoo.cfg")
VOXYGEN_HOST_MAGIC = 0x4252544E  # "BRTN"
_VOX_SPLIT_RE = re.compile(r"([.?!:;،؛\n\r]+)")


def _vox_split_phrases(text, max_len=140):
	text = (text or "").strip()
	if not text:
		return []
	if len(text) <= max_len and not any(p in text for p in ".?!:;،؛\n\r"):
		return [text]
	tokens = _VOX_SPLIT_RE.split(text)
	parts = []
	cur = []
	cur_len = 0
	for i in range(0, len(tokens), 2):
		chunk = tokens[i]
		delim = tokens[i + 1] if i + 1 < len(tokens) else ""
		piece = chunk + delim
		if not piece:
			continue
		if any(p in delim for p in ".?!:;،؛\n\r") or (cur and (cur_len + len(piece) > max_len)):
			cur.append(piece)
			parts.append("".join(cur).strip())
			cur = []
			cur_len = 0
		else:
			cur.append(piece)
			cur_len += len(piece)
	if cur:
		parts.append("".join(cur).strip())
	return [p for p in parts if p]


def _vox_read_exact(stream, n, timeout=3.5):
	"""Read exactly n bytes from a Windows pipe with timeout (falls back to blocking read on non-Windows)."""
	if os.name == "nt":
		import msvcrt
		h = msvcrt.get_osfhandle(stream.fileno())
		buf = bytearray()
		start = time.perf_counter()
		avail = ctypes.c_ulong(0)
		while len(buf) < n:
			if not ctypes.windll.kernel32.PeekNamedPipe(h, None, 0, None, ctypes.byref(avail), None):
				raise EOFError("voxygen.exe pipe closed")
			if avail.value > 0:
				to_read = min(n - len(buf), avail.value)
				chunk = stream.read(to_read)
				if not chunk:
					raise EOFError("Unexpected EOF from voxygen.exe")
				buf.extend(chunk)
				start = time.perf_counter()
			else:
				if time.perf_counter() - start > timeout:
					raise TimeoutError("Timeout reading from voxygen.exe")
				time.sleep(0.001)
		return bytes(buf)
	buf = bytearray()
	while len(buf) < n:
		chunk = stream.read(n - len(buf))
		if not chunk:
			raise EOFError("Unexpected EOF from voxygen.exe")
		buf.extend(chunk)
	return bytes(buf)


def _vox_read_str16(stream, timeout=3.0):
	raw_len = _vox_read_exact(stream, 2, timeout=timeout)
	slen = struct.unpack("<H", raw_len)[0]
	if slen == 0:
		return ""
	return _vox_read_exact(stream, slen, timeout=timeout).decode("utf-8", errors="replace")


def _detect_pe_arch(dll_path):
	"""Return 'x64', 'x86', or None by reading the Windows PE COFF Machine field."""
	try:
		with open(dll_path, "rb") as f:
			if f.read(2) != b"MZ":
				return None
			f.seek(0x3C)
			pe_off = struct.unpack("<I", f.read(4))[0]
			f.seek(pe_off)
			if f.read(4) != b"PE\x00\x00":
				return None
			machine = struct.unpack("<H", f.read(2))[0]
			if machine == 0x8664:
				return "x64"
			if machine == 0x014C:
				return "x86"
	except Exception:
		return None
	return None


def _get_user_documents_dir():
	"""Return the user's real Windows Documents folder (handles OneDrive/custom redirection)."""
	if os.name == "nt":
		try:
			buf = ctypes.create_unicode_buffer(260)
			# CSIDL_PERSONAL (5) = My Documents
			if ctypes.windll.shell32.SHGetFolderPathW(None, 5, None, 0, buf) == 0 and buf.value:
				return buf.value
		except Exception:
			pass
	return os.path.join(os.path.expanduser("~"), "Documents")


def _ensure_byob_folders():
	"""Ensure Documents\VocalVault BYOB\Voxygen\voices exists with guides so updates never wipe user files."""
	docs_dir = _get_user_documents_dir()
	user_byob = os.path.join(docs_dir, "VocalVault BYOB")
	src_byob = os.path.join(ENGINES_DIR, "BYOB")
	try:
		os.makedirs(os.path.join(user_byob, "Voxygen", "voices"), exist_ok=True)
		os.makedirs(os.path.join(user_byob, "SAPI4"), exist_ok=True)
		os.makedirs(os.path.join(user_byob, "Engines"), exist_ok=True)
		for rel in (
			"README.txt",
			os.path.join("Voxygen", "HOW_TO_INSTALL.txt"),
			os.path.join("Voxygen", "voices", "PUT_VOICE_FOLDERS_HERE.txt"),
			os.path.join("SAPI4", "HOW_TO_INSTALL.txt"),
		):
			src = os.path.join(src_byob, rel)
			dst = os.path.join(user_byob, rel)
			if os.path.isfile(src):
				need_write = not os.path.isfile(dst)
				if not need_write and rel.endswith(".txt"):
					try:
						with open(dst, "rb") as ef:
							head = ef.read(1024)
							if b"===" in head or (rel == "README.txt" and b"Engines" not in head):
								need_write = True
					except Exception:
						pass
				if need_write:
					with open(src, "rb") as sf, open(dst, "wb") as df:
						df.write(sf.read())
	except Exception:
		log.warning("Vocal Vault: Failed to create Documents\VocalVault BYOB folder", exc_info=True)
	return user_byob


def _get_user_engines_dir():
	return os.path.join(_get_user_documents_dir(), "VocalVault BYOB", "Engines")


def _resolve_engine_path(*parts):
	user_p = os.path.join(_get_user_engines_dir(), *parts)
	if os.path.exists(user_p):
		return user_p
	return os.path.join(ENGINES_DIR, *parts)


def _voxygen_search_roots():
	user_byob = _ensure_byob_folders()
	roots = [
		os.path.join(user_byob, "Voxygen"),
		os.path.join(ENGINES_DIR, "BYOB", "Voxygen"),
	]
	return roots


_VOX_OBB_PREFIX_RE = re.compile(r"[A-Za-z0-9._-]+\.obb@")


def _prepare_voxygen_cfg(cfg_dir, cfg_file):
	"""If an Android .obb baratinoo.cfg contains '<name>.obb@' prefixes, write a clean Windows copy."""
	full_path = os.path.join(cfg_dir, cfg_file)
	try:
		with open(full_path, "r", encoding="utf-8", errors="replace") as f:
			text = f.read()
		if ".obb@" not in text:
			return cfg_file
		cleaned = _VOX_OBB_PREFIX_RE.sub("", text)
		out_name = "vocalvault_win.cfg"
		out_path = os.path.join(cfg_dir, out_name)
		with open(out_path, "w", encoding="utf-8", newline="\n") as f:
			f.write(cleaned)
		log.info("Vocal Vault: Cleaned Android .obb@ prefixes for %s -> %s", full_path, out_name)
		return out_name
	except Exception:
		log.warning("Vocal Vault: Failed to clean .obb@ prefixes in %s", full_path, exc_info=True)
		return cfg_file


def _find_voxygen_assets():
	"""Find user-supplied Voxygen host exe (optional), Windows DLL, and all voice cfg folders."""
	found_host = None
	found_dll = None
	found_arch = None
	configs = []
	seen_cfgs = set()

	for root in _voxygen_search_roots():
		if not os.path.isdir(root):
			continue
		if found_host is None:
			for sub in (root, os.path.join(root, "bin")):
				cand_exe = os.path.join(sub, "voxygen.exe")
				cand_dll = os.path.join(sub, "voxygen.dll")
				if os.path.isfile(cand_exe) and os.path.isfile(cand_dll):
					found_host = cand_exe
					found_dll = cand_dll
					found_arch = _detect_pe_arch(cand_dll) or "x86"
					break

		if found_dll is None:
			for sub in (root, os.path.join(root, "bin")):
				for name in VOXYGEN_DLL_CANDIDATES:
					cand = os.path.join(sub, name)
					if os.path.isfile(cand):
						arch = _detect_pe_arch(cand)
						if arch in ("x64", "x86"):
							found_dll = cand
							found_arch = arch
							break
				if found_dll:
					break

		# Scan root, root/voices/<any>, and root/<any> (including root/voice)
		scan_dirs = [root]
		voices_dir = os.path.join(root, "voices")
		if os.path.isdir(voices_dir):
			for entry in sorted(os.listdir(voices_dir)):
				full = os.path.join(voices_dir, entry)
				if os.path.isdir(full):
					scan_dirs.append(full)
		for entry in sorted(os.listdir(root)):
			if entry.lower() in ("voices", "bin"):
				continue
			full = os.path.join(root, entry)
			if os.path.isdir(full):
				scan_dirs.append(full)

		for d in scan_dirs:
			for cname in VOXYGEN_CFG_CANDIDATES:
				cfg = os.path.join(d, cname)
				if os.path.isfile(cfg):
					norm = os.path.normcase(os.path.abspath(d))
					if norm not in seen_cfgs:
						seen_cfgs.add(norm)
						configs.append((d, _prepare_voxygen_cfg(d, cname)))
					break

	return found_host, found_dll, found_arch, configs


class _VoxygenHostProcess:
	"""Streaming binary-pipe bridge for user-supplied voxygen.exe + voxygen.dll (BRTN protocol)."""

	def __init__(self, host_exe, cfg_path):
		self.host_exe = host_exe
		self.host_dir = os.path.dirname(host_exe)
		self.cfg_path = cfg_path.replace("\\", "/")
		self.lock = threading.Lock()
		self.proc = None
		self.voices = []
		self._event_name = f"Local\\VocalVaultVoxCancel_{os.getpid()}_{id(self)}"
		self._cancel_handle = None
		if os.name == "nt":
			self._cancel_handle = ctypes.windll.kernel32.CreateEventA(
				None, True, False, self._event_name.encode("ascii")
			)
		self._start()

	def _start(self):
		self._stop()
		kw = dict(
			stdin=subprocess.PIPE,
			stdout=subprocess.PIPE,
			stderr=subprocess.DEVNULL,
			bufsize=0,
			cwd=self.host_dir,
		)
		if os.name == "nt":
			kw["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
		self.proc = subprocess.Popen([self.host_exe, self.cfg_path, self._event_name], **kw)
		hdr = _vox_read_exact(self.proc.stdout, 12, timeout=3.5)
		magic, status, nvoices = struct.unpack("<Iii", hdr)
		if magic != VOXYGEN_HOST_MAGIC or status != 0 or nvoices <= 0:
			self._stop()
			raise RuntimeError(f"voxygen.exe init failed (magic=0x{magic:08x}, status={status}, voices={nvoices})")
		voices = []
		iso_map = {
			"arb": "ar", "ara": "ar", "eng": "en", "fra": "fr", "fre": "fr",
			"deu": "de", "ger": "de", "spa": "es", "ita": "it", "rus": "ru", "tur": "tr",
		}
		for idx in range(nvoices):
			name = _vox_read_str16(self.proc.stdout, timeout=2.0) or f"Voice_{idx}"
			lang = _vox_read_str16(self.proc.stdout, timeout=2.0)
			iso_lang = (_vox_read_str16(self.proc.stdout, timeout=2.0) or "en").lower()
			_iso3 = _vox_read_str16(self.proc.stdout, timeout=2.0)
			country = _vox_read_str16(self.proc.stdout, timeout=2.0)
			_gender = _vox_read_str16(self.proc.stdout, timeout=2.0)
			sr_khz = struct.unpack("<i", _vox_read_exact(self.proc.stdout, 4, timeout=2.0))[0]
			iso2 = iso_map.get(iso_lang, iso_lang[:2] if len(iso_lang) > 2 else iso_lang)
			nvda_lang = f"{iso2}-{country}" if country else iso2
			voices.append({
				"index": idx,
				"name": name,
				"language": lang or nvda_lang,
				"nvda_lang": nvda_lang,
				"sample_rate": (sr_khz * 1000) if sr_khz > 0 else 16000,
			})
		self.voices = voices

	def trigger_cancel(self):
		if self._cancel_handle and os.name == "nt":
			ctypes.windll.kernel32.SetEvent(self._cancel_handle)

	def reset_cancel(self):
		if self._cancel_handle and os.name == "nt":
			ctypes.windll.kernel32.ResetEvent(self._cancel_handle)

	def synth_stream(self, voice_idx, sample_rate, utf8_text, is_cancelled, on_chunk):
		if is_cancelled():
			return False
		text_bytes = utf8_text.encode("utf-8", errors="replace")
		if not text_bytes:
			return False
		with self.lock:
			if is_cancelled():
				return False
			if self.proc is None or self.proc.poll() is not None:
				try:
					self._start()
				except Exception:
					log.warning("Vocal Vault: failed to restart voxygen.exe host", exc_info=True)
					return False
			try:
				req_hdr = b"\x01" + struct.pack("<iii", int(voice_idx), int(sample_rate), len(text_bytes))
				self.proc.stdin.write(req_hdr)
				self.proc.stdin.write(text_bytes)
				self.proc.stdin.flush()
				while True:
					raw_len = _vox_read_exact(self.proc.stdout, 4, timeout=4.0)
					chunk_len = struct.unpack("<i", raw_len)[0]
					if chunk_len <= 0:
						break
					pcm = _vox_read_exact(self.proc.stdout, chunk_len, timeout=4.0)
					if not is_cancelled():
						on_chunk(pcm)
				return not is_cancelled()
			except Exception:
				log.warning("Vocal Vault: voxygen.exe stream error", exc_info=True)
				self._stop()
				return False

	def _stop(self):
		proc = self.proc
		self.proc = None
		if proc is not None:
			try:
				if proc.poll() is None:
					try:
						if proc.stdin and not proc.stdin.closed:
							proc.stdin.write(b"\xFF")
							proc.stdin.flush()
					except Exception:
						pass
					try:
						proc.wait(timeout=0.3)
					except Exception:
						proc.kill()
			except Exception:
				pass
			finally:
				for st in (proc.stdin, proc.stdout, proc.stderr):
					if st is not None:
						try:
							if not st.closed:
								st.close()
						except Exception:
							pass

	def close(self):
		self.trigger_cancel()
		acq = self.lock.acquire(timeout=0.4)
		try:
			self._stop()
		finally:
			if acq:
				self.lock.release()
		if self._cancel_handle and os.name == "nt":
			ctypes.windll.kernel32.CloseHandle(self._cancel_handle)
			self._cancel_handle = None


class _VoxygenBackend:
	"""Unified Voxygen/Baratinoo BYOB backend supporting voxygen.exe host, 64-bit DLL, and 32-bit bridge."""

	def __init__(self):
		self.mode = None
		self._dll = None
		self._proc = None
		self._hosts = {}  # cfg_full -> _VoxygenHostProcess
		self._host_voice_meta = {}  # global_idx -> (host_proc, local_idx, sample_rate)
		self.voices = OrderedDict()  # voice_id -> (display_name, lang, "voxygen", global_idx, sample_rate)

	def load(self):
		host_exe, dll_path, arch, configs = _find_voxygen_assets()
		if not configs:
			return
		if host_exe:
			self._load_host(host_exe, configs)
			if self.voices:
				return
		if not dll_path:
			return
		if arch == "x64":
			self._load_x64(dll_path, configs)
		elif arch == "x86":
			self._load_x86(dll_path, configs)

	def _register_voice(self, global_idx, name, lang, sample_rate=16000):
		slug = "".join(c.lower() if c.isalnum() else "_" for c in name).strip("_") or f"v{global_idx}"
		vid = f"voxygen:{global_idx}:{slug}"
		disp = f"Voxygen: {name} (Best-of-Vox)"
		self.voices[vid] = (disp, lang or "en-US", "voxygen", global_idx, int(sample_rate or 16000))

	def _write_minimal_cfg(self, cfg_dir):
		lic_name = "voxygen.lic" if os.path.isfile(os.path.join(cfg_dir, "voxygen.lic")) else "baratinoo.lic"
		min_cfg = os.path.join(cfg_dir, "vocalvault_min.cfg")
		content = (
			"[INPUT]\n"
			"volume.default.lin 100\n"
			"volume.default.db 3\n"
			f"licence.path ./{lic_name}\n"
			"flushOnEmptyLines on\n"
			"strict.SSML on\n\n"
			"[OUTPUT]\n\n"
			"[OPTIONS]\n"
			"info.engine off\n"
			"http.proxy off\n"
			"voices.path data\n\n"
			"[VOICES]\n"
		)
		with open(min_cfg, "w", encoding="utf-8", newline="\n") as f:
			f.write(content)
		return min_cfg

	def _load_host(self, host_exe, configs):
		gidx = 0
		for cfg_dir, cfg_file in configs:
			cfg_full = os.path.join(cfg_dir, cfg_file)
			hp = None
			try:
				hp = _VoxygenHostProcess(host_exe, cfg_full)
			except Exception as first_err:
				try:
					min_cfg = self._write_minimal_cfg(cfg_dir)
					hp = _VoxygenHostProcess(host_exe, min_cfg)
					cfg_full = min_cfg
					log.info("Vocal Vault: Loaded voice via minimal fallback config %s", min_cfg)
				except Exception:
					log.warning(
						"Vocal Vault: voxygen.exe rejected %s (%s). Voice likely needs a newer Baratinoo DLL/codec (e.g. Opus 24kHz) or matching license.",
						cfg_full,
						first_err,
					)
			if hp is not None:
				self._hosts[cfg_full] = hp
				for v in hp.voices:
					self._host_voice_meta[gidx] = (hp, v["index"], v["sample_rate"])
					self._register_voice(gidx, v["name"], v["nvda_lang"], v["sample_rate"])
					gidx += 1
		if self.voices:
			self.mode = "host"
			log.info("Vocal Vault: Loaded %d Voxygen voice(s) via voxygen.exe host bridge", len(self.voices))

	def _load_x64(self, user_dll, configs):
		bridge = os.path.join(ENGINES_DIR, "voxygen_byob-x64.dll")
		if not os.path.isfile(bridge):
			return
		try:
			dll = ctypes.CDLL(bridge)
			dll.vox_init.argtypes = [ctypes.c_char_p]
			dll.vox_init.restype = ctypes.c_int
			dll.vox_add_config.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
			dll.vox_add_config.restype = ctypes.c_int
			dll.vox_voice_count.argtypes = []
			dll.vox_voice_count.restype = ctypes.c_int
			dll.vox_voice_info.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_int]
			dll.vox_voice_info.restype = ctypes.c_int
			dll.vox_synth.argtypes = [
				ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
				ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)), ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
			]
			dll.vox_synth.restype = ctypes.c_int
			dll.vox_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
			dll.vox_free.restype = None
			dll.vox_cancel.argtypes = []
			dll.vox_cancel.restype = None
			dll.vox_shutdown.argtypes = []
			dll.vox_shutdown.restype = None
			dll.vox_last_error.argtypes = []
			dll.vox_last_error.restype = ctypes.c_char_p

			if dll.vox_init(user_dll.encode("utf-8")) != 0:
				return
			for cfg_dir, cfg_file in configs:
				dll.vox_add_config(cfg_dir.encode("utf-8"), cfg_file.encode("utf-8"))
			total = dll.vox_voice_count()
			if total <= 0:
				dll.vox_shutdown()
				return
			nbuf = ctypes.create_string_buffer(96)
			lbuf = ctypes.create_string_buffer(32)
			for i in range(total):
				if dll.vox_voice_info(i, nbuf, 96, lbuf, 32) == 0:
					self._register_voice(i, nbuf.value.decode("utf-8", "replace"), lbuf.value.decode("utf-8", "replace"))
			self._dll = dll
			self.mode = "x64"
		except Exception:
			log.warning("Vocal Vault: Voxygen x64 BYOB load failed", exc_info=True)

	def _load_x86(self, user_dll, configs):
		bridge = os.path.join(ENGINES_DIR, "voxygen_bridge32.exe")
		if not os.path.isfile(bridge):
			return
		try:
			flags = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
			proc = subprocess.Popen(
				[bridge],
				stdin=subprocess.PIPE,
				stdout=subprocess.PIPE,
				stderr=subprocess.DEVNULL,
				creationflags=flags,
			)
			proc.stdin.write(f"INIT {user_dll}\n".encode("utf-8"))
			proc.stdin.flush()
			resp = proc.stdout.readline().decode("utf-8", "replace").strip()
			if not resp.startswith("OK"):
				proc.terminate()
				return
			for cfg_dir, cfg_file in configs:
				proc.stdin.write(f"ADD_CFG {cfg_dir}\t{cfg_file}\n".encode("utf-8"))
				proc.stdin.flush()
				hdr = proc.stdout.readline().decode("utf-8", "replace").strip()
				if hdr.startswith("VOICES "):
					cnt = int(hdr.split()[1])
					for _ in range(cnt):
						vline = proc.stdout.readline().decode("utf-8", "replace").rstrip("\r\n")
						parts = vline.split("\t")
						if len(parts) >= 3:
							self._register_voice(int(parts[0]), parts[1], parts[2])
			if not self.voices:
				try:
					proc.stdin.write(b"QUIT\n")
					proc.stdin.flush()
				except Exception:
					pass
				proc.terminate()
				return
			self._proc = proc
			self.mode = "x86"
		except Exception:
			log.warning("Vocal Vault: Voxygen 32-bit bridge load failed", exc_info=True)

	def cancel(self):
		if self.mode == "host":
			for hp in list(self._hosts.values()):
				hp.trigger_cancel()
		elif self.mode == "x64" and self._dll is not None:
			try:
				self._dll.vox_cancel()
			except Exception:
				pass

	def _build_host_prosody(self, rate, pitch, infl):
		if rate < 50:
			rate_pct = int(45 + (rate / 50.0) * 55)
		elif rate > 50:
			rate_pct = int(100 + ((rate - 50) / 50.0) * 160)
		else:
			rate_pct = 100
		if rate_pct < 100:
			rate_tag = f"\\rate{{-{100 - rate_pct:03d}%}}"
		elif rate_pct > 100:
			rate_tag = f"\\rate{{+{rate_pct - 100:03d}%}}"
		else:
			rate_tag = "\\rate"
		pitch_pct = int(50 + pitch)
		infl_pct = int(50 + infl)
		if pitch_pct == 100 and infl_pct == 100:
			pitch_tag = "\\pitch"
		else:
			p_sign = "+" if pitch_pct >= 100 else "-"
			i_sign = "+" if infl_pct >= 100 else "-"
			pitch_tag = f"\\pitch{{{p_sign}{abs(pitch_pct - 100):03d}% {i_sign}{abs(infl_pct - 100):03d}%}}"
		return f"{rate_tag} {pitch_tag} \\volume{{100}} "

	def synth_host_stream(self, global_idx, text, rate, pitch, infl, is_cancelled, on_chunk):
		meta = self._host_voice_meta.get(global_idx)
		if not meta:
			return False, 16000
		hp, local_idx, sr = meta
		hp.reset_cancel()
		clean = text.replace("\\", " ")
		query = self._build_host_prosody(rate, pitch, infl) + clean
		ok = hp.synth_stream(local_idx, sr, query, is_cancelled, on_chunk)
		return ok, sr

	def synth(self, global_idx, text, rate, pitch, infl, vol):
		if self.mode == "x64" and self._dll is not None:
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samp = ctypes.c_int(0)
			sr = ctypes.c_int(16000)
			rc = self._dll.vox_synth(
				int(global_idx), text.encode("utf-8"), int(rate), int(pitch), int(infl), int(vol),
				ctypes.byref(pcm_ptr), ctypes.byref(n_samp), ctypes.byref(sr),
			)
			if rc == 0 and n_samp.value > 0 and pcm_ptr:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samp.value * 2)
					return raw, sr.value
				finally:
					self._dll.vox_free(pcm_ptr)
			if rc != 0:
				try:
					err = self._dll.vox_last_error()
					log.warning("Vocal Vault: Voxygen x64 synth rc=%d err=%s", rc, err.decode("utf-8", "replace") if err else "")
				except Exception:
					pass
			return b"", 16000
		if self.mode == "x86" and self._proc is not None and self._proc.poll() is None:
			tb = text.encode("utf-8")
			cmd = f"SYNTH {int(global_idx)} {int(rate)} {int(pitch)} {int(infl)} {int(vol)} {len(tb)}\n".encode("ascii")
			self._proc.stdin.write(cmd)
			self._proc.stdin.write(tb)
			self._proc.stdin.flush()
			hdr = self._proc.stdout.readline().decode("ascii", "replace").strip()
			if hdr.startswith("PCM "):
				_, sr_s, nbytes_s = hdr.split()
				sr = int(sr_s)
				nbytes = int(nbytes_s)
				raw = self._proc.stdout.read(nbytes) if nbytes > 0 else b""
				return raw, sr
			elif hdr.startswith("ERR "):
				log.warning("Vocal Vault: Voxygen x86 synth %s", hdr)
		return b"", 16000

	def close(self):
		if self.mode == "host":
			for hp in list(self._hosts.values()):
				hp.close()
			self._hosts.clear()
			self._host_voice_meta.clear()
		if self.mode == "x64" and self._dll is not None:
			try:
				self._dll.vox_shutdown()
			except Exception:
				pass
			self._dll = None
		if self.mode == "x86" and self._proc is not None:
			try:
				self._proc.stdin.write(b"QUIT\n")
				self._proc.stdin.flush()
				self._proc.wait(timeout=1.5)
			except Exception:
				try:
					self._proc.terminate()
				except Exception:
					pass
			self._proc = None
		self.mode = None

_SAPI4_LANG_MAP = {
	0x01: "ar",
	0x04: "zh-CN",
	0x07: "de-DE",
	0x09: "en-US",
	0x0A: "es-ES",
	0x0C: "fr-FR",
	0x10: "it-IT",
	0x11: "ja-JP",
	0x12: "ko-KR",
	0x13: "nl-NL",
	0x15: "pl-PL",
	0x16: "pt-BR",
	0x19: "ru-RU",
	0x1D: "sv-SE",
	0x1F: "tr-TR",
}


class _Sapi4Backend:
	"""32-bit out-of-process SAPI 4 bridge (sapi4_bridge32.exe) for 64-bit NVDA."""

	def __init__(self, bridge_exe=None):
		self._bridge_exe = bridge_exe or os.path.join(ENGINES_DIR, "sapi4_bridge32.exe")
		self._proc = None
		self._io_lock = threading.Lock()
		self._cond = threading.Condition()
		self._done_marks = set()
		self._cancel_seq = 0
		self._mark_counter = 1
		self._reader_thread = None
		self._list_result = None
		self._closed = False
		self.voices = OrderedDict()

	def _reader_loop(self):
		proc = self._proc
		if proc is None or proc.stdout is None:
			return
		try:
			while True:
				line = proc.stdout.readline()
				if not line:
					break
				text = line.decode("utf-8", errors="replace").strip()
				if text.startswith("DONE "):
					try:
						mid = int(text.split()[1])
					except Exception:
						continue
					with self._cond:
						self._done_marks.add(mid)
						self._cond.notify_all()
				elif text.startswith("VOICES "):
					try:
						count = int(text.split()[1])
					except Exception:
						count = 0
					rows = []
					for _ in range(count):
						rline = proc.stdout.readline()
						if not rline:
							break
						rows.append(rline.decode("utf-8", errors="replace").rstrip("\r\n"))
					with self._cond:
						self._list_result = rows
						self._cond.notify_all()
		except Exception:
			log.debug("Vocal Vault: SAPI 4 bridge reader exited", exc_info=True)
		finally:
			with self._cond:
				self._closed = True
				self._cond.notify_all()

	def load(self):
		_ensure_byob_folders()
		if not os.path.isfile(self._bridge_exe):
			return False
		try:
			kwargs = {
				"stdin": subprocess.PIPE,
				"stdout": subprocess.PIPE,
				"stderr": subprocess.DEVNULL,
			}
			if os.name == "nt":
				kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
			self._proc = subprocess.Popen([self._bridge_exe], **kwargs)
			banner = self._proc.stdout.readline().decode("utf-8", errors="replace").strip()
			if not banner.startswith("OK 1"):
				log.info("Vocal Vault: 32-bit SAPI 4 runtime not installed (banner=%r)" % (banner,))
				self.close()
				return False
			self._closed = False
			self._reader_thread = threading.Thread(
				target=self._reader_loop,
				name="VocalVaultSapi4Reader",
				daemon=True,
			)
			self._reader_thread.start()
			with self._cond:
				self._list_result = None
			with self._io_lock:
				self._proc.stdin.write(b"LIST\n")
				self._proc.stdin.flush()
			with self._cond:
				deadline = time.monotonic() + 5.0
				while self._list_result is None and not self._closed:
					rem = deadline - time.monotonic()
					if rem <= 0:
						break
					self._cond.wait(timeout=rem)
				rows = self._list_result or []
			self.voices.clear()
			for row in rows:
				parts = row.split("\t")
				if len(parts) < 4:
					continue
				try:
					idx = int(parts[0])
					lang_id = int(parts[3])
				except Exception:
					continue
				name = parts[1].strip() or parts[2].strip() or ("SAPI 4 Voice %d" % (idx + 1))
				slug = re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")[:32] or ("v%d" % idx)
				vid = "sapi4:%d:%s" % (idx, slug)
				lang = _SAPI4_LANG_MAP.get(lang_id & 0x3FF, "en-US")
				display = "%s (SAPI 4)" % name
				self.voices[vid] = (display, lang, "sapi4", idx, 22050)
			if not self.voices:
				log.info("Vocal Vault: SAPI 4 runtime found, 0 voices installed")
				self.close()
				return False
			log.info("Vocal Vault: Loaded %d SAPI 4 voice(s) via 32-bit bridge" % len(self.voices))
			return True
		except Exception:
			log.warning("Vocal Vault: Failed to initialize 32-bit SAPI 4 bridge", exc_info=True)
			self.close()
			return False

	def speak_and_wait(self, voice_idx, text, rate, pitch, volume, is_cancelled):
		if self._proc is None or self._closed:
			return False
		raw = text.encode("utf-8", errors="ignore")
		if not raw:
			return True
		with self._cond:
			mid = self._mark_counter
			self._mark_counter += 1
			c_seq = self._cancel_seq
		cmd = ("SPEAK %d %d %d %d %d %d\n" % (voice_idx, rate, pitch, volume, mid, len(raw))).encode("ascii")
		try:
			with self._io_lock:
				if self._proc is None or self._proc.stdin is None:
					return False
				self._proc.stdin.write(cmd)
				self._proc.stdin.write(raw)
				self._proc.stdin.flush()
		except Exception:
			log.warning("Vocal Vault: SAPI 4 bridge write failed", exc_info=True)
			return False
		with self._cond:
			while mid not in self._done_marks and not self._closed:
				if self._cancel_seq != c_seq or is_cancelled():
					return False
				self._cond.wait(timeout=0.05)
			self._done_marks.discard(mid)
		return not is_cancelled()

	def cancel(self):
		with self._cond:
			self._cancel_seq += 1
			self._cond.notify_all()
		if self._proc is not None and not self._closed:
			try:
				with self._io_lock:
					if self._proc and self._proc.stdin:
						self._proc.stdin.write(b"CANCEL\n")
						self._proc.stdin.flush()
			except Exception:
				pass

	def pause(self, switch):
		if self._proc is not None and not self._closed:
			try:
				with self._io_lock:
					if self._proc and self._proc.stdin:
						self._proc.stdin.write(b"PAUSE 1\n" if switch else b"PAUSE 0\n")
						self._proc.stdin.flush()
			except Exception:
				pass

	def close(self):
		proc = self._proc
		self._proc = None
		with self._cond:
			self._closed = True
			self._cancel_seq += 1
			self._cond.notify_all()
		if proc is not None:
			try:
				if proc.stdin:
					proc.stdin.write(b"QUIT\n")
					proc.stdin.flush()
			except Exception:
				pass
			try:
				proc.wait(timeout=1.5)
			except Exception:
				try:
					proc.kill()
				except Exception:
					pass


class SynthDriver(BaseSynthDriver):
	name = "vocalVault"
	description = "Vocal Vault (Retro TTS Museum)"
	supportedSettings = (
		BaseSynthDriver.VoiceSetting(),
		BaseSynthDriver.RateSetting(),
		BaseSynthDriver.PitchSetting(),
		BaseSynthDriver.VolumeSetting(),
	)
	supportedCommands = {
		IndexCommand,
	}
	supportedNotifications = {synthIndexReached, synthDoneSpeaking}

	_voice = "pico:en-us"
	pitch = 50
	rate = 50
	volume = 100

	@classmethod
	def check(cls):
		return ctypes.sizeof(ctypes.c_void_p) == 8


	def _ensure_dhvani(self):
		if self._dhvani_dll is not None and self._dhvani_inited:
			return self._dhvani_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["dhvani"]))
		dll.dhvani_museum_init.argtypes = [ctypes.c_char_p]
		dll.dhvani_museum_init.restype = ctypes.c_int
		dll.dhvani_museum_synth.argtypes = [
			ctypes.c_char_p,
			ctypes.c_int,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.dhvani_museum_synth.restype = ctypes.c_int
		dll.dhvani_museum_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.dhvani_museum_free.restype = None
		dll.dhvani_museum_close.argtypes = []
		dll.dhvani_museum_close.restype = None
		rc = dll.dhvani_museum_init(_resolve_engine_path("dhvani-data").encode("utf-8"))
		if rc != 0:
			raise RuntimeError(f"Dhvani failed to initialize (rc={rc})")
		self._dhvani_dll = dll
		self._dhvani_inited = True
		return dll


	def _ensure_recite(self):
		if getattr(self, "_recite_dll", None) is not None:
			return self._recite_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["recite"]))
		dll.recite_museum_synth.argtypes = [
			ctypes.c_char_p,
			ctypes.c_int,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.recite_museum_synth.restype = ctypes.c_int
		dll.recite_museum_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.recite_museum_free.restype = None
		self._recite_dll = dll
		return dll

	def _ensure_ahotts(self, lang):
		if self._ahotts_dll is None:
			dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["ahotts"]))
			dll.ahotts_museum_init.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
			dll.ahotts_museum_init.restype = ctypes.c_void_p
			dll.ahotts_museum_synth.argtypes = [
				ctypes.c_void_p,
				ctypes.c_char_p,
				ctypes.c_float,
				ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
				ctypes.POINTER(ctypes.c_int),
				ctypes.POINTER(ctypes.c_int),
			]
			dll.ahotts_museum_synth.restype = ctypes.c_int
			dll.ahotts_museum_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
			dll.ahotts_museum_free.restype = None
			dll.ahotts_museum_close.argtypes = [ctypes.c_void_p]
			dll.ahotts_museum_close.restype = None
			self._ahotts_dll = dll
		if lang not in self._ahotts_handles:
			h = self._ahotts_dll.ahotts_museum_init(
				_resolve_engine_path("ahotts-data").encode("utf-8"),
				lang.encode("ascii"),
			)
			if not h:
				raise RuntimeError(f"AhoTTS failed to initialize for lang={lang}")
			self._ahotts_handles[lang] = h
		return self._ahotts_dll, self._ahotts_handles[lang]

	def _getAvailableVoices(self):
		voices = OrderedDict()
		for voice_id, (display_name, lang, engine, key, _) in VOICE_CATALOG.items():
			dll_path = _resolve_engine_path(ENGINE_DLL_FILES[engine])
			if not os.path.isfile(dll_path):
				continue
			if engine in ("mbrola", "almintiq"):
				vfile = _resolve_engine_path("mbrola-voices", *str(key[0]).split("/"))
				if not os.path.isfile(vfile):
					continue
			voices[voice_id] = VoiceInfo(voice_id, display_name, lang)
		vox = getattr(self, "_voxygen", None)
		if vox is not None:
			for voice_id, (display_name, lang, _, _, _) in vox.voices.items():
				voices[voice_id] = VoiceInfo(voice_id, display_name, lang)
		s4 = getattr(self, "_sapi4", None)
		if s4 is not None:
			for voice_id, (display_name, lang, _, _, _) in s4.voices.items():
				voices[voice_id] = VoiceInfo(voice_id, display_name, lang)
		pm = getattr(self, "_plugins", None)
		if pm is not None:
			pm.refresh()
			for voice_id, (display_name, lang, _, _, _) in pm.voices.items():
				voices[voice_id] = VoiceInfo(voice_id, display_name, lang)
		return voices

	def __init__(self):
		self._state_lock = threading.Lock()
		self._engine_lock = threading.Lock()
		self._generation = 0

		# Lazy-loaded engine handles
		self._pico_dll = None
		self._pico_mem = None
		self._pico_system = None
		self._pico_engine = None
		self._pico_resources = None
		self._pico_loaded_voice = None

		self._flite_dll = None
		self._gnuspeech_dll = None
		self._gnuspeech_voice = None
		self._rutts_dll = None
		self._rsynth_dll = None
		self._sam_dll = None
		self._sp0256_dll = None
		self._votrax_dll = None
		self._tms5220_dll = None
		self._flitehts_dll = None
		self._mbrola_dll = None
		self._mbrola_loaded_voice = None
		self._nvsp_dll = None
		self._nvsp_ipa = None
		self._nvsp_sp_mod = None
		self._nvda_espeak = _NvdaEspeakPhonemizer()
		self._milena_dll = None
		self._milena_handle = None
		self._ojtalk_dll = None
		self._ojtalk_handle = None
		self._txt2pho_dll = None
		self._txt2pho_handle = None
		self._dhvani_dll = None
		self._dhvani_inited = False
		self._ahotts_dll = None
		self._ahotts_handles = {}

		self._player_rate = None
		self.player = None
		self._ensure_player(16000)

		self.queue = queue.Queue()
		self.lastIndex = None
		self.background_thread = threading.Thread(
			target=self._background_thread_func,
			name="VocalVaultSynth",
			daemon=True,
		)
		self.background_thread.start()

		self._voxygen = _VoxygenBackend()
		self._voxygen.load()
		self._sapi4 = _Sapi4Backend()
		self._plugins = _PluginEngineManager()
		self._sapi4.load()

		available = self._getAvailableVoices()
		default_voice = "pico:en-us" if "pico:en-us" in available else next(iter(available))
		self._set_voice(default_voice)

	def _ensure_player(self, sample_rate):
		if self.player is not None and self._player_rate == sample_rate:
			return
		if self.player is not None:
			try:
				self.player.stop()
				self.player.close()
			except Exception:
				pass
		self.player = nvwave.WavePlayer(
			channels=1,
			samplesPerSec=sample_rate,
			bitsPerSample=16,
			outputDevice=_get_output_device(),
		)
		self._player_rate = sample_rate

	# ------------------------------------------------------------------
	# Lazy engine loaders
	# ------------------------------------------------------------------
	def _ensure_pico(self, pico_voice_key):
		if self._pico_dll is None:
			dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["pico"]))
			c_void_p = ctypes.c_void_p
			c_char_p = ctypes.c_char_p
			c_int = ctypes.c_int
			c_uint32 = ctypes.c_uint32
			c_int16 = ctypes.c_int16
			c_int32 = ctypes.c_int32
			P = ctypes.POINTER
			sigs = {
				"pico_initialize": ([c_void_p, c_uint32, P(c_void_p)], c_int),
				"pico_terminate": ([P(c_void_p)], c_int),
				"pico_getSystemStatusMessage": ([c_void_p, c_int, c_char_p], c_int),
				"pico_loadResource": ([c_void_p, c_char_p, P(c_void_p)], c_int),
				"pico_unloadResource": ([c_void_p, P(c_void_p)], c_int),
				"pico_getResourceName": ([c_void_p, c_void_p, c_char_p], c_int),
				"pico_createVoiceDefinition": ([c_void_p, c_char_p], c_int),
				"pico_addResourceToVoiceDefinition": ([c_void_p, c_char_p, c_char_p], c_int),
				"pico_releaseVoiceDefinition": ([c_void_p, c_char_p], c_int),
				"pico_newEngine": ([c_void_p, c_char_p, P(c_void_p)], c_int),
				"pico_disposeEngine": ([c_void_p, P(c_void_p)], c_int),
				"pico_putTextUtf8": ([c_void_p, c_char_p, c_int16, P(c_int16)], c_int),
				"pico_getData": ([c_void_p, c_void_p, c_int16, P(c_int16), P(c_int16)], c_int),
				"pico_resetEngine": ([c_void_p, c_int32], c_int),
				"pico_getEngineStatusMessage": ([c_void_p, c_int, c_char_p], c_int),
			}
			for fname, (argtypes, restype) in sigs.items():
				fn = getattr(dll, fname)
				fn.argtypes = argtypes
				fn.restype = restype

			self._pico_mem = ctypes.create_string_buffer(SVOX_MEMORY_SIZE)
			self._pico_system = ctypes.c_void_p()
			res = dll.pico_initialize(self._pico_mem, SVOX_MEMORY_SIZE, ctypes.byref(self._pico_system))
			if res != 0:
				raise RuntimeError(f"SVOX Pico initialize failed: {res}")
			self._pico_dll = dll

		if self._pico_loaded_voice == pico_voice_key and self._pico_engine:
			return

		dll = self._pico_dll
		if self._pico_engine:
			dll.pico_disposeEngine(self._pico_system, ctypes.byref(self._pico_engine))
			self._pico_engine = None
		if self._pico_resources:
			name, lang_res, spk_res = self._pico_resources
			dll.pico_releaseVoiceDefinition(self._pico_system, name)
			dll.pico_unloadResource(self._pico_system, ctypes.byref(lang_res))
			dll.pico_unloadResource(self._pico_system, ctypes.byref(spk_res))
			self._pico_resources = None

		name, ta_file, sg_file = PICO_VOICE_RESOURCES[pico_voice_key]
		lang_res = ctypes.c_void_p()
		spk_res = ctypes.c_void_p()
		ta_path = _resolve_engine_path("svox-pico-data", ta_file).encode("utf-8")
		sg_path = _resolve_engine_path("svox-pico-data", sg_file).encode("utf-8")
		if dll.pico_loadResource(self._pico_system, ta_path, ctypes.byref(lang_res)) != 0:
			raise RuntimeError(f"SVOX Pico failed to load {ta_file}")
		if dll.pico_loadResource(self._pico_system, sg_path, ctypes.byref(spk_res)) != 0:
			raise RuntimeError(f"SVOX Pico failed to load {sg_file}")

		ta_name = ctypes.create_string_buffer(200)
		sg_name = ctypes.create_string_buffer(200)
		dll.pico_getResourceName(self._pico_system, lang_res, ta_name)
		dll.pico_getResourceName(self._pico_system, spk_res, sg_name)
		dll.pico_createVoiceDefinition(self._pico_system, name)
		dll.pico_addResourceToVoiceDefinition(self._pico_system, name, ta_name)
		dll.pico_addResourceToVoiceDefinition(self._pico_system, name, sg_name)
		self._pico_resources = (name, lang_res, spk_res)

		self._pico_engine = ctypes.c_void_p()
		if dll.pico_newEngine(self._pico_system, name, ctypes.byref(self._pico_engine)) != 0:
			raise RuntimeError(f"SVOX Pico failed to create engine for {pico_voice_key}")
		self._pico_loaded_voice = pico_voice_key

	def _ensure_flite(self):
		if self._flite_dll is not None:
			return self._flite_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["flite"]))
		dll.flite_museum_init.argtypes = []
		dll.flite_museum_init.restype = ctypes.c_int
		dll.flite_museum_synth.argtypes = [
			ctypes.c_int,
			ctypes.c_char_p,
			ctypes.c_float,
			ctypes.c_float,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.flite_museum_synth.restype = ctypes.c_int
		dll.flite_museum_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.flite_museum_free.restype = None
		dll.flite_museum_init()
		self._flite_dll = dll
		return dll

	def _ensure_gnuspeech(self, voice_key):
		if self._gnuspeech_dll is None:
			dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["gnuspeech"]))
			dll.gnuspeech_initialize.argtypes = [ctypes.c_char_p]
			dll.gnuspeech_initialize.restype = ctypes.c_int
			dll.gnuspeech_synthesize.argtypes = [
				ctypes.c_char_p,
				ctypes.POINTER(ctypes.POINTER(ctypes.c_short)),
				ctypes.POINTER(ctypes.c_int),
				ctypes.POINTER(ctypes.c_int),
				ctypes.POINTER(ctypes.POINTER(ctypes.c_int)),
				ctypes.POINTER(ctypes.c_int),
			]
			dll.gnuspeech_synthesize.restype = ctypes.c_int
			dll.gnuspeech_shutdown.argtypes = []
			dll.gnuspeech_shutdown.restype = None
			dll.gnuspeech_set_voice.argtypes = [ctypes.c_char_p]
			dll.gnuspeech_set_voice.restype = ctypes.c_int
			dll.gnuspeech_set_rate.argtypes = [ctypes.c_double]
			dll.gnuspeech_set_rate.restype = ctypes.c_int
			dll.gnuspeech_set_pitch.argtypes = [ctypes.c_double]
			dll.gnuspeech_set_pitch.restype = ctypes.c_int
			dll.gnuspeech_set_volume.argtypes = [ctypes.c_double]
			dll.gnuspeech_set_volume.restype = ctypes.c_int

			res = dll.gnuspeech_initialize(_resolve_engine_path("gnuspeech-data", "en").encode("utf-8"))
			if res != 0:
				raise RuntimeError(f"GnuspeechSA initialize failed: {res}")
			self._gnuspeech_dll = dll
			self._gnuspeech_voice = None

		if self._gnuspeech_voice != voice_key:
			self._gnuspeech_dll.gnuspeech_set_voice(voice_key.encode("utf-8"))
			self._gnuspeech_voice = voice_key
		return self._gnuspeech_dll

	def _ensure_rutts(self):
		if self._rutts_dll is not None:
			return self._rutts_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["rutts"]))
		dll.ru_tts_config_init.argtypes = [ctypes.POINTER(_RuTTSConf)]
		dll.ru_tts_config_init.restype = None
		dll.ru_tts_transfer.argtypes = [
			ctypes.POINTER(_RuTTSConf),
			ctypes.c_char_p,
			ctypes.c_void_p,
			ctypes.c_size_t,
			_RUTTS_CB_TYPE,
			ctypes.c_void_p,
		]
		dll.ru_tts_transfer.restype = None
		self._rutts_dll = dll
		return dll

	def _ensure_rsynth(self):
		if self._rsynth_dll is not None:
			return self._rsynth_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["rsynth"]))
		dll.rsynth_museum_synth.argtypes = [
			ctypes.c_char_p,
			ctypes.c_int,
			ctypes.c_float,
			ctypes.c_float,
			ctypes.c_int,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.rsynth_museum_synth.restype = ctypes.c_int
		dll.rsynth_museum_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.rsynth_museum_free.restype = None
		self._rsynth_dll = dll
		return dll

	def _ensure_sam(self):
		if self._sam_dll is not None:
			return self._sam_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["sam"]))
		dll.sam_synthesize.argtypes = [
			ctypes.c_char_p,
			ctypes.c_ubyte,
			ctypes.c_ubyte,
			ctypes.c_ubyte,
			ctypes.c_ubyte,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.sam_synthesize.restype = ctypes.c_int
		dll.sam_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.sam_free.restype = None
		self._sam_dll = dll
		return dll

	def _ensure_sp0256(self):
		if self._sp0256_dll is not None:
			return self._sp0256_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["sp0256"]))
		dll.sp0256_museum_synth.argtypes = [
			ctypes.c_char_p,
			ctypes.c_float,
			ctypes.c_float,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.sp0256_museum_synth.restype = ctypes.c_int
		dll.sp0256_museum_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.sp0256_museum_free.restype = None
		self._sp0256_dll = dll
		return dll

	def _ensure_votrax(self):
		if self._votrax_dll is not None:
			return self._votrax_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["votrax"]))
		dll.votrax_museum_synth.argtypes = [
			ctypes.c_char_p,
			ctypes.c_float,
			ctypes.c_float,
			ctypes.c_int,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.votrax_museum_synth.restype = ctypes.c_int
		dll.votrax_museum_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.votrax_museum_free.restype = None
		self._votrax_dll = dll
		return dll

	def _ensure_tms5220(self):
		if self._tms5220_dll is not None:
			return self._tms5220_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["tms5220"]))
		dll.tms5220_museum_synth.argtypes = [
			ctypes.c_char_p,
			ctypes.c_float,
			ctypes.c_float,
			ctypes.c_int,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.tms5220_museum_synth.restype = ctypes.c_int
		dll.tms5220_museum_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.tms5220_museum_free.restype = None
		self._tms5220_dll = dll
		return dll

	def _ensure_flitehts(self):
		if self._flitehts_dll is not None:
			return self._flitehts_dll
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["flitehts"]))
		dll.flitehts_init.argtypes = [ctypes.c_char_p]
		dll.flitehts_init.restype = ctypes.c_int
		dll.flitehts_synth.argtypes = [
			ctypes.c_char_p,
			ctypes.c_double,
			ctypes.c_double,
			ctypes.c_double,
			ctypes.c_double,
			ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.flitehts_synth.restype = ctypes.c_int
		dll.flitehts_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.flitehts_free.restype = None
		dll.flitehts_close.argtypes = []
		dll.flitehts_close.restype = None
		rc = dll.flitehts_init(_resolve_engine_path("hts-data", "cmu_us_arctic_slt.htsvoice").encode("utf-8"))
		if rc != 0:
			raise RuntimeError(f"Flite+HTS failed to load voice (rc={rc})")
		self._flitehts_dll = dll
		return dll

	def _ensure_mbrola(self, voice_name):
		if self._mbrola_dll is None:
			dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["mbrola"]))
			dll.mbrola_museum_init.argtypes = [ctypes.c_char_p]
			dll.mbrola_museum_init.restype = ctypes.c_int
			dll.mbrola_museum_synth.argtypes = [
				ctypes.c_char_p,
				ctypes.c_int,
				ctypes.c_float,
				ctypes.c_float,
				ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
				ctypes.POINTER(ctypes.c_int),
				ctypes.POINTER(ctypes.c_int),
			]
			dll.mbrola_museum_synth.restype = ctypes.c_int
			dll.mbrola_museum_synth_pho.argtypes = [
				ctypes.c_char_p,
				ctypes.c_float,
				ctypes.c_float,
				ctypes.POINTER(ctypes.POINTER(ctypes.c_int16)),
				ctypes.POINTER(ctypes.c_int),
				ctypes.POINTER(ctypes.c_int),
			]
			dll.mbrola_museum_synth_pho.restype = ctypes.c_int
			dll.mbrola_museum_free.argtypes = [ctypes.POINTER(ctypes.c_int16)]
			dll.mbrola_museum_free.restype = None
			dll.mbrola_museum_close.argtypes = []
			dll.mbrola_museum_close.restype = None
			self._mbrola_dll = dll
		if self._mbrola_loaded_voice != voice_name:
			vpath = _resolve_engine_path("mbrola-voices", *voice_name.split("/"))
			rc = self._mbrola_dll.mbrola_museum_init(vpath.encode("utf-8"))
			if rc != 0:
				raise RuntimeError(f"MBROLA failed to load {voice_name} (rc={rc})")
			self._mbrola_loaded_voice = voice_name
		return self._mbrola_dll

	def _ensure_nvsp(self):
		if self._nvsp_dll is not None:
			return self._nvsp_dll, self._nvsp_ipa, self._nvsp_sp_mod
		import importlib.util
		nvsp_dir = _resolve_engine_path("nvsp")
		import sys as _sys
		parent_dir = os.path.dirname(nvsp_dir)
		if parent_dir not in _sys.path:
			_sys.path.insert(0, parent_dir)
		from nvsp import speechPlayer as sp_mod
		from nvsp import ipa as ipa_mod
		dll = sp_mod.load_dll(_resolve_engine_path(ENGINE_DLL_FILES["nvsp"]))
		self._nvsp_dll = dll
		self._nvsp_ipa = ipa_mod
		self._nvsp_sp_mod = sp_mod
		return dll, ipa_mod, sp_mod

	def _ensure_milena(self):
		if self._milena_dll is not None and self._milena_handle:
			return self._milena_dll, self._milena_handle
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["milena"]))
		dll.milena_bridge_init.argtypes = [ctypes.c_char_p]
		dll.milena_bridge_init.restype = ctypes.c_void_p
		dll.milena_bridge_text_to_pho.argtypes = [
			ctypes.c_void_p,
			ctypes.c_char_p,
			ctypes.c_char_p,
			ctypes.c_int,
		]
		dll.milena_bridge_text_to_pho.restype = ctypes.c_int
		dll.milena_bridge_close.argtypes = [ctypes.c_void_p]
		dll.milena_bridge_close.restype = None
		handle = dll.milena_bridge_init(_resolve_engine_path("milena-data").encode("utf-8"))
		if not handle:
			raise RuntimeError("Milena failed to initialize")
		self._milena_dll = dll
		self._milena_handle = handle
		return dll, handle

	def _ensure_ojtalk(self):
		if self._ojtalk_dll is not None and self._ojtalk_handle:
			return self._ojtalk_dll, self._ojtalk_handle
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["ojtalk"]))
		dll.ojtalk_init.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
		dll.ojtalk_init.restype = ctypes.c_void_p
		dll.ojtalk_synth.argtypes = [
			ctypes.c_void_p,
			ctypes.c_char_p,
			ctypes.c_double,
			ctypes.c_double,
			ctypes.c_double,
			ctypes.POINTER(ctypes.c_int),
			ctypes.POINTER(ctypes.c_int),
		]
		dll.ojtalk_synth.restype = ctypes.POINTER(ctypes.c_int16)
		dll.ojtalk_free_audio.argtypes = [ctypes.POINTER(ctypes.c_int16)]
		dll.ojtalk_free_audio.restype = None
		dll.ojtalk_close.argtypes = [ctypes.c_void_p]
		dll.ojtalk_close.restype = None
		handle = dll.ojtalk_init(
			_resolve_engine_path("openjtalk-data", "dic").encode("utf-8"),
			_resolve_engine_path("openjtalk-data", "mei_normal.htsvoice").encode("utf-8"),
		)
		if not handle:
			raise RuntimeError("Open JTalk failed to initialize")
		self._ojtalk_dll = dll
		self._ojtalk_handle = handle
		return dll, handle

	def _ensure_txt2pho(self):
		if self._txt2pho_dll is not None and self._txt2pho_handle:
			return self._txt2pho_dll, self._txt2pho_handle
		dll = ctypes.CDLL(_resolve_engine_path(ENGINE_DLL_FILES["txt2pho"]))
		dll.txt2pho_bridge_init.argtypes = [ctypes.c_char_p]
		dll.txt2pho_bridge_init.restype = ctypes.c_void_p
		dll.txt2pho_bridge_text_to_pho.argtypes = [
			ctypes.c_void_p,
			ctypes.c_char_p,
			ctypes.c_int,
			ctypes.c_char_p,
			ctypes.c_int,
		]
		dll.txt2pho_bridge_text_to_pho.restype = ctypes.c_int
		dll.txt2pho_bridge_close.argtypes = [ctypes.c_void_p]
		dll.txt2pho_bridge_close.restype = None
		handle = dll.txt2pho_bridge_init(_resolve_engine_path("txt2pho-data").encode("utf-8"))
		if not handle:
			raise RuntimeError("Hadifix txt2pho failed to initialize")
		self._txt2pho_dll = dll
		self._txt2pho_handle = handle
		return dll, handle

	# ------------------------------------------------------------------
	# Voice / lifecycle management
	# ------------------------------------------------------------------
	def _get_voice(self):
		return self._voice

	def _resolve_voice(self, value):
		if value in VOICE_CATALOG:
			return VOICE_CATALOG[value]
		vox = getattr(self, "_voxygen", None)
		if vox is not None and value in vox.voices:
			return vox.voices[value]
		s4 = getattr(self, "_sapi4", None)
		if s4 is not None and value in s4.voices:
			return s4.voices[value]
		pm = getattr(self, "_plugins", None)
		if pm is not None:
			if value not in pm.voices:
				pm.refresh()
			if value in pm.voices:
				return pm.voices[value]
		return None

	def _set_voice(self, value):
		avail = self._getAvailableVoices()
		if value not in avail or self._resolve_voice(value) is None:
			fallback = "pico:en-us" if "pico:en-us" in avail else (next(iter(avail)) if avail else "sam:classic")
			log.warning("Vocal Vault: voice %r not currently installed, falling back to %s" % (value, fallback))
			value = fallback
		self.cancel()
		self.queue.join()
		with self._engine_lock:
			_, _, engine, key, sample_rate = self._resolve_voice(value)
			self._ensure_player(sample_rate)
			if engine == "pico":
				self._ensure_pico(key)
			self._voice = value

	def cancel(self):
		with self._state_lock:
			self._generation += 1
			if self.player:
				self.player.stop()
			vox = getattr(self, "_voxygen", None)
			if vox is not None:
				vox.cancel()
			s4 = getattr(self, "_sapi4", None)
			if s4 is not None:
				s4.cancel()
		try:
			while True:
				self.queue.get_nowait()
				self.queue.task_done()
		except queue.Empty:
			pass
		self.lastIndex = None

	def pause(self, switch):
		if self.player:
			self.player.pause(switch)
		s4 = getattr(self, "_sapi4", None)
		if s4 is not None and self._voice.startswith("sapi4:"):
			s4.pause(switch)

	def terminate(self):
		self.cancel()
		self.queue.put((None, None, -1, None))
		self.background_thread.join(timeout=5.0)
		if self.player:
			try:
				self.player.close()
			except Exception:
				pass
			self.player = None
		with self._engine_lock:
			if self._pico_dll and self._pico_system:
				if self._pico_engine:
					self._pico_dll.pico_disposeEngine(self._pico_system, ctypes.byref(self._pico_engine))
					self._pico_engine = None
				if self._pico_resources:
					name, lang_res, spk_res = self._pico_resources
					self._pico_dll.pico_releaseVoiceDefinition(self._pico_system, name)
					self._pico_dll.pico_unloadResource(self._pico_system, ctypes.byref(lang_res))
					self._pico_dll.pico_unloadResource(self._pico_system, ctypes.byref(spk_res))
					self._pico_resources = None
				self._pico_dll.pico_terminate(ctypes.byref(self._pico_system))
				self._pico_system = None
			if getattr(self, "_voxygen", None) is not None:
				self._voxygen.close()
			if getattr(self, "_sapi4", None) is not None:
				self._sapi4.close()
			if getattr(self, "_plugins", None) is not None:
				self._plugins.close()
			if getattr(self, "_nvda_espeak", None) is not None:
				self._nvda_espeak.close()
			if self._gnuspeech_dll:
				try:
					self._gnuspeech_dll.gnuspeech_shutdown()
				except Exception:
					pass
			if self._flitehts_dll:
				try:
					self._flitehts_dll.flitehts_close()
				except Exception:
					pass
			if self._mbrola_dll:
				try:
					self._mbrola_dll.mbrola_museum_close()
				except Exception:
					pass
			if self._milena_dll and self._milena_handle:
				try:
					self._milena_dll.milena_bridge_close(self._milena_handle)
				except Exception:
					pass
				self._milena_handle = None
			if self._ojtalk_dll and self._ojtalk_handle:
				try:
					self._ojtalk_dll.ojtalk_close(self._ojtalk_handle)
				except Exception:
					pass
				self._ojtalk_handle = None
			if self._txt2pho_dll and self._txt2pho_handle:
				try:
					self._txt2pho_dll.txt2pho_bridge_close(self._txt2pho_handle)
				except Exception:
					pass
				self._txt2pho_handle = None
			if self._dhvani_dll and self._dhvani_inited:
				try:
					self._dhvani_dll.dhvani_museum_close()
				except Exception:
					pass
				self._dhvani_inited = False
			if self._ahotts_dll and self._ahotts_handles:
				for h in list(self._ahotts_handles.values()):
					try:
						self._ahotts_dll.ahotts_museum_close(h)
					except Exception:
						pass
				self._ahotts_handles.clear()
		self._pico_mem = None
		self._pico_dll = None
		self._flite_dll = None
		self._gnuspeech_dll = None
		self._rutts_dll = None
		self._rsynth_dll = None
		self._sam_dll = None
		self._sp0256_dll = None
		self._flitehts_dll = None
		self._mbrola_dll = None
		self._mbrola_loaded_voice = None
		self._nvsp_dll = None
		self._nvsp_ipa = None
		self._nvsp_sp_mod = None

	# ------------------------------------------------------------------
	# Synchronized PCM feeding (eliminates mid-word clipping & speech bleed)
	# ------------------------------------------------------------------
	def _safe_feed(self, chunk, gen, on_done=None):
		"""Feed a PCM chunk only if generation is still current (synchronized with cancel)."""
		with self._state_lock:
			if gen != self._generation:
				return False
		self.player.feed(chunk, onDone=on_done)
		return True

	def _feed_pcm_chunked(self, pcm_bytes, gen, on_done=None):
		if not pcm_bytes:
			if on_done is not None and gen == self._generation:
				on_done()
			return
		total = len(pcm_bytes)
		pos = 0
		while pos < total:
			if gen != self._generation:
				return
			end = min(pos + FEED_CHUNK_BYTES, total)
			chunk = pcm_bytes[pos:end]
			cb = on_done if (end >= total) else None
			if not self._safe_feed(chunk, gen, on_done=cb):
				return
			pos = end

	# ------------------------------------------------------------------
	# Engine synthesizers
	# ------------------------------------------------------------------
	def _synth_pico(self, text, key, gen, on_done):
		self._ensure_pico(key)
		pitch = int(self.pitch + 50 if self.pitch <= 50 else self.pitch * 2)
		pitch = max(50, min(200, pitch))
		speed = int(20 + (self.rate / 50.0) * 80) if self.rate <= 50 else int(100 + (self.rate - 50) * 8)
		speed = max(20, min(500, speed))
		volume = int(max(0, min(100, self.volume * 0.7)))
		payload = (
			'<pitch level="%d"><speed level="%d"><volume level="%d">%s</volume></speed></pitch>'
			% (pitch, speed, volume, xml_escape(text))
		).encode("utf-8") + b"\x00"

		bytes_sent = ctypes.c_int16()
		out_buffer = ctypes.create_string_buffer(OUT_BUFFER_SIZE)
		bytes_received = ctypes.c_int16()
		data_type = ctypes.c_int16()

		remaining = len(payload)
		offset = 0
		buf = BytesIO()

		while remaining > 0 and gen == self._generation:
			chunk_len = min(remaining, MAX_PUT_TEXT_CHUNK)
			res = self._pico_dll.pico_putTextUtf8(
				self._pico_engine,
				payload[offset:],
				chunk_len,
				ctypes.byref(bytes_sent),
			)
			if res < 0 or bytes_sent.value <= 0:
				break
			remaining -= bytes_sent.value
			offset += bytes_sent.value

			status = PICO_STEP_BUSY
			while status == PICO_STEP_BUSY and gen == self._generation:
				status = self._pico_dll.pico_getData(
					self._pico_engine,
					out_buffer,
					OUT_BUFFER_SIZE,
					ctypes.byref(bytes_received),
					ctypes.byref(data_type),
				)
				if status < 0:
					break
				if bytes_received.value > 0:
					buf.write(ctypes.string_at(out_buffer, bytes_received.value))
					# Pre-buffer 32 KB (~1s) so short utterances play as one unbroken block
					# and long utterances never starve WASAPI during rapid scrolling.
					if buf.tell() >= PREBUFFER_BYTES:
						if not self._safe_feed(buf.getvalue(), gen):
							break
						buf.seek(0)
						buf.truncate(0)

		if gen != self._generation:
			self._pico_dll.pico_resetEngine(self._pico_engine, PICO_RESET_FULL)
			return

		if buf.tell() > 0:
			self._safe_feed(buf.getvalue(), gen, on_done=on_done)
		elif on_done is not None:
			on_done()

	def _synth_flite(self, text, voice_idx, gen, on_done):
		dll = self._ensure_flite()
		if self.rate <= 50:
			stretch = 2.0 - (self.rate / 50.0)
		else:
			stretch = 1.0 - ((self.rate - 50) / 50.0) * 0.65
		f0_shift = 0.6 + (self.pitch / 100.0) * 0.8

		clauses = _split_clauses(text, max_chars=260)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.flite_museum_synth(
				voice_idx,
				clause.encode("utf-8", errors="ignore"),
				stretch,
				f0_shift,
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.flite_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_gnuspeech(self, text, voice_key, gen, on_done):
		dll = self._ensure_gnuspeech(voice_key)
		tempo = max(0.2, 1.0 * (self.rate / 50.0))
		pitch_offset = ((self.pitch - 50.0) / 50.0) * 12.0
		if self.volume <= 0:
			vol_db = 0.0
		else:
			vol_db = max(0.0, min(60.0, 60.0 + 20.0 * math.log10(self.volume / 100.0)))
		dll.gnuspeech_set_rate(tempo)
		dll.gnuspeech_set_pitch(pitch_offset)
		dll.gnuspeech_set_volume(vol_db)

		out_buf = ctypes.POINTER(ctypes.c_short)()
		out_count = ctypes.c_int(0)
		out_rate = ctypes.c_int(0)
		out_idx_buf = ctypes.POINTER(ctypes.c_int)()
		out_idx_count = ctypes.c_int(0)

		clauses = _split_clauses(text, max_chars=260)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			res = dll.gnuspeech_synthesize(
				clause.encode("utf-8", errors="ignore"),
				ctypes.byref(out_buf),
				ctypes.byref(out_count),
				ctypes.byref(out_rate),
				ctypes.byref(out_idx_buf),
				ctypes.byref(out_idx_count),
			)
			if res == 0 and out_buf and out_count.value > 0:
				sr = out_rate.value or 44100
				self._ensure_player(sr)
				raw = ctypes.string_at(out_buf, out_count.value * 2)
				if gen != self._generation:
					return
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(raw, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_rutts(self, text, voice_flags, gen, on_done):
		dll = self._ensure_rutts()
		conf = _RuTTSConf()
		dll.ru_tts_config_init(ctypes.byref(conf))
		conf.flags |= voice_flags
		conf.speech_rate = int(35 + (self.rate / 50.0) * 65) if self.rate <= 50 else int(100 + (self.rate - 50) * 4)
		conf.voice_pitch = int(60 + (self.pitch / 100.0) * 160)

		buf = ctypes.create_string_buffer(4096)
		vol = self.volume
		accum = BytesIO()

		@_RUTTS_CB_TYPE
		def wave_cb(data_ptr, size, _ud):
			if gen != self._generation:
				return 1
			if size > 0:
				s8 = ctypes.string_at(data_ptr, size)
				accum.write(_s8_to_pcm16(s8, vol))
				if accum.tell() >= PREBUFFER_BYTES:
					if not self._safe_feed(accum.getvalue(), gen):
						return 1
					accum.seek(0)
					accum.truncate(0)
			return 0

		encoded = text.encode("koi8-r", errors="replace")
		dll.ru_tts_transfer(ctypes.byref(conf), encoded, buf, 4096, wave_cb, None)
		if gen != self._generation:
			return
		if accum.tell() > 0:
			self._safe_feed(accum.getvalue(), gen, on_done=on_done)
		elif on_done is not None:
			on_done()

	def _synth_rsynth(self, text, params, gen, on_done):
		dll = self._ensure_rsynth()
		base_f0, monotone = params
		f0_hz = base_f0 * (0.65 + (self.pitch / 100.0) * 0.7)
		speed = (1.8 - (self.rate / 50.0) * 0.8) if self.rate <= 50 else (1.0 - ((self.rate - 50) / 50.0) * 0.55)

		clauses = _split_clauses(text, max_chars=220)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.rsynth_museum_synth(
				clause.encode("ascii", errors="ignore"),
				0,
				f0_hz,
				speed,
				monotone,
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.rsynth_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_sam(self, text, params, gen, on_done):
		dll = self._ensure_sam()
		base_speed, base_pitch, mouth, throat = params
		sam_speed = int(max(20, min(200, base_speed * (1.6 - (self.rate / 100.0) * 1.15))))
		sam_pitch = int(max(20, min(200, base_pitch * (1.5 - (self.pitch / 100.0) * 1.0))))

		clauses = _split_clauses(text, max_chars=160)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			r = dll.sam_synthesize(
				clause.encode("ascii", errors="ignore"),
				sam_speed,
				sam_pitch,
				mouth,
				throat,
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.sam_free(pcm_ptr)
				if gen != self._generation:
					return
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_sp0256(self, text, base_pitch_scale, gen, on_done):
		dll = self._ensure_sp0256()
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.2)
		pitch_scale = base_pitch_scale * (1.45 - (self.pitch / 100.0) * 0.9)

		clauses = _split_clauses(text, max_chars=220)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.sp0256_museum_synth(
				clause.encode("ascii", errors="ignore"),
				speed,
				pitch_scale,
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.sp0256_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_flitehts(self, text, params, gen, on_done):
		dll = self._ensure_flitehts()
		base_ht, alpha, beta = params
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.4)
		half_tone = base_ht + ((self.pitch - 50) / 50.0) * 8.0

		clauses = _split_clauses(text, max_chars=220)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.flitehts_synth(
				clause.encode("ascii", errors="ignore"),
				speed,
				half_tone,
				alpha,
				beta,
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.flitehts_free(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 48000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_mbrola(self, text, params, gen, on_done):
		voice_name, dialect, base_f0 = params
		dll = self._ensure_mbrola(voice_name)
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.4)
		f0 = base_f0 * (0.65 + (self.pitch / 100.0) * 0.7)

		clauses = _split_clauses(text, max_chars=220)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.mbrola_museum_synth(
				clause.encode("ascii", errors="ignore"),
				dialect,
				speed,
				f0,
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.mbrola_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 16000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()


	def _synth_almintiq(self, text, params, gen, on_done):
		voice_name, base_f0 = params
		dll = self._ensure_mbrola(voice_name)
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.4)
		pitch_ratio = 0.65 + (self.pitch / 100.0) * 0.7
		time_ratio = max(0.35, min(2.0, 1.0 / speed))

		clauses = _split_clauses(text, max_chars=220)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pho = _arabic_to_mbrola_pho(clause, base_f0=base_f0)
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.mbrola_museum_synth_pho(
				pho.encode("ascii", errors="ignore"),
				time_ratio,
				pitch_ratio,
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.mbrola_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 16000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()


	def _synth_plugin(self, text, params, gen, on_done):
		plugin_id, voice_key = params
		dll, handle = self._plugins.ensure_loaded(plugin_id)
		rate = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.4)
		pitch = 0.65 + (self.pitch / 100.0) * 0.7

		clauses = _split_clauses(text, max_chars=240)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.vv_synth(
				handle,
				voice_key.encode("utf-8"),
				clause.encode("utf-8", errors="ignore"),
				ctypes.c_float(rate),
				ctypes.c_float(pitch),
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.vv_free(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 16000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_nvsp(self, text, voice_name, gen, on_done):
		dll, ipa_mod, sp_mod = self._ensure_nvsp()
		cur_rate = 0.25 * (2.0 ** (self.rate / 25.0))
		base_pitch = 25.0 + (21.25 * (self.pitch / 12.5))
		vol_gain = max(0.0, min(1.5, self.volume / 75.0))

		player = sp_mod.SpeechPlayer(dll, 16000)
		try:
			clauses = _split_clauses(text, max_chars=220)
			for i, clause in enumerate(clauses):
				if gen != self._generation:
					return
				clause_type = clause[-1] if clause and clause[-1] in ".!?,;:" else None
				ipa_str = ""
				esp = getattr(self, "_nvda_espeak", None)
				if esp is not None:
					ipa_str = esp.text_to_ipa(clause, voice="en-us")
				if not ipa_str:
					buf_len = max(1024, len(clause) * 16 + 256)
					arpa_buf = ctypes.create_string_buffer(buf_len)
					dll.nvsp_text_to_arpabet(clause.encode("ascii", errors="ignore"), arpa_buf, buf_len)
					ipa_str = _arpabet_to_nvsp_ipa(arpa_buf.value.decode("ascii", errors="ignore"))
				if not ipa_str:
					continue
				for args in ipa_mod.generateFramesAndTiming(
					ipa_str,
					speed=cur_rate,
					basePitch=base_pitch,
					inflection=0.6,
					clauseType=clause_type,
				):
					frame = args[0]
					if frame is not None:
						_apply_nvsp_voice(frame, voice_name)
						frame.preFormantGain *= vol_gain
					player.queueFrame(*args)
				player.queueFrame(None, max(20.0, 120.0 / cur_rate), max(10.0, 10.0 / cur_rate))

				accum = BytesIO()
				while gen == self._generation:
					data = player.synthesize(8192)
					if not data:
						break
					accum.write(ctypes.string_at(data, data.length * 2))
				if gen != self._generation:
					return
				cb = on_done if (i == len(clauses) - 1) else None
				if accum.tell() > 0:
					self._feed_pcm_chunked(accum.getvalue(), gen, on_done=cb)
				elif cb is not None:
					cb()
		finally:
			player.close()

	def _synth_milena(self, text, params, gen, on_done):
		voice_name, base_pitch_mul = params
		mil_dll, mil_handle = self._ensure_milena()
		mbr_dll = self._ensure_mbrola(voice_name)
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.4)
		pitch_ratio = base_pitch_mul * (0.65 + (self.pitch / 100.0) * 0.7)

		clauses = _split_clauses(text, max_chars=240)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			buf_len = max(8192, len(clause) * 64 + 4096)
			pho_buf = ctypes.create_string_buffer(buf_len)
			n = mil_dll.milena_bridge_text_to_pho(
				mil_handle,
				clause.encode("utf-8", errors="ignore"),
				pho_buf,
				buf_len,
			)
			pho = pho_buf.value
			if n <= 0 or not pho.strip():
				if i == len(clauses) - 1 and on_done is not None and gen == self._generation:
					on_done()
				continue
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = mbr_dll.mbrola_museum_synth_pho(
				pho,
				speed,
				pitch_ratio,
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					mbr_dll.mbrola_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 16000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_ojtalk(self, text, params, gen, on_done):
		base_ht, alpha = params
		dll, handle = self._ensure_ojtalk()
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.4)
		half_tone = base_ht + ((self.pitch - 50) / 50.0) * 8.0

		clauses = _split_clauses(text, max_chars=180)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			pcm_ptr = dll.ojtalk_synth(
				handle,
				clause.encode("utf-8", errors="ignore"),
				speed,
				half_tone,
				alpha,
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.ojtalk_free_audio(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 48000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_txt2pho(self, text, params, gen, on_done):
		voice_name, female = params
		t2p_dll, t2p_handle = self._ensure_txt2pho()
		mbr_dll = self._ensure_mbrola(voice_name)
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.4)
		pitch_ratio = 0.65 + (self.pitch / 100.0) * 0.7

		clauses = _split_clauses(text, max_chars=240)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			buf_len = max(16384, len(clause) * 80 + 4096)
			pho_buf = ctypes.create_string_buffer(buf_len)
			n = t2p_dll.txt2pho_bridge_text_to_pho(
				t2p_handle,
				clause.encode("latin-1", errors="ignore"),
				int(female),
				pho_buf,
				buf_len,
			)
			pho = pho_buf.value
			if n <= 0 or not pho.strip():
				if i == len(clauses) - 1 and on_done is not None and gen == self._generation:
					on_done()
				continue
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = mbr_dll.mbrola_museum_synth_pho(
				pho,
				speed,
				pitch_ratio,
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					mbr_dll.mbrola_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 16000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	# ------------------------------------------------------------------
	# Background worker & speak()
	# ------------------------------------------------------------------

	def _synth_dhvani(self, text, lang_id, gen, on_done):
		dll = self._ensure_dhvani()
		clauses = _split_clauses(text, max_chars=240)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.dhvani_museum_synth(
				clause.encode("utf-8", errors="ignore"),
				int(lang_id),
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.dhvani_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 16000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()


	def _synth_voxygen(self, text, global_idx, gen, on_done):
		vox = getattr(self, "_voxygen", None)
		if vox is None or gen != self._generation:
			return
		rate = int(self.rate)
		pitch = int(self.pitch)
		infl = 50
		vol = int(self.volume)
		clauses = _vox_split_phrases(text, max_len=140)
		if not clauses:
			if on_done is not None and gen == self._generation:
				on_done()
			return

		if vox.mode == "host":
			is_cancelled = lambda: (gen != self._generation)
			meta = vox._host_voice_meta.get(global_idx)
			sr = meta[2] if meta else 16000
			self._ensure_player(sr)
			for clause in clauses:
				if is_cancelled():
					return
				def _on_chunk(pcm_chunk):
					if pcm_chunk and not is_cancelled():
						self._safe_feed(_scale_pcm16(pcm_chunk, vol), gen)
				vox.synth_host_stream(global_idx, clause, rate, pitch, infl, is_cancelled, _on_chunk)
			if on_done is not None and not is_cancelled():
				on_done()
			return

		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			raw, sr = vox.synth(global_idx, clause, rate, pitch, infl, 100)
			if gen != self._generation:
				return
			cb = on_done if (i == len(clauses) - 1) else None
			if raw:
				self._ensure_player(sr or 16000)
				scaled = _scale_pcm16(raw, vol)
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			else:
				log.warning("Vocal Vault: Voxygen returned empty PCM for voice=%s", global_idx)
				if cb is not None:
					cb()

	def _synth_recite(self, text, pitch_shift_hz, gen, on_done):
		dll = self._ensure_recite()
		clauses = _split_clauses(text, max_chars=240)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.recite_museum_synth(
				clause.encode("ascii", errors="ignore"),
				int(pitch_shift_hz),
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.recite_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 8000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_ahotts(self, text, lang, gen, on_done):
		dll, handle = self._ensure_ahotts(lang)
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.4)
		clauses = _split_clauses(text, max_chars=240)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.ahotts_museum_synth(
				handle,
				clause.encode("cp1252", errors="ignore"),
				ctypes.c_float(speed),
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.ahotts_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				self._ensure_player(sr.value or 16000)
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_votrax(self, text, params, gen, on_done):
		dll = self._ensure_votrax()
		clock_mode, base_pitch_scale = params
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.2)
		pitch_scale = base_pitch_scale * (0.70 + (self.pitch / 100.0) * 0.60)
		clauses = _split_clauses(text, max_chars=220)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.votrax_museum_synth(
				clause.encode("ascii", errors="ignore"),
				speed,
				pitch_scale,
				int(clock_mode),
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.votrax_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_tms5220(self, text, params, gen, on_done):
		dll = self._ensure_tms5220()
		variant, base_pitch_scale = params
		speed = (0.55 + (self.rate / 50.0) * 0.45) if self.rate <= 50 else (1.0 + ((self.rate - 50) / 50.0) * 1.2)
		pitch_scale = base_pitch_scale * (0.72 + (self.pitch / 100.0) * 0.56)
		clauses = _split_clauses(text, max_chars=220)
		for i, clause in enumerate(clauses):
			if gen != self._generation:
				return
			pcm_ptr = ctypes.POINTER(ctypes.c_int16)()
			n_samples = ctypes.c_int()
			sr = ctypes.c_int()
			r = dll.tms5220_museum_synth(
				clause.encode("ascii", errors="ignore"),
				speed,
				pitch_scale,
				int(variant),
				ctypes.byref(pcm_ptr),
				ctypes.byref(n_samples),
				ctypes.byref(sr),
			)
			if r == 0 and pcm_ptr and n_samples.value > 0:
				try:
					raw = ctypes.string_at(pcm_ptr, n_samples.value * 2)
				finally:
					dll.tms5220_museum_free(pcm_ptr)
				if gen != self._generation:
					return
				scaled = _scale_pcm16(raw, self.volume)
				cb = on_done if (i == len(clauses) - 1) else None
				self._feed_pcm_chunked(scaled, gen, on_done=cb)
			elif i == len(clauses) - 1 and on_done is not None and gen == self._generation:
				on_done()

	def _synth_sapi4(self, text, voice_idx, gen, on_done):
		s4 = getattr(self, "_sapi4", None)
		if s4 is None:
			return
		ok = s4.speak_and_wait(
			voice_idx,
			text,
			int(self.rate),
			int(self.pitch),
			int(self.volume),
			lambda: gen != self._generation,
		)
		if ok and on_done is not None and gen == self._generation:
			on_done()

	def _background_thread_func(self):
		while True:
			item = self.queue.get()
			try:
				text, indices, gen, voice_id = item
				if text is None:
					break
				if gen != self._generation:
					continue

				if indices:
					self.lastIndex = indices[-1]

				on_done = None
				if indices:
					def _notify_indices(idx_list=indices, g=gen):
						if g == self._generation:
							for idx in idx_list:
								synthIndexReached.notify(synth=self, index=idx)
					on_done = _notify_indices

				if not text:
					if on_done is not None:
						on_done()
					if gen == self._generation:
						self.player.idle()
						if gen == self._generation:
							synthDoneSpeaking.notify(synth=self)
							self.lastIndex = None
					continue

				with self._engine_lock:
					if gen != self._generation:
						continue
					vinfo = self._resolve_voice(voice_id)
					if vinfo is None:
						continue
					_, _, engine, key, sample_rate = vinfo
					self._ensure_player(sample_rate)

					if engine == "pico":
						self._synth_pico(text, key, gen, on_done)
					elif engine == "flite":
						self._synth_flite(text, key, gen, on_done)
					elif engine == "gnuspeech":
						self._synth_gnuspeech(text, key, gen, on_done)
					elif engine == "rutts":
						self._synth_rutts(text, key, gen, on_done)
					elif engine == "rsynth":
						self._synth_rsynth(text, key, gen, on_done)
					elif engine == "sam":
						self._synth_sam(text, key, gen, on_done)
					elif engine == "sp0256":
						self._synth_sp0256(text, key, gen, on_done)
					elif engine == "flitehts":
						self._synth_flitehts(text, key, gen, on_done)
					elif engine == "mbrola":
						self._synth_mbrola(text, key, gen, on_done)
					elif engine == "almintiq":
						self._synth_almintiq(text, key, gen, on_done)
					elif engine == "nvsp":
						self._synth_nvsp(text, key, gen, on_done)
					elif engine == "milena":
						self._synth_milena(text, key, gen, on_done)
					elif engine == "ojtalk":
						self._synth_ojtalk(text, key, gen, on_done)
					elif engine == "txt2pho":
						self._synth_txt2pho(text, key, gen, on_done)
					elif engine == "dhvani":
						self._synth_dhvani(text, key, gen, on_done)
					elif engine == "ahotts":
						self._synth_ahotts(text, key, gen, on_done)
					elif engine == "recite":
						self._synth_recite(text, key, gen, on_done)
					elif engine == "voxygen":
						self._synth_voxygen(text, key, gen, on_done)
					elif engine == "votrax":
						self._synth_votrax(text, key, gen, on_done)
					elif engine == "tms5220":
						self._synth_tms5220(text, key, gen, on_done)
					elif engine == "sapi4":
						self._synth_sapi4(text, key, gen, on_done)
					elif engine == "plugin":
						self._synth_plugin(text, key, gen, on_done)

					if gen == self._generation:
						self.player.idle()
						if gen == self._generation:
							synthDoneSpeaking.notify(synth=self)
							self.lastIndex = None
			except Exception:
				log.error("Vocal Vault background synthesis error", exc_info=True)
			finally:
				self.queue.task_done()

	def speak(self, speechSequence):
		with self._state_lock:
			gen = self._generation
			voice_id = self._voice

		# Coalesce the entire speechSequence into one unbroken utterance so mid-phrase
		# IndexCommands never split words apart or clip syllables like "the [red] potato".
		text_parts = []
		indices = []
		for item in speechSequence:
			if isinstance(item, str):
				if item:
					text_parts.append(item)
			elif isinstance(item, IndexCommand):
				indices.append(item.index)

		text = " ".join(text_parts).strip()
		if not text and not indices:
			return

		self.queue.put((text, indices, gen, voice_id))
