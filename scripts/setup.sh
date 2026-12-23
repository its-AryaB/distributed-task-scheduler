#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"

echo "── Setting up Distributed Task Scheduler ──"

# 1. Configure & build.
echo "→ Configuring CMake ..."
cmake -S "$PROJECT_ROOT" -B "$PROJECT_ROOT/build" \
    -DCMAKE_BUILD_TYPE=Debug \
    -DBUILD_TESTS=ON

echo "→ Building ..."
cmake --build "$PROJECT_ROOT/build" --parallel "$(sysctl -n hw.ncpu 2>/dev/null || nproc)"

echo "── Build complete ──"
