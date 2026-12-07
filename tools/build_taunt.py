#!/usr/bin/env python3
"""Render the challenge (taunt) GIFs from the game's own "Taunt" clips.

Silk Specials FSM plays the hero clip "Taunt" for the challenge.  Every crest
uses the shared Knight clip except Beast, whose override library has its own
"Taunt".  The GIFs keep the clip's native frame rate, like the other crest
GIFs, followed by the two idle frames those GIFs also end with.

    python3 tools/build_taunt.py [--game-data .../StreamingAssets/aa/StandaloneOSX]
"""
from pathlib import Path
import argparse
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_crest_sets import ASSETS, DATA, ROOT, Renderer, find_clip  # noqa: E402


def main():
    p = argparse.ArgumentParser()
    default = ROOT / 'game_data/StreamingAssets/aa/StandaloneOSX'
    p.add_argument('--game-data', type=Path, default=default if default.exists() else DATA)
    p.add_argument('--output', type=Path, default=ASSETS)
    a = p.parse_args()
    r = Renderer(a.game_data)
    idle = find_clip(r.libs['Knight'], ['idle'])
    tail, tail_delays = r.sequence(idle)
    for lib, out in (('Knight', 'crest_taunt.webp'),
                     ('Hornet CrestWeapon Warrior Anim', 'crest_beast_taunt.webp')):
        clip = find_clip(r.libs[lib], ['taunt'])
        frames, delays = r.sequence(clip)
        r.save(a.output / out, frames + tail[:2], delays + tail_delays[:2])
        print(out, clip.name, f'{len(clip.frames)} frames @ {clip.fps} fps')


if __name__ == '__main__':
    main()
