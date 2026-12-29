#!/bin/sh
# Linux and macOS. Requires Python 3 for JSON and ZIP, curl on cache misses.
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
pin=$here/manifest.json
out=$HOME/.pino/cache/sqlite
cache=$HOME/.pino/cache/vendor
archive=
probe=yes
while [ "$#" -gt 0 ]; do
    case $1 in
        --out-dir) out=$2; shift 2 ;;
        --cache-dir) cache=$2; shift 2 ;;
        --archive-path) archive=$2; shift 2 ;;
        --skip-probe) probe=no; shift ;;
        *) echo "Unknown argument: $1" >&2; exit 2 ;;
    esac
done
cc=${CC:-cc}
ar=${AR:-ar}
work=$(mktemp -d "${TMPDIR:-/tmp}/pino-sqlite.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' INT TERM HUP

sha256() {
    if command -v sha256sum >/dev/null; then
        result=$(sha256sum < "$1")
    else
        result=$(shasum -a 256 < "$1")
    fi
    printf '%s\n' "${result%% *}"
}

field() {
    python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$pin" "$1"
}

url=$(field url)
name=${url##*/}
zip=$work/source.zip
download=no
if [ -n "$archive" ]; then
    cp "$archive" "$zip"
elif [ -f "$cache/$name" ]; then
    cp "$cache/$name" "$zip"
else
    curl -fsSL --proto '=https' "$url" -o "$zip"
    download=yes
fi
expected=$(field sha256)
if [ "$(sha256 "$zip")" != "$expected" ]; then
    echo "SHA-256 mismatch for $name" >&2
    exit 1
fi
if [ "$download" = yes ]; then
    mkdir -p "$cache"
    cp "$zip" "$cache/$name"
fi

python3 - "$pin" "$work" <<'PY'
import json, pathlib, re, sys, zipfile
pin = json.load(open(sys.argv[1]))
work = pathlib.Path(sys.argv[2])
stem = pathlib.Path(pin["url"]).stem
with zipfile.ZipFile(work / "source.zip") as z:
    for name in ("sqlite3.c", "sqlite3.h"):
        (work / name).write_bytes(z.read(stem + "/" + name))
header = (work / "sqlite3.h").read_text(encoding="utf-8")
for key in ("version", "version_number", "source_id"):
    match = re.search(r"^#define SQLITE_" + key.upper() + r"\s+(.+)$", header, re.M)
    if not match or json.loads(match[1]) != pin[key]:
        sys.exit("Mismatched SQLite " + key)
(work / "defines").write_bytes("".join("-D" + d + "\n" for d in pin["compile_defines"]).encode())
PY

set -- -O2 -fno-lto -fPIC
while IFS= read -r define; do
    set -- "$@" "$define"
done < "$work/defines"
"$cc" "$@" -c "$work/sqlite3.c" -o "$work/sqlite3.o"
lib=libpino_sqlite3.a
"$ar" rcs "$work/$lib" "$work/sqlite3.o"
if [ "$probe" = yes ]; then
    "$cc" -std=c99 -pedantic-errors -Wall -Wextra -Werror -DPROBE_STATIC \
        -I"$work" "$here/probe.c" "$work/$lib" -lpthread -lm -o "$work/probe"
    (cd "$work" && ./probe)
fi

target=$("$cc" -dumpmachine)
compiler=$("$cc" --version)
libhash=$(sha256 "$work/$lib")
headerhash=$(sha256 "$work/sqlite3.h")
python3 - "$pin" "$target" "$compiler" "$probe" "$libhash" "$headerhash" "$@" \
    > "$work/build-manifest.json" <<'PY'
import json, sys
_, pin, target, compiler, probe, lib, header, *flags = sys.argv
print(json.dumps(dict(
    source=json.load(open(pin)), target=target, compiler=compiler.splitlines()[0],
    flags=flags, system_libs=["-lpthread", "-lm"], probed=probe == "yes",
    artifacts={"libpino_sqlite3.a": lib, "sqlite3.h": header}
), indent=2))
PY
mkdir -p "$out"
cp "$work/$lib" "$work/sqlite3.h" "$work/build-manifest.json" "$out/"
