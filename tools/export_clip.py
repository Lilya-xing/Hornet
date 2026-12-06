#!/usr/bin/env python3
"""Export one AudioClip from a Silksong bundle as a WAV file.

    python3 tools/export_clip.py <bundle> <clip name> <out.wav>

Used for the Bellhome bell (Bell_deep in sfxstatic_assets_areabell.bundle).
"""
import sys
from pathlib import Path

import UnityPy

UnityPy.config.FALLBACK_UNITY_VERSION = '6000.0.50f1'


def main():
    bundle, name, out = sys.argv[1], sys.argv[2], Path(sys.argv[3])
    for o in UnityPy.load(bundle).objects:
        if o.type.name != 'AudioClip':
            continue
        clip = o.read()
        if clip.m_Name == name:
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(next(iter(clip.samples.values())))
            print('wrote', out)
            return
    raise SystemExit(f'AudioClip {name!r} not found in {bundle}')


if __name__ == '__main__':
    main()
