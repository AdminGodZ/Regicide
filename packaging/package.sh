#!/usr/bin/env bash
# Packs the release files from the built programs: the last job of .github/workflows/release.yml, also run by hand.
#   packaging/package.sh BIN_DIR OUT_DIR
# BIN_DIR holds the build jobs' artifacts: program-windows-x64/{regicide.exe,libregicide_cb.dll},
# program-linux-x64/{regicide,MIN_OS.txt} and, when built, program-macos-arm64/{regicide,MIN_OS.txt}; MIN_OS.txt names the oldest
# system the program runs on ("glibc 2.38", "macOS 15.0"), as the build job read it from the program. OUT_DIR receives
#   regicide-<version>-windows-checkerboard.zip  Regicide64.dll, LICENSE.txt, README.txt
#   regicide-<version>-windows-x64.zip           regicide.exe, LICENSE.txt, README.txt
#   regicide-<version>-linux-x64.tar.gz          regicide, LICENSE, README.txt
#   regicide-<version>-macos-arm64.tar.gz        regicide, LICENSE, README.txt
#   SHA256SUMS.txt
# each archive with one top folder of its own name. The version and the bench signature come from CMakeLists.txt;
# file dates are the commit's (SOURCE_DATE_EPOCH, default: the last commit), so the archives are reproducible.
set -euo pipefail
shopt -u patsub_replacement 2> /dev/null || true   # bash 5.2: "&" in ${t//x/y} replacements stays literal
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=$(cd "$1" && pwd)
mkdir -p "$2"; OUT=$(cd "$2" && pwd)

V=$(sed -n 's/^project(Regicide VERSION \([0-9][0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")
BENCH=$(sed -n 's/^set(REGICIDE_BENCH_SIGNATURE \([0-9]*\))/\1/p' "$ROOT/CMakeLists.txt")
[ -n "$V" ] && [ -n "$BENCH" ] || { echo "version or bench signature not found in CMakeLists.txt" >&2; exit 1; }
EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$ROOT" log -1 --format=%ct)}

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT

# fill TEMPLATE PLATFORM RUN REQUIRES NOTE: the README template with its placeholders replaced.
fill() {
    local t
    t=$(cat "$ROOT/packaging/$1")
    t=${t//@VERSION@/$V}; t=${t//@BENCH@/$BENCH}; t=${t//@PLATFORM@/$2}; t=${t//@RUN@/$3}
    t=${t//@REQUIRES@/$4}; t=${t//@NOTE@/$5}
    printf '%s\n' "$t"
}
crlf() { sed 's/\r*$/\r/'; }   # text files in the Windows archives
# pack NAME FORMAT: archive the staged folder NAME as zip or tar.gz.
pack() {
    find "$STAGE/$1" -exec touch -h -d "@$EPOCH" {} +
    rm -f "$OUT/$1.$2"
    if [ "$2" = zip ]; then
        python3 - "$STAGE" "$1" "$OUT/$1.zip" "$EPOCH" <<'PY'
import os, sys, time, zipfile
stage, name, out, epoch = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
with zipfile.ZipFile(out, 'w') as z:
    for root, dirs, files in os.walk(os.path.join(stage, name)):
        dirs.sort()
        for f in sorted(files):
            path = os.path.join(root, f)
            info = zipfile.ZipInfo(os.path.relpath(path, stage), time.gmtime(epoch)[:6])
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            with open(path, 'rb') as data:
                z.writestr(info, data.read(), compresslevel=9)
PY
    else
        # Python's tarfile rather than GNU tar's --sort/--mtime, so this also runs on a Mac (bsdtar).
        python3 - "$STAGE" "$1" "$OUT/$1.tar.gz" "$EPOCH" <<'PY'
import gzip, os, sys, tarfile
stage, name, out, epoch = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
def norm(t):
    t.uid = t.gid = 0; t.uname = t.gname = ""; t.mtime = epoch
    return t
with open(out, 'wb') as raw, gzip.GzipFile(fileobj=raw, mode='wb', compresslevel=9, mtime=0, filename='') as gz, \
        tarfile.open(fileobj=gz, mode='w', format=tarfile.GNU_FORMAT) as tar:
    for root, dirs, files in os.walk(os.path.join(stage, name)):
        dirs.sort()
        tar.add(root, arcname=os.path.relpath(root, stage), recursive=False, filter=norm)
        for f in sorted(files):
            path = os.path.join(root, f)
            tar.add(path, arcname=os.path.relpath(path, stage), filter=norm)
PY
    fi
    echo "$OUT/$1.$2"
}
need() { [ -s "$1" ] || { echo "missing $1" >&2; exit 1; }; }

X86_REQ="A processor with AVX2 (x86-64-v3): Intel Core from Haswell (2013) on, AMD from Excavator (2015) and Zen on."

# CheckerBoard plug-in
N=regicide-$V-windows-checkerboard
need "$BIN/program-windows-x64/libregicide_cb.dll"
mkdir -p "$STAGE/$N"
cp "$BIN/program-windows-x64/libregicide_cb.dll" "$STAGE/$N/Regicide64.dll"
crlf < "$ROOT/LICENSE" > "$STAGE/$N/LICENSE.txt"
fill README-checkerboard.txt "" "" "" "" | crlf > "$STAGE/$N/README.txt"
pack "$N" zip

# Terminal program, Windows
N=regicide-$V-windows-x64
need "$BIN/program-windows-x64/regicide.exe"
mkdir -p "$STAGE/$N"
cp "$BIN/program-windows-x64/regicide.exe" "$STAGE/$N/"
crlf < "$ROOT/LICENSE" > "$STAGE/$N/LICENSE.txt"
fill README-terminal.txt "Windows, x86-64" "regicide.exe" "64-bit Windows 10 or 11.
$X86_REQ" "" \
    | crlf > "$STAGE/$N/README.txt"
pack "$N" zip

# Terminal program, Linux
N=regicide-$V-linux-x64
need "$BIN/program-linux-x64/regicide"; need "$BIN/program-linux-x64/MIN_OS.txt"
mkdir -p "$STAGE/$N"
install -m 755 "$BIN/program-linux-x64/regicide" "$STAGE/$N/regicide"
install -m 644 "$ROOT/LICENSE" "$STAGE/$N/LICENSE"
fill README-terminal.txt "Linux, x86-64" "./regicide" \
    "64-bit Linux with $(cat "$BIN/program-linux-x64/MIN_OS.txt") or later (the C library).
$X86_REQ" "" \
    > "$STAGE/$N/README.txt"
pack "$N" tar.gz

# Terminal program, macOS: built by hand on a Mac (see .github/workflows/release.yml), so it may be missing here.
N=regicide-$V-macos-arm64
if [ -s "$BIN/program-macos-arm64/regicide" ]; then
need "$BIN/program-macos-arm64/MIN_OS.txt"
mkdir -p "$STAGE/$N"
install -m 755 "$BIN/program-macos-arm64/regicide" "$STAGE/$N/regicide"
install -m 644 "$ROOT/LICENSE" "$STAGE/$N/LICENSE"
fill README-terminal.txt "macOS, Apple silicon" "./regicide" \
    "A Mac with Apple silicon (M1 or later) and $(cat "$BIN/program-macos-arm64/MIN_OS.txt") or later." \
    "
The program is not signed by Apple, so macOS refuses to open it the first time. Allow it once with

  xattr -d com.apple.quarantine regicide

or under System Settings, Privacy & Security, \"Open Anyway\".
" > "$STAGE/$N/README.txt"
pack "$N" tar.gz
else
    echo "no program-macos-arm64 in $BIN: no macOS archive"
fi

(cd "$OUT" && sha256sum regicide-"$V"-*.zip regicide-"$V"-*.tar.gz > SHA256SUMS.txt)
cat "$OUT/SHA256SUMS.txt"
