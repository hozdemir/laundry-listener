#!/usr/bin/env bash
# Builds and runs every host test. Exits non-zero on the first failure.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
build="$root/tests/build"
core="$root/firmware/components/beep_detector"
python="${PYTHON:-$root/.venv/bin/python}"
mkdir -p "$build"

echo "== C++ core (test_core)"
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -I"$core" \
  -DRECORDINGS_DIR="\"$root/tests/recordings\"" \
  "$root/tests/test_core.cpp" "$core/beep_core.cpp" -o "$build/test_core"
"$build/test_core"

echo "== beep_analyze.py"
"$python" "$root/tests/test_beep_analyze.py"

echo "== all tests passed"
