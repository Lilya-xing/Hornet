#!/usr/bin/env python3
"""Make icon.png (512x512) from the generated idle animation.

The repository ships no artwork; the app icon is the first idle frame of
Hornet, rendered from your own copy of the game by build_pet_sprites.py.
Run after the animations exist; tools/build_macos_icon.sh then makes
icon.icns from it.
"""
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'assets'   # generated sprites, sounds and data (assets/res.qrc)
SIZE = 512


def main():
    frame = Image.open(ASSETS / 'idle.webp').convert('RGBA')
    box = frame.getbbox()
    sprite = frame.crop(box)
    scale = (SIZE * 0.86) / max(sprite.size)
    sprite = sprite.resize((round(sprite.width * scale), round(sprite.height * scale)), Image.LANCZOS)
    icon = Image.new('RGBA', (SIZE, SIZE))
    icon.alpha_composite(sprite, ((SIZE - sprite.width) // 2, (SIZE - sprite.height) // 2))
    icon.save(ASSETS / 'icon.png')
    print('wrote', ASSETS / 'icon.png')


if __name__ == '__main__':
    main()
