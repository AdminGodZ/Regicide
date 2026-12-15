#!/usr/bin/env python3
"""Prepare Checkers System Tal for Windows CheckerBoard matches, or build its optional six-piece tables."""

import argparse
import hashlib
import itertools
import os
from pathlib import Path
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
        paths = sorted(p for p in folder.rglob("*") if p.is_file())
        with (folder / "SHA256SUMS").open("w", encoding="utf-8", newline="\n") as out:
            for p in paths:
                print(digest(p), p.relative_to(folder).as_posix(), sep="  ", file=out)
        folder.rename(dest)
    print(f"Checkers System Tal {VERSION}, {6 if args.six else 5} pieces: {dest / 'cstal64.dll'}")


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
    args = parser.parse_args()
    if args.action == "tables":
        if args.threads < 1:
            parser.error("--threads must be positive")
        tables(args)
    else:
        prepare(args)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, struct.error, subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        sys.exit(str(error))
