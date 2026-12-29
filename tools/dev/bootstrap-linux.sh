#!/usr/bin/env bash
set -euo pipefail

if [[ "${1:-}" != "--install" || $# != 1 ]]; then
  echo "Usage: bash tools/dev/bootstrap-linux.sh --install" >&2
  echo "Installs system packages; use only on an isolated Ubuntu x64 host or with explicit permission." >&2
  exit 2
fi
if [[ "$(uname -s)" != Linux || "$(uname -m)" != x86_64 ]]; then
  echo "Bootstrap requires Ubuntu Linux x64." >&2
  exit 1
fi
source /etc/os-release
if [[ "$ID" != ubuntu ]]; then
  echo "Bootstrap requires Ubuntu; install the README prerequisites manually on other distributions." >&2
  exit 1
fi

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
version="$(cat "$root/tools/dev/buck2-version")"
sudo apt-get update
sudo apt-get install --no-install-recommends -y \
  clang libclang-rt-dev lld llvm python3 pkg-config qt6-base-dev qt6-base-dev-tools \
  unzip zstd curl ca-certificates

bin="$HOME/.local/bin"
mkdir -p "$bin"
if [[ ! -x "$bin/buck2" || ! -f "$bin/pluteus-buck2-version" ||
      "$(cat "$bin/pluteus-buck2-version")" != "$version" ]]; then
  archive="$(mktemp)"
  executable="$(mktemp "$bin/pluteus-buck2.XXXXXX")"
  trap 'rm -f "$archive" "$executable"' EXIT
  curl -fsSL --retry 3 \
    "https://github.com/meta/buck2/releases/download/$version/buck2-x86_64-unknown-linux-gnu.zst" \
    -o "$archive"
  expected="$(awk '$2 == "buck2-x86_64-unknown-linux-gnu.zst" { print $1 }' "$root/tools/dev/buck2.sha256")"
  printf '%s  %s\n' "$expected" "$archive" | sha256sum --check
  zstd -d -f "$archive" -o "$executable"
  chmod +x "$executable"
  "$executable" --version
  mv "$executable" "$bin/buck2"
  printf '%s\n' "$version" > "$bin/pluteus-buck2-version"
fi
if [[ -n "${GITHUB_PATH:-}" ]]; then
  printf '%s\n' "$bin" >> "$GITHUB_PATH"
fi
echo "Installed prerequisites. Add $bin to PATH and run python3 tools/dev/check.py qt."
