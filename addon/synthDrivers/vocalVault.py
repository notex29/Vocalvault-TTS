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
import queue
import re
import threading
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
	"nvsp": "speechPlayer-x64.dll",
	"milena": "milena-x64.dll",
	"ojtalk": "openjtalk-x64.dll",
	"txt2pho": "txt2pho-x64.dll",
	"dhvani": "dhvani-x64.dll",
	"ahotts": "ahotts-x64.dll",
}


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
		if ctypes.sizeof(ctypes.c_void_p) != 8:
			return False
		return any(
			os.path.isfile(os.path.join(ENGINES_DIR, dll_name))
			for dll_name in ENGINE_DLL_FILES.values()
		)


	def _ensure_dhvani(self):
		if self._dhvani_dll is not None and self._dhvani_inited:
			return self._dhvani_dll
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["dhvani"]))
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
		rc = dll.dhvani_museum_init(DHVANI_DATA_DIR.encode("utf-8"))
		if rc != 0:
			raise RuntimeError(f"Dhvani failed to initialize (rc={rc})")
		self._dhvani_dll = dll
		self._dhvani_inited = True
		return dll


	def _ensure_ahotts(self, lang):
		if self._ahotts_dll is None:
			dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["ahotts"]))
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
				AHOTTS_DATA_DIR.encode("utf-8"),
				lang.encode("ascii"),
			)
			if not h:
				raise RuntimeError(f"AhoTTS failed to initialize for lang={lang}")
			self._ahotts_handles[lang] = h
		return self._ahotts_dll, self._ahotts_handles[lang]

	def _getAvailableVoices(self):
		voices = OrderedDict()
		for voice_id, (display_name, lang, engine, _, _) in VOICE_CATALOG.items():
			dll_path = os.path.join(ENGINES_DIR, ENGINE_DLL_FILES[engine])
			if os.path.isfile(dll_path):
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
		self._flitehts_dll = None
		self._mbrola_dll = None
		self._mbrola_loaded_voice = None
		self._nvsp_dll = None
		self._nvsp_ipa = None
		self._nvsp_sp_mod = None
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
			dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["pico"]))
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
		ta_path = os.path.join(PICO_DATA_DIR, ta_file).encode("utf-8")
		sg_path = os.path.join(PICO_DATA_DIR, sg_file).encode("utf-8")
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
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["flite"]))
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
			dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["gnuspeech"]))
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

			res = dll.gnuspeech_initialize(GNUSPEECH_DATA_DIR.encode("utf-8"))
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
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["rutts"]))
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
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["rsynth"]))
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
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["sam"]))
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
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["sp0256"]))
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

	def _ensure_flitehts(self):
		if self._flitehts_dll is not None:
			return self._flitehts_dll
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["flitehts"]))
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
		rc = dll.flitehts_init(HTS_VOICE_FILE.encode("utf-8"))
		if rc != 0:
			raise RuntimeError(f"Flite+HTS failed to load voice (rc={rc})")
		self._flitehts_dll = dll
		return dll

	def _ensure_mbrola(self, voice_name):
		if self._mbrola_dll is None:
			dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["mbrola"]))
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
			vpath = os.path.join(MBROLA_VOICES_DIR, *voice_name.split("/"))
			rc = self._mbrola_dll.mbrola_museum_init(vpath.encode("utf-8"))
			if rc != 0:
				raise RuntimeError(f"MBROLA failed to load {voice_name} (rc={rc})")
			self._mbrola_loaded_voice = voice_name
		return self._mbrola_dll

	def _ensure_nvsp(self):
		if self._nvsp_dll is not None:
			return self._nvsp_dll, self._nvsp_ipa, self._nvsp_sp_mod
		import importlib.util
		nvsp_dir = os.path.join(BASE_PATH, "vocalVault_engines", "nvsp")
		import sys as _sys
		parent_dir = os.path.dirname(nvsp_dir)
		if parent_dir not in _sys.path:
			_sys.path.insert(0, parent_dir)
		from nvsp import speechPlayer as sp_mod
		from nvsp import ipa as ipa_mod
		dll = sp_mod.load_dll(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["nvsp"]))
		self._nvsp_dll = dll
		self._nvsp_ipa = ipa_mod
		self._nvsp_sp_mod = sp_mod
		return dll, ipa_mod, sp_mod

	def _ensure_milena(self):
		if self._milena_dll is not None and self._milena_handle:
			return self._milena_dll, self._milena_handle
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["milena"]))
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
		handle = dll.milena_bridge_init(MILENA_DATA_DIR.encode("utf-8"))
		if not handle:
			raise RuntimeError("Milena failed to initialize")
		self._milena_dll = dll
		self._milena_handle = handle
		return dll, handle

	def _ensure_ojtalk(self):
		if self._ojtalk_dll is not None and self._ojtalk_handle:
			return self._ojtalk_dll, self._ojtalk_handle
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["ojtalk"]))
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
			OPENJTALK_DIC_DIR.encode("utf-8"),
			OPENJTALK_VOICE_FILE.encode("utf-8"),
		)
		if not handle:
			raise RuntimeError("Open JTalk failed to initialize")
		self._ojtalk_dll = dll
		self._ojtalk_handle = handle
		return dll, handle

	def _ensure_txt2pho(self):
		if self._txt2pho_dll is not None and self._txt2pho_handle:
			return self._txt2pho_dll, self._txt2pho_handle
		dll = ctypes.CDLL(os.path.join(ENGINES_DIR, ENGINE_DLL_FILES["txt2pho"]))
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
		handle = dll.txt2pho_bridge_init(TXT2PHO_DATA_DIR.encode("utf-8"))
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

	def _set_voice(self, value):
		if value not in VOICE_CATALOG:
			log.warning("Vocal Vault: unknown voice %r, falling back to pico:en-us" % (value,))
			value = "pico:en-us"
		self.cancel()
		self.queue.join()
		with self._engine_lock:
			_, _, engine, key, sample_rate = VOICE_CATALOG[value]
			self._ensure_player(sample_rate)
			if engine == "pico":
				self._ensure_pico(key)
			self._voice = value

	def cancel(self):
		with self._state_lock:
			self._generation += 1
			if self.player:
				self.player.stop()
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
					_, _, engine, key, sample_rate = VOICE_CATALOG[voice_id]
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
