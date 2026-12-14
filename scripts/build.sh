#!/usr/bin/env bash
# Configure and build the editor (app/build/bin/character-creator) plus the native tests.
# The main translation unit needs ~2.5 GB of RAM to compile; on machines with little memory the build runs memory-capped
# (pipeline/safe_run.sh) so it can never push the desktop into swap. JOBS defaults to 1 below 12 GB of RAM.
# usage: scripts/build.sh [extra make targets]      env: JOBS=<n>, BUILD_TYPE=Release|Debug
set -euo pipefail
cd "$(dirname "$0")/.."
mem_gb=$(awk '/MemTotal/ {print int($2/1048576)}' /proc/meminfo)
JOBS=${JOBS:-$([ "$mem_gb" -ge 12 ] && nproc || echo 1)}
cmake -S app -B app/build -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-Release}"
if [ "$mem_gb" -lt 12 ] && command -v systemd-run >/dev/null; then
  FB_MEM_MAX=${FB_MEM_MAX:-3500M} pipeline/safe_run.sh cmake --build app/build -j "$JOBS" -- "$@"
else
  cmake --build app/build -j "$JOBS" -- "$@"
fi
echo "Built: app/build/bin/character-creator"
