"""Mix the Sound boot and water reels with the original stone steps. Needs numpy."""
import argparse
from pathlib import Path
import wave

import numpy as np

RATE = 44100
N = round(.26 * RATE)
TIME = np.arange(N) / RATE
ROOT = Path(__file__).resolve().parents[1] / "assets/audio"


def read(path):
    with wave.open(str(path)) as f:
        assert f.getsampwidth() == 2
        pcm = np.frombuffer(f.readframes(f.getnframes()), "<i2").reshape(-1, f.getnchannels())
        return pcm.mean(1), f.getframerate()


def slice_take(source, at, speed=1):
    data, rate = source
    x = np.interp((at + TIME * speed) * rate, np.arange(len(data)), data, right=0)
    return x / max(1, np.max(abs(x)))


def band(noise, low, high):
    f = np.fft.rfftfreq(N, 1 / RATE)
    return np.fft.irfft(np.fft.rfft(noise) * (1 - np.exp(-(f/low)**2)) * np.exp(-(f/high)**2), n=N)


def delay(x, seconds):
    n = round(RATE * seconds)
    return np.pad(x, (n, 0))[:N]


def envelope(t, span):
    return np.exp(-np.maximum(0, TIME - t) / span) * (TIME >= t)


def make(boots, water):
    onsets = (.244, 2.314, 4.244, 6.097, 8.064, 9.994, 11.99, 14.03)
    for take in range(4):
        base = slice_take(read(ROOT / f"sfx_footstep_{take+1}.wav"), 0)
        for index, name in enumerate(("water", "gravel", "tile", "sand")):
            rng = np.random.default_rng(9151 + index * 4 + take)
            hit = slice_take(boots, onsets[2 * index + take % 2], (.94, 1.02, 1.09, .90)[take])
            noise = rng.normal(size=N)
            if name == "water":
                splash = slice_take(water, (3.414, 3.433, 3.405, 3.421)[take], (.9, 1.22, 1.04, 1.12)[take])
                droplets = slice_take(water, (1.64, .223, 1.65, .24)[take], 1.1)
                x = .53 * base + .14 * hit + .57 * splash + .12 * droplets
                x += .26 * band(noise, 700, 6500) * envelope(.013, .06)
            elif name == "gravel":
                chips = sum(rng.uniform(.3, 1) * envelope(t, .008) for t in rng.uniform(.01, .145, 21))
                x = .48 * base + .48 * hit + .27 * band(noise, 650, 7900) * chips
            elif name == "tile":
                click = band(hit, 750, 10500)
                x = .4 * base + .57 * hit + .42 * click + .27 * delay(click, .047 + .002 * take)
                x += .09 * np.sin(TIME * 2 * np.pi * (1480 + 36 * take)) * envelope(.013, .016)
            else:
                scuff = envelope(.016, .049) + .8 * envelope(.078 + take * .005, .035)
                x = .55 * band(base, 45, 620) + .18 * hit + .38 * band(noise, 300, 2900) * scuff
            for space in ("outside", "inside"):
                pcm = x.copy()
                if space == "inside":
                    pcm += .18 * delay(x, .021) + .11 * delay(x, .045)
                pcm *= np.clip(TIME / .004, 0, 1) * np.clip((TIME[-1] - TIME) / .032, 0, 1)
                pcm = np.rint(pcm * (24500 / np.max(abs(pcm)))).astype("<i2")
                with wave.open(str(ROOT / "environment" / f"step_{name}_{space}_{take+1}.wav"), "wb") as f:
                    f.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
                    f.writeframes(pcm.tobytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("boots")
    parser.add_argument("water")
    args = parser.parse_args()
    make(read(args.boots), read(args.water))
