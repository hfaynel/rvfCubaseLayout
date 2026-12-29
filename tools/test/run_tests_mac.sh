#!/bin/bash
# Test automatique de rvfCubaseLayout sur macOS, dans un REAPER à part (réglages dans build-mac/test-reaper) :
# ne touche ni aux réglages de l'utilisateur ni à un REAPER déjà ouvert. Code de sortie 0 = tout est bon.
#   tools/test/run_tests_mac.sh [REAPER.app]
root="$(cd "$(dirname "$0")/../.." && pwd)"
app="${1:-/Applications/REAPER.app}"
dylib="$root/build-mac/reaper_rvfCubaseLayout.dylib"
dir="$root/build-mac/test-reaper"
user="$HOME/Library/Application Support/REAPER"
limit=90
[ -d "$app" ] || { echo "REAPER not found: $app"; exit 2; }
[ -f "$dylib" ] || { echo "dylib not found: $dylib (build it first)"; exit 2; }
if [ -d "$dir" ]; then
  [ -f "$dir/rvf_test_marker" ] || { echo "$dir was not created by this test: remove it by hand"; exit 2; }
  rm -rf "$dir"
fi
mkdir -p "$dir/UserPlugins" "$dir/Scripts" "$dir/no_vst"
echo "rvfCubaseLayout test folder, deleted at each run" > "$dir/rvf_test_marker"
cp "$dylib" "$dir/UserPlugins/"
cp "$root/tools/test/rvf_tests.lua" "$dir/Scripts/__startup.lua"
clang++ -std=c++17 -fobjc-arc -w -dynamiclib -framework Cocoa -I "$root/build-mac/_deps/reaper_sdk-src/sdk" \
  -I "$root/build-mac/_deps/wdl-src" -I "$root/build-mac/_deps/wdl-src/WDL" -I "$root/build-mac/_deps/wdl-src/WDL/swell" \
  "$root/tools/test/shot_mac.mm" -o "$dir/UserPlugins/reaper_rvftestshot.dylib" || { echo "shot_mac.mm does not compile"; exit 2; }   # répond aussi aux boîtes de dialogue
# Liste des Audio Units déjà connue (copie) : leur analyse prendrait des minutes
cp "$user"/reaper-auplugins*.ini "$dir/" 2>/dev/null
if [ -x "$root/build-mac/ptx_tests" ]; then
  mkdir -p "$dir/ptx"
  "$root/build-mac/ptx_tests" --sample "$dir/ptx" > /dev/null
  cp "$dir/ptx/Audio Files/Kick_01.wav" "$dir/ptx/Audio Files/Bass_01.wav"   # absent exprès : boîte de recherche
fi
cat > "$dir/reaper.ini" <<INI
[REAPER]
verchk=0
loadlastproj=0
splash=0
vstpath64=$dir/no_vst
vstpath_arm64=$dir/no_vst
vstfullstate=49989
INI
# Carte son déjà choisie (sinon REAPER pose la question au démarrage et bloque le test ; le master est muet)
if grep -q '^coreaudio' "$user/reaper.ini" 2>/dev/null; then grep '^coreaudio' "$user/reaper.ini"
else printf 'coreaudioindevnew=<none>\ncoreaudiooutdevnew=<none>\n'; fi >> "$dir/reaper.ini"

fail=0
for phase in 1 2; do
  echo "--- REAPER start $phase / 2"
  open -n -a "$app" --args -cfgfile "$dir/reaper.ini" -newinst -nosplash
  pid=""
  for i in 1 2 3 4 5 6 7 8 9 10; do pid=$(pgrep -f -- "-cfgfile $dir/reaper.ini" | head -1); [ -n "$pid" ] && break; sleep 0.5; done
  [ -n "$pid" ] || { echo "FAIL  REAPER did not start"; fail=1; break; }
  end=$(( $(date +%s) + limit ))
  while kill -0 "$pid" 2>/dev/null && [ "$(date +%s)" -lt "$end" ]; do sleep 0.5; done
  if kill -0 "$pid" 2>/dev/null; then
    kill -9 "$pid"   # seulement le REAPER lancé par ce script
    echo "FAIL  REAPER did not finish in $limit s (see progress_*.png)"; fail=1
  fi
  report="$dir/report_$phase.txt"
  [ -f "$report" ] && grep -E '^(PASS|FAIL|INFO)' "$report"
  grep -q '^FAIL' "$report" 2>/dev/null && fail=1
  if ! grep -q '^DONE' "$report" 2>/dev/null; then
    echo "FAIL  checks interrupted, last step: $(grep '^STEP' "$report" 2>/dev/null | tail -1)"; fail=1; break
  fi
done
for f in "$dir"/rvfCubaseLayout_*.log; do [ -s "$f" ] && { echo "FAIL  crash log: $f"; fail=1; }; done
[ $fail = 0 ] && echo "RESULT: all checks passed. Details: $dir" || echo "RESULT: problems found. Details: $dir"
exit $fail
