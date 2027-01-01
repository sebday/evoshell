#!/usr/bin/env bash
set -euo pipefail
WEB="$(cd "$(dirname "$0")/.." && pwd)"
ROOT="$(cd "${WEB}/.." && pwd)"

BLOOD="${BLOOD:-$HOME/.blood/bin/blood}"
unset BLOOD_CC
mkdir -p "${WEB}/.build"

echo "Building EvoShell WASM island..."
(
  cd "${ROOT}"
  "$BLOOD" build evoshell_web.bw_call -o "${WEB}/.build/evoshell-web.wasm" --emit cdylib --target wasm32-unknown-unknown --opt 3 --lto full
)

echo "Building evoshell.dev SSG..."
(
  cd "${ROOT}"
  "$BLOOD" build evoshell_site.main -o "${WEB}/.build/evoshell-site" --release
)

echo "Generating static site -> dist/..."
cd "${WEB}"
rm -rf dist
./.build/evoshell-site .
python3 tools/cachebust_runtime.py
