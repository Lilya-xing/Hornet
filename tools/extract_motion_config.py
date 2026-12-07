#!/usr/bin/env python3
"""Refresh motion-config.json from the locally installed Silksong.

Reads (never modifies) the game's Addressables bundles, finds the
HeroController component and the per-crest HeroControllerConfig assets, and
copies their movement constants into ../motion-config.json.  Every numeric
field it finds is also written to extracted/hero_motion_raw.json so values
can be checked by hand.

    python3 -m pip install UnityPy
    python3 tools/extract_motion_config.py            # default Steam path
    python3 tools/extract_motion_config.py --game-data <.../StandaloneOSX>

Field names differ between game patches, so matching is by case-insensitive
name candidates; anything not found keeps its current value and is listed
at the end.
"""
import argparse
import json
import re
from pathlib import Path

import UnityPy

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'assets'   # generated sprites, sounds and data (assets/res.qrc)
DEFAULT_DATA = (Path.home() / 'Library/Application Support/Steam/steamapps/common'
                / 'Hollow Knight Silksong/Hollow Knight Silksong.app/Contents'
                / 'Resources/Data/StreamingAssets/aa/StandaloneOSX')
CRESTS = ['hunter', 'wanderer', 'reaper', 'beast', 'witch', 'architect', 'shaman']

# motion-config "hero" key -> candidate HeroController field names
HERO_FIELDS = {
    'runSpeed': ['RUN_SPEED'],
    'walkSpeed': ['WALK_SPEED'],
    'sprintSpeed': ['SPRINT_SPEED', 'RUN_SPEED_SPRINT', 'SPRINT_RUN_SPEED'],
    'jumpSpeed': ['JUMP_SPEED'],
    'maxFallSpeed': ['MAX_FALL_VELOCITY', 'MAX_FALL_SPEED'],
    'dashSpeed': ['DASH_SPEED'],
    'dashTime': ['DASH_TIME'],
    'dashCooldown': ['DASH_COOLDOWN'],
    'wallSlideSpeed': ['WALLSLIDE_SPEED', 'WALL_SLIDE_SPEED'],
    'wallJumpKick': ['WJ_KICKOFF_SPEED', 'WALL_JUMP_KICKOFF_SPEED'],
    'wallJumpLock': ['WALLJUMP_LOCK', 'WJLOCK_STEPS_LONG'],
    'doubleJumpSpeed': ['DOUBLE_JUMP_SPEED', 'DOUBLE_JUMP_RISE_SPEED'],
}
# crest key -> candidate HeroControllerConfig field names
CREST_FIELDS = {
    'downspikeSpeed': ['downspikeSpeed', 'DownspikeSpeed', 'DOWNSPIKE_SPEED'],
    'downspikeTime': ['downspikeTime', 'DownspikeTime', 'DOWNSPIKE_TIME'],
    'downspikeAntic': ['downspikeAnticTime', 'DownspikeAnticTime', 'DOWNSPIKE_ANTIC_TIME'],
    'downspikeThrust': ['downspikeThrusts', 'DownspikeThrusts', 'downSpikeThrusts'],
    'attackCooldown': ['attackCooldownTime', 'AttackCooldownTime', 'ATTACK_COOLDOWN_TIME'],
    'dashStabSpeed': ['dashStabSpeed', 'DashStabSpeed'],
    'dashStabTime': ['dashStabTime', 'DashStabTime'],
}


def numeric_fields(tree, prefix=''):
    out = {}
    if isinstance(tree, dict):
        for k, v in tree.items():
            if k.startswith('m_') and k not in ('m_GravityScale',):
                continue
            out.update(numeric_fields(v, f'{prefix}{k}.' if isinstance(v, dict) else f'{prefix}{k}'))
    elif isinstance(tree, (int, float, bool)):
        out[prefix.rstrip('.')] = tree
    return out


def pick(fields, candidates):
    lower = {k.lower(): v for k, v in fields.items()}
    for name in candidates:
        if name in fields:
            return fields[name]
        if name.lower() in lower:
            return lower[name.lower()]
    return None


def script_name(obj):
    try:
        return obj.read().m_Script.read().m_Name
    except Exception:
        return ''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game-data', type=Path, default=DEFAULT_DATA)
    parser.add_argument('--config', type=Path, default=ASSETS / 'motion-config.json')
    args = parser.parse_args()
    UnityPy.config.FALLBACK_UNITY_VERSION = '6000.0.50f1'

    bundles = sorted(args.game_data.glob('hero*.bundle'))
    if not bundles:
        raise SystemExit(f'No hero*.bundle files in {args.game_data}')
    env = UnityPy.load(*(str(p) for p in bundles))

    hero, configs, ppu = None, {}, None
    for obj in env.objects:
        if obj.type.name != 'MonoBehaviour':
            continue
        name = script_name(obj)
        if name not in ('HeroController', 'HeroControllerConfig', 'tk2dSpriteCollectionData'):
            continue
        try:
            tree = obj.read_typetree()
        except Exception:
            continue
        if name == 'HeroController' and hero is None:
            hero = numeric_fields(tree)
        elif name == 'HeroControllerConfig':
            configs[tree.get('m_Name', str(obj.path_id))] = numeric_fields(tree)
        elif name == 'tk2dSpriteCollectionData' and ppu is None:
            if 'hornet' in str(tree.get('spriteCollectionName', '')).lower():
                defs = tree.get('spriteDefinitions') or []
                if defs and defs[0].get('texelSize', {}).get('x'):
                    ppu = round(1 / defs[0]['texelSize']['x'], 3)

    raw = {'HeroController': hero, 'HeroControllerConfig': configs, 'pixelsPerUnit': ppu}
    raw_path = ROOT / 'extracted' / 'hero_motion_raw.json'
    raw_path.parent.mkdir(parents=True, exist_ok=True)
    raw_path.write_text(json.dumps(raw, indent=2, ensure_ascii=False) + '\n')

    config = json.loads(args.config.read_text())
    found, missing = [], []
    if ppu:
        config['pixelsPerUnit'] = ppu
        found.append(f'pixelsPerUnit={ppu}')
    if hero:
        for key, names in HERO_FIELDS.items():
            value = pick(hero, names)
            if isinstance(value, (int, float)) and not isinstance(value, bool) and value:
                config['hero'][key] = abs(round(float(value), 4))
                found.append(f'hero.{key}={value}')
            else:
                missing.append(f'hero.{key}')
        g = pick(hero, ['DEFAULT_GRAVITY'])
        if g:
            # Silksong scales Physics2D gravity by the Rigidbody gravity scale.
            config['hero']['gravity'] = round(abs(float(g)) * 60.0, 3)
            found.append(f'hero.gravity=DEFAULT_GRAVITY*60={config["hero"]["gravity"]}')

    for crest in CRESTS:
        match = next((v for k, v in configs.items() if crest in k.lower()), None)
        if not match:
            missing.append(f'crests.{crest}')
            continue
        entry = config['crests'][crest]
        spike = list(entry['downspike'])
        for slot, key in enumerate(['downspikeSpeed', 'downspikeAntic', 'downspikeTime', 'downspikeThrust']):
            value = pick(match, CREST_FIELDS[key])
            if value is not None:
                spike[slot] = bool(value) if key == 'downspikeThrust' else abs(float(value))
                found.append(f'{crest}.{key}={value}')
        entry['downspike'] = spike
        cooldown = pick(match, CREST_FIELDS['attackCooldown'])
        if cooldown:
            entry['attackCooldown'] = round(float(cooldown), 4)
            found.append(f'{crest}.attackCooldown={cooldown}')
        speed, time = pick(match, CREST_FIELDS['dashStabSpeed']), pick(match, CREST_FIELDS['dashStabTime'])
        if speed and time:
            entry['dashAttack'][0] = round(abs(float(speed)) * float(time), 3)
            entry['dashAttack'][1] = round(float(time), 3)
            found.append(f'{crest}.dashAttack={speed}*{time}')

    config['_source'] = 'game (tools/extract_motion_config.py)' if found else config.get('_source', 'defaults')
    args.config.write_text(json.dumps(config, indent=2, ensure_ascii=False) + '\n')
    print('Updated:', *found, sep='\n  ')
    if missing:
        print('Not found (kept previous values):', *missing, sep='\n  ')
    print(f'Raw values: {raw_path}\nRebuild the app (make) to embed the new motion-config.json.')


if __name__ == '__main__':
    main()
