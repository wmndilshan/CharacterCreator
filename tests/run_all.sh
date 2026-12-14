#!/usr/bin/env bash
# Regression runner: every GUI suite in sequence (one GPU), with core dumps enabled and the editor's peak RSS and
# exit status recorded per suite -> artifacts/tests/regression/<suite>.log + summary.tsv
set -u
cd "$(dirname "$0")/.."
OUT=${OUT:-artifacts/tests/regression}
mkdir -p "$OUT"
ulimit -c unlimited
: > "$OUT/summary.tsv"
run() {
  local name="$1"; shift
  local t0=$(date +%s)
  # sample the editor's RSS every 2 s while the suite runs
  ( peak=0; while sleep 2; do for p in $(pgrep -f 'app/build/bin/character-creator( |$)'); do r=$(awk '/VmRSS/{print $2}' /proc/$p/status 2>/dev/null); [ -n "$r" ] && [ "$r" -gt "$peak" ] && peak=$r; done; echo "$peak" > "$OUT/$name.peak_rss_kb"; done ) &
  local mon=$!
  timeout 3600 "$@" > "$OUT/$name.log" 2>&1
  local rc=$?
  kill $mon 2>/dev/null
  local res=$(grep -E "^(PASS|FAIL)" "$OUT/$name.log" | tail -1)
  printf "%s\t%s\t%s\t%ss\t%s kB\n" "$name" "$rc" "${res:-no result}" "$(( $(date +%s) - t0 ))" "$(cat "$OUT/$name.peak_rss_kb" 2>/dev/null)" >> "$OUT/summary.tsv"
  pkill -f 'app/build/bin/character-creator( |$)' 2>/dev/null; sleep 2
}
run timeline_math   app/build/bin/timeline_math_test
run internal_api    python3 tests/test_internal_api.py
run studio          python3 tests/test_studio.py
run animation_ui          python3 tests/test_animation_ui.py
run face_mesh_girl  python3 tests/test_face_mesh.py girl
run face_mesh_face5 python3 tests/test_face_mesh.py face5
run feature_editor      python3 tests/test_feature_editor.py
run animation            python3 tests/test_animation.py
run previews        python3 tests/test_previews.py
run accessories     python3 tests/test_accessories.py girl
run pose_hd         python3 tests/test_pose_hd.py
run garment         python3 tests/test_garment.py
cat "$OUT/summary.tsv"
