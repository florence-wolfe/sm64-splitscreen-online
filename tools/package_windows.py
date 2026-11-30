#!/usr/bin/env python3
"""Packages online play for a Windows computer into one zip: both players' NET=1 ROMs, Ares, a portable
Python, tools/netplay.py and a launcher per player. Nothing to install on the Windows computer: unzip
it and double-click "Player 1.bat" or "Player 2.bat".

Build both ROMs first (make NET=1 VIEW=1, make NET=1 VIEW=2). Ares and Python are downloaded once into
build/downloads and checked against the hashes below (taken from the first download; the releases
publish none). The zip has the ROMs in it, so it is for your own computers, not for sharing.

usage: tools/package_windows.py [OUTPUT]   (default build/sm64-splitscreen-online-windows.zip)
"""
import hashlib
import os
import sys
import time
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOWNLOADS = os.path.join(ROOT, "build", "downloads")
FOLDER = "sm64-splitscreen-online"  # what the zip unpacks to
# (url, cached file name, SHA-256, folder inside the zip to take, where it goes in ours)
DOWNLOADED = [
    ("https://github.com/ares-emulator/ares/releases/download/v148/ares-windows-x64.zip",
     "ares-windows-x64-v148.zip", "fa97958e1d359e3fe254353f87b6508f2762a959d7eb264c69965ad002037298",
     "ares-v148/", "ares/"),
    ("https://www.python.org/ftp/python/3.15.2/python-3.15.2-embed-amd64.zip",
     "python-3.15.2-embed-amd64.zip", "d012f3aa29cf07436dae8aea1fec0fd195c2612a0b059b1f915ae0afb9ad1f62",
     "", "python/"),
]
ROMS = [("build/net/view1/sm64-splitscreen-online.z64", "roms/player1.z64"),
        ("build/net/view2/sm64-splitscreen-online.z64", "roms/player2.z64")]
ROM_INPUTS = ["src", "Makefile", "tools/patch_rom.py"]  # a ROM older than these is stale
TOOLS = ["tools/netplay.py", "tools/ares_link.py", "tools/ares_gdb.py"]

# Ares pauses the game while its window is in the background unless Input/Defocus is Allow, and the
# player is in the other window when pasting the code.
LAUNCHER = r"""@echo off
rem Player {n}'s side of an online game: starts Ares with the player {n} ROM and its debug server, then
rem tools\netplay.py, which shows this computer's code and asks for the other player's.
rem Options go to netplay.py, for example: "Player {n}.bat" --peer 100.101.102.103:46464
cd /d "%~dp0"
start "" "%~dp0ares\ares.exe" --setting DebugServer/Enabled=true --setting DebugServer/Port=9123 --setting Input/Defocus=Allow "%~dp0roms\player{n}.z64"
"%~dp0python\python.exe" "%~dp0tools\netplay.py" %*
pause
"""

README = """SM64 Splitscreen Online, for Windows

Everything is in this folder: Ares v148, a portable Python 3.15, both players' ROMs and the netplay
program (tools\\netplay.py). Nothing to install.

1. If the zip was downloaded (from a browser, Discord...), right-click it, Properties, tick Unblock,
   OK. Then extract all of it.
2. Double-click "Player 2.bat" ("Player 1.bat" if this computer is player 1). Ares opens and waits on
   a black screen, and a second window shows this computer's code.
3. The first time: check your controller in Ares (Settings, Input, controller port 1) while it waits.
4. Send your code to the other player and paste theirs into the window (Ctrl+V). Both games start
   when both computers are in.

- Windows Firewall asks about Python on the first run: allow it.
- If the codes don't connect: install Tailscale on both computers, then run this from a Command
  Prompt in this folder, with the other computer's Tailscale address:
  "Player 2.bat" --peer 100.101.102.103:46464
"""


def entry(name, date_time):
    info = zipfile.ZipInfo(name, date_time)
    info.external_attr = 0o644 << 16  # unzip on macOS or Linux would otherwise make it unreadable
    return info


def crlf(text):
    return text.replace("\n", "\r\n").encode()


def fetch(url, name, sha256):
    path = os.path.join(DOWNLOADS, name)
    if not os.path.exists(path):
        print(f"Downloading {url}")
        os.makedirs(DOWNLOADS, exist_ok=True)
        urllib.request.urlretrieve(url, path + ".part")
        os.replace(path + ".part", path)
    with open(path, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    if digest != sha256:
        sys.exit(f"{path}: SHA-256 {digest}, expected {sha256}. Delete it to download it again.")
    return path


def newest(path):
    if os.path.isfile(path):
        return os.path.getmtime(path)
    return max(os.path.getmtime(os.path.join(d, f)) for d, _, files in os.walk(path) for f in files)


def main():
    output = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "sm64-splitscreen-online-windows.zip")
    inputs = max(newest(os.path.join(ROOT, p)) for p in ROM_INPUTS)
    for rom, _ in ROMS:
        path = os.path.join(ROOT, rom)
        if not os.path.exists(path) or os.path.getmtime(path) < inputs:
            sys.exit(f"{rom} is missing or older than the source: build it (make NET=1 VIEW=1, make NET=1 VIEW=2).")
    downloaded = [(fetch(url, name, sha256), inside, to) for url, name, sha256, inside, to in DOWNLOADED]

    now = time.localtime()[:6]
    with zipfile.ZipFile(output + ".part", "w", zipfile.ZIP_DEFLATED) as out:
        for n in ("1", "2"):
            out.writestr(entry(f"{FOLDER}/Player {n}.bat", now), crlf(LAUNCHER.replace("{n}", n)),
                         zipfile.ZIP_DEFLATED)
        out.writestr(entry(f"{FOLDER}/README.txt", now), crlf(README), zipfile.ZIP_DEFLATED)
        for rom, name in ROMS:
            out.write(os.path.join(ROOT, rom), f"{FOLDER}/{name}")
        for tool in TOOLS:
            out.write(os.path.join(ROOT, tool), f"{FOLDER}/{tool}")
        for path, inside, to in downloaded:
            with zipfile.ZipFile(path) as source:
                for info in source.infolist():
                    if info.is_dir() or not info.filename.startswith(inside):
                        continue
                    name = f"{FOLDER}/{to}{info.filename[len(inside):]}"
                    out.writestr(entry(name, info.date_time), source.read(info), zipfile.ZIP_DEFLATED)
    os.replace(output + ".part", output)
    print(f"{output}: {os.path.getsize(output) / 2**20:.0f} MiB")


if __name__ == "__main__":
    main()
