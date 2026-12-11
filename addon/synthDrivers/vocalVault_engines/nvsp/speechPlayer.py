# 64-bit Python 3.13 ctypes binding for NV Speech Player (GPL v2, 2014 NV Access)
from ctypes import (
	CDLL,
	POINTER,
	Structure,
	byref,
	c_bool,
	c_char_p,
	c_double,
	c_int,
	c_short,
	c_uint,
	c_void_p,
)

speechPlayer_frameParam_t = c_double


class Frame(Structure):
	_fields_ = [
		(name, speechPlayer_frameParam_t)
		for name in [
			"voicePitch",
			"vibratoPitchOffset",
			"vibratoSpeed",
			"voiceTurbulenceAmplitude",
			"glottalOpenQuotient",
			"voiceAmplitude",
			"aspirationAmplitude",
			"cf1", "cf2", "cf3", "cf4", "cf5", "cf6", "cfN0", "cfNP",
			"cb1", "cb2", "cb3", "cb4", "cb5", "cb6", "cbN0", "cbNP",
			"caNP",
			"fricationAmplitude",
			"pf1", "pf2", "pf3", "pf4", "pf5", "pf6",
			"pb1", "pb2", "pb3", "pb4", "pb5", "pb6",
			"pa1", "pa2", "pa3", "pa4", "pa5", "pa6",
			"parallelBypass",
			"preFormantGain",
			"outputGain",
			"endVoicePitch",
		]
	]


def load_dll(dll_path):
	dll = CDLL(dll_path)
	dll.speechPlayer_initialize.argtypes = [c_int]
	dll.speechPlayer_initialize.restype = c_void_p
	dll.speechPlayer_queueFrame.argtypes = [
		c_void_p,
		POINTER(Frame),
		c_uint,
		c_uint,
		c_int,
		c_bool,
	]
	dll.speechPlayer_queueFrame.restype = None
	dll.speechPlayer_synthesize.argtypes = [c_void_p, c_uint, POINTER(c_short)]
	dll.speechPlayer_synthesize.restype = c_int
	dll.speechPlayer_getLastIndex.argtypes = [c_void_p]
	dll.speechPlayer_getLastIndex.restype = c_int
	dll.speechPlayer_terminate.argtypes = [c_void_p]
	dll.speechPlayer_terminate.restype = None
	dll.nvsp_text_to_arpabet.argtypes = [c_char_p, c_char_p, c_int]
	dll.nvsp_text_to_arpabet.restype = c_int
	return dll


class SpeechPlayer(object):
	def __init__(self, dll, sampleRate):
		self._dll = dll
		self.sampleRate = sampleRate
		self._handle = dll.speechPlayer_initialize(sampleRate)
		if not self._handle:
			raise RuntimeError("speechPlayer_initialize failed")

	def queueFrame(self, frame, minFrameDuration, fadeDuration, userIndex=-1, purgeQueue=False):
		frame_ptr = byref(frame) if frame is not None else None
		samples_per_ms = self.sampleRate / 1000.0
		self._dll.speechPlayer_queueFrame(
			self._handle,
			frame_ptr,
			int(max(1, minFrameDuration * samples_per_ms)),
			int(max(1, fadeDuration * samples_per_ms)),
			int(userIndex if userIndex is not None else -1),
			bool(purgeQueue),
		)

	def synthesize(self, numSamples):
		buf = (c_short * numSamples)()
		res = self._dll.speechPlayer_synthesize(self._handle, numSamples, buf)
		if res > 0:
			buf.length = res
			return buf
		return None

	def close(self):
		if self._handle:
			self._dll.speechPlayer_terminate(self._handle)
			self._handle = None
