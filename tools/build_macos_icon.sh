#!/bin/sh
# Package the existing PNG as a macOS icon; no new artwork or recoloring.
set -eu
project_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
icon_work=$(mktemp -d "${TMPDIR:-/tmp}/hornet-icon.XXXXXX")
icon_set="$icon_work/Hornet.iconset"
mkdir "$icon_set"
for size in 16 32 128 256 512; do
    sips -z "$size" "$size" "$project_dir/assets/icon.png" --out "$icon_set/icon_${size}x${size}.png" >/dev/null
    retina=$((size * 2))
    # Source artwork is 512px: do not pretend an upscaled 1024px is native.
    if [ "$retina" -le 512 ]; then
        sips -z "$retina" "$retina" "$project_dir/assets/icon.png" --out "$icon_set/icon_${size}x${size}@2x.png" >/dev/null
    fi
done
iconutil -c icns "$icon_set" -o "$project_dir/assets/icon.icns"
printf 'Generated %s\n' "$project_dir/assets/icon.icns"
