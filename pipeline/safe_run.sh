#!/usr/bin/env bash
# Run a heavy step (scan wrap / bake / render / photo build / compile) without freezing the desktop.
# On machines with little RAM and swap, a job that outgrows memory pushes the whole OS into swap thrash. The step runs
# in its own cgroup scope with a hard memory cap and NO swap, so if it outgrows the cap the kernel OOM-kills only that
# step (exit 137) instead of stalling the desktop. Low CPU / IO priority and
# 2 BLAS threads keep the editor and IDE responsive.
# usage: FB_MEM_MAX=2600M pipeline/safe_run.sh python3 pipeline/scan_detail_bake.py ...
set -u
MEM="${FB_MEM_MAX:-2600M}"
avail=$(awk '/MemAvailable/ {print int($2/1024)}' /proc/meminfo)
need=$(numfmt --from=iec "${MEM}" | awk '{print int($1/1048576)}')
if [ "$avail" -lt $((need + 800)) ]; then
  echo "[safe_run] only ${avail} MB available, need ${need} MB + 800 MB headroom: close the app / other jobs first" >&2
  exit 75
fi
export OMP_NUM_THREADS=2 OPENBLAS_NUM_THREADS=2 MKL_NUM_THREADS=2
exec systemd-run --user --scope --quiet -p MemoryMax="$MEM" -p MemorySwapMax=0 \
  nice -n 15 ionice -c3 "$@"
