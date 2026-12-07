#!/usr/bin/env python3
"""Export Silksong's colour pipeline for Hornet into color-grade.json.

In game Hornet is not shown with her raw atlas colours.  Every frame goes
through (shader code read from shaders_assets_all.bundle, Metal variants):

1. "Sprites/Default-ColorFlash" with IS_CHARACTER + IS_HERO:
       c  = tex * vertexColour
       c += 0.4 * (2 * c * ambient - c)          # RenderSettings.ambientLight
       lum = saturate(dot(c, (0.22, 0.707, 0.071)))
       c  += _HeroDesaturation * (lum - c)
   CustomSceneManager.UpdateScene sets ambient = defaultColor *
   lerp(1, defaultIntensity, AmbientIntesityMix 0.5) and the global
   _HeroDesaturation = -(heroSaturationOffset + 0.5): a 1.5x saturation boost
   for the hero only.
2. tk2dCamera BloomOptimized (OnRenderImage before UberPostprocess): half-res
   downsample, max(c - threshold, 0) * intensity, 7-tap gaussian blurs, added.
3. UberPostprocess with ColorCorrectionCurves: per-channel curve LUT
   (256 entries, point sampled; no x1.2 because bloom is active), then
   saturation lerp around the same luminance with
   AdjustSaturationForPlatform(saturation) = saturation + 0.4.
   BrightnessEffect stays at its 1/1 defaults.

Values differ per scene; a few representative scenes are exported as
presets.  Run with the scene bundles from
StreamingAssets/aa/StandaloneOSX/scenes_scenes_scenes.

    python3 tools/build_color_grade.py --game-data game_data/StreamingAssets/aa/StandaloneOSX
"""
import argparse
import json
import math
from pathlib import Path

import UnityPy

UnityPy.config.FALLBACK_UNITY_VERSION = '6000.0.50f1'
ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'assets'   # generated sprites, sounds and data (assets/res.qrc)

# (scene bundle, menu label).  bone_01 is the default: grey ambient, no hero
# saturation offset and a saturation close to the median of the game's scenes.
PRESETS = [
    ('bone_01', 'The Marrow'),
    ('tut_01', 'Moss Grotto'),
    ('belltown', 'Bellhart'),
    ('greymoor_01', 'Greymoor'),
    ('shellwood_01', 'Shellwood'),
    ('dock_01', 'Deep Docks'),
    ('song_01', 'Citadel'),
]
AMBIENT_INTENSITY_MIX = 0.5   # CustomSceneManager.AmbientIntesityMix
PLATFORM_SATURATION = 0.4     # CustomSceneManager.AdjustSaturationForPlatform
# tk2dCamera BloomOptimized: threshold/intensity/blur from the prefab; its
# private `resolution` is never serialized, so it is Resolution.Low: buffers
# at 1/4 size and blur size scaled by 0.5.  Blur pass i uses
# (blurSize * 0.5 + i) * blurShape horizontally and (blurSize * 0.5 + i)
# vertically, in quarter-res texels, with the 7-tap FastBloom kernel.
CAMERA_BLOOM = dict(threshold=0.35, intensity=0.43, downsample=4,
                    passes=[[0.5, 1.0], [1.0, 2.0]],
                    kernel=[0.0205, 0.0855, 0.232, 0.324, 0.232, 0.0855, 0.0205])


def evaluate(keys, t):
    """UnityEngine.AnimationCurve.Evaluate for non-weighted keys (clamped)."""
    if t <= keys[0]['time']:
        return keys[0]['value']
    if t >= keys[-1]['time']:
        return keys[-1]['value']
    for k0, k1 in zip(keys, keys[1:]):
        if k0['time'] <= t <= k1['time']:
            dt = k1['time'] - k0['time']
            if dt <= 0:
                return k1['value']
            m0, m1 = k0['outSlope'], k1['inSlope']
            if math.isinf(m0) or math.isinf(m1):
                return k0['value']
            s = (t - k0['time']) / dt
            h00 = 2 * s ** 3 - 3 * s ** 2 + 1
            h10 = s ** 3 - 2 * s ** 2 + s
            h01 = -2 * s ** 3 + 3 * s ** 2
            h11 = s ** 3 - s ** 2
            return h00 * k0['value'] + h10 * dt * m0 + h01 * k1['value'] + h11 * dt * m1
    return keys[-1]['value']


def lut(curve):
    keys = curve['m_Curve']
    # ColorCorrectionCurves.UpdateParameters: Clamp01(Evaluate(i / 255)).
    return [round(min(1.0, max(0.0, evaluate(keys, i * 0.003921569))), 5) for i in range(256)]


def scene_grade(path):
    env = UnityPy.load(str(path))
    for o in env.objects:
        if o.type.name != 'MonoBehaviour':
            continue
        try:
            t = o.read_typetree()
        except Exception:
            continue
        if 'heroSaturationOffset' not in t:
            continue
        mul = 1 + (t['defaultIntensity'] - 1) * AMBIENT_INTENSITY_MIX
        ambient = [t['defaultColor'][c] * mul for c in 'rgb']
        return dict(
            ambient=[round(a, 5) for a in ambient],
            # c + 0.4 * (2 c a - c) = c * (0.6 + 0.8 a)
            ambientMul=[round(0.6 + 0.8 * a, 5) for a in ambient],
            heroDesaturation=round(-(t['heroSaturationOffset'] + 0.5), 5),
            saturation=round(t['saturation'] + PLATFORM_SATURATION, 5),
            lut=dict(r=lut(t['redChannel']), g=lut(t['greenChannel']), b=lut(t['blueChannel'])))
    raise SystemExit(f'{path.name}: no CustomSceneManager')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    default = ROOT / 'game_data/StreamingAssets/aa/StandaloneOSX'
    p.add_argument('--game-data', type=Path, default=default)
    p.add_argument('--output', type=Path, default=ASSETS / 'color-grade.json')
    a = p.parse_args()
    scenes = a.game_data / 'scenes_scenes_scenes'
    presets = []
    for scene, label in PRESETS:
        g = scene_grade(scenes / f'{scene}.bundle')
        presets.append(dict(id=scene, label=label, **g))
        print(scene, label, 'ambientMul', g['ambientMul'], 'hero', g['heroDesaturation'],
              'saturation', g['saturation'])
    out = dict(luminance=[0.22, 0.707, 0.071], bloom=CAMERA_BLOOM,
               default=PRESETS[0][0], presets=presets)
    a.output.write_text(json.dumps(out, separators=(',', ':')) + '\n')
    print('wrote', a.output)


if __name__ == '__main__':
    main()
