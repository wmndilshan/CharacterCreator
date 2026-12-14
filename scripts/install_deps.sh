#!/usr/bin/env bash
# Install everything needed to build and run Character Creator on Ubuntu/Debian:
# system build dependencies, a Python virtual environment (.venv) for the pipeline, and the AI agent's Node packages.
# usage: scripts/install_deps.sh [--no-apt] [--no-python] [--no-agent]
set -euo pipefail
cd "$(dirname "$0")/.."
APT=1; PY=1; AGENT=1
for a in "$@"; do
  case "$a" in
    --no-apt) APT=0 ;; --no-python) PY=0 ;; --no-agent) AGENT=0 ;;
    *) echo "unknown option $a" >&2; exit 2 ;;
  esac
done
if [ "$APT" = 1 ]; then
  sudo apt-get update
  sudo apt-get install -y build-essential cmake pkg-config \
    libglfw3-dev libglew-dev libglm-dev libx11-dev libgl1-mesa-dev \
    python3 python3-venv python3-pip
fi
if [ "$PY" = 1 ]; then
  python3 -m venv .venv
  .venv/bin/pip install --upgrade pip
  .venv/bin/pip install -r pipeline/requirements.txt
fi
if [ "$AGENT" = 1 ]; then
  if command -v npm >/dev/null; then
    (cd agent && npm ci && npm run build)
  else
    echo "Node.js 20+ not found: install it (https://nodejs.org or nvm) to use the AI assistant" >&2
  fi
fi
echo "Dependencies ready. Next: scripts/build.sh, then fetch the assets described in assets/README.md."
