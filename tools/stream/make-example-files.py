"""Makes the example resources' picture and sound files from nothing: their origin is this script.

    py tools/stream/make-example-files.py      (Pillow for the pictures; ffmpeg with libopus for the sound)

- example.stream  stream/signs/open.png    64 x 32, a colour pattern
- example.stream  stream/sounds/horn.opus  2 s, two mixed tones like a car horn
- marina.showroom badge.png                64 x 64, a disc and a wave in three flat colours
"""
import math
import pathlib
import subprocess

from PIL import Image

examples = pathlib.Path(__file__).resolve().parents[2] / 'server/examples'

sign = Image.new('RGBA', (64, 32))
for y in range(32):
    for x in range(64):
        sign.putpixel((x, y), (x * 4, y * 8, (x // 16 + y // 16) % 2 * 255, 255))
sign.save(examples / 'example.stream/stream/signs/open.png', optimize=True)

badge = Image.new('RGBA', (64, 64), (16, 40, 72, 255))
for y in range(64):
    for x in range(64):
        if (x - 31.5) ** 2 + (y - 31.5) ** 2 < 28 ** 2:
            badge.putpixel((x, y), (240, 240, 240, 255) if y < 36 + 5 * math.sin(x / 5) else (32, 144, 208, 255))
badge.save(examples / 'content-source/marina.showroom/badge.png', optimize=True)

tones = '0.25*sin(2*PI*392*t)+0.25*sin(2*PI*494*t)+0.08*sin(2*PI*784*t)+0.08*sin(2*PI*988*t)'
subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', f'aevalsrc={tones}:s=48000:d=2',
                '-af', 'afade=t=in:d=0.02,afade=t=out:st=1.85:d=0.15', '-c:a', 'libopus', '-b:a', '64k', '-map_metadata', '-1',
                '-fflags', '+bitexact', '-flags:a', '+bitexact', str(examples / 'example.stream/stream/sounds/horn.opus')], check=True)
