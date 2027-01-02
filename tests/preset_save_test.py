#!/usr/bin/env python3
"""UI regression: preset Save uses the native Save As dialog.

Checks a Chinese name/path outside the default presets library, the confirmation
message, immediate list refresh, persistence after restart, the default library
location, and cancellation. Uses an isolated data directory under build/.
"""
import ctypes
import json
import os
import shutil
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path

from PIL import ImageGrab

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import smoke_test as s

u = s.user32
u.GetDlgCtrlID.argtypes = [wintypes.HWND]
u.GetDlgCtrlID.restype = ctypes.c_int
try:
    ctypes.windll.shcore.SetProcessDpiAwareness(2)
except Exception:
    pass

WORK = ROOT / "build" / "savetest"
shutil.rmtree(WORK, ignore_errors=True)
DATA = WORK / "data"
(DATA / "presets").mkdir(parents=True)
OUT = WORK / "outbox"
OUT.mkdir()
TARGET = OUT / "我的方案.packed.json"
SHOTS = WORK / "shots"
SHOTS.mkdir()

env = os.environ.copy()
env["PACKED_DATA_DIR"] = str(DATA)


def top_windows(pid, cls=None, title=None):
    out = []
    for h in s.windows(pid):
        if cls is not None and s.cls(h) != cls:
            continue
        if title is not None and s.text(h) != title:
            continue
        out.append(h)
    return out


def bring(h):
    u.ShowWindow(h, 9)
    u.SetForegroundWindow(h)
    u.SetWindowPos(h, -1, 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010)
    time.sleep(0.3)


def click_page3(h):
    pt = wintypes.POINT(0, 0)
    u.ClientToScreen(h, ctypes.byref(pt))
    for _ in range(6):
        u.SetCursorPos(pt.x + 400, pt.y + 35)
        u.mouse_event(2, 0, 0, 0, 0)
        u.mouse_event(4, 0, 0, 0, 0)
        time.sleep(0.45)
        if u.IsWindowVisible(u.GetDlgItem(h, 501)):
            return
    raise RuntimeError("could not select 其他 page")


def capture_window(h, path):
    r = wintypes.RECT()
    u.GetWindowRect(h, ctypes.byref(r))
    ImageGrab.grab(bbox=(r.left, r.top, r.right, r.bottom)).convert("RGB").save(path)


def open_save_dialog(h, pid):
    u.PostMessageW(u.GetDlgItem(h, 501), 0xF5, 0, 0)
    d = s.wait_for(lambda: next(iter(top_windows(pid, "#32770", "另存为")), None), 10, "save dialog")
    time.sleep(0.6)
    return d


def set_filename(dialog, path):
    edit = next(c for c in s.children(dialog) if s.cls(c) == "Edit" and u.GetDlgCtrlID(c) == 1001 and u.IsWindowVisible(c))
    buf = ctypes.create_unicode_buffer(str(path))
    u.SendMessageW(edit, 0x000C, 0, ctypes.cast(buf, ctypes.c_void_p).value)
    time.sleep(0.3)


def click_button(top, predicate):
    button = next(c for c in s.children(top) if s.cls(c) == "Button" and u.IsWindowVisible(c) and predicate(s.text(c)))
    u.PostMessageW(button, 0xF5, 0, 0)


def launch():
    p = subprocess.Popen([str(ROOT / "dist" / "Packed.exe")], cwd=str(ROOT / "dist"), env=env)
    h = s.wait_for(lambda: next(iter(top_windows(p.pid, "PackedBuilderMainWindow")), None), 15, "main window")
    s.wait_for(lambda: bool(u.IsWindowVisible(u.GetDlgItem(h, 105))), 10, "main tab")
    bring(h)
    return p, h


p, h = launch()
try:
    click_page3(h)
    capture_window(h, SHOTS / "01-before-save.png")
    dialog = open_save_dialog(h, p.pid)
    capture_window(dialog, SHOTS / "02-standard-save-dialog.png")
    print("dialog title:", s.text(dialog))
    print("dialog starts in:", [s.text(c) for c in s.children(dialog) if "地址:" in s.text(c)])
    print("filename edit before:", [s.text(c) for c in s.children(dialog) if s.cls(c) == "Edit"])
    set_filename(dialog, TARGET)
    click_button(dialog, lambda t: t.startswith("保存"))
    msg = s.wait_for(lambda: next(iter(top_windows(p.pid, "#32770", "保存预设")), None), 14, "saved message box")
    time.sleep(0.4)
    bring(msg)
    capture_window(msg, SHOTS / "03-saved-messagebox.png")
    texts = [s.text(c) for c in s.children(msg) if s.cls(c) == "Static" and s.text(c).strip()]
    print("message box texts:", texts)
    print("file exists:", TARGET.exists(), "size:", TARGET.stat().st_size if TARGET.exists() else 0)
    print("saved json:", TARGET.read_text(encoding="utf-8")[:260] if TARGET.exists() else "missing")
    print("path index:", (DATA / "preset_paths.txt").read_text(encoding="utf-8") if (DATA / "preset_paths.txt").exists() else "missing")
    click_button(msg, lambda t: t.replace("&", "") in ("确定", "OK"))
    s.wait_for(lambda: not u.IsWindowVisible(msg), 5, "message box close")
    time.sleep(0.4)
    capture_window(h, SHOTS / "04-after-save-list.png")

    # Accepting the suggested name stores into the default presets library.
    dialog = open_save_dialog(h, p.pid)
    click_button(dialog, lambda t: t.startswith("保存"))
    msg = s.wait_for(lambda: next(iter(top_windows(p.pid, "#32770", "保存预设")), None), 14, "library saved message box")
    texts = [s.text(c) for c in s.children(msg) if s.cls(c) == "Static" and s.text(c).strip()]
    print("library save message:", texts)
    print("library preset exists:", (DATA / "presets" / "Packed.packed.json").exists())
    click_button(msg, lambda t: t.replace("&", "") in ("确定", "OK"))
    s.wait_for(lambda: not u.IsWindowVisible(msg), 5, "message box close")
    time.sleep(0.4)
    capture_window(h, SHOTS / "04b-after-library-save.png")

    # Reopen the standard dialog and cancel: nothing should be created or shown.
    def saved_files():
        return sorted(
            str(x.relative_to(WORK))
            for base in (DATA, OUT)
            for x in base.rglob("*")
            if x.is_file()
        )

    before = saved_files()
    dialog = open_save_dialog(h, p.pid)
    capture_window(dialog, SHOTS / "05-reopened-save-dialog.png")
    click_button(dialog, lambda t: t.startswith("取消"))
    s.wait_for(lambda: not u.IsWindowVisible(dialog), 5, "save dialog close")
    time.sleep(0.6)
    after = saved_files()
    print("cancel leaves files unchanged:", before == after)
    print("other dialogs after cancel:", [s.text(x) for x in top_windows(p.pid, "#32770")])
finally:
    p.terminate()
    p.wait(3)

# Restart and verify the externally saved preset is still listed.
p, h = launch()
try:
    click_page3(h)
    capture_window(h, SHOTS / "06-after-restart-list.png")
    print("path index after restart:", (DATA / "preset_paths.txt").read_text(encoding="utf-8"))
finally:
    p.terminate()
    p.wait(3)
