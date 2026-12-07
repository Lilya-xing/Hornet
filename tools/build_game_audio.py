#!/usr/bin/env python3
"""Build Hornet's per-crest action data (sounds, timings, motion) from Silksong.

Reads (never modifies) the locally installed game's Addressables bundles and
writes:

  audio/game/*.wav     the exact AudioClips the game plays for these actions
  crest-actions.json   physics constants, per-crest HeroControllerConfig
                       values, RandomAudioClipTables and, for every pet
                       action, a sound timeline and a motion program

Where the data comes from
-------------------------
* HeroController (Hero_Hornet prefab): RUN_SPEED, JUMP_SPEED, JUMP_STEPS,
  DASH_SPEED, MAX_FALL_VELOCITY, AIR_HANG_*, NAIL_CHARGE_* ...
* Physics2DSettings.m_Gravity (-60) and TimeManager fixed step (0.02 s) are
  read from globalgamemanagers when it is available.
* HeroControllerConfig assets (one per crest): attack duration / cooldown,
  downspike speed / antic / time, dash stab speed / time / steps ...
* HeroController.configs[]: the slash objects of every crest.  Their
  AudioSource clip, pitch and volume is what NailSlash.StartSlash() plays.
* RandomAudioClipTable assets (voice lines, cloak rustle ...): every
  probability, pitch / volume range, cooldown and "fair" multiplier.
* Charge slash objects: their Animator clip activates child "Audio Player
  Actor" objects at fixed times; those times are decoded from the clip.
* tk2d animation libraries: clip fps, frame count and trigger frames, which
  the PlayMaker FSMs wait for ("Tk2dPlayAnimationWithEvents").

The PlayMaker FSM flows (Silk Specials / Sprint / Nail Arts / Crest Attacks)
are encoded below as small programs.  Each step names the FSM state it comes
from; velocities and clip names are copied from those states.  Unity's
SetVelocityByScale uses negative speeds for "forward" (the hero sprite faces
left at +x scale), so FSM speed -50 is written here as forward 50.

    python3 tools/build_game_audio.py [--game-data .../StreamingAssets/aa/StandaloneOSX]
"""
from __future__ import annotations

import argparse
import json
import os
import struct
import sys
import wave
import zlib
from pathlib import Path

import UnityPy

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'assets'   # generated sprites, sounds and data (assets/res.qrc)
STEAM = (Path.home() / 'Library/Application Support/Steam/steamapps/common/'
         'Hollow Knight Silksong/Hollow Knight Silksong.app/Contents/Resources/Data')
UNITY_VERSION = '6000.0.50f1'
IS_ACTIVE = zlib.crc32(b'm_IsActive') & 0xffffffff

BUNDLES = [
    '94696d22b6ed0a74097d1bd58feb4dce_monoscripts.bundle',
    'heroloading_assets_all.bundle', 'herodynamic_assets_all.bundle',
    'herosfxstatic_assets_all.bundle', 'herostatic_assets_all.bundle',
    'sfxstatic_assets_shared.bundle', 'sfxdynamic_assets_shared.bundle',
    'sfxstaticpatch_assets_shared.bundle', 'fsmtemplates_assets_shared.bundle',
    'tk2danimations_assets_shared.bundle', 'animations_assets_shared.bundle',
    'herocontrollerconfigs.bundle', 'crestitems.bundle', 'audioobjects_assets_all.bundle',
]

CRESTS = ['hunter', 'wanderer', 'reaper', 'beast', 'witch', 'architect', 'shaman']
CONFIG_NAME = {'hunter': 'Default', 'wanderer': 'Wanderer', 'reaper': 'Reaper',
               'beast': 'Warrior', 'witch': 'Whip', 'architect': 'Toolmaster',
               'shaman': 'Shaman'}
ANIM_LIB = {'hunter': 'Knight', 'wanderer': 'Hornet CrestWeapon Dagger Anim',
            'reaper': 'Hornet CrestWeapon Scythe Anim',
            'beast': 'Hornet CrestWeapon Warrior Anim',
            'witch': 'Hornet CrestWeapon Whip Anim',
            'architect': 'Hornet CrestWeapon Drill Lance Anim',
            'shaman': 'Hornet CrestWeapon Shaman Anim'}


# --------------------------------------------------------------------------
# Unity access
# --------------------------------------------------------------------------
class Game:
    def __init__(self, data: Path):
        UnityPy.config.FALLBACK_UNITY_VERSION = UNITY_VERSION
        found = {}
        for dp, _, files in os.walk(data):
            for f in files:
                if f in BUNDLES:
                    found[f] = os.path.join(dp, f)
        missing = [b for b in BUNDLES if b not in found]
        if missing:
            raise SystemExit(f'missing bundles under {data}: {missing}')
        self.env = UnityPy.load(*found.values())
        self.by_file = {}
        for o in self.env.objects:
            self.by_file.setdefault(o.assets_file.name, {})[o.path_id] = o
        self._script = {}
        self.ggm = None
        for cand in (data.parents[2] / 'globalgamemanagers', data.parents[1] / 'globalgamemanagers'):
            if cand.exists():
                self.ggm = cand
                break

    def get(self, owner, pptr):
        if not pptr or pptr.get('m_PathID', 0) == 0:
            return None
        fid = pptr['m_FileID']
        if fid == 0:
            name = owner.assets_file.name
        else:
            name = owner.assets_file.externals[fid - 1].path.split('/')[-1].split('.')[0]
        return self.by_file.get(name, {}).get(pptr['m_PathID'])

    def script(self, o):
        if o.path_id not in self._script:
            try:
                self._script[o.path_id] = o.read().m_Script.read().m_ClassName
            except Exception:
                self._script[o.path_id] = None
        return self._script[o.path_id]

    def monos(self, script):
        for o in self.env.objects:
            if o.type.name == 'MonoBehaviour' and self.script(o) == script:
                yield o

    def tree(self, o):
        return o.read_typetree()

    def name(self, o):
        t = o.read_typetree()
        if t.get('m_Name'):
            return t['m_Name']
        if 'm_GameObject' in t:
            g = self.get(o, t['m_GameObject'])
            if g is not None:
                return g.read_typetree()['m_Name']
        return ''

    def components(self, go):
        return [c for c in (self.get(go, x['component']) for x in go.read_typetree()['m_Component']) if c]

    def children(self, go):
        tr = next(c for c in self.components(go) if c.type.name == 'Transform')
        out = []
        for ch in tr.read_typetree()['m_Children']:
            t = self.get(tr, ch)
            out.append(self.get(t, t.read_typetree()['m_GameObject']))
        return out

    def path(self, go):
        parts = []
        tr = next(c for c in self.components(go) if c.type.name == 'Transform')
        while tr is not None:
            t = tr.read_typetree()
            parts.append(self.get(tr, t['m_GameObject']).read_typetree()['m_Name'])
            tr = self.get(tr, t['m_Father'])
        return '/'.join(reversed(parts))

    def find_go(self, suffix):
        for o in self.env.objects:
            if o.type.name == 'GameObject' and o.read_typetree()['m_Name'] == suffix.split('/')[-1]:
                if self.path(o).endswith(suffix):
                    return o
        raise KeyError(suffix)


# --------------------------------------------------------------------------
# Extraction helpers
# --------------------------------------------------------------------------
class Extractor:
    def __init__(self, game: Game, audio_dir: Path):
        self.g = game
        self.audio_dir = audio_dir
        self.clips = {}          # clip name -> {"file","length"}
        self.tables = {}
        self._clip_objs = {}
        for o in game.env.objects:
            if o.type.name == 'AudioClip':
                self._clip_objs.setdefault(o.read_typetree()['m_Name'], o)
        self.anim = {}
        for o in game.monos('tk2dSpriteAnimation'):
            lib = game.name(o)
            clips = {}
            for c in o.read_typetree()['clips']:
                fr = c['frames']
                clips[c['name']] = {
                    'fps': c['fps'], 'frames': len(fr),
                    'triggers': [i for i, f in enumerate(fr) if f.get('triggerEvent')]}
            if lib in ANIM_LIB.values():
                self.anim[lib] = clips

    # -- animation -------------------------------------------------------
    def clip(self, crest, name):
        for lib in (ANIM_LIB[crest], 'Knight'):
            c = self.anim.get(lib, {}).get(name)
            if c:
                return c
        raise KeyError(f'{crest}: no tk2d clip {name!r}')

    def dur(self, crest, name):
        c = self.clip(crest, name)
        return round(c['frames'] / c['fps'], 4)

    def trig(self, crest, name, index=0):
        """Time of the n-th trigger frame (Tk2dPlayAnimationWithEvents)."""
        c = self.clip(crest, name)
        if len(c['triggers']) <= index:
            return self.dur(crest, name)
        return round(c['triggers'][index] / c['fps'], 4)

    # -- audio -----------------------------------------------------------
    def wav(self, name):
        if name in self.clips:
            return self.clips[name]['file']
        o = self._clip_objs.get(name)
        if o is None:
            raise KeyError(f'AudioClip {name!r} not found')
        clip = o.read()
        samples = clip.samples
        data = next(iter(samples.values()))
        fname = name.replace(' ', '_') + '.wav'
        (self.audio_dir / fname).write_bytes(data)
        with wave.open(str(self.audio_dir / fname)) as w:
            length = w.getnframes() / w.getframerate()
        self.clips[name] = {'file': fname, 'length': round(length, 4)}
        return fname

    def clip_of(self, owner, pptr):
        o = self.g.get(owner, pptr)
        return None if o is None else o.read_typetree()['m_Name']

    def table(self, name):
        if name in self.tables:
            return name
        for o in self.g.monos('RandomAudioClipTable'):
            t = o.read_typetree()
            if t['m_Name'] != name:
                continue
            clips = []
            for c in t['clips']:
                cn = self.clip_of(o, c['Clip'])
                if cn and cn in self._clip_objs:
                    clips.append([c['Probability'], self.wav(cn)])
            others = [self.g.name(self.g.get(o, x)) for x in t.get('addCooldownTo', [])]
            self.tables[name] = {
                'clips': clips, 'pitch': [t['pitchMin'], t['pitchMax']],
                'volume': [t['volumeMin'], t['volumeMax']],
                'chance': t['totalProbability'],
                'noRepeat': bool(t['disallowRepeatingPrevious']),
                'fair': t['unselectedMultiplier'], 'cooldown': t['cooldownDuration'],
                'voice': t['type'] != 0, 'priority': t['priority'],
                'cooldownTo': [x for x in others if x]}
            for other in self.tables[name]['cooldownTo']:
                self.table(other)
            return name
        raise KeyError(f'RandomAudioClipTable {name!r}')

    def source(self, go):
        """AudioSource on a slash object: what NailSlash.StartSlash plays."""
        for c in self.g.components(go):
            if c.type.name == 'AudioSource':
                a = c.read_typetree()
                cn = self.clip_of(c, a['m_audioClip'])
                if cn:
                    return {'clip': self.wav(cn), 'pitch': [a['m_Pitch']] * 2, 'volume': a['m_Volume']}
        return None

    def activation(self, go, t0=0.0):
        """Sounds fired when a charge slash object is activated."""
        out = []
        comps = self.g.components(go)
        for c in comps:
            if c.type.name != 'MonoBehaviour' or self.g.script(c) != 'PlayRandomAudioEvent':
                continue
            a = c.read_typetree()
            if not a.get('playOnEnable'):
                continue
            if a['table']['m_PathID']:
                vol = None
                if a.get('useOwnAudio'):
                    src = [x for x in comps if x.type.name == 'AudioSource']
                    vol = src[0].read_typetree()['m_Volume'] if src else None
                ev = {'t': t0, 'table': self.table(self.g.name(self.g.get(c, a['table'])))}
                if vol is not None:
                    ev['sourceVolume'] = vol
                out.append(ev)
            else:
                e = a['audioEvent']
                names = [self.clip_of(c, x) for x in e['Clips']]
                names = [n for n in names if n]
                if names:
                    out.append({'t': t0, 'clip': self.wav(names[0]),
                                'pitch': [e['PitchMin'], e['PitchMax']], 'volume': e['Volume']})
        animator = [c for c in comps if c.type.name == 'Animator']
        animated = {}
        if animator:
            ctrl = self.g.get(animator[0], animator[0].read_typetree()['m_Controller'])
            ct = ctrl.read_typetree()
            clip = self.g.get(ctrl, ct['m_AnimationClips'][0]).read_typetree()
            binds = clip['m_ClipBindingConstant']['genericBindings']
            paths = {}

            def walk(g, prefix):
                for ch in self.g.children(g):
                    n = prefix + ch.read_typetree()['m_Name']
                    paths[zlib.crc32(n.encode()) & 0xffffffff] = (n, ch)
                    walk(ch, n + '/')
            walk(go, '')
            state = {}
            for t, keys in decode_streamed(clip['m_MuscleClip']['m_Clip']['data']['m_StreamedClip']['data']):
                for idx, value in keys:
                    b = binds[idx] if idx < len(binds) else None
                    if not b or b['attribute'] != IS_ACTIVE or b['path'] not in paths:
                        continue
                    n, ch = paths[b['path']]
                    if value > 0.5 and state.get(n) is not True:
                        animated.setdefault(n, []).append(max(0.0, t))
                    state[n] = value > 0.5
            for n, times in animated.items():
                child = paths[zlib.crc32(n.encode()) & 0xffffffff][1]
                for t in times:
                    out += self.activation(child, round(t0 + t, 4))
        for ch in self.g.children(go):
            ct = ch.read_typetree()
            if ct['m_IsActive'] and ct['m_Name'] not in animated:
                out += self.activation(ch, t0)
        return out


def decode_streamed(words):
    raw = struct.pack('<%dI' % len(words), *words)
    p = 0
    frames = []
    while p < len(raw):
        t, n = struct.unpack_from('<fI', raw, p)
        p += 8
        keys = []
        for _ in range(n):
            idx, = struct.unpack_from('<I', raw, p)
            value = struct.unpack_from('<4f', raw, p + 4)[3]
            p += 20
            keys.append((idx, value))
        frames.append((t, keys))
    return frames


# --------------------------------------------------------------------------
# Action programs
# --------------------------------------------------------------------------
def snd(t, clip, pitch=(1.0, 1.0), volume=1.0):
    return {'t': round(t, 4), 'clip': clip, 'pitch': list(pitch), 'volume': volume}


def tab(t, table):
    return {'t': round(t, 4), 'table': table}


def at(events, t0):
    return [dict(e, t=round(e['t'] + t0, 4)) for e in events]


def build(game: Game, ex: Extractor):
    g = game
    hc_obj = next(g.monos('HeroController'))
    hc = hc_obj.read_typetree()
    configs = {o.read_typetree()['m_Name']: o.read_typetree() for o in g.monos('HeroControllerConfig')}
    configs.update({o.read_typetree()['m_Name']: o.read_typetree() for o in g.monos('HeroControllerConfigWarrior')})

    # ---- slash objects per crest (HeroController.configs) ---------------
    groups = {}
    for grp in hc['configs']:
        cfg = g.get(hc_obj, grp['Config'])
        groups[cfg.read_typetree()['m_Name']] = grp
    slots = {}
    for crest in CRESTS:
        grp = groups[CONFIG_NAME[crest]]
        s = {}
        for slot in ('NormalSlashObject', 'AlternateSlashObject', 'UpSlashObject',
                     'DownSlashObject', 'AltDownSlashObject', 'WallSlashObject', 'ChargeSlash'):
            go = g.get(hc_obj, grp[slot])
            if go is not None:
                s[slot] = go
        slots[crest] = s

    def slash_sound(crest, slot, t=0.0):
        e = ex.source(slots[crest][slot])
        return dict(e, t=round(t, 4))

    def obj_sound(path, t=0.0):
        e = ex.source(g.find_go(path))
        return dict(e, t=round(t, 4))

    # Attack() plays HeroController.attackAudioTable before every slash.
    voice_attack = ex.table(g.name(g.get(hc_obj, hc['attackAudioTable'])))
    voice_heavy = ex.table('Attack Heavy Hornet Voice')
    voice_art = ex.table('Attack Needle Art Hornet Voice')
    grunt = ex.table(g.name(g.get(hc_obj, hc['gruntAudioTable'])))
    cloak = ex.table('small_movement_cloak')
    release_burst = ex.wav('hornet_needle_art_release_burst')     # Nail Arts: Antic Type

    cfg = {c: configs[CONFIG_NAME[c]] for c in CRESTS}
    actions = {}

    def charge_slash(crest, t0):
        return ex.activation(slots[crest]['ChargeSlash'], t0)

    for crest in CRESTS:
        c = cfg[crest]
        A = lambda name, **kw: actions.__setitem__(f'{crest}_{name}', kw)

        # -- ordinary slashes: HeroController.Attack() -> NailSlash.StartSlash
        normal = {'sounds': [tab(0, voice_attack), slash_sound(crest, 'NormalSlashObject')]}
        if crest == 'architect':
            # Toolmaster slashes have NailSlash.drillPull: HeroController.DrillDash
            # -> Recoil(forward, RECOIL_HOR_STEPS, RECOIL_HOR_VELOCITY_DRILLDASH).
            push = {'t': 0, 'vx': hc['RECOIL_HOR_VELOCITY_DRILLDASH'], 'every': True, 'keepInput': True,
                    'gravity': True}
            normal['program'] = [push, {'t': round(hc['RECOIL_HOR_STEPS'] * 0.02, 4), 'release': True}]
        A('attack', **normal)
        alt = dict(normal, sounds=[tab(0, voice_attack), slash_sound(crest, 'AlternateSlashObject')])
        A('attack_alt', **alt)
        A('attack_up', sounds=[tab(0, voice_attack), slash_sound(crest, 'UpSlashObject')])
        A('wall_slash', sounds=[tab(0, voice_attack), slash_sound(crest, 'WallSlashObject')],
          program=[{'t': 0, 'wallSlash': bool(c['wallSlashSlowdown'])}, {'t': 0, 'release': True}])

    # -- down attacks ------------------------------------------------------
    # Hunter: DownSlashType DownSpike, DownspikeThrusts.
    d = cfg['hunter']
    actions['hunter_attack_down'] = {
        'sounds': [tab(0, voice_attack), slash_sound('hunter', 'DownSlashObject', d['downspikeAnticTime'])],
        'program': [
            # DownAttack(): clamp vy to DOWNSPIKE_ANTIC_CLAMP_VEL_Y, gravity off,
            # velocity *= DOWNSPIKE_ANTIC_DECELERATION each fixed step.
            {'t': 0, 'gravity': False, 'clampVy': [hc['DOWNSPIKE_ANTIC_CLAMP_VEL_Y']['Start'],
                                                    hc['DOWNSPIKE_ANTIC_CLAMP_VEL_Y']['End']],
             'decel': hc['DOWNSPIKE_ANTIC_DECELERATION']},
            # Downspike(): (±speed, -speed) for downspikeTime.
            {'t': d['downspikeAnticTime'], 'vx': d['downspikeSpeed'], 'vy': -d['downspikeSpeed'],
             'every': True, 'gravity': False, 'endOnLand': True},
            {'t': round(d['downspikeAnticTime'] + d['downspikeTime'], 4), 'gravity': True, 'release': True}]}
    # Wanderer: DownSlashType Slash (an ordinary downward NailSlash).
    actions['wanderer_attack_down'] = {
        'sounds': [tab(0, voice_attack), slash_sound('wanderer', 'DownSlashObject')]}
    actions['wanderer_attack_down_alt'] = {
        'sounds': [tab(0, voice_attack), slash_sound('wanderer', 'AltDownSlashObject')]}
    # Reaper: Crest Attacks "Rpr Downslash Antic" -> "Rpr Downslash" -> "Fall".
    antic = ex.dur('reaper', 'v3 Down Slash Antic')
    actions['reaper_attack_down'] = {
        'sounds': [tab(0, voice_attack), obj_sound('Attacks/Scythe/DownSlash New', antic)],
        'program': [
            # Antic runs DecelerateV2 0.85 *and* DecelerateXY 0.8 every step:
            # Hornet all but stops in the air before the slash.
            {'t': 0, 'gravity': False, 'decel': round(0.85 * 0.8, 4)},
            {'t': antic, 'vx': 30.0, 'vy': -30.0, 'decel': 0.7, 'gravity': False, 'endOnLand': True},
            {'t': round(antic + ex.dur('reaper', 'v3 Down Slash'), 4), 'gravity': True, 'release': True}]}
    # Beast (Warrior): "SpinBall Antic" -> "SpinBall Launch" -> "SpinBall Start/Air".
    antic = ex.dur('beast', 'SpinBall Antic')
    launch = ex.dur('beast', 'SpinBall Launch')
    actions['beast_attack_down'] = {
        'sounds': [tab(0, voice_attack), obj_sound('Attacks/Warrior/SpinSlash', antic + launch)],
        'program': [
            {'t': 0, 'vx': 10.0, 'vy': 5.0, 'decelY': 0.9, 'gravity': False},
            {'t': antic, 'vx': 25.0, 'gravity': True},
            # SpinBall Air: AddForce2d (0, -90) every fixed step.
            {'t': round(antic + launch, 4), 'gravity': True, 'extraGravity': 90.0, 'endOnLand': True}]}
    # Witch: "Witch Downslash Antic" -> "Witch Downslash" (gravity back after 0.1 s).
    antic = ex.dur('witch', 'DownSpike Antic')
    actions['witch_attack_down'] = {
        'sounds': [tab(0, voice_attack), obj_sound('Attacks/Witch/DownSlash New', antic)],
        'program': [
            {'t': 0, 'decel': 0.98},
            {'t': antic, 'vy': -10.0, 'addVx': 5.0, 'clampVx': 25.0, 'decel': 0.78 * 0.9, 'gravity': False},
            {'t': round(antic + 0.1, 4), 'decel': 0.78 * 0.9, 'gravity': True},
            {'t': round(antic + ex.dur('witch', 'DownSpike'), 4), 'vx': 0.0, 'vy': 0.0, 'release': True}]}
    # Architect (Toolmaster): "ToolM ChargeStart" -> "ToolM ChargeCancelable"
    # -> "ToolM Antic" -> "Drill Uncharged".
    t1 = ex.dur('architect', 'DownSpike Charge')
    t2 = round(t1 + ex.dur('architect', 'DownSpike Antic'), 4)
    actions['architect_attack_down'] = {
        'sounds': [tab(0, voice_attack),
                   snd(0, ex.wav('hornet_architect_charge_attack_in_air_start'), (0.95, 1.05)),
                   snd(t1, ex.wav('hornet_architect_charge_prep_short'), (0.95, 1.05)),
                   snd(t2, ex.wav('hornet_architect_charge_attack_slashes_short'), (0.95, 1.05)),
                   obj_sound('Attacks/Toolmaster/DownSlash New', t2)],
        'stopAt': {'clip': 'hornet_architect_charge_prep_short', 't': t1 + 0.0},
        'program': [
            {'t': 0, 'vx': -1.5, 'vy': 1.5, 'every': True, 'gravity': False},
            {'t': t1, 'vx': 0.0, 'vy': 0.0, 'gravity': False},
            {'t': t2, 'vx': 12.0, 'vy': -8.0, 'gravity': False, 'endOnLand': True},
            {'t': round(t2 + ex.dur('architect', 'DownSpike'), 4), 'gravity': True, 'release': True}]}
    # Shaman: "Shaman Downslash Antic" (trigger frame) -> "Shaman Downslash".
    antic = ex.trig('shaman', 'DownSlash')
    actions['shaman_attack_down'] = {
        'sounds': [tab(0, voice_attack), obj_sound('Attacks/Shaman/DownSlash', antic)],
        'program': [
            {'t': 0, 'gravity': False, 'clampVy': [0.0, 999.0], 'decelX': 0.9},
            {'t': antic, 'vx': -10.0, 'vy': 12.0, 'decelX': 0.9, 'gravity': True},
            {'t': ex.dur('shaman', 'DownSlash'), 'release': True}]}

    # -- dash attacks (Sprint FSM) -------------------------------------------
    def dash_single(crest, clips):
        """Attack Antic -> Attack Dash Start/Attack Dash -> Attack Recovery."""
        k = cfg[crest]
        sounds, prog, t = [], [], 0.0
        for step, clip in enumerate(clips):
            antic_name = 'Dash Attack Antic' if len(clips) == 1 else f'Dash Attack Antic {step + 1}'
            sounds.append(snd(t, ex.wav('hornet_new_kickoff')))                  # Attack Antic
            prog.append({'t': round(t, 4), 'gravity': False, 'decelX': 0.85})       # DecelerateXY
            t += ex.dur(crest, antic_name)
            sounds.append(tab(t, voice_heavy))                                    # Attack Dash Start
            sounds.append(snd(t, ex.wav(clip), (0.9, 1.1)))
            # Attack Dash Start / Attack Dash: SetVelocity once, DecelerateXY 0.925.
            prog.append({'t': round(t, 4), 'vx': -k['dashStabSpeed'], 'decelX': 0.925, 'gravity': False})
            t += k['dashStabTime']
        prog.append({'t': round(t, 4), 'decelX': 0.8, 'gravity': True})          # Attack Recovery
        prog.append({'t': round(t + ex.dur(crest, 'Dash Attack Recover'), 4), 'release': True})
        return {'sounds': sounds, 'program': prog}

    actions['hunter_attack_dash'] = dash_single('hunter', ['hornet_sword_4'])
    # Witch: dashStabSteps 2, "Set Audio Witch" picks slash_4 then slash_3.
    actions['witch_attack_dash'] = dash_single('witch', ['hornet_witch_slash_4', 'hornet_witch_slash_3'])

    # Reaper: "Reaper Antic" -> "Reaper Upper" -> "Reaper End".
    antic = ex.dur('reaper', 'Dash Upper Antic')
    upper = ex.dur('reaper', 'Dash Upper')
    actions['reaper_attack_dash'] = {
        'sounds': [tab(0, voice_attack), snd(antic, ex.wav('hornet_reaper_dash_scrape')),
                   obj_sound('Attacks/Scythe/DashUpper Slash', antic)],
        'program': [{'t': 0, 'decel': 0.65},
                    # Reaper Upper: forward 50 with DecelerateXY 0.85; vertical
                    # speed follows the state's CurveFloat over 0.3 s.
                    {'t': antic, 'vx': 50.0, 'decelX': 0.85, 'gravity': False,
                     'vyCurve': {'time': 0.3, 'keys': [[0.0, 2.5], [0.35, 25.0], [1.0, 7.0]]}},
                    {'t': round(antic + upper, 4), 'vy': 7.0, 'gravity': True, 'release': True}]}
    # Wanderer: "Wanderer Nml" (anim trigger) -> "Nml Audio" -> "Attack Start" (0.15 s).
    for name, anim, clip in (('attack_dash', 'Wanderer Dash Attack', 'hornet_wanderer_dash_sword_1'),
                             ('dash_attack_alt', 'Wanderer Dash Attack Alt', 'hornet_wanderer_dash_sword_2')):
        t = ex.trig('wanderer', anim)
        actions[f'wanderer_{name}'] = {
            'sounds': [snd(t, ex.wav(clip)), tab(t, voice_heavy)],
            'program': [{'t': 0, 'keepVx': True, 'gravity': False},
                        {'t': t, 'vx': -cfg['wanderer']['dashStabSpeed'], 'every': True, 'gravity': False},
                        # Wanderer Recovery: "Dash Attack Recover" with velocity 0, then control.
                        {'t': round(t + 0.15, 4), 'vx': 0.0, 'every': True, 'gravity': True},
                        {'t': round(t + 0.15 + ex.dur('wanderer', 'Dash Attack Recover'), 4), 'release': True}]}
    # Beast: "Warrior Antic" -> "Warrior Leap" -> "Warrior Slash" (until landing).
    antic = ex.dur('beast', 'Dash Attack Antic')
    leap = ex.dur('beast', 'Dash Attack Leap')
    actions['beast_attack_dash'] = {
        'sounds': [snd(0, ex.wav('hornet_beast_dash_attack_foley')),
                   obj_sound('Attacks/Warrior/DashSlash', antic + leap)],
        'program': [{'t': 0, 'keepVx': True, 'gravity': True},
                    {'t': antic, 'vx': 20.0, 'vy': 18.0, 'gravity': True},
                    # Warrior Slash: AddForce2d (0, -60) every fixed step.
                    {'t': round(antic + leap, 4), 'gravity': True, 'extraGravity': 60.0, 'endOnLand': True}]}
    # Shaman: "Shaman Antic" -> "Shaman Leap" -> "Shaman Slash".
    antic = ex.dur('shaman', 'Dash Attack Antic')
    leap = ex.dur('shaman', 'Dash Attack Leap')
    actions['shaman_attack_dash'] = {
        'sounds': [snd(0, ex.wav('hornet_beast_dash_attack_foley')), tab(antic, voice_attack),
                   obj_sound('Attacks/Shaman/DashSlash', antic + leap)],
        'program': [{'t': 0, 'keepVx': True, 'gravity': True},
                    {'t': antic, 'vy': 14.5, 'vx': 10.0, 'every': 'vx', 'gravity': True},
                    {'t': round(antic + leap, 4), 'vx': -8.0, 'vy': 10.0, 'decel': 0.9, 'gravity': True,
                     'endOnLand': True}]}
    # Architect: "Drill Charge Start" -> "Drill Charge" -> "Drill Antic/Type"
    # -> "Drill Attack Unch" (Wait 0.15).
    t1 = ex.dur('architect', 'Dash Attack Charge')
    t2 = round(t1 + ex.dur('architect', 'Dash Attack Antic'), 4)
    actions['architect_attack_dash'] = {
        'sounds': [snd(0, ex.wav('hornet_architect_charge_attack_grounded_start'), (0.95, 1.05)),
                   snd(t1, ex.wav('hornet_architect_charge_prep_long'), (0.95, 1.05)),
                   tab(t2, voice_attack),
                   snd(t2, ex.wav('hornet_architect_charge_attack_slashes_short'), (0.95, 1.05))],
        'stopAt': {'clip': 'hornet_architect_charge_prep_long', 't': t2},
        'program': [{'t': 0, 'decelX': 0.9, 'gravity': True},
                    {'t': t2, 'vx': 22.0, 'gravity': False},
                    {'t': round(t2 + 0.15, 4), 'vx': 0.0, 'gravity': True},
                    {'t': round(t2 + 0.15 + ex.dur('architect', 'Dash Attack Recover'), 4), 'release': True}]}

    # -- charged attacks (Nail Arts FSM) ---------------------------------------
    def charged(crest, antic_t, extra_sounds, program):
        return {'sounds': [snd(0, release_burst)] + extra_sounds + charge_slash(crest, antic_t),
                'program': program}

    t = ex.trig('hunter', 'Slash_Charged')
    actions['hunter_attack_charged'] = charged('hunter', t, [], [
        {'t': 0, 'decel': 0.85, 'gravity': True}, {'t': ex.dur('hunter', 'Slash_Charged'), 'release': True}])
    t = ex.trig('reaper', 'Slash_Charged')
    actions['reaper_attack_charged'] = charged('reaper', t, [snd(0, ex.wav('hornet_reaper_nailart_start_on_flash'))], [
        {'t': 0, 'vy': 10.0, 'onlyGrounded': True, 'gravity': True},              # Reaper Kickoff
        {'t': 0.02, 'decel': 0.85, 'gravity': True},                              # Antic Rpr
        {'t': ex.dur('reaper', 'Slash_Charged'), 'release': True}])
    t = ex.trig('wanderer', 'Slash_Charged')
    actions['wanderer_attack_charged'] = charged('wanderer', t, [snd(t, ex.wav('hornet_wanderer_needle_art'))], [
        {'t': 0, 'decel': 0.85, 'gravity': True},
        {'t': t, 'vx': 45.0, 'vy': 0.0, 'decelX': 0.78, 'accelY': [0.25, -10.0], 'gravity': False},  # Wanderer Attack
        {'t': ex.dur('wanderer', 'Slash_Charged'), 'release': True}])
    # Beast: Antic Type WARRIOR -> "Warrior2 Antic" (NeedleArt Dash) -> Leap -> Slash.
    t1 = ex.trig('beast', 'NeedleArt Dash', 0)
    t2 = ex.trig('beast', 'NeedleArt Dash', 1)
    actions['beast_attack_charged'] = {
        'sounds': [snd(0, release_burst), snd(t1, ex.wav('hornet_jump_nogap')),
                   snd(t2, ex.wav('hornet_reaper_needle_art'), (1.15, 1.15))]
                  + charge_slash('beast', t2),
        'program': [{'t': 0, 'decel': 0.85, 'gravity': True},
                    {'t': t1, 'vx': 15.0, 'gravity': True},
                    {'t': t2, 'decel': 0.85, 'gravity': True},                 # Warrior2 Slash
                    {'t': ex.dur('beast', 'NeedleArt Dash'), 'vx': 0.0, 'release': True}]}
    # Witch: chargeSlashChain -> "Begin Spin" plays the needle art clip.
    t = ex.trig('witch', 'Slash_Charged')
    actions['witch_attack_charged'] = charged('witch', t, [snd(t, ex.wav('hornet_witch_needle_art'))], [
        {'t': 0, 'decel': 0.85, 'gravity': True}, {'t': ex.dur('witch', 'Slash_Charged'), 'release': True}])
    # Architect: "Antic Drill" (pulls back 30) -> "Drill Sfx" -> "Do Lunge"
    # (chargeSlashLungeSpeed / chargeSlashLungeDeceleration).
    t = ex.trig('architect', 'Slash_Charged')
    k = cfg['architect']
    actions['architect_attack_charged'] = charged('architect', t, [snd(t, ex.wav('hornet_architect_charge_attack'))], [
        {'t': 0, 'vx': -30.0, 'decelX': 0.83, 'gravity': True},                     # Antic Drill
        {'t': t, 'vx': -k['chargeSlashLungeSpeed'], 'decel': k['chargeSlashLungeDeceleration'], 'gravity': True},
        {'t': ex.dur('architect', 'Slash_Charged'), 'release': True}])
    t = ex.trig('shaman', 'Slash_Charged')
    actions['shaman_attack_charged'] = charged('shaman', t, [], [
        {'t': 0, 'vy': 10.0, 'onlyGrounded': True, 'gravity': True},              # Shaman Kickoff
        {'t': 0.02, 'decel': 0.85, 'gravity': True},
        {'t': ex.dur('shaman', 'Slash_Charged'), 'release': True}])

    # -- crest moves that follow a hit in game ----------------------------------
    contact = ex.wav('hornet_witch_downslash_contact')
    actions['witch_sprint_followup'] = {                          # Sprint: "Witch Lash To"
        'sounds': [snd(0, contact)],
        'program': [{'t': 0, 'vx': 35.0, 'every': True, 'gravity': False},
                    {'t': 0.08, 'vx': 0.0, 'gravity': True, 'release': True}]}
    actions['witch_downspike_followup'] = {                       # Crest Attacks: "Witch Lash Aimless"
        'sounds': [snd(0, contact)],
        'program': [{'t': 0, 'vx': 35.0, 'vy': -35.0, 'gravity': False, 'endOnLand': True},
                    {'t': 0.08, 'vx': 0.0, 'vy': 0.0, 'gravity': True, 'release': True}]}
    actions['witch_revenge_slash'] = {                            # Crest Attacks: "Revenge Antic/Slash"
        'sounds': [obj_sound('Attacks/Witch/RevengeSlash')],
        'program': [{'t': 0, 'gravity': False},
                    {'t': ex.dur('witch', 'Revenge Slash'), 'gravity': True, 'release': True}]}
    actions['architect_drill_grind'] = {                          # Crest Attacks: "Drill Grind"
        'sounds': [],
        'program': [{'t': 0, 'vx': 8.0, 'vy': -8.0, 'gravity': False},
                    {'t': ex.dur('architect', 'Drill Grind'), 'gravity': True, 'release': True}]}
    actions['architect_drill_grind_charged'] = {
        'sounds': [snd(0, ex.wav('hornet_architect_charge_attack_slashes_long'), (0.95, 1.05))],
        'program': [{'t': 0, 'vx': 8.0, 'vy': -8.0, 'gravity': False},
                    {'t': ex.dur('architect', 'Drill Grind Charged'), 'gravity': True, 'release': True}]}
    actions['beast_dash_spinball'] = dict(actions['beast_attack_down'])

    # -- taunt (Silk Specials: Taunt Check -> Silk Check -> Silk Taunt -> Voice
    #    Type -> Beast/Standard -> Taunt Antic -> Taunt -> Taunt Slash -> End) ----
    for crest in CRESTS:
        voice = ex.table('hornet_taunt_beast' if crest == 'beast' else 'Taunt Hornet Voice')
        clip = ex.clip(crest, 'Taunt')
        trig1 = ex.trig(crest, 'Taunt', 0)
        trig2 = ex.trig(crest, 'Taunt', 1)
        actions[f'{crest}_taunt'] = {
            'sounds': [snd(0, ex.wav('hornet_taunt_silk')),          # Silk Taunt
                       tab(0, voice),                                 # Beast / Standard
                       snd(0, ex.wav('hornet_taunt')),               # Taunt Antic
                       snd(trig1, ex.wav('sword_5')),                # Taunt
                       tab(trig2, cloak)],                           # Taunt End
            'program': [{'t': 0, 'vx': 0.0, 'gravity': True},
                        {'t': round(clip['frames'] / clip['fps'], 4), 'release': True}],
            'anim': {'fps': clip['fps'], 'frames': clip['frames'], 'triggers': clip['triggers']}}

    # -- locomotion (HeroAudioController / HeroController) ----------------------
    audio_ctrl = next(g.monos('HeroAudioController'))
    act = audio_ctrl.read_typetree()

    def ctrl_source(field, pitch=None):
        src = g.get(audio_ctrl, act[field])
        a = src.read_typetree()
        e = {'t': 0, 'clip': ex.wav(ex.clip_of(src, a['m_audioClip'])),
             'pitch': list(pitch or (a['m_Pitch'], a['m_Pitch'])), 'volume': a['m_Volume']}
        if a['Loop']:
            e['loop'] = True
        return e

    # PlaySound(): JUMP / WALLJUMP randomise pitch 0.9-1.1; SOFT_LANDING
    # randomises the jump source instead, so the landing itself stays at 1.0.
    actions['jump'] = {'sounds': [ctrl_source('jump', (0.9, 1.1))]}
    actions['wall_jump'] = {'sounds': [ctrl_source('walljump', (0.9, 1.1))]}
    # BackOnGround() spawns softLandingEffectPrefab: SoftLandEffect plays its
    # softLandClip (plain ground) through PlayOneShot.  A landing after
    # BIG_FALL_TIME at terminal speed is DoHardLandingEffect(): the
    # controller's hardLanding source plus the Hard Land Effect's grunt.
    actions['land_soft'] = {'sounds': [snd(0, ex.wav('hornet_land_hard_surface'))]}
    actions['land_hard'] = {'sounds': [ctrl_source('hardLanding'), tab(0, grunt)]}
    actions['dash'] = {'sounds': [ctrl_source('dash'), tab(0, grunt)]}         # HeroDash()
    actions['double_jump'] = {'sounds': [snd(0, ex.wav(ex.clip_of(hc_obj, hc['doubleJumpClip'])))]}
    actions['nail_charge'] = {'sounds': [ctrl_source('nailArtCharge')]}
    actions['nail_charge_ready'] = {'sounds': [snd(0, ex.wav(ex.clip_of(hc_obj, hc['nailArtChargeComplete']))),
                                               ctrl_source('nailArtReady')]}
    # -- parry: Silk Specials "Parry Start" (Attack voice, hornet_parry_prepare,
    #    AffectedByGravity(0)) -> "Parry Stance" (DecelerateV2 0.775 until the
    #    clip ends) -> "Parry Recover" (gravity still off) -> Special End.
    #    hero_parry only plays on "Parry Clash", i.e. when something is parried.
    for name, stance, recover in (('defence', 'Parry Stance', 'Parry Recover'),
                                  ('defence_ground', 'Parry Stance Ground', 'Parry Recover Ground')):
        t1 = ex.dur('hunter', stance)
        actions[name] = {
            'sounds': [tab(0, voice_attack), snd(0, ex.wav('hornet_parry_prepare'))],
            'program': [{'t': 0, 'gravity': False, 'decel': 0.775},
                        {'t': t1, 'gravity': False},
                        {'t': round(t1 + ex.dur('hunter', recover), 4), 'gravity': True, 'release': True}]}

    # -- bind: Spell Control.  Bind Start (Bind Hornet Voice), Check Grounded
    #    (hornet_bind_pt_1), Bind Ground/Air (cloak swish), Binding (Sounds/
    #    Bind Loop while in the state) for $Bind Time, Bind Burst
    #    (hornet_bind_pt_2, burst clip), Regain Control (vy clamped to <= -0.25).
    bind_voice = ex.table('Bind Hornet Voice')
    swish = snd(0, ex.wav('hornet_cloak_swish_for_umbrella_quest_fin'))
    loop_src = ex.source(g.find_go('Sounds/Bind Loop'))
    pt1, pt2 = ex.wav('hornet_bind_pt_1'), ex.wav('hornet_bind_pt_2')
    burst_ground, burst_air = ex.dur('hunter', 'BindBurst Ground'), ex.dur('hunter', 'BindBurst Air')
    for crest in CRESTS:
        for where in ('ground', 'air'):
            if crest == 'beast':          # Rage Bind: Bind Time 0.2, Burst Time 0.17
                bind_t, burst_t = 0.2, min(0.17, ex.dur('beast', 'Rage Bind Burst'))
            elif crest == 'witch':        # 0.2 s + Witch Tentancles! 0.2 s, Witch Bind End 0.17 s
                bind_t, burst_t = 0.4, 0.17
            elif crest == 'shaman':       # Shaman Bind: 1.2 s, its own BindCharge Heal Burst
                bind_t, burst_t = 1.2, ex.dur('shaman', 'BindCharge Heal Burst')
            else:                         # Set Normal: 1.2 s
                bind_t, burst_t = 1.2, burst_ground if where == 'ground' else burst_air
            sounds = [tab(0, bind_voice), snd(0, pt1), swish,
                      dict(loop_src, t=0, loop=True)]
            if crest == 'witch':
                sounds.append(snd(0.2, ex.wav('hornet_witch_vine_burst_separate_burst')))
            else:
                sounds.append(snd(bind_t, pt2))
            if crest == 'beast':
                # Warrior Kickup (ground: Translate y 0.3), Deceleration 0.9,
                # Burst Rise? sets vy 15 when Binding starts.
                prog = ([{'t': 0, 'gravity': False, 'lift': 0.3, 'vx': 0.0, 'vy': 15.0,
                          'onlyGrounded': True, 'decel': 0.9}] if where == 'ground' else
                        [{'t': 0, 'gravity': False, 'clampVy': [-12.0, 12.0], 'decel': 0.9}])
            elif crest == 'witch':
                # Witch: ClampVelocity2D y±12, Deceleration 0.8, rise 10 from the ground.
                prog = [{'t': 0, 'gravity': False, 'clampVy': [-12.0, 12.0], 'decel': 0.8},
                        ] + ([{'t': 0, 'vy': 10.0, 'onlyGrounded': True}] if where == 'ground' else [])
            elif where == 'ground':       # Start Bind Ground: velocity 0, Deceleration 1
                prog = [{'t': 0, 'gravity': False, 'vx': 0.0, 'vy': 0.0}]
            else:                         # Off Ground: clamp y±12, decel 0.85; vy <= 7.5
                prog = [{'t': 0, 'gravity': False, 'clampVy': [-12.0, 7.5], 'decel': 0.85}]
            if crest == 'beast':
                prog.append({'t': 0.02, 'decel': 0.9})
            elif crest != 'witch' and where == 'air':
                prog.append({'t': 0.02, 'decel': 0.85})
            end = round(bind_t + burst_t, 4)
            prog.append({'t': end, 'vy': -0.25, 'gravity': True, 'release': True})
            actions[f'{crest}_bind_{where}'] = {
                'sounds': sounds, 'program': prog,
                'stopAt': {'clip': loop_src['clip'][:-4], 't': bind_t}}
            if crest == 'shaman' and where == 'air':
                # Bind Air -> Shaman Air (decelerate to the clip's trigger) ->
                # Shaman Fall (straight down at max fall speed until grounded)
                # -> Shaman Impact -> Bind Ground ... Bind Burst.  The bind
                # loop and hornet_bind_pt_2 follow the landing, so the pet
                # plays them from the timeline (shaman_bind_burst).
                air = ex.trig('shaman', 'BindCharge Air')
                actions['shaman_bind_air'] = {
                    'sounds': [tab(0, bind_voice), snd(0, pt1), swish, dict(loop_src, t=0, loop=True)],
                    'program': [{'t': 0, 'gravity': False, 'clampVy': [-12.0, 7.5], 'decel': 0.85},
                                {'t': air, 'vx': 0.0, 'vy': -hc['MAX_FALL_VELOCITY'], 'every': True,
                                 'gravity': False, 'endOnLand': True}]}
                actions['shaman_bind_impact'] = {'sounds': []}
                actions['shaman_bind_burst'] = {'sounds': [snd(0, pt2)]}
            if crest == 'architect':
                # Architect binds by Quick Craft (tool restore): Quick Craft
                # Start (hornet_architect_bind_pt_1) -> QC Start Ground/Air ->
                # Crafting Started -> Quick Craft Burst at the clip's second
                # trigger (hornet_architect_bind_pt_2, TryReplenishTools).
                clip = 'Quick Craft Ground' if where == 'ground' else 'Quick Craft Air'
                burst_at = ex.trig('hunter', clip, 1)
                actions[f'architect_bind_{where}'] = {
                    'sounds': [snd(0, ex.wav('hornet_architect_bind_pt_1')),
                               snd(burst_at, ex.wav('hornet_architect_bind_pt_2'))],
                    'program': ([{'t': 0, 'gravity': False, 'vx': 0.0, 'vy': 0.0}] if where == 'ground' else
                                [{'t': 0, 'gravity': False, 'clampVy': [-12.0, 7.5], 'decel': 0.85}])
                               + [{'t': ex.dur('hunter', clip), 'vy': -0.25, 'gravity': True, 'release': True}]}

    # -- Harpoon Dash FSM (Clawline / "飞针"), free-air throw ---------------
    #   Take Control: AffectedByGravity(0); Kick Up?: Translate y +0.25 on ground
    #   Antic  ("Harpoon Antic"): ClampVelocity2D x±20 y[-10,5], DecelerateXY
    #          0.975/0.875 with brakeOnExit (velocity zeroed on exit)
    #   Throw  ("Harpoon Throw"): DecelerateV2 0.9
    #   Dash   SetVelocityAsAngle 70 every step, ClampVelocity2D y±5, Wait 0.1
    #   Catch  ("Harpoon Catch"): DecelerateV2 0.75, ClampVelocity2D y±5
    #   Wall Slide? -> Wallslide Cancel, else Harpoon Dash End -> RegainControl
    #   + HarpoonDashEnd(): in the air a DecayingVelocity(vx, decay 4/s).
    h_antic, h_throw, h_catch = (ex.dur('hunter', n) for n in ('Harpoon Antic', 'Harpoon Throw', 'Harpoon Catch'))
    t_dash = round(h_antic + h_throw, 4)
    t_catch = round(t_dash + 0.1, 4)
    actions['needle_throw'] = {
        'sounds': [tab(0, voice_attack), snd(0, ex.wav('hornet_needle_dash'))],
        'program': [{'t': 0, 'gravity': False, 'lift': 0.25, 'addVx': 0.0, 'clampVx': 20.0,
                     'clampVy': [-10.0, 5.0], 'decelX': 0.975, 'decelY': 0.875},
                    {'t': h_antic, 'vx': 0.0, 'vy': 0.0, 'decel': 0.9},
                    {'t': t_dash, 'vx': 70.0, 'vy': 0.0, 'every': True, 'clampVy': [-5.0, 5.0]},
                    {'t': t_catch, 'decel': 0.75, 'clampVy': [-5.0, 5.0]},
                    {'t': round(t_catch + h_catch, 4), 'gravity': True, 'release': True,
                     'grabWall': True, 'airCarry': 4.0}]}
    # Left/Right: RayCastHeroBlocker 9 u -> Wall Needle -> Hit Wall, which spawns
    # "Nail Terrain Hit Effect" (its AudioSource plays sword_terrain_temp at
    # 0.75-1.25) and also plays it itself through PlayAudioEvent (0.9-1.1).
    terrain = ex.wav('sword_terrain_temp')
    actions['needle_wall_hit'] = {'sounds': [snd(h_antic, terrain, (0.75, 1.25)),
                                             snd(h_antic, terrain, (0.9, 1.1))]}

    # ---- physics ---------------------------------------------------------
    gravity, fixed = 60.0, 0.02
    if game.ggm:
        genv = UnityPy.load(str(game.ggm))
        for o in genv.objects:
            raw = o.get_raw_data()
            if o.type.name == 'Physics2DSettings':
                gravity = -struct.unpack_from('<2f', raw, 0)[1]
            elif o.type.name == 'TimeManager' and len(raw) >= 16:
                count, num, den = struct.unpack_from('<qII', raw, 0)
                if num and den:
                    fixed = round(count * num / den, 6)
    keys = ['RUN_SPEED', 'WALK_SPEED', 'JUMP_SPEED', 'MIN_JUMP_SPEED', 'JUMP_STEPS', 'JUMP_STEPS_MIN',
            'AIR_HANG_GRAVITY', 'AIR_HANG_ACCEL', 'DOUBLE_JUMP_RISE_STEPS', 'DOUBLE_JUMP_FALL_STEPS',
            'WJLOCK_STEPS_SHORT', 'WJLOCK_STEPS_LONG', 'WJ_KICKOFF_SPEED', 'DASH_SPEED', 'DASH_TIME',
            'AIR_DASH_TIME', 'DASH_COOLDOWN', 'WALLSLIDE_ACCEL', 'WALLSLIDE_SHUTTLECOCK_VEL',
            'NAIL_CHARGE_TIME', 'NAIL_CHARGE_BEGIN_TIME', 'DEFAULT_GRAVITY', 'ALT_ATTACK_RESET',
            'MAX_FALL_VELOCITY', 'MAX_FALL_VELOCITY_DJUMP', 'BIG_FALL_TIME', 'HARD_LANDING_TIME',
            'RECOIL_HOR_VELOCITY_DRILLDASH', 'RECOIL_HOR_STEPS', 'DOWNSPIKE_LAND_RECOVERY_TIME']
    hero = {k: hc[k] for k in keys}
    crest_cfg = {}
    for crest in CRESTS:
        k = cfg[crest]
        crest_cfg[crest] = {f: k[f] for f in (
            'attackDuration', 'attackRecoveryTime', 'attackCooldownTime', 'quickAttackCooldownTime',
            'downSlashType', 'downspikeAnticTime', 'downspikeTime', 'downspikeSpeed',
            'downspikeRecoveryTime', 'downspikeThrusts', 'dashStabSpeed', 'dashStabTime',
            'dashStabSteps', 'chargeSlashLungeSpeed', 'chargeSlashLungeDeceleration',
            'chargeSlashChain', 'chargeSlashRecoils', 'wallSlashSlowdown', 'canTurnWhileSlashing')}
    sprint_fsm = {'dashSpeed': 28.0, 'sprintSpeed': 20.0, 'sprintSpeedQuick': 30.0,
                  'airSprintSpeed': 12.0, 'accelerate': 1.1, 'airSprintTime': 0.235,
                  '_source': 'Sprint FSM variables (Dash Speed / Sprint Speed Regular / Air Sprint Speed, '
                             'AccelerateToX 1.1 per fixed step, Air Sprint R Wait 0.235)'}
    return {
        '_comment': 'Generated by tools/build_game_audio.py from the installed Silksong. '
                    'Speeds are game units/s (forward is positive vx, up is positive vy); '
                    'times are seconds; program phases run on the game\'s fixed step.',
        'fixedStep': fixed, 'gravity': gravity, 'hero': hero, 'sprint': sprint_fsm,
        'crests': crest_cfg, 'tables': ex.tables, 'clips': ex.clips, 'actions': actions}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    default = ROOT / 'game_data/StreamingAssets/aa/StandaloneOSX'
    if not default.exists():
        default = STEAM / 'StreamingAssets/aa/StandaloneOSX'
    p.add_argument('--game-data', type=Path, default=default)
    p.add_argument('--output', type=Path, default=ASSETS)
    a = p.parse_args()
    audio = a.output / 'audio/game'
    audio.mkdir(parents=True, exist_ok=True)
    game = Game(a.game_data)
    ex = Extractor(game, audio)
    data = build(game, ex)
    used = {c['file'] for c in data['clips'].values()}
    for stale in audio.glob('*.wav'):
        if stale.name not in used:
            stale.unlink()
    (a.output / 'crest-actions.json').write_text(json.dumps(data, indent=1, ensure_ascii=False) + '\n')
    print(f"{len(data['actions'])} actions, {len(data['tables'])} tables, {len(data['clips'])} clips")


if __name__ == '__main__':
    sys.exit(main())
