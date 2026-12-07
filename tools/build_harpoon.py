#!/usr/bin/env python3
"""Render the Clawline / harpoon dash ("飞针") from the game's own clips.

Follows the hero's "Harpoon Dash" PlayMaker FSM (free-air throw, no target):

  Take Control   gravity off (on the ground "Kick Up?" lifts Hornet 0.25 u)
  Antic          "Harpoon Antic" (3 frames @ 20 fps), Attack voice +
                 hornet_needle_dash, DecelerateXY 0.875
  Left/Right     ray casts 9 u ahead; nothing hit -> "Air Needle":
                 the needle object appears at once 9.25 u ahead, 0.5 u down
                 and plays "Harpoon Needle"; its child "Thread" plays
                 "Harpoon Thread" (local offset 6.313 u back, scale -1.65/-0.79)
  Throw          "Harpoon Throw" (3 frames @ 20 fps), DecelerateV2 0.9
  Dash           SetVelocityAsAngle 70 u/s every step, Wait 0.1 -> END,
                 "Harpoon Dash"; the needle stays where it is in the world
  Catch          "Harpoon Catch" (2 frames @ 20 fps): needle deactivated,
                 DecelerateV2 0.75 (Hornet keeps sliding), then control returns

The pet window follows Hornet, so the GIF is drawn in her frame of
reference: she stays at the canvas centre and the world-fixed needle comes
towards her by the distance she dashes.  The runtime moves her with the
same FSM program (crest-actions.json "needle_throw"), so the two match.

    python3 tools/build_harpoon.py --game-data game_data/StreamingAssets/aa/StandaloneOSX
"""
import argparse
import json
from pathlib import Path

import sys

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_crest_sets import DATA, ROOT, ORIGIN, Renderer, alpha_gif, find_clip

PPU = 64
CANVAS = (1920, 560)          # work canvas; cropped (centred) to fit the needle
SPRITE_OFFSET = (640, 0)      # the 640x560 pivot canvas, centred
NEEDLE_OFFSET = (-9.25, -0.5) # "Air Needle L": Translate x -9.25, y -0.5 (self space)
THREAD_LOCAL = (6.313, -0.033)
THREAD_SCALE = (-1.65, -0.79)
DASH_SPEED = 70.0             # FSM variable "Dash Speed"
DASH_TIME = 0.1               # "Dash": Wait 0.1 -> END
FIXED = 0.02                  # Time.fixedDeltaTime


def place(canvas, sprite, pivot, scale=(1.0, 1.0)):
    """Composite a pivot-centred 640x560 sprite with its pivot at `pivot`."""
    box = sprite.getbbox()
    if not box:
        return
    part = sprite.crop(box)
    ox, oy = box[0] - ORIGIN[0], box[1] - ORIGIN[1]
    sx, sy = scale
    if sx != 1 or sy != 1:
        w = max(1, round(part.width * abs(sx)))
        h = max(1, round(part.height * abs(sy)))
        part = part.resize((w, h), Image.Resampling.BILINEAR)
        if sx < 0:
            part = part.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
        if sy < 0:
            part = part.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
        x0 = ox * sx if sx > 0 else (ox + box[2] - box[0]) * sx
        y0 = oy * sy if sy > 0 else (oy + box[3] - box[1]) * sy
        ox, oy = x0, y0
    canvas.alpha_composite(part, (round(pivot[0] + ox), round(pivot[1] + oy)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    default = ROOT / 'game_data/StreamingAssets/aa/StandaloneOSX'
    parser.add_argument('--game-data', type=Path, default=default if default.exists() else DATA)
    parser.add_argument('--output', type=Path, default=ROOT / 'harpoon_dash_common.webp')
    args = parser.parse_args()
    r = Renderer(args.game_data)
    knight = r.libs['Knight']
    clip = lambda name: find_clip(knight, [name])
    antic, throw, dash, catch = (clip('Harpoon Antic'), clip('Harpoon Throw'),
                                 clip('Harpoon Dash'), clip('Harpoon Catch'))
    needle, thread, idle = clip('Harpoon Needle'), clip('Harpoon Thread'), clip('Idle')
    assert all([antic, throw, dash, catch, needle, thread, idle])
    ms = lambda c: round(1000 * len(c.frames) / c.fps)
    antic_ms, throw_ms, catch_ms = ms(antic), ms(throw), ms(catch)
    dash_start = antic_ms + throw_ms
    dash_ms = round(DASH_TIME * 1000)
    end = dash_start + dash_ms + catch_ms

    def at(c, t_ms):
        # wrap mode "Once": hold the last frame
        i = min(len(c.frames) - 1, max(0, int(t_ms * c.fps / 1000 + 1e-6)))
        return r.sprite(c.frames[i])

    def travelled(t_ms):
        """Distance Hornet has dashed (px), integrated per fixed step."""
        steps = max(0, min(int((t_ms - dash_start) / (FIXED * 1000) + 1e-6), round(DASH_TIME / FIXED)))
        return steps * DASH_SPEED * FIXED * PPU

    hero = (SPRITE_OFFSET[0] + ORIGIN[0], SPRITE_OFFSET[1] + ORIGIN[1])
    frames, delays, objects = [], [], []
    for t in range(0, end, 10):
        canvas = Image.new('RGBA', CANVAS)
        if t < antic_ms:
            body = at(antic, t)
        elif t < dash_start:
            body = at(throw, t - antic_ms)
        elif t < dash_start + dash_ms:
            body = at(dash, t - dash_start)
        else:
            body = at(catch, t - dash_start - dash_ms)
        if antic_ms <= t < dash_start + dash_ms:
            # Needle (and its child thread) exist from "Air Needle" until "Catch".
            since = t - antic_ms
            n_pivot = (hero[0] + NEEDLE_OFFSET[0] * PPU + travelled(t), hero[1] - NEEDLE_OFFSET[1] * PPU)
            th_pivot = (n_pivot[0] + THREAD_LOCAL[0] * PPU, n_pivot[1] - THREAD_LOCAL[1] * PPU)
            place(canvas, r.light_layer(at(thread, since)), th_pivot, THREAD_SCALE)
            place(canvas, at(needle, since), n_pivot)
            # Where the needle object is: the pet grades it without the
            # hero shader (it is its own GameObject, not Hornet's sprite).
            alone = Image.new('RGBA', CANVAS)
            place(alone, at(needle, since), n_pivot)
            nb, bb = alone.getbbox(), body.getbbox()
            if nb and bb:
                body_left = bb[0] + SPRITE_OFFSET[0]
                nb = (nb[0], nb[1], min(nb[2], body_left), nb[3])
            objects.append(list(nb) if nb and nb[2] > nb[0] else None)
        else:
            objects.append(None)
        canvas.alpha_composite(body, SPRITE_OFFSET)
        frames.append(canvas)
        delays.append(10)
    for f in idle.frames[:2]:
        canvas = Image.new('RGBA', CANVAS)
        canvas.alpha_composite(r.sprite(f), SPRITE_OFFSET)
        objects.append(None)
        frames.append(canvas)
        delays.append(max(20, int(1000 / idle.fps / 10 + .5) * 10))
    # Crop symmetrically around Hornet to the widest frame (the needle's
    # point, 9.25 u ahead plus its length, must not be cut by the edge).
    centre = CANVAS[0] // 2
    reach = 320
    for f in frames:
        b = f.getbbox()
        if b:
            reach = max(reach, centre - b[0] + 8, b[2] - centre + 8)
    width = int(-(-reach // 16)) * 32
    left = centre - width // 2
    frames = [f.crop((left, 0, left + width, CANVAS[1])) for f in frames]
    objects = [[max(0, o[0] - left), o[1], min(width, o[2] - left), o[3]] if o else None for o in objects]
    args.output = alpha_gif(args.output, frames, delays)
    report = dict(file=args.output.name, canvas=[width, CANVAS[1]],
                  needle_distance_px=round(-NEEDLE_OFFSET[0] * PPU),
                  distance_px=round(DASH_SPEED * DASH_TIME * PPU),
                  pull_delay_s=dash_start / 1000, pull_time_s=DASH_TIME,
                  catch_ms=dash_start + dash_ms, end_ms=end,
                  clips=[c.name for c in (antic, throw, needle, thread, dash, catch)],
                  frames=len(frames), duration_ms=sum(delays))
    # WebP keeps every frame (alpha_gif prevents merging) with whole-ms delays.
    frame_ends, elapsed = [], 0
    for d in delays:
        elapsed += max(10, int(round(d)))
        frame_ends.append(elapsed)
    report.update(frame_end_ms=frame_ends, object_rects=objects)
    args.output.with_name('harpoon-timeline.json').write_text(json.dumps(report, indent=1) + '\n')
    print(json.dumps({k: v for k, v in report.items() if k not in ('frame_end_ms', 'object_rects')}, indent=1))


if __name__ == '__main__':
    main()
