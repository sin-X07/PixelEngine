"""Re-cut the six legacy equip routes from project foley. Requires ffmpeg and numpy."""
from functools import lru_cache
from pathlib import Path
import subprocess
import wave

import numpy as np

ROOT = Path(__file__).resolve().parents[1] / "assets/audio"
HZ = 44100
# Duration, then source, in/out points (ms), playback rate, offset (ms), relative gain.
# Keep a subdued handling layer under a weapon-specific latch or slide.
CUES = {
    "glock18": (245, [
        ("sfx_equip.mp3", 26, 134, 1.14, 0, .46),
        ("reload_glock.mp3", 1515, 1685, 1.06, 64, 1),
    ]),
    "mp5sd": (290, [
        ("sfx_pickup.wav", 0, 113, 1.08, 0, .36),
        ("reload_mp5sd.mp3", 564, 872, 1.12, 10, 1),
    ]),
    "nova": (345, [
        ("sfx_equip.mp3", 20, 150, .86, 0, .62),
        ("reload_shotgun.mp3", 38, 273, .98, 90, 1),
        ("knives/cleaver_draw.wav", 10, 140, .91, 159, .39),
    ]),
    "m249": (385, [
        ("reload_m249.mp3", 1320, 1490, .91, 0, .81),
        ("sfx_pickup.wav", 0, 113, .8, 25, .35),
        ("reload_m249.mp3", 1940, 2170, .99, 146, 1),
    ]),
    "grenade_he": (257, [
        ("sfx_pickup.wav", 0, 206, .98, 0, .72),
        ("knives/puukko_draw.wav", 55, 248, 1.16, 68, 1),
    ]),
    "c4_v2": (326, [
        ("sfx_equip.mp3", 102, 355, .86, 0, .7),
        ("knives/dirk_draw.wav", 0, 189, .92, 116, .8),
    ]),
}


def frames(ms):
    return round(ms * HZ / 1000)


@lru_cache(None)
def read(name):
    raw = subprocess.check_output(["ffmpeg", "-v", "error", "-i", str(ROOT / name),
                                   "-ar", str(HZ), "-ac", "1", "-f", "f32le", "-"])
    return np.frombuffer(raw, "<f4").astype(float)


def mix(duration, layers):
    out = np.zeros(frames(duration))
    for source, start, end, rate, offset, level in layers:
        segment = read(source)[frames(start):frames(end)]
        clip = np.interp(np.arange(0, len(segment), rate), np.arange(len(segment)), segment)
        clip -= clip.mean()
        clip[:frames(2)] *= np.linspace(0, 1, frames(2))
        clip[-frames(22):] *= np.linspace(1, 0, frames(22))
        at = frames(offset)
        out[at:at + len(clip)] += level * clip / np.max(np.abs(clip))
    out = np.tanh(1.25 * out)
    return np.rint(out * (.82 * 32767 / np.max(np.abs(out)))).astype("<i2")


if __name__ == "__main__":
    for name, recipe in CUES.items():
        pcm = mix(*recipe)
        with wave.open(str(ROOT / f"switch_{name}.wav"), "wb") as file:
            file.setparams((1, 2, HZ, 0, "NONE", "not compressed"))
            file.writeframes(pcm.tobytes())
