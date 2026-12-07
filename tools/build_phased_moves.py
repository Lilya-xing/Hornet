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
import UnityPy
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_crest_sets as bc          # noqa: E402  tk2d renderer, same canvas/pivot
import build_game_audio as ga          # noqa: E402  prefab / FSM access

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'assets'   # generated sprites, sounds and data (assets/res.qrc)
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
        frames = [widen(f, self.width) if f.width != self.width else f for f in frames]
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

    # -- effect blending ---------------------------------------------------
    @staticmethod
    def fx_layer(crest, img):
        """Slash/charge effects keep their real colours and alpha (shaders
        Sprites/Default-ColorFlash, Sprites/Lit: normal alpha blending), so
        their grey shading stays visible over light windows.  Shaman's use
        Sprites/(Approximate) Screen, which only lightens: luminance alpha."""
        return bc.Renderer.light_layer(img) if crest == 'shaman' else img

    # -- tk2d clips ------------------------------------------------------
    def clip(self, crest, *names, fallback=True):
        c = bc.find_clip(self.r.libs[LIBS[crest]], list(names))
        if c is None and fallback and crest != 'hunter':
            c = bc.find_clip(self.r.libs['Knight'], list(names))
        return c

    def frames(self, clip):
        return [self.r.sprite(f) for f in clip.frames], [1000.0 / clip.fps] * len(clip.frames)

    def overlay(self, body, effect, effect_at_ms=0.0, step=20.0, layer=lambda img: img):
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
        self.charge_travel = None
        for c in comps:
            if c.type.name == 'MonoBehaviour' and g.script(c) == 'NailSlashTravel':
                t = c.read_typetree()
                self.charge_travel = (t['travelDistance']['x'], t['travelDistance']['y'], t['travelDuration'])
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
                img = self.fx_layer(crest, s.image.convert('RGBA'))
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

    def fx_object(self, go):
        """(effect clip, x, y, sx, sy, rot, travel) for a GameObject that
        plays a tk2d effect (NailSlash/Downspike animName, else the
        animator's default clip)."""
        g = self.game
        x, y, sx, sy, rot = self.local_transform(go)
        lib = anim = travel = None
        default = None
        for c in g.components(go):
            if c.type.name != 'MonoBehaviour':
                continue
            sc = g.script(c)
            if sc == 'tk2dSprite':
                ms = c.read_typetree().get('_scale') or {'x': 1, 'y': 1}
                sx, sy = sx * ms['x'], sy * ms['y']
            elif sc == 'tk2dSpriteAnimator':
                a = c.read_typetree()
                l = g.get(c, a['library'])
                lib = g.name(l) if l else None
                if l is not None:
                    full = l.read_typetree().get('clips', [])
                    i = a.get('defaultClipId', -1)
                    default = full[i]['name'] if 0 <= i < len(full) else None
            elif sc in ('NailSlash', 'Downspike'):
                anim = c.read_typetree().get('animName')
            elif sc == 'NailSlashTravel':
                t = c.read_typetree()
                travel = (t['travelDistance']['x'], t['travelDistance']['y'], t['travelDuration'])
        name = anim or default
        clip = bc.find_clip(self.r.libs.get(lib, []), [name]) if lib and name else None
        return clip, x, y, sx, sy, rot, travel

    def hero_object(self, path):
        """A child of the hero by path (e.g. 'Attacks/Shaman/DashSlash')."""
        return self.game.find_go(path)

    def find_named(self, name):
        """First hero GameObject with this name (NA Charge, NA Charged ...)."""
        g = self.game
        for o in g.env.objects:
            if o.type.name == 'GameObject':
                try:
                    if o.read_typetree()['m_Name'] == name:
                        return o
                except Exception:
                    pass
        return None

    def slot_object(self, crest, slot):
        g = self.game
        go = g.get(self.hc_obj, self.groups[ga.CONFIG_NAME[crest]][slot])
        return go if go is not None and go.type.name == 'GameObject' else None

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

    def slash(self, body, fx, step=20.0, crest='hunter', fx_at_ms=0.0, min_ms=0.0, body_loop=None):
        """Body clip + the slot's effect, both from t=0 (HeroController.Attack
        plays the body clip and NailSlash.StartSlash together), the effect
        placed with the slot transform and moved by NailSlashTravel."""
        clip, x, y, sx, sy, rot, travel = fx
        bdur = len(body.frames) * 1000 / body.fps
        edur = len(clip.frames) * 1000 / clip.fps if clip else 0
        tdur = travel[2] * 1000 if travel else 0
        end = max(bdur, fx_at_ms + edur, min_ms)
        layers = []
        for i in range(math.ceil(end / step)):
            t = i * step
            bi = int(t * body.fps / 1000)
            if bi >= len(body.frames) and body_loop is not None:   # tk2d loop section
                span = len(body.frames) - body_loop
                bi = body_loop + (bi - body_loop) % max(1, span)
            f = self.r.sprite(body.frames[min(len(body.frames) - 1, bi)])
            e = None
            te = t - fx_at_ms
            if clip and 0 <= te < edur:
                local = self.fx_layer(crest, self.r.sprite(clip.frames[min(len(clip.frames) - 1, int(te * clip.fps / 1000))]))
                u = min(1.0, te / tdur) if tdur else 0.0
                ox = x + (travel[0] * u if travel else 0.0)
                oy = y + (travel[1] * u if travel else 0.0)
                e = self.place_canvas(local, ox, oy, sx, sy, rot)
            layers.append((f, e))
        return layers

    def deref(self, owner, ref):
        """g.get() that also finds objects in sprite atlases / texture bundles
        the base set does not load (located once by scanning their file lists)."""
        o = self.game.get(owner, ref)
        if o is not None or not ref.get('m_PathID'):
            return o
        fid = ref['m_FileID']
        if not fid:
            return None
        cab = owner.assets_file.externals[fid - 1].path.split('/')[-1]
        if not hasattr(self, '_cab_index'):
            self._cab_index, self._cab_env = {}, {}
            for b in list(self.data.rglob('atlases_assets_*/**/*.bundle')) + list(self.data.glob('textures_assets_*.bundle')):
                try:
                    env = UnityPy.load(str(b))
                except Exception:
                    continue
                for f in env.files.values():
                    for name in getattr(f, 'files', {}):
                        self._cab_index[name] = b
        b = self._cab_index.get(cab)
        if b is None:
            return None
        if b not in self._cab_env:
            self._cab_env[b] = UnityPy.load(str(b))
        for f in self._cab_env[b].files.values():
            for sf in getattr(f, 'files', {}).values():
                obj = getattr(sf, 'objects', {}).get(ref['m_PathID'])
                if obj is not None:
                    return obj
        return None

    def animator_frames(self, go, clip_name=None, crest='hunter'):
        """Render an Animator-driven effect (SpriteRenderers on the object and
        its children, sprite keys + m_Enabled / m_IsActive keys) as
        [(t_ms, [placed image ...])], plus the clip length in ms."""
        g = self.game
        anim = next((c for c in g.components(go) if c.type.name == 'Animator'), None)
        if anim is None:
            return [], 0
        ctrl = g.get(anim, anim.read_typetree()['m_Controller'])
        clips = [g.get(ctrl, x) for x in ctrl.read_typetree()['m_AnimationClips']]
        clipo = next((c for c in clips if c.read_typetree()['m_Name'] == clip_name), clips[0])
        clip = clipo.read_typetree()
        binds = clip['m_ClipBindingConstant']['genericBindings']
        mapping = clip['m_ClipBindingConstant']['pptrCurveMapping']
        # path hash -> GameObject (the animated object itself is path 0)
        paths = {0: go}

        def walk(node, prefix):
            for ch in g.children(node):
                n = prefix + ch.read_typetree()['m_Name']
                paths[zlib.crc32(n.encode()) & 0xffffffff] = ch
                walk(ch, n + '/')
        walk(go, '')
        active = {}      # path -> bool
        enabled = {}     # path -> bool
        sprite = {}      # path -> mapping index
        for ph, node in paths.items():
            active[ph] = bool(node.read_typetree().get('m_IsActive', 1)) if ph else True
            enabled[ph] = True
        events = []
        data = clip['m_MuscleClip']['m_Clip']['data']
        for t, kv in ga.decode_streamed(data['m_StreamedClip']['data']):
            if not math.isfinite(t):
                continue
            for i, v in kv:
                if i >= len(binds):
                    continue
                b = binds[i]
                ph = b['path']
                if b['typeID'] == 212 and b.get('isPPtrCurve'):
                    sprite[ph] = int(round(v))
                elif b['typeID'] == 212 and b['attribute'] == ENABLED_ATTR:
                    enabled[ph] = v > 0.5
                elif b['typeID'] == 1 and b['attribute'] == ga.IS_ACTIVE:
                    active[ph] = v > 0.5
            events.append((max(0.0, t) * 1000, dict(sprite), dict(enabled), dict(active)))
        stop = clip['m_MuscleClip']['m_StopTime'] * 1000
        cache = {}

        def placed(ph, k):
            if (ph, k) not in cache:
                ref = mapping[k]
                if not ref['m_PathID'] or ph not in paths:
                    cache[(ph, k)] = None
                else:
                    so = self.deref(clipo, ref)
                    if so is None:
                        cache[(ph, k)] = None
                        return None
                    sp = so.read()
                    img = self.fx_layer(crest, sp.image.convert('RGBA'))
                    x, y, sx, sy, rot = self.local_transform(paths[ph])
                    cache[(ph, k)] = self.place((img, (sp.m_Pivot.x, sp.m_Pivot.y), sp.m_PixelsToUnits),
                                                x, y, sx, sy, rot)
            return cache[(ph, k)]

        def visible(ph, act):
            # every ancestor path must be active
            node = paths.get(ph)
            return act.get(ph, True)
        out = []
        for t, spr, en, act in events:
            if t >= stop:
                break
            imgs = [placed(ph, k) for ph, k in spr.items() if en.get(ph, True) and visible(ph, act)]
            out.append((t, [i for i in imgs if i]))
        return out, stop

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
    actions = json.loads((ASSETS / 'crest-actions.json').read_text())['actions']
    timelines = {}

    def compose_frame(f, e, width):
        """Body frame (640 wide) + optional placed effect on a `width` canvas."""
        canvas = widen(f, width) if width != f.width else f.copy()
        if e:
            img, (ox, oy) = e
            layer = Image.new('RGBA', canvas.size)
            layer.paste(img, (round(ox) + (width - CANVAS[0]) // 2, round(oy)), img)
            canvas = Image.alpha_composite(canvas, layer)
        return canvas

    def layers_width(layers):
        half = CANVAS[0] // 2
        for _, e in layers:
            if e:
                img, (ox, oy) = e
                box = img.getbbox()
                if box:
                    half = max(half, ORIGIN[0] - (ox + box[0]) + 8, (ox + box[2]) - ORIGIN[0] + 8)
        return int(math.ceil(half / 16.0)) * 32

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

    # -- wall: cling / slide / climb / mantle -----------------------------------
    # HeroController + Wall Scramble / Mantle FSMs: "Wall Cling" while holding
    # toward the wall, "Wall Slide" when sliding, "Wall Scramble" then
    # "Wall Scramble Repeat" while climbing, and the ledge pull-up "Mantle
    # Cling" + "Mantle Vault" (0.3 s) then "Mantle Land".  Cling/slide face
    # away from the wall; scramble and mantle face it.
    s = Strip()
    cling = m.clip('hunter', 'Wall Cling')
    slide = m.clip('hunter', 'Wall Slide')
    s.add('cling', *m.frames(cling), loop=cling.loopStart)
    s.add('slide', *m.frames(slide), loop=slide.loopStart)
    sa, da = m.frames(m.clip('hunter', 'Wall Scramble Antic'))
    sc, dc = m.frames(m.clip('hunter', 'Wall Scramble'))
    sr, dr = m.frames(m.clip('hunter', 'Wall Scramble Repeat'))
    s.add('climb', sa + sc + sr, da + dc + dr, loop=len(sa) + len(sc))
    mc, dmc = m.frames(m.clip('hunter', 'Mantle Cling'))
    mv, dmv = m.frames(m.clip('hunter', 'Mantle Vault'))
    s.add('mantle', mc + mv, dmc + dmv)
    s.add('mantle_land', *m.frames(m.clip('hunter', 'Mantle Land')))
    timelines['wall.webp'] = s.save(out / 'wall.webp')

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
        # The DownSlashObject (Hunter's Downspike thrust, Witch's lash, the
        # Architect's drill) plays its effect for the whole thrust.
        fx = m.slash_object(crest, 'DownSlashObject')
        nominal = 1000 * (times[-1] - antic_end)
        layers = m.slash(spike, fx, crest=crest, min_ms=max(nominal, 120),
                         body_loop=spike.loopStart if spike.wrapMode == 1 else None)
        canvas_frames = [compose_frame(f, e, CANVAS[0]) for f, e in layers]
        s.add('spike', canvas_frames, [20.0] * len(canvas_frames))
        steps.append(['spike', 'release'])
        s.add('recovery', *m.frames(m.clip(crest, 'DownSpike Recovery', 'Downspike Recovery')))
        s.add('land', *m.frames(m.clip(crest, 'Downspike Recovery Land')))
        t = s.save(out / f'crest_{crest}_attack_down.webp')
        t.update(steps=steps, tail={'air': 'recovery', 'ground': 'land'},
                 land_root_ms=1000 * json.loads((ASSETS / 'crest-actions.json').read_text())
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

    # Reaper down slash, Crest Attacks: Rpr Downslash Antic ("v3 Down Slash
    # Antic", Hornet brakes to a stop in the air) -> Rpr Downslash ("v3 Down
    # Slash" + the Attacks/Scythe/DownSlash New object's "v3 Down Slash
    # Effect") -> Fall.
    times = phase_times('reaper_attack_down')
    s = Strip()
    s.add('antic', *m.frames(m.clip('reaper', 'v3 Down Slash Antic', fallback=False)))
    body = m.clip('reaper', 'v3 Down Slash', fallback=False)
    fx = m.fx_object(m.hero_object('Attacks/Scythe/DownSlash New'))
    layers = m.slash(body, fx, crest='reaper')
    w = max(CANVAS[0], layers_width(layers))
    s2 = Strip(w)
    seg = s.segments['antic']
    s2.add('antic', s.frames[:seg['count']], s.ms[:seg['count']])
    s2.add('slash', [compose_frame(f, e, w) for f, e in layers], [20.0] * len(layers))
    t = s2.save(out / 'crest_reaper_v3_down_slash.webp')
    # Rpr Downslash plays its clip to the end (FINISHED), landing or not.
    t['steps'] = [['antic', times[1]], ['slash', times[2]]]
    timelines['crest_reaper_v3_down_slash.webp'] = t

    # Reaper dash attack, Sprint FSM: Reaper Antic ("Dash Upper Antic",
    # decelerate) -> Reaper Upper ("Dash Upper" + the Attacks/Scythe/DashUpper
    # Slash object's "Dash Upper Effect") -> Reaper End; "Dash Upper Recovery"
    # as she comes out of it.
    times = phase_times('reaper_attack_dash')
    s = Strip()
    s.add('antic', *m.frames(m.clip('reaper', 'Dash Upper Antic', fallback=False)))
    body = m.clip('reaper', 'Dash Upper', fallback=False)
    layers = m.slash(body, m.fx_object(m.hero_object('Attacks/Scythe/DashUpper Slash')), crest='reaper')
    w = max(CANVAS[0], layers_width(layers))
    s2 = Strip(w)
    s2.add('antic', s.frames, s.ms)
    s2.add('upper', [compose_frame(f, e, w) for f, e in layers], [20.0] * len(layers))
    s2.add('recovery', *m.frames(m.clip('reaper', 'Dash Upper Recovery', fallback=False)))
    t = s2.save(out / 'crest_reaper_dash_upper.webp')
    t['steps'] = [['antic', times[1]], ['upper', 'release']]
    t['tail'] = {'air': 'recovery', 'ground': 'recovery'}
    timelines['crest_reaper_dash_upper.webp'] = t

    # Beast (Warrior) dash attack, Sprint FSM: Warrior Antic ("Dash Attack
    # Antic") -> Warrior Leap ("Dash Attack Leap", vx 20 / vy 18) -> Rage Mode?
    # -> Warrior Slash ("Dash Attack Slash" + the Attacks/Warrior/DashSlash
    # object's effect, extra gravity) until she lands.
    times = phase_times('beast_attack_dash')
    s = Strip()
    s.add('antic', *m.frames(m.clip('beast', 'Dash Attack Antic', fallback=False)))
    s.add('leap', *m.frames(m.clip('beast', 'Dash Attack Leap', fallback=False)))
    body = m.clip('beast', 'Dash Attack Slash', fallback=False)
    layers = m.slash(body, m.fx_object(m.hero_object('Attacks/Warrior/DashSlash')), crest='beast')
    w = max(CANVAS[0], layers_width(layers))
    s2 = Strip(w)
    for name in ('antic', 'leap'):
        seg = s.segments[name]
        s2.add(name, s.frames[seg['start']:seg['start'] + seg['count']], s.ms[seg['start']:seg['start'] + seg['count']])
    s2.add('slash', [compose_frame(f, e, w) for f, e in layers], [20.0] * len(layers))
    t = s2.save(out / 'crest_beast_attack_dash.webp')
    t['steps'] = [['antic', times[1]], ['leap', times[2]], ['slash', 'release']]
    timelines['crest_beast_attack_dash.webp'] = t

    # Wanderer dash attack, Sprint FSM: Wanderer Nml/Alt plays "Wanderer Dash
    # Attack (Alt)" -> Wanderer Attack Start (0.15 s lunge, the DashStab /
    # DashStabAlt object's DashStabEffect starts) -> Wanderer Recovery
    # ("Dash Attack Recover", velocity 0) -> Continue Sprint?.
    for key, body_name, slot, outname in (
            ('wanderer_attack_dash', 'Wanderer Dash Attack', 'DashStab', 'crest_wanderer_attack_dash.webp'),
            ('wanderer_dash_attack_alt', 'Wanderer Dash Attack Alt', 'DashStabAlt', 'crest_wanderer_dash_attack_alt.webp')):
        times = phase_times(key)
        body = m.clip('wanderer', body_name, fallback=False)
        fx = m.fx_object(m.slot_object('wanderer', slot))
        layers = m.slash(body, fx, crest='wanderer', fx_at_ms=1000 * times[1], min_ms=1000 * times[2])
        s = Strip()
        s.add('attack', [compose_frame(f, e, CANVAS[0]) for f, e in layers], [20.0] * len(layers))
        recover = m.clip('wanderer', 'Dash Attack Recover')
        s.add('recover', *m.frames(recover))
        t = s.save(out / outname)
        t['steps'] = [['attack', times[2]], ['recover', times[2] + len(recover.frames) / recover.fps]]
        timelines[outname] = t

    # Shaman dash attack, Sprint FSM: Shaman Antic ("Dash Attack Antic") ->
    # Shaman Leap ("Dash Attack Leap") -> Shaman Slash ("Dash Attack Slash";
    # the Attacks/Shaman/DashSlash object flies forward with its
    # "SlashEffect Dash", NailSlashTravel).
    times = phase_times('shaman_attack_dash')
    slash_clip = m.clip('shaman', 'Dash Attack Slash', fallback=False)
    fx = m.fx_object(m.hero_object('Attacks/Shaman/DashSlash'))
    s = Strip()
    s.add('antic', *m.frames(m.clip('shaman', 'Dash Attack Antic', fallback=False)))
    s.add('leap', *m.frames(m.clip('shaman', 'Dash Attack Leap', fallback=False)))
    layers = m.slash(slash_clip, fx, crest='shaman')
    w = max(CANVAS[0], layers_width(layers))
    s2 = Strip(w)
    for name in ('antic', 'leap'):
        seg = s.segments[name]
        s2.add(name, s.frames[seg['start']:seg['start'] + seg['count']], s.ms[seg['start']:seg['start'] + seg['count']])
    s2.add('slash', [compose_frame(f, e, w) for f, e in layers], [20.0] * len(layers))
    t = s2.save(out / 'crest_shaman_attack_dash.webp')
    t['steps'] = [['antic', times[1]], ['leap', times[2]], ['slash', times[2] + len(layers) * 0.02]]
    timelines['crest_shaman_attack_dash.webp'] = t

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

    def compose(layers, name, tail=False):
        """Frames on one canvas wide enough for every effect, centred on the
        pivot.  No idle tail: the pet returns to idle / fall / wall itself,
        so a mid-air slash never ends in a standing pose."""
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
        # Timings for the pet (no decoding on first play).
        timelines[name] = s.save(out / name)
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
            w = compose(m.slash(body, fx, crest=crest), f'crest_{crest}_{outname}.webp')
            print(f'{crest:9s} {outname:11s} body={body.name:10s} effect={fx[0].name if fx[0] else None!s:16s} '
                  f'pos=({fx[1]:.2f},{fx[2]:.2f}) scale=({fx[3]:.2f},{fx[4]:.2f}) rot={fx[5]:.0f} '
                  f'travel={fx[6]} canvas={w}')

    # -- charged slashes ------------------------------------------------------
    for crest in ('hunter', 'wanderer', 'reaper', 'witch', 'architect', 'shaman'):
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
                tr = m.charge_travel
                if e and tr:                     # NailSlashTravel (Shaman blade)
                    u = min(1.0, (t - start) / (tr[2] * 1000))
                    img, (ox, oy) = e
                    e = (img, (ox + tr[0] * u * PPU, oy - tr[1] * u * PPU))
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

    body = m.clip('beast', 'NeedleArt Dash', fallback=False)
    start = 1000 * phase_times('beast_attack_charged')[2]
    fx, active = m.charge_slash_frames('beast')
    layers = []
    end = max(len(body.frames) * 1000 / body.fps, start + active)
    for i in range(math.ceil(end / 20)):
        t = i * 20.0
        f = m.r.sprite(body.frames[min(len(body.frames) - 1, int(t * body.fps / 1000))])
        e = None
        if start <= t < start + active:
            for kt, img in fx:
                if kt <= t - start:
                    e = img
        layers.append((f, e))
    w = compose(layers, 'crest_beast_needle_art_dash.webp')
    print('beast heavy attack: Slash_Charged Effect at', round(start), 'ms; canvas', w)

    # Nail charge glow while Attack is held (hero objects "NA Charge" while
    # charging, "NA Charged" once ready; both loop).  Drawn by the pet over
    # whatever pose Hornet is in.
    for name, outname in (('NA Charge', 'charge_glow.webp'), ('NA Charged', 'charge_ready.webp')):
        go = m.find_named(name)
        fx = m.fx_object(go) if go is not None else None
        if not fx or not fx[0]:
            print('no', name, 'effect')
            continue
        clip = fx[0]
        frames = []
        blank = Image.new('RGBA', CANVAS)
        for fr in clip.frames:
            local = m.r.sprite(fr)
            img, (ox, oy) = m.place_canvas(local, fx[1], fx[2], fx[3], fx[4], fx[5])
            c = blank.copy()
            c.paste(img, (round(ox), round(oy)), img)
            frames.append(c)
        s = Strip()
        loop = clip.loopStart if clip.wrapMode == 1 else (0 if clip.wrapMode == 0 else None)
        s.add('loop', frames, [1000.0 / clip.fps] * len(frames), loop=loop)
        timelines[outname] = s.save(out / outname)
        print(name, '->', outname, len(frames), 'frames, loop from', loop, 'pos', (round(fx[1], 2), round(fx[2], 2)))

    # -- crest bind effects (Spell Control) ----------------------------------
    from PIL import ImageSequence

    def load_frames(name):
        im = Image.open(out / name)
        return [f.convert('RGBA') for f in ImageSequence.Iterator(im)]

    def overlay_at(frames, effects, step=20.0):
        """effects: [(start_ms, [(t_ms, [placed ...]) ...], stop_ms)] onto 20 ms frames."""
        res = []
        for i, f in enumerate(frames):
            t = i * step
            c = f.copy()
            for start, keys, stop in effects:
                te = t - start
                if te < 0 or te >= stop:
                    continue
                cur = None
                for kt, imgs in keys:
                    if kt <= te:
                        cur = imgs
                for img, (ox, oy) in cur or []:
                    layer = Image.new('RGBA', c.size)
                    layer.paste(img, (round(ox) + (c.width - CANVAS[0]) // 2, round(oy)), img)
                    c = Image.alpha_composite(c, layer)
            res.append(c)
        return res

    def anim(path, clip=None, crest='hunter'):
        keys, stop = m.animator_frames(m.hero_object(path), clip, crest)
        return keys, stop

    def tk2d_keys(path):
        clip, x, y, sx, sy, rot, _ = m.fx_object(m.hero_object(path))
        keys = [(i * 1000 / clip.fps, [m.place_canvas(m.r.sprite(f), x, y, sx, sy, rot)])
                for i, f in enumerate(clip.frames)]
        return keys, len(clip.frames) * 1000 / clip.fps

    # Beast Rage Bind: Warrior_Bind_antic_silk from the start.
    # Witch Bind: Whip_Bind_silk_antic from the start, the "Witch Bind" vines
    # from Witch Tentancles! (0.2 s).
    silk_beast = anim('Bind Effects/Warrior_Bind_antic_silk', 'Hornet_warrior_bind_silk')
    silk_witch = anim('Bind Effects/Whip_Bind_silk_antic', 'Witch Bind Antic Silk')
    vines = anim('Bind Effects/Witch Bind', 'Witch Bind')
    for crest, fx in (('beast', [(0, *silk_beast)]), ('witch', [(0, *silk_witch), (200, *vines)])):
        for where in ('ground', 'air'):
            name = f'crest_{crest}_bind_{where}.webp'
            if not (out / name).exists():
                continue
            frames = overlay_at(load_frames(name), fx)
            bc.alpha_gif(out / name, frames, [20.0] * len(frames))
            timelines[name] = {'frames_ms': [20.0] * len(frames),
                               'segments': {'all': {'start': 0, 'count': len(frames), 'loop': None}},
                               'canvas': list(frames[0].size)}
            print(name, 'bind effects added')

    # Shaman bind with the silk cocoon (Shaman_Bind_antic_silk start / loop /
    # end).  Ground: Shaman Silk? -> Bind Ground ("BindCharge Ground") ->
    # Binding 1.2 s -> Bind Burst -> Shaman End?.  Air: Bind Air -> Shaman Air
    # ("BindCharge Air" to its trigger) -> Shaman Fall (straight down until
    # grounded) -> Shaman Impact ("BindCharge Ground Land", cocoon ends) ->
    # Bind Ground with "BindCharge Ground Land" -> Binding 1.2 s -> burst.
    cs, cs_stop = anim('Bind Effects/Shaman_Bind_antic_silk', 'Hornet_shaman_bind_silk_start', 'shaman')
    cl, cl_stop = anim('Bind Effects/Shaman_Bind_antic_silk', 'Hornet_shaman_bind_silk_loop', 'shaman')
    ce, ce_stop = anim('Bind Effects/Shaman_Bind_antic_silk', 'Hornet_shaman_bind_silk_end', 'shaman')

    def silk_at(t):
        """Cocoon start then its loop, t ms after the bind began."""
        if t < cs_stop:
            keys, te = cs, t
        else:
            keys, te = cl, (t - cs_stop) % max(1.0, cl_stop)
        cur = []
        for kt, imgs in keys:
            if kt <= te:
                cur = imgs
        return cur

    def with_layers(body, layers):
        c = body.copy()
        for img, (ox, oy) in layers:
            lay = Image.new('RGBA', c.size)
            lay.paste(img, (round(ox), round(oy)), img)
            c = Image.alpha_composite(c, lay)
        return c

    def clip_frames_ms(clip, t0, t1, loop=True):
        res = []
        t = t0
        while t < t1:
            i = int(t * clip.fps / 1000)
            if i >= len(clip.frames):
                ls = clip.loopStart if loop and clip.wrapMode == 1 else len(clip.frames) - 1
                i = ls + (i - ls) % max(1, len(clip.frames) - ls) if loop and clip.wrapMode == 1 else len(clip.frames) - 1
            res.append(m.r.sprite(clip.frames[i]))
            t += 20
        return res

    sh = lambda n: m.clip('shaman', n, fallback=False)
    burst, end_clip = sh('BindCharge Heal Burst'), sh('BindCharge End')
    burst_ms = len(burst.frames) * 1000 / burst.fps
    end_ms = len(end_clip.frames) * 1000 / end_clip.fps

    def end_frames(clip, ms, keys):
        res = []
        for i, f in enumerate(clip_frames_ms(clip, 0, ms, loop=False)):
            cur = []
            for kt, imgs in keys:
                if kt <= i * 20:
                    cur = imgs
            res.append(with_layers(f, cur))
        return res

    # ground
    charge = sh('BindCharge Ground')
    s = Strip()
    body = clip_frames_ms(charge, 0, 1200)
    s.add('charge', [with_layers(f, silk_at(i * 20)) for i, f in enumerate(body)], [20.0] * len(body))
    s.add('burst', end_frames(burst, burst_ms, ce), [20.0] * math.ceil(burst_ms / 20))
    s.add('end', *m.frames(end_clip))
    t = s.save(out / 'crest_shaman_bind_ground.webp')
    t['steps'] = [['charge', 1.2], ['burst', 'release']]
    t['tail'] = {'air': 'end', 'ground': 'end'}
    timelines['crest_shaman_bind_ground.webp'] = t
    # air (the shell slam)
    air, land = sh('BindCharge Air'), sh('BindCharge Ground Land')
    air_trig = next((i for i, f in enumerate(air.frames) if getattr(f, 'triggerEvent', 0)), 3) * 1000 / air.fps
    s = Strip()
    seq = clip_frames_ms(air, 0, air_trig)
    s.add('air', [with_layers(f, silk_at(i * 20)) for i, f in enumerate(seq)], [20.0] * len(seq))
    # falling: the air clip's loop section with the looping cocoon (long
    # enough for any drop; the segment loops)
    fall = clip_frames_ms(air, air_trig, air_trig + 600)
    s.add('fall', [with_layers(f, silk_at(air_trig + i * 20)) for i, f in enumerate(fall)], [20.0] * len(fall), loop=0)
    impact = clip_frames_ms(land, 0, 1200)
    s.add('impact', end_frames(land, ce_stop, ce) + impact[len(end_frames(land, ce_stop, ce)):], [20.0] * len(impact))
    s.add('burst', *m.frames(burst))
    s.add('end', *m.frames(end_clip))
    t = s.save(out / 'crest_shaman_bind_air.webp')
    t['steps'] = [['air', air_trig / 1000], ['fall', 'release'], ['impact', '+1.2', 'shaman_bind_impact'],
                  ['burst', '+%.4f' % (burst_ms / 1000), 'shaman_bind_burst'], ['end', '+%.4f' % (end_ms / 1000)]]
    timelines['crest_shaman_bind_air.webp'] = t
    print('shaman binds: cocoon added; air bind slams down from', round(air_trig), 'ms')

    # Architect bind = Quick Craft (tool restore): Quick Craft Start (QuickCraft
    # Silk on) -> QC Start Ground/Air ("Quick Craft Ground"/"Air" to trigger 1)
    # -> Crafting Started (to trigger 2) -> Quick Craft Burst (Craft Flash,
    # TryReplenishTools) to the clip's end.
    qsilk = tk2d_keys('Tool Effects/QuickCraft Silk')
    flash = anim('Tool Effects/Craft Flash')
    for where, body_name in (('ground', 'Quick Craft Ground'), ('air', 'Quick Craft Air')):
        body = m.clip('hunter', body_name)
        trig = [i * 1000 / body.fps for i, f in enumerate(body.frames) if getattr(f, 'triggerEvent', 0)]
        frames = clip_frames_ms(body, 0, len(body.frames) * 1000 / body.fps, loop=False)
        frames = overlay_at(frames, [(0, *qsilk), (trig[-1], *flash)])
        bc.alpha_gif(out / f'crest_architect_bind_{where}.webp', frames, [20.0] * len(frames))
        timelines[f'crest_architect_bind_{where}.webp'] = {
            'frames_ms': [20.0] * len(frames),
            'segments': {'all': {'start': 0, 'count': len(frames), 'loop': None}},
            'canvas': list(frames[0].size)}
        print(f'architect quick craft ({where}): {len(frames) * 20} ms, burst at {round(trig[-1])} ms')

    (out / 'action-timelines.json').write_text(json.dumps(timelines, indent=1) + '\n')
    print('wrote', ', '.join(timelines))


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--game-data', type=Path,
                    default=ROOT / 'game_data/StreamingAssets/aa/StandaloneOSX')
    ap.add_argument('--output', type=Path, default=ASSETS)
    a = ap.parse_args()
    build(Moves(a.game_data), a.output)
