#!/usr/bin/env python3
"""Render the parry and bind GIFs from the game's own clips.

Parry (Silk Specials "Parry Start" -> "Parry Stance" -> "Parry Recover"):
the clip is "Parry Stance"/"Parry Recover", or the "... Ground" pair when
Hornet is on the ground (ConvertBoolToString on $On Ground).

Bind (Spell Control): "Bind Ground"/"Bind Air" play the charge clip on the
hero and "Bind Silk" on the Bind Silk child for $Bind Time (Set Normal 1.2 s,
Rage Bind / Witch Bind 0.2 s), then "Bind Burst" plays the burst clip.
Warrior (Beast) uses its Rage Bind clips; Witch the "BindCharge Witch" clip,
whose burst state goes straight to "Witch Bind End" (0.17 s, no burst clip).
Shaman keeps its own crest_shaman_bind_*.webp.

    python3 tools/build_parry_bind.py [--game-data .../StandaloneOSX]
"""
from pathlib import Path
import argparse
import json
import sys

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_crest_sets import ASSETS, CANVAS, DATA, ROOT, Renderer, find_clip  # noqa: E402

STEP = 20  # ms per rendered frame for the composited bind timeline


def at(r, clip, t_ms):
    n = len(clip.frames)
    i = int(t_ms * clip.fps / 1000 + 1e-6)
    if i >= n:
        if clip.wrapMode == 0:
            i %= n
        elif clip.wrapMode == 1:
            ls = min(clip.loopStart, n - 1)
            i = ls + (i - ls) % (n - ls)
        else:
            i = n - 1
    return r.sprite(clip.frames[i])


def clip_ms(clip):
    return round(1000 * len(clip.frames) / clip.fps)


def main():
    p = argparse.ArgumentParser()
    default = ROOT / 'game_data/StreamingAssets/aa/StandaloneOSX'
    p.add_argument('--game-data', type=Path, default=default if default.exists() else DATA)
    p.add_argument('--output', type=Path, default=ASSETS)
    a = p.parse_args()
    r = Renderer(a.game_data)
    knight = r.libs['Knight']
    warrior = r.libs['Hornet CrestWeapon Warrior Anim']
    K = lambda name: find_clip(knight, [name])
    idle = K('idle')
    tail, tail_delays = r.sequence(idle)
    tail, tail_delays = [], []   # no idle tail: mid-air parry/bind must not end standing
    report = {}

    # -- parry ------------------------------------------------------------
    for out, stance, recover in (('defence.webp', 'Parry Stance', 'Parry Recover'),
                                 ('defence_ground.webp', 'Parry Stance Ground', 'Parry Recover Ground')):
        s, rc = K(stance), K(recover)
        f1, d1 = r.sequence(s)
        f2, d2 = r.sequence(rc)
        r.save(a.output / out, f1 + f2 + tail, d1 + d2 + tail_delays)
        report[out] = dict(stance=stance, recover=recover,
                           stance_s=round(len(s.frames) / s.fps, 4),
                           recover_s=round(len(rc.frames) / rc.fps, 4))

    # -- bind -------------------------------------------------------------
    silk = K('Bind Silk')
    normal = {'ground': (K('BindCharge Ground'), K('BindBurst Ground')),
              'air': (K('BindCharge Air'), K('BindBurst Air'))}
    rage = {'ground': (find_clip(warrior, ['Rage Bind Grounded']), find_clip(warrior, ['Rage Bind Burst'])),
            'air': (find_clip(warrior, ['Rage Bind']), find_clip(warrior, ['Rage Bind Burst']))}
    witch = {'ground': (K('BindCharge Witch'), None), 'air': (K('BindCharge Witch'), None)}
    plans = {c: (normal, 1200, True) for c in ('hunter', 'wanderer', 'reaper', 'architect')}
    plans['beast'] = (rage, 200, False)
    plans['witch'] = (witch, 400, True)  # Witch Tentacles? 0.2 s + Witch Tentancles! 0.2 s
    built = {}
    for crest, (clips, bind_ms, with_silk) in plans.items():
        for where in ('ground', 'air'):
            charge, burst = clips[where]
            key = (charge.name, burst.name if burst else None, bind_ms, with_silk)
            out = f'crest_{crest}_bind_{where}.webp'
            if key in built:
                (a.output / out).write_bytes((a.output / built[key]).read_bytes())
                report[out] = report[built[key]]
                continue
            # Bind Burst ends on the burst clip's ANIM END; Warrior also stops
            # once Burst Time (0.17 s) has passed; Witch Bind End waits 0.17 s.
            burst_ms = clip_ms(burst) if burst else 170
            if crest == 'beast':
                burst_ms = min(burst_ms, 170)
            frames, delays = [], []
            for t in range(0, bind_ms, STEP):
                frame = Image.new('RGBA', CANVAS)
                frame.alpha_composite(at(r, charge, t))
                if with_silk:
                    frame.alpha_composite(at(r, silk, t))
                frames.append(frame)
                delays.append(STEP)
            for t in range(0, burst_ms, STEP):
                frames.append(at(r, burst, t) if burst else at(r, charge, bind_ms + t))
                delays.append(STEP)
            r.save(a.output / out, frames + tail, delays + tail_delays)
            built[key] = out
            report[out] = dict(charge=charge.name, burst=burst.name if burst else None,
                               silk=with_silk, bind_s=bind_ms / 1000, burst_s=burst_ms / 1000)
    (a.output / 'parry-bind.json').write_text(json.dumps(report, indent=1) + '\n')
    print(json.dumps(report, indent=1))


if __name__ == '__main__':
    main()
