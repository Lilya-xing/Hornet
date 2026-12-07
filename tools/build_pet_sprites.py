"""Build pet GIFs from the installed game's sprite quads, pivots and clips.

Requires UnityPy, numpy and Pillow. No per-frame fit/centering: every layer
shares one scale and origin, including the weapon trails. Existing extracted
GIFs are not used because they have already lost the original sprite pivots.
"""
import argparse
import json
import math
import re
from functools import lru_cache
from pathlib import Path

import numpy as np
import UnityPy
from PIL import Image, ImageDraw

CANVAS = (640, 560)
ORIGIN = (320, 280)
ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'assets'   # generated sprites, sounds and data (assets/res.qrc)
DEFAULT_DATA = (Path.home() / 'Library/Application Support/Steam/steamapps/common'
                / 'Hollow Knight Silksong/Hollow Knight Silksong.app/Contents'
                / 'Resources/Data/StreamingAssets/aa/StandaloneOSX')


def key(name):
    return re.sub(r'[^a-z0-9]+', '_', name.lower()).strip('_')


class Builder:
    def __init__(self, data):
        UnityPy.config.FALLBACK_UNITY_VERSION = '6000.0.50f1'
        self.env = UnityPy.load(str(data / 'herocollections_assets_shared.bundle'),
                                str(data / 'herodynamic_assets_all.bundle'))
        self.collections = {}
        self.clips = {}
        for obj in self.env.objects:
            if obj.type.name != 'MonoBehaviour':
                continue
            value = obj.read()
            if getattr(value, 'spriteCollectionName', ''):
                self.collections[obj.path_id] = value
            clips = getattr(value, 'clips', None)
            if clips and len(clips) > 500:
                self.clips = {key(c.name): c for c in clips if c.frames}
        assert self.clips, 'Knight animation library not found'
        self.report = {}

    @lru_cache(maxsize=8)
    def texture(self, collection_id, material_id):
        collection = self.collections[collection_id]
        return np.asarray(collection.textures[material_id].read().image.convert('RGBA'))

    @lru_cache(maxsize=256)
    def sprite(self, collection_id, sprite_id):
        d = self.collections[collection_id].spriteDefinitions[sprite_id]
        tex = self.texture(collection_id, d.materialId)
        th, tw = tex.shape[:2]
        w = round((d.positions[1].x - d.positions[0].x) / d.texelSize.x)
        h = round((d.positions[2].y - d.positions[0].y) / d.texelSize.y)
        assert w > 0 and h > 0 and len(d.uvs) == 4
        # Sample TEXEL CENTERS, including rotated atlas entries. tw-1/rint
        # shifts sampling by half a texel and can leak neighbouring sprites.
        x, y = np.meshgrid((np.arange(w) + .5) / w,
                           1 - (np.arange(h) + .5) / h)
        uv = np.array([(v.x, v.y) for v in d.uvs])
        weights = np.stack([(1-x)*(1-y), x*(1-y), (1-x)*y, x*y])
        u = (weights * uv[:, 0, None, None]).sum(axis=0)
        v = (weights * uv[:, 1, None, None]).sum(axis=0)
        px = np.clip(np.floor(u * tw).astype(int), 0, tw - 1)
        py = np.clip(np.floor((1-v) * th).astype(int), 0, th - 1)
        pixels = Image.fromarray(tex[py, px])
        left = ORIGIN[0] + round(d.positions[0].x / d.texelSize.x)
        top = ORIGIN[1] - round(d.positions[2].y / d.texelSize.y)
        assert left >= 8 and top >= 8, (d.name, left, top)
        assert left+w <= CANVAS[0]-8 and top+h <= CANVAS[1]-8, d.name
        result = Image.new('RGBA', CANVAS)
        result.alpha_composite(pixels, (left, top))
        return result

    def at(self, name, time_ms):
        clip = self.clips[name]
        index = min(len(clip.frames)-1, int((time_ms + 1e-6) * clip.fps / 1000))
        frame = clip.frames[index]
        return self.sprite(frame.spriteCollection.path_id, frame.spriteId)

    def duration(self, name):
        c = self.clips[name]
        return len(c.frames) * 1000 / c.fps

    def sequence(self, names):
        frames, durations = [], []
        for name in names:
            clip = self.clips[name]
            # GIF has 10ms resolution. Never emit 10ms delays: Qt can treat
            # them as 100ms, making a fast weapon trail linger on screen.
            delay = max(20, int(1000 / clip.fps / 10.0 + 0.5) * 10)
            for frame in clip.frames:
                frames.append(self.sprite(frame.spriteCollection.path_id, frame.spriteId))
                durations.append(delay)
        return frames, durations

    def attack(self, body, effect, offset_ms, recovery):
        frames, durations = [], []
        end = max(self.duration(body), offset_ms + self.duration(effect))
        # One clock, independent body/FX rates; repeated body poses are kept
        # while the faster down-stab trail advances. 20ms is Qt-safe.
        for t in range(0, math.ceil(end / 20) * 20, 20):
            frame = self.at(body, t).copy()
            if offset_ms <= t < offset_ms + self.duration(effect):
                frame.alpha_composite(self.effect_layer(self.at(effect, t - offset_ms)))
            frames.append(frame)
            durations.append(20)
        tail, delays = self.sequence(recovery)
        return frames + tail, durations + delays

    @staticmethod
    def effect_layer(sprite):
        """Remove dark atlas fringes while keeping the effect's shape."""
        pixels = np.asarray(sprite).astype(np.float32)
        luminance = (pixels[:, :, :3] * np.array([.2126, .7152, .0722])).sum(axis=2) / 255
        result = np.full(pixels.shape, 255, dtype=np.uint8)
        result[:, :, 3] = np.round(pixels[:, :, 3] * luminance).astype(np.uint8)
        return Image.fromarray(result)

    def save(self, out, name, frames, durations, idle=False, mirror=False):
        if idle:
            tail, delays = self.sequence(['idle'])
            frames, durations = frames + tail[:2], durations + delays[:2]
        if mirror:
            frames = [f.transpose(Image.Transpose.FLIP_LEFT_RIGHT) for f in frames]
        # Lossless animated WebP with full alpha (see build_crest_sets.alpha_gif).
        from build_crest_sets import alpha_gif
        alpha_gif(out / (name + '.webp'), frames, durations)
        self.report[name] = dict(input_frames=len(frames), duration_ms=sum(durations),
                                 mirrored=mirror, canvas=CANVAS, origin=ORIGIN)

    def build(self, out):
        out.mkdir(parents=True, exist_ok=True)
        sequences = {
            'idle': ['idle'], 'lwalk': ['run'], 'rwalk': ['run'],
            'lwall': ['wall_scramble'], 'rwall': ['wall_scramble'],
            'dash': ['dash', 'dash_to_run', 'run_to_idle'],
            'attack_dash': ['dash_attack_antic', 'dash_attack', 'dash_attack_recover', 'run_to_idle'],
            'defence': ['parry_stance', 'parry_recover'],
            'duck': ['lookdown', 'lookdowntoidle'],
            'jump1': ['airborne', 'fall', 'land'], 'jump2': ['fall', 'land'],
            'back': ['turn', 'turntoidle'],
        }
        for name, parts in sequences.items():
            self.save(out, name, *self.sequence(parts),
                      idle=name not in ('idle', 'lwalk', 'rwalk', 'lwall', 'rwall'),
                      mirror=name in ('rwalk', 'rwall'))
        attacks = {
            'attack': ('slash', 'slasheffect', 50, ['slash_to_run', 'run_to_idle']),
            'attack_alt': ('slashalt', 'slasheffectalt', 50, ['slash_to_run', 'run_to_idle']),
            'attack_up': ('upslash', 'upslasheffect', 0, ['land', 'run_to_idle']),
            'attack_down': ('downspike', 'downslasheffect', 0,
                            ['downspike_recovery', 'downspike_recovery_land']),
        }
        for name, spec in attacks.items():
            self.save(out, name, *self.attack(*spec), idle=True)
            self.report[name]['body_clip'] = spec[0]
            self.report[name]['effect_clip'] = spec[1]
            self.report[name]['effect_offset_ms'] = spec[2]
        (out / 'sprite-build.json').write_text(json.dumps(self.report, indent=2) + '\n')
        print(f'Built {len(self.report)} GIFs at {out}')

    def build_jumps(self, out):
        """One visual timeline; window motion reads the same phase markers."""
        out.mkdir(parents=True,exist_ok=True)
        timelines={}
        # Match the compact timing of the in-game move rather than letting
        # the extracted recovery/landing clips turn the pet's jump into a
        # long floating pause.  The source poses are still sampled in order;
        # only the phase durations are brought back to gameplay speed.
        for name, double in [('jump1',False),('double_jump',True)]:
            rise=430; boost=560 if double else 0; fall=220; land=430
            landing=rise+boost+fall; duration=landing+land
            frames=[]
            for t in range(0,duration,20):
                if t < rise:
                    frame=self.at('airborne',t/rise*self.duration('airborne')).copy()
                elif double and t < rise+boost:
                    dt=t-rise
                    frame=self.at('double_jump',dt/boost*self.duration('double_jump')).copy()
                    if dt < self.duration('double_jump_effect'):
                        frame.alpha_composite(self.effect_layer(self.at('double_jump_effect',dt)))
                elif t < landing:
                    frame=self.at('fall',(t-rise-boost)/fall*self.duration('fall')).copy()
                else:
                    frame=self.at('land',(t-landing)/land*self.duration('land')).copy()
                frames.append(frame)
            self.save(out,name,frames,[20]*len(frames))
            timelines[name]=dict(duration_ms=len(frames)*20,landing_ms=landing,
                                 apex_ms=950 if double else rise,
                                 boost_ms=rise if double else 0,
                                 first_apex_ms=400 if double else rise)
        (out/'jump-timelines.json').write_text(json.dumps(timelines,indent=2)+'\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game-data', type=Path, default=DEFAULT_DATA)
    parser.add_argument('--output', type=Path, default=ASSETS)
    parser.add_argument('--jumps-only', action='store_true')
    args = parser.parse_args()
    builder=Builder(args.game_data)
    if not args.jumps_only:
        builder.build(args.output)
    builder.build_jumps(args.output)
