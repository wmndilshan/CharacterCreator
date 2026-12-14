#!/usr/bin/env bash
# build + run the CLO3D Atelier garment exporter (clo3d sources are read-only).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CLO=$(cd "$ROOT/../clo3d" && pwd)
mkdir -p "$ROOT/app/build/tools" "$ROOT/assets/garments"
g++ -std=c++20 -O2 -march=native -fopenmp -I"$CLO/cpp" -I"$ROOT/app/third_party" -o "$ROOT/app/build/tools/clo3d_garment_export" "$ROOT/app/tools/garment_library_export.cpp"
"$ROOT/app/build/tools/clo3d_garment_export" "$CLO/data" "$ROOT/assets/garments" "$@"
