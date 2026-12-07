#!/bin/sh
# Regenerate every game-derived file in assets/ from YOUR installed copy of
# Hollow Knight: Silksong (e.g. after a game update).
#
#   python3 -m venv .venv && .venv/bin/pip install -r tools/requirements.txt
#   PYTHON=.venv/bin/python sh tools/build_assets.sh ["/path/to/.../Contents/Resources/Data"]
#
# The default path is the Steam install on macOS.  Output: the animations
# (*.webp), audio/, crest-actions.json and the other data files, icon.png
# and icon.icns, all in assets/ -- everything assets/res.qrc lists.
# Then build (see README).
set -eu
cd "$(dirname "$0")/.."
DATA=${1:-"$HOME/Library/Application Support/Steam/steamapps/common/Hollow Knight Silksong/Hollow Knight Silksong.app/Contents/Resources/Data"}
G="$DATA/StreamingAssets/aa/StandaloneOSX"
PY=${PYTHON:-python3}
[ -d "$G" ] || { echo "error: Silksong data not found at: $DATA" >&2; exit 1; }

step() { echo "==> $*"; }
step "sounds, timings and motion data";  $PY tools/build_game_audio.py --game-data "$G" >/dev/null
step "base animations";                  $PY tools/build_pet_sprites.py --game-data "$G"
step "crest move sets";                  $PY tools/build_crest_sets.py --game-data "$G" >/dev/null
step "challenge (taunt)";                $PY tools/build_taunt.py --game-data "$G"
step "parry and bind";                   $PY tools/build_parry_bind.py --game-data "$G" >/dev/null
step "needle throw";                     $PY tools/build_harpoon.py --game-data "$G" --output assets/harpoon_dash_common.webp >/dev/null
step "Bellhome";                         $PY tools/build_home_scene.py --data "$G"
step "scene colour grading";             $PY tools/build_color_grade.py --game-data "$G"
step "phased moves and slashes";         $PY tools/build_phased_moves.py --game-data "$G"
step "Bellhome bell";                    $PY tools/export_clip.py "$G/sfxstatic_assets_areabell.bundle" Bell_deep assets/audio/bell_deep.wav
step "app icon";                         $PY tools/make_icon.py && sh tools/build_macos_icon.sh

# Every resource the app bundles must now exist.
MISSING=$(grep -o '<file[^>]*>[^<]*</file>' assets/res.qrc | sed 's/<[^>]*>//g' | while read -r f; do [ -e "assets/$f" ] || echo "assets/$f"; done)
if [ -n "$MISSING" ]; then echo "error: still missing:" >&2; echo "$MISSING" >&2; exit 1; fi
echo "All assets generated.  Next: build (see README)."
