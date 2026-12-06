#!/usr/bin/env python3
"""Read the Bellhome scene (Belltown_Room_Spare) as a flat list of sprites.

For every SpriteRenderer the world transform is resolved through the
Transform hierarchy, together with sorting layer/order, z depth, tint,
flips and whether the object (and all parents) are active by default.
Furnishings bought in the game are inactive in the scene file; callers
decide whether to show them.
"""
import math
import os
import warnings
from pathlib import Path

import UnityPy

warnings.filterwarnings('ignore')
UnityPy.config.FALLBACK_UNITY_VERSION = '6000.0.50f1'


def quat_rotate(q, v):
    x, y, z, w = q
    vx, vy, vz = v
    # q * v * q^-1
    ix = w * vx + y * vz - z * vy
    iy = w * vy + z * vx - x * vz
    iz = w * vz + x * vy - y * vx
    iw = -x * vx - y * vy - z * vz
    return (ix * w + iw * -x + iy * -z - iz * -y,
            iy * w + iw * -y + iz * -x - ix * -z,
            iz * w + iw * -z + ix * -y - iy * -x)


def quat_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw,
            aw * bw - ax * bx - ay * by - az * bz)


def sorting_layers(data_root):
    """Sorting layer id -> draw rank, from the TagManager."""
    ggm = Path(data_root) / 'globalgamemanagers'
    ranks = {}
    try:
        env = UnityPy.load(str(ggm))
        for o in env.objects:
            if o.type.name == 'TagManager':
                tree = o.read_typetree()
                for i, layer in enumerate(tree.get('m_SortingLayers', [])):
                    ranks[layer['uniqueID']] = (i, layer['name'])
    except Exception:
        pass
    return ranks


def load_scene(aa_root, scene='belltown_room_spare.bundle', data_root=None):
    env = UnityPy.load(os.path.join(aa_root, 'scenes_scenes_scenes', scene))
    # Sprites referenced by the scene live in sprite atlas bundles; load the
    # atlases so PPtr reads resolve.
    atlases = Path(aa_root) / 'atlases_assets_assets' / 'sprites' / '_atlases'
    extra = [str(p) for p in atlases.glob('*.bundle')]
    env_all = UnityPy.load(os.path.join(aa_root, 'scenes_scenes_scenes', scene), *extra)
    objs = {o.path_id: o for o in env_all.objects}
    layers = sorting_layers(data_root) if data_root else {}

    transforms, gameobjects = {}, {}
    for o in env_all.objects:
        if o.type.name in ('Transform', 'RectTransform'):
            transforms[o.path_id] = o.read_typetree()
        elif o.type.name == 'GameObject':
            gameobjects[o.path_id] = o.read_typetree()
    go_transform = {}
    for tid, t in transforms.items():
        go_transform[t['m_GameObject']['m_PathID']] = tid

    world_cache = {}

    def world(tid):
        if tid in world_cache:
            return world_cache[tid]
        t = transforms[tid]
        p = t['m_LocalPosition']; r = t['m_LocalRotation']; s = t['m_LocalScale']
        lp = (p['x'], p['y'], p['z']); lr = (r['x'], r['y'], r['z'], r['w']); ls = (s['x'], s['y'], s['z'])
        parent = t['m_Father']['m_PathID']
        if parent and parent in transforms:
            pp, pr, ps = world(parent)
            scaled = (lp[0] * ps[0], lp[1] * ps[1], lp[2] * ps[2])
            rp = quat_rotate(pr, scaled)
            res = ((pp[0] + rp[0], pp[1] + rp[1], pp[2] + rp[2]), quat_mul(pr, lr),
                   (ps[0] * ls[0], ps[1] * ls[1], ps[2] * ls[2]))
        else:
            res = (lp, lr, ls)
        world_cache[tid] = res
        return res

    def path_and_active(go_id):
        names, active = [], True
        tid = go_transform.get(go_id)
        while tid:
            t = transforms[tid]
            g = gameobjects.get(t['m_GameObject']['m_PathID'], {})
            names.append(g.get('m_Name', '?'))
            active = active and bool(g.get('m_IsActive', 1))
            tid = t['m_Father']['m_PathID'] or None
            if tid not in transforms:
                break
        return '/'.join(reversed(names)), active

    sprites = []
    for o in env_all.objects:
        if o.type.name != 'SpriteRenderer':
            continue
        sr = o.read_typetree()
        sp_id = sr['m_Sprite']['m_PathID']
        if not sp_id:
            continue
        go_id = sr['m_GameObject']['m_PathID']
        tid = go_transform.get(go_id)
        if tid is None:
            continue
        try:
            sprite = o.read().m_Sprite.read()
        except Exception:
            continue
        pos, rot, scale = world(tid)
        path, active = path_and_active(go_id)
        angle = math.degrees(2 * math.atan2(rot[2], rot[3]))
        c = sr['m_Color']
        sprites.append(dict(
            path=path, active=active and bool(sr.get('m_Enabled', 1)),
            sprite=sprite, sprite_name=sprite.m_Name,
            x=pos[0], y=pos[1], z=pos[2], sx=scale[0], sy=scale[1], angle=angle,
            flip_x=bool(sr.get('m_FlipX', 0)), flip_y=bool(sr.get('m_FlipY', 0)),
            color=(c['r'], c['g'], c['b'], c['a']),
            layer=layers.get(sr.get('m_SortingLayerID', 0), (0, 'Default')),
            order=sr.get('m_SortingOrder', 0),
        ))
    return sprites


if __name__ == '__main__':
    import sys
    aa = sys.argv[1]
    data = sys.argv[2] if len(sys.argv) > 2 else None
    for s in sorted(load_scene(aa, data_root=data), key=lambda s: (s['layer'][0], s['order'], -s['z'])):
        print(f"{'A' if s['active'] else '-'} L{s['layer'][0]}:{s['layer'][1][:10]:10} o{s['order']:4} "
              f"z{s['z']:7.2f} ({s['x']:7.2f},{s['y']:7.2f}) s({s['sx']:.2f},{s['sy']:.2f}) "
              f"r{s['angle']:6.1f} {s['sprite_name'][:34]:34} {s['path'][-70:]}")
