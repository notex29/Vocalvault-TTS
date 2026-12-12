# -*- coding: utf-8 -*-
# VocalVault Resource Downloader Global Plugin for NVDA 2026.1+
# Multi-threaded, HTTP Range resumable engine pack downloader storing engines
# in Documents\VocalVault BYOB\Engines so NVDA/add-on updates never wipe them.

import concurrent.futures
import ctypes
import hashlib
import json
import os
import shutil
import threading
import urllib.error
import urllib.request
import zipfile

try:
	import addonHandler
	addonHandler.initTranslation()
except Exception:
	def _(s):
		return s

try:
	import globalPluginHandler
	import gui
	import wx
	import ui
	from logHandler import log
except ImportError:
	globalPluginHandler = None
	gui = None
	wx = None
	ui = None

	class _FallbackLog:
		def info(self, *a, **k): pass
		def warning(self, *a, **k): pass
		def error(self, *a, **k): pass
		def debug(self, *a, **k): pass

	log = _FallbackLog()

MANIFEST_URL = "https://huggingface.co/datasets/Notex29/vocalvault-engines/resolve/main/manifest.json"
USER_AGENT = "VocalVault-Downloader/5.8 (NVDA)"
SEGMENT_THRESHOLD = 1024 * 1024  # 1 MB: use multi-threaded HTTP Range segments above this size
NUM_SEGMENTS = 4
MAX_PARALLEL_ENGINES = 3
CHUNK_SIZE = 65536


def get_user_documents_dir():
	if os.name == "nt":
		try:
			buf = ctypes.create_unicode_buffer(260)
			if ctypes.windll.shell32.SHGetFolderPathW(None, 5, None, 0, buf) == 0 and buf.value:
				return buf.value
		except Exception:
			pass
	return os.path.join(os.path.expanduser("~"), "Documents")


def get_user_engines_dir():
	path = os.path.join(get_user_documents_dir(), "VocalVault BYOB", "Engines")
	os.makedirs(path, exist_ok=True)
	return path


def format_size(num_bytes):
	if num_bytes < 1024:
		return "%d B" % num_bytes
	if num_bytes < 1024 * 1024:
		return "%.1f KB" % (num_bytes / 1024.0)
	return "%.2f MB" % (num_bytes / (1024.0 * 1024.0))


def _http_request(url, headers=None, method="GET", timeout=30):
	hdrs = {"User-Agent": USER_AGENT}
	if headers:
		hdrs.update(headers)
	return urllib.request.Request(url, headers=hdrs, method=method)


class ResumableEngineDownloader:
	"""Multi-threaded, HTTP Range resumable downloader & extractor for VocalVault engine packs."""

	def __init__(self, engines_dir=None, manifest_url=MANIFEST_URL):
		self.engines_dir = engines_dir or get_user_engines_dir()
		os.makedirs(self.engines_dir, exist_ok=True)
		self.manifest_url = manifest_url
		self._cache_path = os.path.join(self.engines_dir, ".manifest_cache.json")

	def fetch_manifest(self):
		try:
			req = _http_request(self.manifest_url, timeout=20)
			with urllib.request.urlopen(req, timeout=20) as resp:
				data = json.loads(resp.read().decode("utf-8"))
			try:
				with open(self._cache_path, "w", encoding="utf-8") as f:
					json.dump(data, f, indent=2, ensure_ascii=False)
			except Exception:
				pass
			return data
		except Exception:
			if os.path.isfile(self._cache_path):
				with open(self._cache_path, "r", encoding="utf-8") as f:
					return json.load(f)
			raise

	def is_installed(self, entry):
		dll = entry.get("dll", "")
		if not dll:
			return False
		return os.path.isfile(os.path.join(self.engines_dir, dll))

	def partial_progress(self, entry):
		"""Return (downloaded_bytes, total_bytes) if a paused/partial download exists, else None."""
		part_path = os.path.join(self.engines_dir, entry["zip"] + ".part")
		state_path = os.path.join(self.engines_dir, entry["zip"] + ".state.json")
		total = int(entry.get("size", 0))
		if os.path.isfile(state_path) and os.path.isfile(part_path):
			try:
				with open(state_path, "r", encoding="utf-8") as f:
					st = json.load(f)
				done = sum(int(seg["done"]) for seg in st.get("segments", []))
				st_total = int(st.get("total", total))
				if st_total > 0 and done > 0:
					return (min(done, st_total), st_total)
			except Exception:
				pass
		elif os.path.isfile(part_path) and total > 0:
			sz = os.path.getsize(part_path)
			if sz > 0:
				return (min(sz, total), total)
		return None

	def remove_engine(self, entry):
		for rel in entry.get("remove_paths", [entry.get("dll", "")]):
			if not rel:
				continue
			full = os.path.normpath(os.path.join(self.engines_dir, rel))
			if not full.startswith(os.path.normpath(self.engines_dir)):
				continue
			if os.path.isdir(full):
				shutil.rmtree(full, ignore_errors=True)
			elif os.path.isfile(full):
				try:
					os.remove(full)
				except OSError:
					pass
		for suffix in (".part", ".state.json"):
			p = os.path.join(self.engines_dir, entry["zip"] + suffix)
			if os.path.isfile(p):
				try:
					os.remove(p)
				except OSError:
					pass

	def _probe_range(self, url, fallback_size):
		try:
			req = _http_request(url, headers={"Range": "bytes=0-0"}, timeout=20)
			with urllib.request.urlopen(req, timeout=20) as resp:
				status = getattr(resp, "status", 200)
				cr = resp.headers.get("Content-Range", "")
				if status == 206 and "/" in cr:
					total_str = cr.rsplit("/", 1)[-1].strip()
					if total_str.isdigit():
						return True, int(total_str)
				cl = resp.headers.get("Content-Length", "")
				if cl.isdigit():
					return (resp.headers.get("Accept-Ranges", "").lower() == "bytes"), int(cl)
		except Exception:
			pass
		return False, int(fallback_size or 0)

	def download_and_install(self, entry, cancel_event, progress_cb=None):
		"""Download with multi-threaded HTTP Range + resume, verify SHA-256, and extract."""
		url = entry["url"]
		expected_sha = entry.get("sha256", "").lower()
		expected_size = int(entry.get("size", 0))
		part_path = os.path.join(self.engines_dir, entry["zip"] + ".part")
		state_path = os.path.join(self.engines_dir, entry["zip"] + ".state.json")

		supports_range, total_size = self._probe_range(url, expected_size)
		if total_size <= 0:
			total_size = expected_size

		if supports_range and total_size >= SEGMENT_THRESHOLD:
			self._download_segmented(url, part_path, state_path, total_size, cancel_event, progress_cb)
		else:
			self._download_single_resumable(url, part_path, total_size, supports_range, cancel_event, progress_cb)

		if cancel_event.is_set():
			return False

		# Verify SHA-256
		if expected_sha:
			h = hashlib.sha256()
			with open(part_path, "rb") as f:
				while True:
					buf = f.read(262144)
					if not buf:
						break
					h.update(buf)
			if h.hexdigest().lower() != expected_sha:
				for p in (part_path, state_path):
					if os.path.isfile(p):
						try:
							os.remove(p)
						except OSError:
							pass
				raise RuntimeError("SHA-256 verification failed for %s" % entry["zip"])

		# Extract safely into self.engines_dir
		base_real = os.path.realpath(self.engines_dir)
		with zipfile.ZipFile(part_path, "r") as zf:
			for member in zf.infolist():
				target = os.path.realpath(os.path.join(self.engines_dir, member.filename))
				if not (target == base_real or target.startswith(base_real + os.sep)):
					raise RuntimeError("Unsafe path in archive: %s" % member.filename)
			zf.extractall(self.engines_dir)

		for p in (part_path, state_path):
			if os.path.isfile(p):
				try:
					os.remove(p)
				except OSError:
					pass
		return True

	def _download_single_resumable(self, url, part_path, total_size, supports_range, cancel_event, progress_cb):
		existing = os.path.getsize(part_path) if os.path.isfile(part_path) else 0
		if total_size > 0 and existing > total_size:
			existing = 0
		if total_size > 0 and existing == total_size:
			if progress_cb:
				progress_cb(total_size, total_size)
			return

		headers = {}
		mode = "wb"
		if existing > 0 and supports_range:
			headers["Range"] = "bytes=%d-" % existing
			mode = "ab"
		else:
			existing = 0

		req = _http_request(url, headers=headers, timeout=30)
		with urllib.request.urlopen(req, timeout=30) as resp:
			status = getattr(resp, "status", 200)
			if existing > 0 and status != 206:
				existing = 0
				mode = "wb"
			done = existing
			with open(part_path, mode) as f:
				while not cancel_event.is_set():
					chunk = resp.read(CHUNK_SIZE)
					if not chunk:
						break
					f.write(chunk)
					done += len(chunk)
					if progress_cb:
						progress_cb(done, total_size or done)

	def _download_segmented(self, url, part_path, state_path, total_size, cancel_event, progress_cb):
		state = None
		if os.path.isfile(state_path) and os.path.isfile(part_path):
			try:
				with open(state_path, "r", encoding="utf-8") as f:
					cand = json.load(f)
				if int(cand.get("total", 0)) == total_size and os.path.getsize(part_path) == total_size:
					state = cand
			except Exception:
				state = None

		if state is None:
			seg_size = (total_size + NUM_SEGMENTS - 1) // NUM_SEGMENTS
			segments = []
			for i in range(NUM_SEGMENTS):
				s = i * seg_size
				e = min(total_size - 1, (i + 1) * seg_size - 1)
				if s <= e:
					segments.append({"start": s, "end": e, "done": 0})
			state = {"total": total_size, "segments": segments}
			with open(part_path, "wb") as f:
				f.truncate(total_size)
			with open(state_path, "w", encoding="utf-8") as f:
				json.dump(state, f)

		state_lock = threading.Lock()
		file_lock = threading.Lock()

		def save_state():
			tmp = state_path + ".tmp"
			with open(tmp, "w", encoding="utf-8") as sf:
				json.dump(state, sf)
			os.replace(tmp, state_path)

		def fetch_segment(seg):
			seg_len = seg["end"] - seg["start"] + 1
			retries = 0
			while seg["done"] < seg_len and not cancel_event.is_set():
				cur_start = seg["start"] + seg["done"]
				req = _http_request(url, headers={"Range": "bytes=%d-%d" % (cur_start, seg["end"])}, timeout=30)
				got_any = False
				with urllib.request.urlopen(req, timeout=30) as resp:
					if getattr(resp, "status", 200) != 206:
						raise RuntimeError("Server did not return 206 Partial Content")
					offset = cur_start
					since_save = 0
					while seg["done"] < seg_len and not cancel_event.is_set():
						rem = seg_len - seg["done"]
						chunk = resp.read(min(CHUNK_SIZE, rem))
						if not chunk:
							break
						got_any = True
						with file_lock:
							with open(part_path, "r+b") as f:
								f.seek(offset)
								f.write(chunk)
						n = len(chunk)
						offset += n
						since_save += n
						with state_lock:
							seg["done"] += n
							total_done = sum(s["done"] for s in state["segments"])
							if since_save >= 262144:
								save_state()
								since_save = 0
						if progress_cb:
							progress_cb(total_done, total_size)
				with state_lock:
					save_state()
				if seg["done"] < seg_len and not cancel_event.is_set():
					retries = 0 if got_any else (retries + 1)
					if retries >= 5:
						raise RuntimeError("Incomplete segment download after retries")

		# Report initial resumed progress
		if progress_cb:
			progress_cb(sum(s["done"] for s in state["segments"]), total_size)

		with concurrent.futures.ThreadPoolExecutor(max_workers=len(state["segments"])) as pool:
			futs = [pool.submit(fetch_segment, seg) for seg in state["segments"]]
			for fut in futs:
				fut.result()


if wx is not None and globalPluginHandler is not None:

	class VocalVaultDownloaderDialog(wx.Dialog):

		def __init__(self, parent):
			super().__init__(
				parent,
				title=_("VocalVault Resource Downloader"),
				style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER,
				size=(700, 480),
			)
			self.downloader = ResumableEngineDownloader()
			self.engines = []
			self._cancel_event = threading.Event()
			self._worker_thread = None
			self._downloading = False
			self._engine_progress = {}

			main_sizer = wx.BoxSizer(wx.VERTICAL)

			info_lbl = wx.StaticText(
				self,
				label=_("Downloaded engines are saved to: {path}").format(path=self.downloader.engines_dir),
			)
			main_sizer.Add(info_lbl, 0, wx.ALL | wx.EXPAND, 10)

			self.list_ctrl = wx.ListCtrl(self, style=wx.LC_REPORT | wx.BORDER_SUNKEN)
			self.list_ctrl.InsertColumn(0, _("Engine"), width=280)
			self.list_ctrl.InsertColumn(1, _("Voices"), width=70)
			self.list_ctrl.InsertColumn(2, _("Size"), width=90)
			self.list_ctrl.InsertColumn(3, _("Status"), width=200)
			main_sizer.Add(self.list_ctrl, 1, wx.LEFT | wx.RIGHT | wx.EXPAND, 10)

			self.gauge = wx.Gauge(self, range=100)
			main_sizer.Add(self.gauge, 0, wx.ALL | wx.EXPAND, 10)

			self.status_lbl = wx.StaticText(self, label=_("Loading engine catalog..."))
			main_sizer.Add(self.status_lbl, 0, wx.LEFT | wx.RIGHT | wx.BOTTOM | wx.EXPAND, 10)

			btn_sizer1 = wx.BoxSizer(wx.HORIZONTAL)
			self.btn_download = wx.Button(self, label=_("&Download Selected"))
			self.btn_download_all = wx.Button(self, label=_("Download &All"))
			self.btn_pause = wx.Button(self, label=_("&Pause / Stop"))
			self.btn_remove = wx.Button(self, label=_("&Remove Selected"))
			btn_sizer1.Add(self.btn_download, 0, wx.RIGHT, 6)
			btn_sizer1.Add(self.btn_download_all, 0, wx.RIGHT, 6)
			btn_sizer1.Add(self.btn_pause, 0, wx.RIGHT, 6)
			btn_sizer1.Add(self.btn_remove, 0)
			main_sizer.Add(btn_sizer1, 0, wx.LEFT | wx.RIGHT | wx.BOTTOM, 10)

			btn_sizer2 = wx.BoxSizer(wx.HORIZONTAL)
			self.btn_open_dir = wx.Button(self, label=_("&Open Engines Folder"))
			self.btn_refresh = wx.Button(self, label=_("Re&fresh"))
			self.btn_close = wx.Button(self, id=wx.ID_CLOSE, label=_("&Close"))
			btn_sizer2.Add(self.btn_open_dir, 0, wx.RIGHT, 6)
			btn_sizer2.Add(self.btn_refresh, 0, wx.RIGHT, 6)
			btn_sizer2.AddStretchSpacer()
			btn_sizer2.Add(self.btn_close, 0)
			main_sizer.Add(btn_sizer2, 0, wx.LEFT | wx.RIGHT | wx.BOTTOM | wx.EXPAND, 10)

			self.SetSizer(main_sizer)
			self.CentreOnScreen()

			self.btn_download.Bind(wx.EVT_BUTTON, self._on_download_selected)
			self.btn_download_all.Bind(wx.EVT_BUTTON, self._on_download_all)
			self.btn_pause.Bind(wx.EVT_BUTTON, self._on_pause)
			self.btn_remove.Bind(wx.EVT_BUTTON, self._on_remove_selected)
			self.btn_open_dir.Bind(wx.EVT_BUTTON, self._on_open_folder)
			self.btn_refresh.Bind(wx.EVT_BUTTON, self._on_refresh)
			self.btn_close.Bind(wx.EVT_BUTTON, self._on_close)
			self.Bind(wx.EVT_CLOSE, self._on_close)

			self._set_busy(False)
			self._load_catalog_async()

		def _set_busy(self, busy):
			self._downloading = busy
			self.btn_download.Enable(not busy)
			self.btn_download_all.Enable(not busy)
			self.btn_remove.Enable(not busy)
			self.btn_refresh.Enable(not busy)
			self.btn_pause.Enable(busy)

		def _status_text_for(self, entry):
			eid = entry["id"]
			if eid in self._engine_progress:
				return self._engine_progress[eid]
			if self.downloader.is_installed(entry):
				return _("Installed")
			part = self.downloader.partial_progress(entry)
			if part is not None:
				done, total = part
				pct = int((done * 100) / max(total, 1))
				return _("Paused ({pct}%)").format(pct=pct)
			return _("Not installed")

		def _populate_list(self):
			selected_ids = {self.engines[i]["id"] for i in self._get_selected_indices() if i < len(self.engines)}
			self.list_ctrl.DeleteAllItems()
			for idx, entry in enumerate(self.engines):
				row = self.list_ctrl.InsertItem(idx, entry["name"])
				self.list_ctrl.SetItem(row, 1, str(entry.get("voices", 1)))
				self.list_ctrl.SetItem(row, 2, format_size(int(entry.get("size", 0))))
				self.list_ctrl.SetItem(row, 3, self._status_text_for(entry))
				if entry["id"] in selected_ids:
					self.list_ctrl.Select(row)

		def _update_row_status(self, eng_id, text):
			self._engine_progress[eng_id] = text
			for idx, entry in enumerate(self.engines):
				if entry["id"] == eng_id:
					self.list_ctrl.SetItem(idx, 3, text)
					break

		def _get_selected_indices(self):
			indices = []
			idx = self.list_ctrl.GetFirstSelected()
			while idx != -1:
				indices.append(idx)
				idx = self.list_ctrl.GetNextSelected(idx)
			return indices

		def _load_catalog_async(self):
			self.status_lbl.SetLabel(_("Loading engine catalog..."))
			def _run():
				try:
					data = self.downloader.fetch_manifest()
					engines = data.get("engines", [])
					wx.CallAfter(self._on_catalog_loaded, engines, None)
				except Exception as e:
					wx.CallAfter(self._on_catalog_loaded, [], str(e))
			threading.Thread(target=_run, daemon=True).start()

		def _on_catalog_loaded(self, engines, err):
			if not self:
				return
			if err:
				self.status_lbl.SetLabel(_("Failed to load catalog: {err}").format(err=err))
				return
			self.engines = engines
			self._engine_progress.clear()
			self._populate_list()
			installed_cnt = sum(1 for e in engines if self.downloader.is_installed(e))
			self.status_lbl.SetLabel(
				_("Ready. {installed} of {total} engines installed.").format(
					installed=installed_cnt, total=len(engines)
				)
			)

		def _start_downloads(self, targets):
			if not targets:
				ui.message(_("Please select one or more engines to download."))
				return
			self._cancel_event.clear()
			self._set_busy(True)
			self.gauge.SetValue(0)
			self.status_lbl.SetLabel(
				_("Downloading {count} engine(s)...").format(count=len(targets))
			)

			total_bytes_all = sum(int(e.get("size", 0)) for e in targets) or 1
			bytes_by_id = {e["id"]: 0 for e in targets}
			lock = threading.Lock()

			def _run_batch():
				errors = []
				completed = 0

				def _do_one(entry):
					nonlocal completed
					eid = entry["id"]
					wx.CallAfter(self._update_row_status, eid, _("Downloading 0%"))

					def _prog(done, total):
						pct = int((done * 100) / max(total, 1))
						with lock:
							bytes_by_id[eid] = done
							overall = int((sum(bytes_by_id.values()) * 100) / total_bytes_all)
						wx.CallAfter(self._update_row_status, eid, _("Downloading {pct}%").format(pct=pct))
						wx.CallAfter(self.gauge.SetValue, min(100, overall))

					try:
						ok = self.downloader.download_and_install(entry, self._cancel_event, progress_cb=_prog)
						if ok:
							with lock:
								completed += 1
							wx.CallAfter(self._update_row_status, eid, _("Installed"))
						else:
							part = self.downloader.partial_progress(entry)
							pct = int((part[0] * 100) / max(part[1], 1)) if part else 0
							wx.CallAfter(self._update_row_status, eid, _("Paused ({pct}%)").format(pct=pct))
					except Exception as ex:
						log.error("VocalVault download failed for %s" % eid, exc_info=True)
						errors.append("%s: %s" % (entry["name"], ex))
						wx.CallAfter(self._update_row_status, eid, _("Error"))

				with concurrent.futures.ThreadPoolExecutor(max_workers=MAX_PARALLEL_ENGINES) as pool:
					futs = [pool.submit(_do_one, e) for e in targets]
					for fut in futs:
						fut.result()

				wx.CallAfter(self._on_batch_finished, completed, len(targets), errors)

			self._worker_thread = threading.Thread(target=_run_batch, daemon=True)
			self._worker_thread.start()

		def _on_batch_finished(self, completed, total, errors):
			if not self:
				return
			self._set_busy(False)
			self._engine_progress.clear()
			self._populate_list()
			if self._cancel_event.is_set():
				msg = _("Download paused. You can resume anytime.")
			elif errors:
				msg = _("Completed {done} of {total} with errors: {err}").format(
					done=completed, total=total, err="; ".join(errors[:2])
				)
			else:
				self.gauge.SetValue(100)
				msg = _("Installed {done} engine(s). Re-select VocalVault or open Voice Settings to use the new voices.").format(done=completed)
			self.status_lbl.SetLabel(msg)
			ui.message(msg)

		def _on_download_selected(self, evt):
			indices = self._get_selected_indices()
			targets = [self.engines[i] for i in indices if i < len(self.engines) and not self.downloader.is_installed(self.engines[i])]
			if not targets and indices:
				ui.message(_("Selected engine(s) are already installed."))
				return
			self._start_downloads(targets)

		def _on_download_all(self, evt):
			targets = [e for e in self.engines if not self.downloader.is_installed(e)]
			if not targets:
				ui.message(_("All engines are already installed."))
				return
			self._start_downloads(targets)

		def _on_pause(self, evt):
			self._cancel_event.set()
			self.status_lbl.SetLabel(_("Pausing downloads..."))

		def _on_remove_selected(self, evt):
			indices = self._get_selected_indices()
			targets = [self.engines[i] for i in indices if i < len(self.engines)]
			if not targets:
				ui.message(_("Please select one or more engines to remove."))
				return
			for entry in targets:
				self.downloader.remove_engine(entry)
			self._engine_progress.clear()
			self._populate_list()
			msg = _("Removed {count} engine(s).").format(count=len(targets))
			self.status_lbl.SetLabel(msg)
			ui.message(msg)

		def _on_open_folder(self, evt):
			path = self.downloader.engines_dir
			os.makedirs(path, exist_ok=True)
			if os.name == "nt":
				os.startfile(path)

		def _on_refresh(self, evt):
			self._load_catalog_async()

		def _on_close(self, evt):
			if self._downloading:
				self._cancel_event.set()
			self.Destroy()


	class GlobalPlugin(globalPluginHandler.GlobalPlugin):

		def __init__(self):
			super().__init__()
			self._dialog = None
			self._menu_item = None
			try:
				tools_menu = gui.mainFrame.sysTrayIcon.toolsMenu
				self._menu_item = tools_menu.Append(
					wx.ID_ANY,
					_("VocalVault Resource Downloader..."),
					_("Download or manage VocalVault retro TTS engines"),
				)
				gui.mainFrame.sysTrayIcon.Bind(wx.EVT_MENU, self._on_open_downloader, self._menu_item)
			except Exception:
				log.error("VocalVault: Failed to add Resource Downloader to Tools menu", exc_info=True)

		def _on_open_downloader(self, evt):
			try:
				if self._dialog and self._dialog:
					self._dialog.Raise()
					return
			except Exception:
				self._dialog = None
			self._dialog = VocalVaultDownloaderDialog(gui.mainFrame)
			self._dialog.Show()

		def terminate(self):
			if self._menu_item is not None:
				try:
					gui.mainFrame.sysTrayIcon.toolsMenu.Remove(self._menu_item)
				except Exception:
					pass
				self._menu_item = None
			super().terminate()
