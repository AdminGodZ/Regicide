#!/usr/bin/env python3
"""Prepare Checkers System Tal for Windows CheckerBoard matches, or build its optional six-piece tables."""

import argparse
import hashlib
import itertools
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import urllib.request
import zipfile


PROJECT = "https://github.com/Chris-Whittington-Chess/Checkers-System-Tal"
VERSION = "v1.0.0"
COMMIT = "8836208af608d17f51e35730c4396d8771a39c7f"
RELEASE = f"{PROJECT}/releases/download/{VERSION}/Checkers-System-Tal-1.0-win64.zip"
ARCHIVE_SHA256 = "273d53330abcd317369ac75b7b49751f401bb84c66b55aafbd1d170c5c1ff5be"
FILES = ("cstal64.dll", "cstal/rcheck.exe", "cstal/data/nnue.bin", "cstal/data/book.bin", "cstal/data/egdb5.bin")
SIX = "cstal/data/egdb6d.bin"


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as src:
        for block in iter(lambda: src.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def check_six(path):
    # Upstream's RCEG directory stores one orientation of each material class. A DLL readback
    # alone is insufficient: it reports six pieces whenever a non-empty table path is set.
    expected = set()
    for bm, bk, wm, wk in itertools.product(range(7), repeat=4):
        b, w = bm + bk, wm + wk
        if b and w and b + w <= 6 and (b, bm) >= (w, wm):
            expected.add((bm, bk, wm, wk))
    with path.open("rb") as src:
        if src.read(16) != struct.pack("<4sIII", b"RCEG", 1, len(expected), 4096):
            raise ValueError("expected a complete six-piece Tal table")
        blocks = 0
        for _ in range(len(expected)):
            bm, bk, wm, wk, kind, first, count = struct.unpack("<5B3xII", src.read(16))
            signature = (bm, bk, wm, wk)
            if signature not in expected or kind != 0 or first != blocks or not count:
                raise ValueError("invalid Tal distance table directory")
            expected.remove(signature)
            blocks += count
        src.seek(4 * blocks, 1)
        end, = struct.unpack("<I", src.read(4))
        if src.tell() + end != path.stat().st_size:
            raise ValueError("incomplete Tal block data")


def tables(args):
    work = args.directory.resolve()
    work.mkdir(parents=True)
    src, data, builder = work / "source", work / "egdb-data6", work / "egdb_build"
    subprocess.run(["git", "clone", "--depth", "1", "--branch", VERSION, PROJECT + ".git", src], check=True)
    if subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=src, text=True).strip() != COMMIT:
        raise ValueError("Tal source revision does not match the pinned release")
    # Only build the offline table generator. The playing engine comes from the official Windows ZIP.
    subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O3", "-pthread", "-march=x86-64-v3",
                    "host/egdb_build.cpp", "src/engine/board.cpp", "src/engine/egdb_index.cpp", "-o", builder],
                   cwd=src, check=True)
    data.mkdir()
    env = dict(os.environ, EGDB_THREADS=str(args.threads))
    subprocess.run([builder, "6", data], env=env, check=True)
    subprocess.run([builder, "prep", "6", "6", data], env=env, check=True)
    output = work / "egdb6d.bin"
    subprocess.run([sys.executable, "tools/egdb_pack.py", data, output], cwd=src, check=True)
    check_six(output)
    print(digest(output), output)


def prepare(args):
    dest = args.directory.resolve()
    if dest.exists():
        raise ValueError(f"choose a fresh directory, already exists: {dest}")
    if args.six:
        check_six(args.six)
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
        archive = args.archive
        if not archive:
            archive = Path(temp) / "tal.zip"
            with urllib.request.urlopen(RELEASE, timeout=90) as src, archive.open("wb") as out:
                shutil.copyfileobj(src, out)
        if digest(archive) != ARCHIVE_SHA256:
            raise ValueError("Tal release ZIP checksum mismatch")
        unpack = Path(temp) / "unpacked"
        with zipfile.ZipFile(archive) as src:
            src.extractall(unpack)
        dll, = unpack.rglob("cstal64.dll")
        folder = dll.parent
        for name in FILES:
            if not (folder / name).is_file() or not (folder / name).stat().st_size:
                raise ValueError(f"missing Tal release file: {name}")
        if args.six:
            shutil.copyfile(args.six, folder / SIX)
        paths = sorted(p for p in folder.rglob("*") if p.is_file() and p.name.lower() != "cstal.ini")
        with (folder / "SHA256SUMS").open("w", encoding="utf-8", newline="\n") as out:
            for p in paths:
                print(digest(p), p.relative_to(folder).as_posix(), sep="  ", file=out)
        folder.rename(dest)
    print(f"Checkers System Tal {VERSION}, {6 if args.six else 5} pieces: {dest / 'cstal64.dll'}")


def windows_path(path):
    return subprocess.check_output(["wslpath", "-w", path.resolve(strict=True)], text=True).strip()


def preflight(host, engine, settings, expected, output):
    # Tal can return success together with an explanatory message for an invalid setting.
    # Read back the actual values before starting the timed processes.
    commands = settings + list(expected)
    dialog = "".join(f"cmd {cmd}\n" for cmd in commands) + "quit\n"
    result = subprocess.run([host, engine], input=dialog, text=True, capture_output=True, timeout=90)
    output.write_text(dialog + result.stdout + result.stderr, encoding="utf-8")
    result.check_returncode()
    replies = [line for line in result.stdout.splitlines() if line.startswith("reply ")]
    if len(replies) != len(commands) or "ready" not in result.stdout.splitlines():
        raise ValueError(f"invalid cbhost preflight, see {output}")
    for cmd, reply in zip(commands, replies):
        if not (reply == "reply 1" or reply.startswith("reply 1 ")):
            raise ValueError(f"{engine} rejected {cmd}: {reply}")
        if cmd in expected and reply[7:].strip() != expected[cmd]:
            raise ValueError(f"{engine} returned {reply} for {cmd}, expected {expected[cmd]}")


def match(args):
    directory = args.directory.resolve(strict=True)
    six = (directory / SIX).exists()
    if six:
        check_six(directory / SIX)
    listed = {}
    for line in (directory / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
        checksum, name = line.split("  ", 1)
        listed[name] = checksum
    for name in FILES + ((SIX,) if six else ()):
        if listed.get(name) != digest(directory / name):
            raise ValueError(f"missing or changed Tal file: {name}")
    if six != (SIX in listed):
        raise ValueError("Tal table coverage differs from the prepared directory")
    host = str(args.host.resolve(strict=True))
    regicide = windows_path(args.regicide)
    tal = windows_path(directory / "cstal64.dll")
    if any('"' in p for p in (host, regicide, tal)):
        raise ValueError("engine paths cannot contain double quotes")
    settings_a = ["set hashsize 128", "set threads 1", "set book 3", f"set dbpath {windows_path(args.db)}"]
    settings_b = ["set hashsize 128", "set threads 1", "set book 1", "set enable_wld 1"]
    if args.book:
        settings_a.append(f"set bookfile {windows_path(args.book)}")
    shared = {"get hashsize": "128", "get threads": "1", "get gametype": "21"}
    args.out.mkdir(parents=True)
    preflight(host, regicide, settings_a, {**shared, "get book": "3", "get dbpieces": "8"},
              args.out / "regicide-preflight.txt")
    preflight(host, tal, settings_b, {**shared, "name": "Checkers System Tal 1.0", "get book": "1",
              "get enable_wld": "1", "get max_dbpieces": "6" if six else "5",
              "get dbfile": "data/egdb6d.bin" if six else ""}, args.out / "tal-preflight.txt")
    cmd = [str(args.runner.resolve(strict=True)), "-a", f'exec:"{host}" "{regicide}"',
           "-b", f'exec:"{host}" "{tal}"', "--openings", args.openings, "--movetime", "0.5", "-c", "1",
           "--pairs-together", "--cb-claims", "--cb-move-limit", "200", "--pdn-comments", "-o", str(args.out)]
    for side, settings in (("a", settings_a), ("b", settings_b)):
        for item in settings:
            cmd.extend(["--option-" + side, item])
    (args.out / "command.txt").write_text(shlex.join(cmd) + "\n", encoding="utf-8")
    shutil.copyfile(directory / "SHA256SUMS", args.out / "tal-sha256.txt")
    os.execv(cmd[0], cmd)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    build = actions.add_parser("tables", help="build six-piece tables on x86-64 Linux or WSL")
    build.add_argument("directory", type=Path, help="new work directory with space for the raw tables")
    build.add_argument("--threads", type=int, default=4)
    install = actions.add_parser("prepare", help="unpack the pinned Windows engine in a private directory")
    install.add_argument("directory", type=Path)
    install.add_argument("--archive", type=Path, help="use an existing copy of the official release ZIP")
    install.add_argument("--six", type=Path, help="use the generated egdb6d.bin alongside the bundled tables")
    play = actions.add_parser("match", help="run Regicide against the prepared Tal DLL from WSL")
    play.add_argument("directory", type=Path)
    play.add_argument("--runner", type=Path, default=Path("build/tools/match"), help="Linux match executable")
    play.add_argument("--host", required=True, type=Path, help="Windows cbhost.exe")
    play.add_argument("--regicide", required=True, type=Path, help="Windows regicide_cb.dll")
    play.add_argument("--db", required=True, type=Path, help="Regicide eight-piece directory")
    play.add_argument("--book", type=Path, help="optional Regicide book for a separate experiment")
    play.add_argument("--openings", default="acf156", help="ACF deck or runner opening file")
    play.add_argument("--out", type=Path, required=True, help="a new match directory")
    args = parser.parse_args()
    if args.action == "tables":
        if args.threads < 1:
            parser.error("--threads must be positive")
        tables(args)
    elif args.action == "match":
        match(args)
    else:
        prepare(args)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, struct.error, subprocess.SubprocessError, zipfile.BadZipFile) as error:
        sys.exit(str(error))
