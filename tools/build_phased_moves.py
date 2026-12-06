#!/usr/bin/env python3
"""Render phase-driven move GIFs from the installed Silksong.

The game does not play these moves as one fixed animation: HeroController
and the PlayMaker FSMs switch tk2d clips when the *motion* changes state.

* Dash (HeroController + Sprint FSM): "Dash" while dashing; a tap ends in
  Do Sprint Skid -> "Skid End 1" -> "Skid End 2"; holding Dash runs
  "Sprint"; in the air "Sprint Air" -> "Sprint Air Loop".
* Down spike (HeroController.Downspike / Crest Attacks FSM):
  "DownSpike Antic" for the antic time, "DownSpike" (loop section) until
  the thrust ends, then "Downspike Recovery" in the air or
  "Downspike Recovery Land" when the thrust hit the ground.
* Dash attack (Sprint FSM: Attack Antic -> Attack Dash -> Attack Recovery):
  "Dash Attack Antic" / "Dash Attack" (+ DashStabEffect) / "Dash Attack
  Recover", each held for its FSM state time.
* Double jump: the complete "Double Jump" clip (wings + flip) at its own
  22 fps, then "Fall", then "Land".
* Charged slash (Nail Arts FSM): "Slash_Charged" with the crest's
  ChargeSlash object switched on at the clip's first trigger frame.  Most
  ChargeSlash objects are SpriteRenderers animated by an Animator clip; the
  sprite keys, transform and DisableAfterTime come from the prefab.

Every GIF is one strip of frames; action-timelines.json records each
segment's frame range, per-frame duration and loop start, plus the rules
(state time, program release, landing) that move between segments.  The
pet chooses frames from its physics state instead of letting the GIF run.

    python3 tools/build_phased_moves.py [--game-data .../StandaloneOSX]
"""
from __future__ import annotations

import argparse
import json
import math
import sys
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_crest_sets as bc          # noqa: E402  tk2d renderer, same canvas/pivot
import build_game_audio as ga          # noqa: E402  prefab / FSM access

ROOT = Path(__file__).resolve().parents[1]
CANVAS, ORIGIN = bc.CANVAS, bc.ORIGIN
PPU = 64.0                              # hero tk2d texel = 1/64 unit
LIBS = bc.PROFILES                      # crest -> tk2d library name
SPRITE_ATTR = zlib.crc32(b'm_Sprite') & 0xffffffff
ENABLED_ATTR = zlib.crc32(b'm_Enabled') & 0xffffffff


class Strip:
    """Frames of one GIF plus named segments."""

    def __init__(self, width=CANVAS[0]):
        self.width = width
        self.frames, self.ms, self.segments = [], [], {}

    def add(self, name, frames, ms, loop=None):
        self.segments[name] = {'start': len(self.frames), 'count': len(frames),
                               'loop': loop}
        if self.width != CANVAS[0]:
            frames = [widen(f, self.width) for f in frames]
        self.frames += frames
        self.ms += ms

    def save(self, path):
        # Lossless WebP keeps whole-ms delays; the pet uses the exact ms
        # from the JSON when it drives the frames itself.
        bc.alpha_gif(path, self.frames, self.ms)
        return {'frames_ms': [round(m, 3) for m in self.ms], 'segments': self.segments,
                'canvas': [self.width, CANVAS[1]]}


def widen(frame, width):
    out = Image.new('RGBA', (width, CANVAS[1]))
    out.alpha_composite(frame, ((width - CANVAS[0]) // 2, 0))
    return out


class Moves:
    def __init__(self, data: Path):
        self.r = bc.Renderer(data)
        self.data = data
        self._game = None

    # -- tk2d clips ------------------------------------------------------
    def clip(self, crest, *names, fallback=True):
        c = bc.find_clip(self.r.libs[LIBS[crest]], list(names))
        if c is None and fallback and crest != 'hunter':
            c = bc.find_clip(self.r.libs['Knight'], list(names))
        return c

    def frames(self, clip):
        return [self.r.sprite(f) for f in clip.frames], [1000.0 / clip.fps] * len(clip.frames)

    def overlay(self, body, effect, effect_at_ms=0.0, step=20.0, layer=bc.Renderer.light_layer):
        """Body and effect on one clock (independent clip rates)."""
        bdur = len(body.frames) * 1000 / body.fps
        edur = len(effect.frames) * 1000 / effect.fps
        end = max(bdur, effect_at_ms + edur)
        frames, ms = [], []
        for i in range(math.ceil(end / step)):
            t = i * step
            f = self.r.sprite(body.frames[min(len(body.frames) - 1, int(t * body.fps / 1000))]).copy()
            if effect_at_ms <= t < effect_at_ms + edur:
                e = effect.frames[min(len(effect.frames) - 1, int((t - effect_at_ms) * effect.fps / 1000))]
                f.alpha_composite(layer(self.r.sprite(e)))
            frames.append(f)
            ms.append(step)
        return frames, ms

    # -- prefab access for ChargeSlash objects ---------------------------
    @property
    def game(self):
        if self._game is None:
            # ChargeSlash sprites live in sprite atlases (Hunter/Reaper/Witch in
            # hornet.spriteatlas, Architect in core.spriteatlas; Reaper also
            # uses a loose texture from textures_assets_shared).
            for extra in ('hornet.spriteatlas.bundle', 'core.spriteatlas.bundle',
                          'textures_assets_shared.bundle'):
                if extra not in ga.BUNDLES:
                    ga.BUNDLES.append(extra)
            self._game = ga.Game(self.data)
            g = self._game
            self.hc_obj = next(g.monos('HeroController'))
            hc = self.hc_obj.read_typetree()
            self.groups = {g.get(self.hc_obj, grp['Config']).read_typetree()['m_Name']: grp
                           for grp in hc['configs']}
        return self._game

    def charge_object(self, crest):
        g = self.game
        return g.get(self.hc_obj, self.groups[ga.CONFIG_NAME[crest]]['ChargeSlash'])

    def local_transform(self, go):
        """Position/scale/rotation of go in Hero_Hornet's space (units)."""
        g = self.game
        x = y = 0.0
        sx = sy = 1.0
        rot = 0.0
        cur = go
        while cur is not None:
            name = cur.read_typetree()['m_Name']
            if name == 'Hero_Hornet':
                break
            tr = next(c for c in g.components(cur) if c.type.name == 'Transform').read_typetree()
            p, s, q = tr['m_LocalPosition'], tr['m_LocalScale'], tr['m_LocalRotation']
            a = 2 * math.degrees(math.atan2(q['z'], q['w']))
            # Apply this level to the accumulated child transform.
            cr, sr = math.cos(math.radians(a)), math.sin(math.radians(a))
            x, y = x * s['x'], y * s['y']
            x, y = x * cr - y * sr + p['x'], x * sr + y * cr + p['y']
            sx, sy, rot = sx * s['x'], sy * s['y'], rot + a
            father = tr['m_Father']
            if not father['m_PathID']:
                break
            ptr = g.get(cur, father)
            cur = g.get(ptr, ptr.read_typetree()['m_GameObject'])
        return x, y, sx, sy, rot

    def charge_slash_frames(self, crest):
        """[(t_ms, RGBA image in hero canvas space)], active duration ms."""
        g = self.game
        go = self.charge_object(crest)
        comps = list(g.components(go))
        animator = [c for c in comps if c.type.name == 'Animator']
        x, y, sx, sy, rot = self.local_transform(go)
        keys = []
        if animator:
            ctrl = g.get(animator[0], animator[0].read_typetree()['m_Controller'])
            clipo = g.get(ctrl, ctrl.read_typetree()['m_AnimationClips'][0])
            clip = clipo.read_typetree()
            binds = clip['m_ClipBindingConstant']['genericBindings']
            mapping = clip['m_ClipBindingConstant']['pptrCurveMapping']
            sprite_idx = [i for i, b in enumerate(binds) if b['typeID'] == 212 and b.get('isPPtrCurve')]
            enabled_idx = [i for i, b in enumerate(binds) if b['typeID'] == 212 and b['attribute'] == ENABLED_ATTR]
            data = clip['m_MuscleClip']['m_Clip']['data']
            sprite, visible = None, True
            for t, kv in ga.decode_streamed(data['m_StreamedClip']['data']):
                if not math.isfinite(t):
                    continue
                for i, v in kv:
                    if i in sprite_idx:
                        sprite = int(round(v))
                    elif i in enabled_idx:
                        visible = v > 0.5
                keys.append((max(0.0, t) * 1000, sprite if visible else None))
            stop = clip['m_MuscleClip']['m_StopTime'] * 1000
            for c in comps:
                if c.type.name == 'MonoBehaviour' and g.script(c) == 'DisableAfterTime':
                    w = c.read_typetree().get('waitTime')
                    if w:
                        stop = min(stop, w * 1000)
            images = {}
            # A null PPtr key means "no sprite": the renderer shows nothing.
            keys = [(t, k if k is not None and mapping[k]['m_PathID'] else None) for t, k in keys]
            for k in {s for _, s in keys if s is not None}:
                s = g.get(clipo, mapping[k]).read()
                img = s.image.convert('RGBA')
                pivot = (s.m_Pivot.x, s.m_Pivot.y)
                ppu = s.m_PixelsToUnits
                images[k] = (img, pivot, ppu)
            out = []
            for i, (t, k) in enumerate(keys):
                if t >= stop:
                    break
                out.append((t, None if k is None else self.place(images[k], x, y, sx, sy, rot)))
            return out, stop
        anim = [c for c in comps if c.type.name == 'MonoBehaviour' and g.script(c) == 'tk2dSpriteAnimator']
        if anim:
            a = anim[0].read_typetree()
            lib = g.name(g.get(anim[0], a['library']))
            clips = self.r.libs.get(lib, [])
            allclips = [c for c in clips]
            # defaultClipId indexes the library's full clip list.
            full = None
            for o in self.r.env.objects:
                if o.type.name != 'MonoBehaviour':
                    continue
                d = o.read()
                try:
                    if d.m_GameObject.read().m_Name == lib and getattr(d, 'clips', None):
                        full = d.clips
                        break
                except Exception:
                    continue
            clip = full[a['defaultClipId']] if full else None
            if clip is None or not getattr(clip, 'frames', None):
                return [], 0
            dur = len(clip.frames) * 1000 / clip.fps
            out = []
            for i, f in enumerate(clip.frames):
                local = self.r.sprite(f)
                out.append((i * 1000 / clip.fps, self.place_canvas(local, x, y, sx, sy, rot)))
            return out, dur
        return [], 0

    def slash_object(self, crest, slot):
        """(effect clip, x, y, sx, sy, rot, travel) of a HeroController slash slot.

        The effect clip is the object's own NailSlash/Downspike animName in the
        object's own tk2dSpriteAnimator library; travel is NailSlashTravel
        (hero-space distance, duration) for travelling slashes (Shaman)."""
        g = self.game
        go = g.get(self.hc_obj, self.groups[ga.CONFIG_NAME[crest]][slot])
        if go is None or go.type.name != 'GameObject':
            return None
        x, y, sx, sy, rot = self.local_transform(go)
        lib = anim = travel = None
        for c in g.components(go):
            if c.type.name != 'MonoBehaviour':
                continue
            sc = g.script(c)
            if sc == 'tk2dSprite':
                # tk2dSprite._scale scales the mesh on top of the Transform.
                ms = c.read_typetree().get('_scale') or {'x': 1, 'y': 1}
                sx, sy = sx * ms['x'], sy * ms['y']
            elif sc == 'tk2dSpriteAnimator':
                l = g.get(c, c.read_typetree()['library'])
                lib = g.name(l) if l else None
            elif sc in ('NailSlash', 'Downspike'):
                anim = c.read_typetree().get('animName')
            elif sc == 'NailSlashTravel':
                t = c.read_typetree()
                travel = (t['travelDistance']['x'], t['travelDistance']['y'], t['travelDuration'])
        clip = bc.find_clip(self.r.libs.get(lib, []), [anim]) if lib and anim else None
        return clip, x, y, sx, sy, rot, travel

    def slash(self, body, fx, step=20.0):
        """Body clip + the slot's effect, both from t=0 (HeroController.Attack
        plays the body clip and NailSlash.StartSlash together), the effect
        placed with the slot transform and moved by NailSlashTravel."""
        clip, x, y, sx, sy, rot, travel = fx
        bdur = len(body.frames) * 1000 / body.fps
        edur = len(clip.frames) * 1000 / clip.fps if clip else 0
        tdur = travel[2] * 1000 if travel else 0
        end = max(bdur, edur)
        layers = []
        for i in range(math.ceil(end / step)):
            t = i * step
            f = self.r.sprite(body.frames[min(len(body.frames) - 1, int(t * body.fps / 1000))])
            e = None
            if clip and t < edur:
                local = bc.Renderer.light_layer(self.r.sprite(clip.frames[min(len(clip.frames) - 1, int(t * clip.fps / 1000))]))
                u = min(1.0, t / tdur) if tdur else 0.0
                ox = x + (travel[0] * u if travel else 0.0)
                oy = y + (travel[1] * u if travel else 0.0)
                e = self.place_canvas(local, ox, oy, sx, sy, rot)
            layers.append((f, e))
        return layers

    @staticmethod
    def place(sprite, x, y, sx, sy, rot):
        img, (px, py), ppu = sprite
        k = PPU / ppu
        w, h = img.size
        img = img.resize((max(1, round(w * k * abs(sx))), max(1, round(h * k * abs(sy)))), Image.BICUBIC)
        if sx < 0:
            img = img.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
        if sy < 0:
            img = img.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
        # Pivot in the scaled image (Unity pivot is from the bottom-left).
        pw = (px if sx >= 0 else 1 - px) * img.width
        ph = (1 - (py if sy >= 0 else 1 - py)) * img.height
        big = Image.new('RGBA', (img.width * 3, img.height * 3))
        big.alpha_composite(img, (img.width, img.height))
        cx, cy = img.width + pw, img.height + ph
        big = big.rotate(rot, resample=Image.BICUBIC, center=(cx, cy))
        return big, (ORIGIN[0] + x * PPU - cx, ORIGIN[1] - y * PPU - cy)

    @staticmethod
    def place_canvas(local, x, y, sx, sy, rot):
        """tk2d frame rendered at ORIGIN -> apply the object's transform."""
        img = local
        if abs(sx) != 1 or abs(sy) != 1:
            img = img.resize((round(img.width * abs(sx)), round(img.height * abs(sy))), Image.BICUBIC)
        if sx < 0:
            img = img.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
        if sy < 0:
            img = img.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
        cx = ORIGIN[0] * abs(sx) if sx >= 0 else img.width - ORIGIN[0] * abs(sx)
        cy = ORIGIN[1] * abs(sy) if sy >= 0 else img.height - ORIGIN[1] * abs(sy)
        if rot:
            img = img.rotate(rot, resample=Image.BICUBIC, center=(cx, cy))
        return img, (ORIGIN[0] + x * PPU - cx, ORIGIN[1] - y * PPU - cy)


# ---------------------------------------------------------------------------
def build(m: Moves, out: Path):
    actions = json.loads((ROOT / 'crest-actions.json').read_text())['actions']
    timelines = {}

    def phase_times(key):
        prog = actions.get(key, {}).get('program') or []
        return [p['t'] for p in prog]

    # -- dash / skid / sprint ---------------------------------------------
    s = Strip()
    s.add('dash', *m.frames(m.clip('hunter', 'Dash')))
    f1, d1 = m.frames(m.clip('hunter', 'Skid End 1'))
    f2, d2 = m.frames(m.clip('hunter', 'Skid End 2'))
    s.add('skid', f1 + f2, d1 + d2)
    s.add('sprint', *m.frames(m.clip('hunter', 'Sprint')), loop=1)
    fa, da = m.frames(m.clip('hunter', 'Sprint Air'))
    fl, dl = m.frames(m.clip('hunter', 'Sprint Air Loop'))
    s.add('sprint_air', fa + fl, da + dl, loop=len(fa))
    s.add('dash_to_idle', *m.frames(m.clip('hunter', 'Dash To Idle')))
    timelines['dash.webp'] = s.save(out / 'dash.webp')

    # -- double jump --------------------------------------------------------
    dj = m.clip('hunter', 'Double Jump')
    fall = m.clip('hunter', 'Fall')
    land = m.clip('hunter', 'Land')
    s = Strip()
    s.add('boost', *m.frames(dj))
    s.add('fall', *m.frames(fall), loop=fall.loopStart)
    s.add('land', *m.frames(land))
    timelines['double_jump.webp'] = s.save(out / 'double_jump.webp')

    # -- down spikes ----------------------------------------------------------
    for crest in ('hunter', 'witch', 'architect'):
        times = phase_times(f'{crest}_attack_down')
        s = Strip()
        steps = []
        if crest == 'architect':
            s.add('charge', *m.frames(m.clip(crest, 'DownSpike Charge', fallback=False)))
            steps.append(['charge', times[1]])
            antic_end = times[2]
        else:
            antic_end = times[1]
        s.add('antic', *m.frames(m.clip(crest, 'DownSpike Antic')))
        steps.append(['antic', antic_end])
        spike = m.clip(crest, 'DownSpike', fallback=False)
        s.add('spike', *m.frames(spike), loop=spike.loopStart if spike.wrapMode == 1 else None)
        steps.append(['spike', 'release'])
        s.add('recovery', *m.frames(m.clip(crest, 'DownSpike Recovery', 'Downspike Recovery')))
        s.add('land', *m.frames(m.clip(crest, 'Downspike Recovery Land')))
        t = s.save(out / f'crest_{crest}_attack_down.webp')
        t.update(steps=steps, tail={'air': 'recovery', 'ground': 'land'},
                 land_root_ms=1000 * json.loads((ROOT / 'crest-actions.json').read_text())
                 ['hero']['DOWNSPIKE_LAND_RECOVERY_TIME'])
        timelines[f'crest_{crest}_attack_down.webp'] = t

    # -- dash attacks (Sprint FSM, single and multiple) ----------------------
    times = phase_times('hunter_attack_dash')
    s = Strip()
    s.add('antic', *m.frames(m.clip('hunter', 'Dash Attack Antic')))
    s.add('attack', *m.overlay(m.clip('hunter', 'Dash Attack'), m.clip('hunter', 'DashStabEffect')))
    s.add('recover', *m.frames(m.clip('hunter', 'Dash Attack Recover')))
    t = s.save(out / 'crest_hunter_attack_dash.webp')
    t['steps'] = [['antic', times[1]], ['attack', times[2]], ['recover', times[3]]]
    timelines['crest_hunter_attack_dash.webp'] = t

    times = phase_times('witch_attack_dash')
    s = Strip()
    s.add('antic1', *m.frames(m.clip('witch', 'Dash Attack Antic 1', fallback=False)))
    s.add('attack1', *m.overlay(m.clip('witch', 'Dash Attack 1', fallback=False),
                                m.clip('witch', 'DashStabEffect 1', fallback=False)))
    s.add('antic2', *m.frames(m.clip('witch', 'Dash Attack Antic 2', fallback=False)))
    s.add('attack2', *m.overlay(m.clip('witch', 'Dash Attack 2', fallback=False),
                                m.clip('witch', 'DashStabEffect 2', fallback=False)))
    s.add('recover', *m.frames(m.clip('witch', 'Dash Attack Recover', fallback=False)))
    t = s.save(out / 'crest_witch_attack_dash.webp')
    t['steps'] = [['antic1', times[1]], ['attack1', times[2]], ['antic2', times[3]],
                  ['attack2', times[4]], ['recover', times[5]]]
    timelines['crest_witch_attack_dash.webp'] = t

    # Architect (Toolmaster) dash attack, Sprint FSM: Drill Charge Start ->
    # Drill Charge ("Dash Attack Charge", 0.375 s) -> Drill Antic ("Dash Attack
    # Antic") -> Drill Attack Unch ("Dash Attack", the 22 u/s lunge) -> Drill
    # End / Attack Recovery ("Dash Attack Recover").  The motion program has
    # the same marks (0.4583 / 0.6083 / 0.7083 s).
    times = phase_times('architect_attack_dash')
    charge = m.clip('architect', 'Dash Attack Charge', fallback=False)
    s = Strip()
    s.add('charge', *m.frames(charge), loop=charge.loopStart if charge.loopStart < len(charge.frames) else None)
    s.add('antic', *m.frames(m.clip('architect', 'Dash Attack Antic', fallback=False)))
    lunge = m.clip('architect', 'Dash Attack', fallback=False)
    s.add('attack', *m.frames(lunge), loop=0 if lunge.wrapMode == 0 else None)
    s.add('recover', *m.frames(m.clip('architect', 'Dash Attack Recover')))
    t = s.save(out / 'crest_architect_attack_dash.webp')
    charge_end = len(charge.frames) / charge.fps
    t['steps'] = [['charge', charge_end], ['antic', times[1]], ['attack', times[2]], ['recover', times[3]]]
    timelines['crest_architect_attack_dash.webp'] = t

    # Shaman bind (Spell Control: Shaman Bind -> Bind Ground/Air -> Binding for
    # $Bind Time 1.2 s -> Bind Burst -> End Bind -> Shaman End?).  The charge
    # clip loops (its loop section) for the whole Bind Time, then
    # "BindCharge Heal Burst" plays to its end and "BindCharge End" closes.
    bind_time = 1.2
    for where, charge_name in (('ground', 'BindCharge Ground'), ('air', 'BindCharge Air')):
        charge = m.clip('shaman', charge_name, fallback=False)
        s = Strip()
        s.add('charge', *m.frames(charge), loop=charge.loopStart)
        s.add('burst', *m.frames(m.clip('shaman', 'BindCharge Heal Burst', fallback=False)))
        s.add('end', *m.frames(m.clip('shaman', 'BindCharge End', fallback=False)))
        t = s.save(out / f'crest_shaman_bind_{where}.webp')
        t['steps'] = [['charge', bind_time], ['burst', 'release']]
        t['tail'] = {'air': 'end', 'ground': 'end'}
        timelines[f'crest_shaman_bind_{where}.webp'] = t

    def compose(layers, name, tail=True):
        """Frames on one canvas wide enough for every effect, centred on the
        pivot; two idle frames settle back like the other attack clips."""
        half = CANVAS[0] // 2
        for _, e in layers:
            if e:
                img, (ox, oy) = e
                box = img.getbbox()
                if box:
                    half = max(half, ORIGIN[0] - (ox + box[0]) + 8, (ox + box[2]) - ORIGIN[0] + 8)
        width = int(math.ceil(half / 16.0)) * 32
        frames, ms = [], []
        for f, e in layers:
            canvas = widen(f, width)
            if e:
                img, (ox, oy) = e
                layer = Image.new('RGBA', canvas.size)
                layer.paste(img, (round(ox) + (width - CANVAS[0]) // 2, round(oy)), img)
                canvas = Image.alpha_composite(canvas, layer)
            frames.append(canvas)
            ms.append(20.0)
        if tail:
            idle = bc.find_clip(m.r.libs['Knight'], ['idle'])
            for fr in idle.frames[:2]:
                frames.append(widen(m.r.sprite(fr), width))
                ms.append(1000.0 / idle.fps)
        s = Strip(width)
        s.frames, s.ms = frames, ms
        s.segments = {'all': {'start': 0, 'count': len(frames), 'loop': None}}
        s.save(out / name)
        return width

    # -- slashes: every crest's normal / alternate / up / down slash ------------
    # Body clips follow the slot (Slash, SlashAlt, UpSlash, DownSlash; a crest
    # library without one uses the shared Knight clip, as tk2d library
    # overrides do in game).  Effects come from each slot's own slash object.
    slash_slots = [('attack', 'NormalSlashObject', 'Slash'),
                   ('attack_alt', 'AlternateSlashObject', 'SlashAlt'),
                   ('attack_up', 'UpSlashObject', 'UpSlash')]
    for crest in ('hunter', 'wanderer', 'reaper', 'beast', 'witch', 'architect', 'shaman'):
        slots = list(slash_slots)
        if crest in ('wanderer', 'shaman'):    # DownSlash type / Shaman downslash object
            slots.append(('attack_down', 'DownSlashObject', 'DownSlash'))
        for outname, slot, body_name in slots:
            fx = m.slash_object(crest, slot)
            body = m.clip(crest, body_name)
            if fx is None or body is None:
                print(f'{crest} {outname}: no slash object / body clip')
                continue
            w = compose(m.slash(body, fx), f'crest_{crest}_{outname}.webp')
            print(f'{crest:9s} {outname:11s} body={body.name:10s} effect={fx[0].name if fx[0] else None!s:16s} '
                  f'pos=({fx[1]:.2f},{fx[2]:.2f}) scale=({fx[3]:.2f},{fx[4]:.2f}) rot={fx[5]:.0f} '
                  f'travel={fx[6]} canvas={w}')

    # -- charged slashes ------------------------------------------------------
    for crest in ('hunter', 'wanderer', 'reaper', 'witch', 'architect'):
        body = m.clip(crest, 'Slash_Charged', fallback=False)
        trig = next((i for i, f in enumerate(body.frames) if getattr(f, 'triggerEvent', 0)), 0)
        start = trig * 1000 / body.fps
        fx, active = m.charge_slash_frames(crest)
        if not fx:
            print('no charge slash effect for', crest)
            continue
        bdur = len(body.frames) * 1000 / body.fps
        end = max(bdur, start + active)
        frames, ms = [], []
        layers = []
        for i in range(math.ceil(end / 20)):
            t = i * 20.0
            f = m.r.sprite(body.frames[min(len(body.frames) - 1, int(t * body.fps / 1000))]).copy()
            e = None
            if start <= t < start + active:
                for kt, img in fx:
                    if kt <= t - start:
                        e = img
            layers.append((f, e))
        # Canvas wide enough for the whole slash, still centred on the pivot.
        half = CANVAS[0] // 2
        for _, e in layers:
            if e:
                img, (ox, oy) = e
                box = img.getbbox()
                if box:
                    half = max(half, ORIGIN[0] - (ox + box[0]) + 8, (ox + box[2]) - ORIGIN[0] + 8)
        width = int(math.ceil(half / 16.0)) * 32
        for f, e in layers:
            canvas = widen(f, width)
            if e:
                img, (ox, oy) = e
                dx = (width - CANVAS[0]) // 2
                layer = Image.new('RGBA', canvas.size)
                layer.paste(img, (round(ox) + dx, round(oy)), img)
                canvas = Image.alpha_composite(canvas, layer)
            frames.append(canvas)
            ms.append(20.0)
        s = Strip(width)
        s.frames, s.ms = frames, ms
        s.segments = {'all': {'start': 0, 'count': len(frames), 'loop': None}}
        timelines[f'crest_{crest}_attack_charged.webp'] = s.save(out / f'crest_{crest}_attack_charged.webp')
        print(crest, 'charged slash: effect at', start, 'ms for', round(active), 'ms; canvas', width)

    (out / 'action-timelines.json').write_text(json.dumps(timelines, indent=1) + '\n')
    print('wrote', ', '.join(timelines))


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--game-data', type=Path,
                    default=ROOT / 'game_data/StreamingAssets/aa/StandaloneOSX')
    ap.add_argument('--output', type=Path, default=ROOT)
    a = ap.parse_args()
    build(Moves(a.game_data), a.output)
