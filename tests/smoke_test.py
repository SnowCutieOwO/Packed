#!/usr/bin/env python3
"""End-to-end smoke test for the optimized Windows build.

This launches the real builder UI with an isolated PACKED_DATA_DIR, clicks
Build, then launches the generated SFX, clicks Start and Finish, and verifies
the extracted bytes. It never touches dist/PackedData and needs no third-party
Python packages.
"""
from __future__ import annotations

import ctypes
import json
import os
import shutil
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist"
WORK = ROOT / "build" / "opt-smoke-test"

user32 = ctypes.WinDLL("user32", use_last_error=True)
user32.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.SendMessageW.restype = ctypes.c_ssize_t
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.PostMessageW.restype = wintypes.BOOL
user32.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
user32.GetDlgItem.restype = wintypes.HWND
user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int
user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetClassNameW.restype = ctypes.c_int
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.IsWindowVisible.argtypes = [wintypes.HWND]
user32.IsWindowVisible.restype = wintypes.BOOL
user32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
user32.SetForegroundWindow.argtypes = [wintypes.HWND]
ENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)


def text(hwnd: int) -> str:
    buf = ctypes.create_unicode_buffer(512)
    user32.GetWindowTextW(hwnd, buf, len(buf))
    return buf.value


def cls(hwnd: int) -> str:
    buf = ctypes.create_unicode_buffer(128)
    user32.GetClassNameW(hwnd, buf, len(buf))
    return buf.value


def windows(pid: int | None = None) -> list[int]:
    found: list[int] = []

    @ENUMPROC
    def callback(hwnd: int, _lparam: int) -> bool:
        proc_id = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(proc_id))
        if (pid is None or proc_id.value == pid) and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    user32.EnumWindows(callback, 0)
    return found


def children(hwnd: int) -> list[int]:
    found: list[int] = []

    @ENUMPROC
    def callback(child: int, _lparam: int) -> bool:
        found.append(child)
        return True

    user32.EnumChildWindows(hwnd, callback, 0)
    return found


def wait_for(predicate, timeout: float, label: str):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        value = predicate()
        if value:
            return value
        time.sleep(0.1)
    raise TimeoutError(f"timed out waiting for {label}")


def find_button(top: int, labels: set[str]):
    for child in children(top):
        if cls(child) == "Button" and text(child) in labels:
            return child, text(child)
    return None


def default_state() -> dict:
    return {
        "sfx": {
            "schema": 1,
            "oneWindow": False,
            "steps": [
                {"title": "解压", "body": "点击“开始”，将文件解压到下面的目录。"},
                {"title": "解压界面", "body": "正在解压，请稍候……"},
                {"title": "解压完成", "body": "文件已成功解压。"},
            ],
            "allowPathSelect": True,
            "showProgress": True,
            "showLog": True,
            "image": {"name": "", "data": ""},
            "sound": {"name": "", "data": ""},
            "completion": {
                "openDirectory": False,
                "soundReminder": False,
                "popupReminder": False,
                "autoExit": False,
            },
            "duplicateMode": 0,
            "encrypted": False,
            "encryptHeaders": False,
            "runProgram": "",
            "triggers": [],
            "shortcuts": [],
            "volumes": [],
            "payloadSize": 0,
            "payloadCrc": 0,
        },
        "compression": {
            "level": 5,
            "method": "LZMA2",
            "dictionary": "16m",
            "wordSize": 32,
            "solid": True,
            "encryptHeaders": True,
        },
        "split": {
            "mode": 0,
            "volumeSizeText": "",
            "volumeCountText": "",
            "volumeNamePattern": "",
            "naming": "suffix",
        },
        "icon": {"path": "", "data": "", "choice": 1},
        "kind": "packed-builder-state",
        "version": 2,
        "sources": [],
        "outputDir": "",
        "baseName": "Packed",
    }


def terminate(proc: subprocess.Popen) -> None:
    if proc.poll() is not None:
        return
    proc.terminate()
    try:
        proc.wait(3)
    except subprocess.TimeoutExpired:
        proc.kill()


def main() -> int:
    builder_exe = DIST / "Packed.exe"
    if not builder_exe.exists():
        print(f"missing {builder_exe}; run tools/build.ps1 -Target all first", file=sys.stderr)
        return 2
    shutil.rmtree(WORK, ignore_errors=True)
    (WORK / "input").mkdir(parents=True)
    (WORK / "data").mkdir(parents=True)
    (WORK / "out").mkdir(parents=True)
    text_file = WORK / "input" / "hello.txt"
    expected = "Hello Packed optimized!\n中文验证\n"
    text_file.write_text(expected, encoding="utf-8")
    state = default_state()
    state["sources"] = [
        {"kind": "file", "path": str(text_file), "entry": "", "check": 1, "expanded": False}
    ]
    state["outputDir"] = str(WORK / "out")
    state["baseName"] = "OptSmoke"
    (WORK / "data" / "state.json").write_text(
        json.dumps(state, ensure_ascii=False, indent=2), encoding="utf-8"
    )

    env = os.environ.copy()
    env["PACKED_DATA_DIR"] = str(WORK / "data")
    builder = subprocess.Popen([str(builder_exe)], cwd=str(DIST), env=env)
    try:
        main_window = wait_for(
            lambda: next((h for h in windows(builder.pid) if cls(h) == "PackedBuilderMainWindow"), None),
            10,
            "builder window",
        )
        user32.ShowWindow(main_window, 9)
        user32.SetForegroundWindow(main_window)
        # The window frame appears before the application has finished creating
        # its first page.  Wait for a control from that page instead of assuming
        # a fixed startup time (busy CI runners can take well over a second).
        wait_for(
            lambda: bool(user32.IsWindowVisible(user32.GetDlgItem(main_window, 112))),
            15,
            "builder controls",
        )
        user32.PostMessageW(main_window, 0x0111, 112, 112)  # WM_COMMAND / IDC_BUILD
        output = WORK / "out" / "OptSmoke.exe"
        wait_for(lambda: output.exists() and output.stat().st_size > 500_000, 60, "SFX output")
        print(f"builder produced {output.name} ({output.stat().st_size} bytes)")
        time.sleep(0.5)
    finally:
        terminate(builder)

    extract_dir = WORK / "extract"
    extract_dir.mkdir(parents=True)
    sfx_copy = extract_dir / "OptSmoke.exe"
    shutil.copy2(WORK / "out" / "OptSmoke.exe", sfx_copy)
    sfx = subprocess.Popen([str(sfx_copy)], cwd=str(extract_dir))
    try:
        sfx_window = wait_for(
            lambda: next((h for h in windows(sfx.pid) if cls(h) == "PackedSfxWindowClass"), None),
            15,
            "SFX window",
        )
        time.sleep(0.5)
        start, _label = wait_for(lambda: find_button(sfx_window, {"开始"}), 5, "Start button")
        print("SFX Start button found")
        user32.PostMessageW(start, 0x00F5, 0, 0)  # BM_CLICK
        finish, _label = wait_for(lambda: find_button(sfx_window, {"完成"}), 40, "Finish button")
        print("SFX Finish button found")
        extracted = wait_for(
            lambda: next(iter((extract_dir / "OptSmoke").rglob("hello.txt")), None), 5, "extracted file"
        )
        actual = extracted.read_text(encoding="utf-8")
        if actual != expected:
            raise RuntimeError(f"extracted content mismatch: {actual!r}")
        print(f"verified extracted file: {extracted.relative_to(WORK)}")
        user32.PostMessageW(finish, 0x00F5, 0, 0)
        cf = sfx.wait(5)
        print(f"SFX exit code: {cf}")
    finally:
        terminate(sfx)
    print("SMOKE TEST PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
