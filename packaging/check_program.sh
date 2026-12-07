#!/usr/bin/env bash
# Checks the release programs of one build and copies them for packaging (a step of .github/workflows/release.yml).
#   packaging/check_program.sh PLATFORM BUILD_DIR OUT_DIR       PLATFORM: windows-x64, linux-x64 or macos-arm64
# - the terminal program names the version of CMakeLists.txt;
# - the files depend on no runtime library a user may not have: on Windows only system DLLs (KERNEL32, the UCRT's
#   api-ms-win-crt-*), on Linux no libstdc++ or libgcc_s, on macOS only /usr/lib and /System;
# - the oldest system they run on is written to OUT_DIR/MIN_OS.txt (Linux: highest glibc symbol version; macOS: the
#   minimum OS in the load commands), for the README.
set -euo pipefail
P=$1; B=$2; OUT=$3
ROOT=$(cd "$(dirname "$0")/.." && pwd)
V=$(sed -n 's/^project(Regicide VERSION \([0-9][0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")
mkdir -p "$OUT"
fail() { echo "::error::$*" >&2; exit 1; }

case $P in
    windows-x64) EXE=$B/regicide.exe; FILES=("$B/regicide.exe" "$B/libregicide_cb.dll") ;;
    linux-x64 | macos-arm64) EXE=$B/regicide; FILES=("$B/regicide") ;;
    *) fail "unknown platform $P" ;;
esac

banner=$(echo quit | "$EXE" | head -n 1 | tr -d '\r')
echo "$banner"
[ "$banner" = "Regicide $V (type 'help')" ] || fail "banner '$banner', expected Regicide $V"

for f in "${FILES[@]}"; do
    echo "== $f"
    case $P in
    windows-x64)
        llvm-objdump -f "$f" | grep -q 'file format coff-x86-64' || fail "$f is not a 64-bit Windows file"
        deps=$(llvm-objdump -p "$f" | sed -n 's/^ *DLL Name: *//p' | tr -d '\r')
        echo "$deps"
        bad=$(echo "$deps" | grep -viE '^(kernel32|user32|advapi32|shell32|ole32|ws2_32|bcrypt|ntdll)\.dll$|^api-ms-win-' || true)
        [ -z "$bad" ] || fail "$f imports non-system DLLs: $bad" ;;
    linux-x64)
        ldd "$f"
        ! ldd "$f" | grep -E 'libstdc\+\+|libgcc_s|libc\+\+|not found' || fail "$f needs a C++ runtime library"
        glibc=$(objdump -T "$f" | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -n 1)
        echo "glibc $glibc" > "$OUT/MIN_OS.txt" ;;
    macos-arm64)
        otool -L "$f"
        bad=$(otool -L "$f" | tail -n +2 | awk '{print $1}' | grep -vE '^(/usr/lib/|/System/)' || true)
        [ -z "$bad" ] || fail "$f links libraries outside the system: $bad"
        lipo -archs "$f" | grep -qx arm64 || fail "$f is not an arm64 program"
        minos=$(otool -l "$f" | awk '/LC_BUILD_VERSION/ {b = 1} b && $1 == "minos" {print $2; exit}')
        [ -n "$minos" ] || fail "no minimum macOS version in $f"
        echo "macOS $minos" > "$OUT/MIN_OS.txt" ;;
    esac
    cp "$f" "$OUT/"
done
[ ! -f "$OUT/MIN_OS.txt" ] || cat "$OUT/MIN_OS.txt"
