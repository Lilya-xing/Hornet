#!/usr/bin/env python3
"""Extract Hornet sprites from a local Steam Silksong installation.

This reads the already-installed local game files; it does not download or
modify the game.  Install UnityPy first with: python3 -m pip install UnityPy
"""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path

import UnityPy
from PIL import Image


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("game_root", type=Path, help="Silksong Contents/Resources/Data directory")
    parser.add_argument("--output", type=Path, default=Path("extracted/silksong_hornet"))
    args = parser.parse_args()

    UnityPy.config.FALLBACK_UNITY_VERSION = "6000.0.50f1"
    atlas = (
        args.game_root
        / "StreamingAssets/aa/StandaloneOSX/atlases_assets_assets/sprites/_atlases/hornet.spriteatlas.bundle"
    )
    if not atlas.is_file():
        raise SystemExit(f"Hornet atlas not found: {atlas}")

    args.output.mkdir(parents=True, exist_ok=True)
    env = UnityPy.load(str(atlas))
    exported = 0
    for obj in env.objects:
        if obj.type.name != "Sprite":
            continue
        sprite = obj.read()
        name = re.sub(r"[^A-Za-z0-9_.-]+", "_", sprite.m_Name)
        sprite.image.save(args.output / f"{name}.png")
        exported += 1

    # The main playable Hornet is stored in a tk2d sprite collection in the
    # shared hero bundle.  Unlike the effect atlas above, this collection has
    # named animation frames (idle, run, jump, evade, etc.).
    hero_bundle = (
        args.game_root
        / "StreamingAssets/aa/StandaloneOSX/herocollections_assets_shared.bundle"
    )
    if hero_bundle.is_file():
        hero_env = UnityPy.load(str(hero_bundle))
        player_dir = args.output / "player"
        player_dir.mkdir(parents=True, exist_ok=True)
        player_exported = 0
        for obj in hero_env.objects:
            if obj.type.name != "MonoBehaviour":
                continue
            data = obj.read()
            if getattr(data, "spriteCollectionName", "") != "Hornet Cln":
                continue
            textures = getattr(data, "textures", [])
            definitions = getattr(data, "spriteDefinitions", [])
            if not textures or not definitions:
                continue
            texture = textures[0].read().image
            width, height = texture.size
            for definition in definitions:
                name = re.sub(r"[^A-Za-z0-9_.-]+", "_", definition.name)
                uvs = getattr(definition, "uvs", [])
                if not name or len(uvs) < 4:
                    continue
                us = [uv.x for uv in uvs]
                vs = [uv.y for uv in uvs]
                left = max(0, int(min(us) * width))
                right = min(width, int(max(us) * width) + 1)
                if right <= left:
                    continue
                # Render the tk2d quad instead of treating the UV rectangle as
                # a normal, axis-aligned crop.  Several Silksong frames are
                # rotated in the atlas and contain neighbouring sprites at
                # the rectangle edges.
                flipped = bool(getattr(definition, "flipped", 0))
                points = [(uv.x * width, (1 - uv.y) * height if flipped else uv.y * height)
                          for uv in uvs]
                quad = (points[2][0], points[2][1], points[3][0], points[3][1],
                        points[1][0], points[1][1], points[0][0], points[0][1])
                tw = float(definition.texelSize.x)
                th = float(definition.texelSize.y)
                out_w = max(1, round(abs(definition.positions[1].x - definition.positions[0].x) / tw))
                out_h = max(1, round(abs(definition.positions[2].y - definition.positions[0].y) / th))
                frame = texture.transform((out_w, out_h), Image.Transform.QUAD, quad,
                                          resample=Image.Resampling.BICUBIC).rotate(180, expand=True)
                frame.save(player_dir / f"{name}.png")
                player_exported += 1
            break
        print(f"Exported {player_exported} playable Hornet frames to {player_dir}")

        # Keep the game's actual tk2d animation ordering alongside the frames.
        # File-name sorting is not animation ordering in this collection.
        dynamics = args.game_root / "StreamingAssets/aa/StandaloneOSX/herodynamic_assets_all.bundle"
        if dynamics.is_file():
            dynamic_env = UnityPy.load(str(dynamics))
            actions = {}
            for dynamic_obj in dynamic_env.objects:
                if dynamic_obj.type.name != "GameObject":
                    continue
                game_object = dynamic_obj.read()
                if game_object.m_Name != "Hornet Anim":
                    continue
                for component in game_object.m_Component:
                    component_data = component.component.read()
                    clips = getattr(component_data, "clips", [])
                    for clip in clips:
                        actions[clip.name] = {
                            "fps": clip.fps,
                            "frames": [frame.spriteId for frame in clip.frames],
                            "loop_start": clip.loopStart,
                        }
                break
            (player_dir / "actions.json").write_text(
                json.dumps(actions, indent=2, ensure_ascii=False) + "\n",
                encoding="utf-8",
            )
            print(f"Recorded {len(actions)} Hornet animation clips to {player_dir / 'actions.json'}")

    print(f"Exported {exported} sprites to {args.output}")


if __name__ == "__main__":
    main()
