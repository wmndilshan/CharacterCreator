#!/usr/bin/env bash
# Start Character Creator from the repository root (relative asset paths resolve from there).
# usage: scripts/run.sh [editor options]     e.g. scripts/run.sh --obj artifacts/photo_builds/studio_photo/head.obj --body
set -euo pipefail
cd "$(dirname "$0")/.."
exec app/build/bin/character-creator "$@"
