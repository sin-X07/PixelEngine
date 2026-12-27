"""Prepare four temporary footstep variations from the existing game asset.

No external audio service is used here. The source MP3 is preserved. Once the
requested ElevenLabs clips are available, replace the four generated WAV files
with four distinct single-step WAVs (44.1 kHz mono, under ~280 ms).
"""
from pathlib import Path
import subprocess
import wave
import numpy as np

RATE = 44100
AUDIO = Path(__file__).resolve().parents[1] / "assets/audio"
SRC = AUDIO / "sfx_footstep.mp3"


def stretch(samples, ratio):
    size = max(2, round(len(samples) * ratio))
    return np.interp(np.linspace(0, len(samples) - 1, size),
                     np.arange(len(samples)), samples)


def envelope_fade(samples, in_seconds=0.003, out_seconds=0.025):
    out = samples.copy()
    i = min(len(out), round(in_seconds * RATE))
    o = min(len(out) - i, round(out_seconds * RATE))
    if i:
        out[:i] *= np.linspace(0.0, 1.0, i)
    if o:
        out[-o:] *= np.linspace(1.0, 0.0, o)
    return out


def write_variant(src, n, ratio, tail_ratio, brightness, tail_gain, offset):
    # Retain the original heel transient. Stretch the captured sole scrape
    # independently instead of introducing a second high-amplitude impact.
    nudge = np.r_[src[0], src[1:] - src[:-1]]
    base = stretch(src + brightness * nudge, ratio)
    t = np.arange(len(base)) / RATE
    base *= 1 + 2.2 * np.clip((t - 0.030) / 0.055, 0, 1)
    base = np.tanh(base * 2.25)
    base = envelope_fade(base, in_seconds=.002, out_seconds=.022)
    tail = stretch(src[round(.025 * RATE):], tail_ratio)
    tail = envelope_fade(np.tanh(tail * 6.0), .018, .040)
    start = round(offset * RATE)
    mixed = np.zeros(max(len(base), start + len(tail)))
    mixed[:len(base)] += base
    mixed[start:start + len(tail)] += tail * tail_gain
    mixed = .76 * mixed / max(np.max(np.abs(mixed)), 1e-6)
    path = AUDIO / f"sfx_footstep_{n}.wav"
    with wave.open(str(path), "wb") as file:
        file.setnchannels(1)
        file.setsampwidth(2)
        file.setframerate(RATE)
        file.writeframes(np.rint(mixed * 32767.0).astype("<i2").tobytes())
    print(f"{path.name}: {len(mixed)/RATE:.3f}s, peak {np.max(np.abs(mixed)):.3f}")


def main():
    raw = subprocess.check_output(
        ["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", str(SRC),
         "-f", "f32le", "-ac", "1", "-ar", str(RATE), "-"]
    )
    src = np.frombuffer(raw, np.float32).astype(float)
    variants = [
        (1.26, 2.04, -.04, .46, .049),
        (1.39, 2.14, .09, .40, .051),
        (1.30, 2.21, .01, .51, .046),
        (1.45, 2.10, -.09, .45, .057),
    ]
    for i, variant in enumerate(variants, 1):
        write_variant(src, i, *variant)


if __name__ == "__main__":
    main()

