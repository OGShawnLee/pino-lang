#!/usr/bin/env bash
# PINO_BIN points to a native Stage 1. Build and stage the current Stage 2.
set -euo pipefail
exec </dev/null
repo=$(cd "$(dirname "$0")/../.." && pwd)
case $(uname -s) in
  Linux) os=linux; cc=gcc ;;
  Darwin) os=macos; cc=clang ;;
  *) echo "Expected Linux or macOS" >&2; exit 2 ;;
esac
case $(uname -m) in
  x86_64|amd64) arch=x64 ;;
  aarch64|arm64) arch=arm64 ;;
  *) echo "Unsupported architecture" >&2; exit 2 ;;
esac
target="$os-$arch"
name="pino-selfhost-$target"
output=.
while (( $# )); do
  case $1 in
    --output-dir) output=$2 ;;
    --cc) cc=$2 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
  shift 2
done
case $cc in gcc|clang) ;; *) echo 'Expected gcc or clang' >&2; exit 2 ;; esac
bootstrap=${PINO_BIN:-$repo/stage1.exe}
if [[ $bootstrap != /* ]]; then bootstrap="$PWD/$bootstrap"; fi
[[ -x $bootstrap ]] || { echo "Missing Stage 1: $bootstrap" >&2; exit 1; }
mkdir -p "$output"
output=$(cd "$output" && pwd)
cd "$repo"
work=$(mktemp -d "${TMPDIR:-/tmp}/pino-package.XXXXXX")
trap 'rm -rf "$work"' EXIT
stage="$work/$name"
mkdir -p "$stage/runtime-re"
"$bootstrap" build self-host/main.pino --cc "$cc" --opt high --unity -o "$stage/pino"
cp runtime-re/*.{c,h,def} "$stage/runtime-re/"
for dir in runtime-re/*/; do
  if [[ $dir != runtime-re/tests/ ]]; then cp -R "$dir" "$stage/runtime-re/$(basename "$dir")"; fi
done
cp -R stdlib LICENSE THIRD_PARTY_NOTICES.md "$stage/"
find "$stage" -type f \( -name .DS_Store -o -name '*.tmp' -o -name '*~' \) -delete
test ! -e "$stage/runtime-re/tests"
for file in str/str_ryu.inc tls/tls_win32.inc numeric/half.inc; do
  test -s "$stage/runtime-re/$file"
done

sha() {
  if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi
}
version=$("$stage/pino" version)
[[ $version =~ ^pino\ ([0-9A-Za-z.+-]+)\ \(self-host\)$ ]]
version=${BASH_REMATCH[1]}
commit=$(git rev-parse HEAD)
binary=$(sha "$stage/pino")
runtime=$(find "$stage/runtime-re" -type f | wc -l)
modules=$(find "$stage/stdlib" -mindepth 1 -maxdepth 1 -type d | wc -l)
files=$(find "$stage" -type f | wc -l)
(( runtime > 0 && modules > 0 ))
cat > "$stage/kit-manifest.json" <<EOF
{"schemaVersion":1,"version":"$version","commit":"$commit","target":"$target","compiler":"$cc","binarySha256":"${binary%% *}","runtimeFiles":$((runtime)),"stdlibModules":$((modules)),"fileCount":$((files+1))}
EOF

flags=(-C "$work")
if tar --version | grep -q 'GNU tar'; then
  flags+=(--sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner)
fi
export COPYFILE_DISABLE=1
tar "${flags[@]}" -cf - "$name" | gzip -n > "$work/kit.tar.gz"
cd "$output"
mv "$work/kit.tar.gz" "$name.tar.gz"
sha "$name.tar.gz" > "$name.tar.gz.sha256"
echo "Packaged $output/$name.tar.gz"
