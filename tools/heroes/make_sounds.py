"""SixM Heroes: our own sounds, made from noise and sine waves (no recordings, nothing of the game). Writes Ogg Opus.

    python tools/heroes/make_sounds.py <folder>      (needs numpy and ffmpeg)

takeoff 0.9 s, boom 2.2 s, landing 1.3 s; wind and beam are loops without a seam. Not played by a resource yet: when and
how loud is in docs/developers/HERO_LOOKS.md. For a server: msix.sound.play (docs/developers/STREAM_CONTENT.md).
"""
import pathlib
import subprocess
import sys

import numpy as np

R = 48000
rng = np.random.default_rng(1224)


def shaped(n, gain):
    """Noise with `gain(frequency)`; it repeats without a seam after n samples."""
    f = np.fft.rfftfreq(n, 1 / R)
    x = np.fft.irfft(np.fft.rfft(rng.standard_normal(n)) * gain(np.maximum(f, 1)), n)
    return x / np.abs(x).max()


def band(lo, hi, slope=2):
    return lambda f: 1 / (1 + (lo / f) ** (2 * slope)) / (1 + (f / hi) ** (2 * slope))


def t(s):
    return np.arange(int(R * s)) / R


def takeoff():
    x = t(0.9)
    low, high = shaped(len(x), band(60, 260)), shaped(len(x), band(500, 3200))
    rise = np.clip(x / 0.16, 0, 1) ** 2
    thump = np.sin(2 * np.pi * (70 * x - 25 * x ** 2)) * np.exp(-x * 14)
    return 0.8 * thump + 0.7 * low * rise * np.exp(-np.maximum(x - 0.16, 0) * 5) + 0.45 * high * rise * np.exp(-np.maximum(x - 0.2, 0) * 7)


def boom():
    x = t(2.2)
    crack = shaped(len(x), band(300, 7000)) * np.exp(-x * 55)
    second = np.roll(crack, int(0.075 * R)) * (x > 0.075) * 0.6  # a shock wave has a front and a tail
    body = np.sin(2 * np.pi * (46 * x - 6 * x ** 2)) * np.exp(-x * 4.5)
    roll = shaped(len(x), band(30, 170)) * np.clip(x / 0.05, 0, 1) * np.exp(-x * 2.4)
    return 0.8 * crack + second + 0.8 * body + 0.9 * roll


def landing():
    x = t(1.3)
    hit = np.sin(2 * np.pi * (58 * x - 18 * x ** 2)) * np.exp(-x * 11)
    grit = shaped(len(x), band(900, 6000)) * np.exp(-x * 9) * (0.4 + 0.6 * (rng.random(len(x)) > 0.985))
    dust = shaped(len(x), band(200, 1400)) * np.clip(x / 0.08, 0, 1) * np.exp(-x * 4)
    return hit + 0.45 * grit + 0.35 * dust


def wind():
    n = R * 6
    x = np.arange(n) / n
    gust = 0.75 + 0.15 * np.sin(2 * np.pi * 2 * x) + 0.10 * np.sin(2 * np.pi * 5 * x + 1)
    return (shaped(n, band(90, 500, 1)) + 0.5 * shaped(n, band(700, 2600, 1)) * gust) * gust


def beam():
    n = R * 3
    x = np.arange(n) / R
    hum = sum(np.sin(2 * np.pi * f * x) / k for k, f in ((1, 110), (2, 220), (2.5, 331), (4, 552)))  # whole cycles in 3 s
    return 0.35 * hum * (0.85 + 0.15 * np.sin(2 * np.pi * 12 * x)) + 0.5 * shaped(n, band(1800, 7000)) * (0.7 + 0.3 * np.sin(2 * np.pi * 31 * x))


def main():
    out = pathlib.Path(sys.argv[1] if len(sys.argv) == 2 else sys.exit(__doc__))
    out.mkdir(parents=True, exist_ok=True)
    for make in (takeoff, boom, landing, wind, beam):
        x = make()
        x = x / np.abs(x).max() * 0.8
        if make not in (wind, beam):  # no click at the ends
            x[:48] *= np.linspace(0, 1, 48)
            x[-2400:] *= np.linspace(1, 0, 2400)
        to = out / f"{make.__name__}.opus"
        subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-f", "s16le", "-ar", str(R), "-ac", "1", "-i", "-", "-c:a", "libopus", "-b:a", "96k", str(to)],
                       input=(x * 32767).astype("<i2").tobytes(), check=True)
        print(to.name, f"{len(x) / R:.1f} s", to.stat().st_size, "bytes")


if __name__ == "__main__":
    main()
