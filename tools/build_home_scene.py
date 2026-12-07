#!/usr/bin/env python3
"""Compose the furnished Bellhome and Hornet's rest animations.

The room is rebuilt from the game's own scene (Belltown_Room_Spare) rather
than a single backdrop: every SpriteRenderer is placed at its world
position with the game camera's perspective (objects further back shrink
and shift), drawn back to front, with the furnishings that are bought in
the game switched on -- bed, desk with chair, lamp bug and quest lists,
gramophone, trophy shelf with mementos, spa bucket, fairy lights, rags and
relic decorations.  Hornet's clips from ``Belltown House Anim`` / the
Knight library are drawn on the bed at the scene's ``bed/hornet`` marker,
between the background and the foreground layers.

    python3 tools/build_home_scene.py --data game_data/StreamingAssets/aa/StandaloneOSX

Writes home_bell.webp (lie down, holds), home_wake.webp (sit up) and
home_sit.webp (seated idle loop) plus home-scene.json with the floor line.
"""
import argparse
import json
from pathlib import Path

import numpy as np
import UnityPy
from PIL import Image

from bellhome_scene import load_scene
from build_crest_sets import ASSETS, DATA, ROOT, Renderer

PX = 64.0              # screen px per world unit at the z = 0 plane (sprite scale)
CAMERA_DISTANCE = 38.1 # game camera sits at z = -38.1 (perspective)
CANVAS = (640, 560)
# World-space view of the room (the pinhome shell plus a little margin).
VIEW = dict(left=16.6, right=31.9, bottom=3.0, top=19.6)
HORNET_MARKER = (27.74, 7.97, 0.06)   # furnishings/bed/hornet (world)

# Purchasable furnishings that are inactive in the scene file but shown
# here as an installed, lived-in Bellhome.  Alternatives that the game only
# shows when something else is missing (items lying on the floor before the
# desk exists, empty rosary hooks) are left out, as are prompts and flashes.
SHOW_INACTIVE = ('furnishings/Desk Group/desk', 'furnishings/Desk Group/materium_desk',
                 'furnishings/Desk Group/farview_desk', 'furnishings/fairy_lights_states/fairy_lights',
                 'furnishings/bed/RestBench/Light Small')
HIDE = ('Floor Group', 'Memento Appear Flash', 'Vignette Cutout', 'floor inspect', 'inspect plink',
        'rosary_string_empty', 'UI Msg', 'Collection View', 'Crawbell', 'Hero Detector')


# Screen-space darkness: in game these black out everything around the
# house.  On the desktop the room must sit on a transparent background.
MASK_SPRITES = ('black_fader', 'black_solid', 'soft_masker', 'ultrawide_cutout', 'white_fader')


def visible(s):
    path = s['path']
    if s['layer'][1] != 'Default' or any(h in path for h in HIDE):
        return False
    if s['sprite_name'].startswith(MASK_SPRITES):
        return False
    if s['active']:
        return True
    return any(path.startswith(p) for p in SHOW_INACTIVE)


def project(x, y, z, cam):
    k = CAMERA_DISTANCE / (CAMERA_DISTANCE + z)
    return cam[0] + (x - cam[2]) * PX * k, cam[1] - (y - cam[3]) * PX * k, k


def draw_sprite(canvas, s, cam):
    sprite = s['sprite']
    img = sprite.image.convert('RGBA')
    r, g, b, a = s['color']
    if (r, g, b, a) != (1, 1, 1, 1):
        bands = [band.point(lambda v, m=m: int(v * m)) for band, m in zip(img.split(), (r, g, b, a))]
        img = Image.merge('RGBA', bands)
    ppu = sprite.m_PixelsToUnits or 100.0
    X, Y, k = project(s['x'], s['y'], s['z'], cam)
    sx, sy = s['sx'], s['sy']
    w = max(1, round(img.width * abs(sx) * PX * k / ppu))
    h = max(1, round(img.height * abs(sy) * PX * k / ppu))
    if w * h > 4_000_000:
        return
    img = img.resize((w, h), Image.Resampling.LANCZOS)
    if (sx < 0) != s['flip_x']:
        img = img.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
    if (sy < 0) != s['flip_y']:
        img = img.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
    pivot = sprite.m_Pivot
    px = pivot.x * w if not ((sx < 0) != s['flip_x']) else (1 - pivot.x) * w
    py = (1 - pivot.y) * h if not ((sy < 0) != s['flip_y']) else pivot.y * h
    # Rotate around the pivot: centre the pivot on a square pad first.
    if abs(s['angle']) > 0.05:
        pad = int(2 * max(px, w - px, py, h - py)) + 2
        tmp = Image.new('RGBA', (pad, pad))
        tmp.alpha_composite(img, (int(pad / 2 - px), int(pad / 2 - py)))
        img = tmp.rotate(s['angle'], resample=Image.Resampling.BICUBIC)
        px = py = pad / 2
    canvas.alpha_composite(img, (int(round(X - px)), int(round(Y - py)))) if \
        0 <= int(round(X - px)) and 0 <= int(round(Y - py)) else paste_clipped(canvas, img, X - px, Y - py)


def paste_clipped(canvas, img, x, y):
    x, y = int(round(x)), int(round(y))
    left, top = max(0, -x), max(0, -y)
    if left >= img.width or top >= img.height:
        return
    canvas.alpha_composite(img.crop((left, top, img.width, img.height)), (x + left, y + top))


def is_silhouette(s):
    """Near-black cut-out in front of the room (the camera frame in game)."""
    if s['z'] >= 0:
        return False
    import numpy as np
    px = np.asarray(s['sprite'].image.convert('RGBA')).astype(float)
    cover = px[:, :, 3].sum()
    if cover == 0:
        return True
    lum = (px[:, :, :3].mean(axis=2) * px[:, :, 3]).sum() / cover * max(s['color'][:3])
    return lum < 6


# Bell-house outline in world units: straight walls under a rounded top.
ARCH = dict(left=19.5, right=30.1, floor=4.9, shoulder=11.8, top=17.9)


def arch_mask(size, cam):
    """Soft-edged arch around the room.  In game the house is surrounded by
    darkness; on the desktop that darkness fades to transparent instead."""
    from PIL import ImageDraw, ImageFilter
    mask = Image.new('L', size, 0)
    d = ImageDraw.Draw(mask)
    x0, y_floor, _ = project(ARCH['left'], ARCH['floor'], 0, cam)
    x1, y_shoulder, _ = project(ARCH['right'], ARCH['shoulder'], 0, cam)
    _, y_top, _ = project(ARCH['left'], ARCH['top'], 0, cam)
    d.rectangle((x0, y_shoulder, x1, y_floor), fill=255)
    d.ellipse((x0, y_top, x1, y_shoulder + (y_shoulder - y_top)), fill=255)
    return mask.filter(ImageFilter.GaussianBlur(22))


def render_room(aa, data_root):
    all_sprites = [s for s in load_scene(str(aa), data_root=str(data_root)) if visible(s)]
    silhouettes = [s for s in all_sprites if is_silhouette(s)]
    sprites = [s for s in all_sprites if s not in silhouettes]
    # Native-resolution render of the view rectangle at the z = 0 plane.
    width = int((VIEW['right'] - VIEW['left']) * PX)
    height = int((VIEW['top'] - VIEW['bottom']) * PX)
    cam_x = (VIEW['left'] + VIEW['right']) / 2
    cam_y = (VIEW['bottom'] + VIEW['top']) / 2
    cam = (width / 2, height / 2, cam_x, cam_y)
    back = Image.new('RGBA', (width, height))
    front = Image.new('RGBA', (width, height))
    order = sorted(sprites, key=lambda s: (s['layer'][0], s['order'], -s['z']))
    for s in order:
        draw_sprite(front if s['z'] < HORNET_MARKER[2] - 0.2 else back, s, cam)
    mask = arch_mask((width, height), cam)
    # Do not add an opaque dark background around the room: it produces a
    # black rim on the desktop. The real artwork retains its RGBA edges.
    names = sorted({s['path'].split('/')[1] if s['path'].startswith('furnishings/') else 'room'
                    for s in sprites})
    return back, front, mask, cam, names


def knight_pose(renderer, frame):
    return renderer.sprite(frame)


def build(aa, data_root, out_dir):
    renderer = Renderer(aa)
    back, front, mask, cam, groups = render_room(aa, data_root)
    hx, hy, hk = project(*HORNET_MARKER, cam)

    # Hornet's bed clips (Belltown House Anim) and the Knight seated idle.
    for bundle in ('tk2dcollections_assets_areabell.bundle',):
        for obj in UnityPy.load(str(aa / bundle)).objects:
            if obj.type.name == 'MonoBehaviour':
                value = obj.read()
                if getattr(value, 'spriteCollectionName', ''):
                    renderer.cols[obj.path_id] = value
    lay_clip = sit_up_clip = None
    for obj in UnityPy.load(str(aa / 'tk2danimations_assets_areabell.bundle')).objects:
        if obj.type.name != 'MonoBehaviour':
            continue
        value = obj.read()
        if getattr(value, 'm_GameObject', None) is None:
            continue
        if value.m_GameObject.read().m_Name != 'Belltown House Anim':
            continue
        clips = {c.name: c for c in getattr(value, 'clips', [])}
        lay_clip, sit_up_clip = clips.get('Hornet Lay Down'), clips.get('Hornet Sit Up')
    assert lay_clip and sit_up_clip, 'Belltown House Anim clips not found'
    sit_clip = renderer.clip('Knight', ['Sit Idle'])
    assert sit_clip is not None

    # Fit the native render into the pet canvas (uniform scale, bottom-aligned).
    scale = min(CANVAS[0] / back.width, CANVAS[1] / back.height)
    size = (round(back.width * scale), round(back.height * scale))
    offset = ((CANVAS[0] - size[0]) // 2, CANVAS[1] - size[1])

    def frames_for(clip):
        poses, delays = renderer.sequence(clip)
        out = []
        for pose in poses:
            layer = Image.new('RGBA', back.size)
            # Knight canvases put the hero pivot at (320, 280).
            body = pose.resize((round(pose.width * hk), round(pose.height * hk)), Image.Resampling.LANCZOS)
            paste_clipped(layer, body, hx - 320 * hk, hy - 280 * hk)
            frame = back.copy()
            frame.alpha_composite(layer)
            frame.alpha_composite(front)
            # Cut the room out along the game's own frame opening.
            frame.putalpha(Image.fromarray((np.asarray(frame.getchannel('A'), dtype=np.uint16)
                                            * np.asarray(mask, dtype=np.uint16) // 255).astype(np.uint8)))
            small = frame.resize(size, Image.Resampling.LANCZOS)
            canvas = Image.new('RGBA', CANVAS)
            canvas.alpha_composite(small, offset)
            out.append(canvas)
        return out, delays

    def save_animation(path, frames, delays, loop):
        # GIF only supports binary transparency, which turns the soft arch
        # and furniture edges jagged. Lossless animated WebP retains RGBA.
        frames[0].save(path, format='WEBP', save_all=True,
                       append_images=frames[1:], duration=delays,
                       loop=loop, lossless=True, method=4)

    lay, lay_delays = frames_for(lay_clip)
    lay_delays[-1] += 6000            # hold the sleeping pose
    save_animation(out_dir / 'home_bell.webp', lay, lay_delays, loop=1)
    wake, wake_delays = frames_for(sit_up_clip)
    save_animation(out_dir / 'home_wake.webp', wake, wake_delays, loop=1)
    sit, sit_delays = frames_for(sit_clip)
    save_animation(out_dir / 'home_sit.webp', sit, sit_delays, loop=0)

    # Floor line in canvas pixels: where the pet's feet line up on leaving.
    floor_world_y = 5.74 + 0.35       # hornet_bell_floor surface
    _, fy, _ = project(HORNET_MARKER[0], floor_world_y, 0, cam)
    meta = dict(canvas=CANVAS, scale=round(scale, 4), floor_y=round(offset[1] + fy * scale),
                hornet=[round(offset[0] + hx * scale), round(offset[1] + hy * scale)],
                furnishings=groups, frames=dict(lay=len(lay), wake=len(wake), sit=len(sit)))
    (out_dir / 'home-scene.json').write_text(json.dumps(meta, indent=1) + '\n')
    print(json.dumps(meta, indent=1))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--data', type=Path, default=DATA, help='.../StreamingAssets/aa/StandaloneOSX')
    parser.add_argument('--output', type=Path, default=ASSETS)
    args = parser.parse_args()
    data_root = args.data.parents[2]   # .../Data (globalgamemanagers for sorting layers)
    build(args.data, data_root, args.output)
