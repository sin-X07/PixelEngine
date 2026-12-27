"""Produce original, non-musical PixelEngine atmosphere and material foley.

Uses the four already licensed project footstep takes as source. Run again
after replacing those base takes (e.g. the planned ElevenLabs refresh).
All outputs stay inside the existing project's assets/audio/environment.
"""
from pathlib import Path
import wave

import numpy as np
from scipy import signal

ROOT = Path(__file__).resolve().parents[1]
AUDIO = ROOT / "assets" / "audio"
OUT = AUDIO / "environment"
OUT.mkdir(exist_ok=True)
RATE = 44100


def write(name, pcm, peak=.72):
    x = np.asarray(pcm, dtype=np.float64)
    x *= peak / max(1.e-8, np.max(np.abs(x)))
    with wave.open(str(OUT / (name + ".wav")), "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(RATE)
        f.writeframes(np.round(x * 32767).astype("<i2").tobytes())


def read_take(i):
    with wave.open(str(AUDIO / f"sfx_footstep_{i}.wav"), "rb") as f:
        assert f.getsampwidth() == 2
        rate, channels = f.getframerate(), f.getnchannels()
        x = np.frombuffer(f.readframes(f.getnframes()), dtype="<i2")
    x = x.reshape(-1, channels).mean(axis=1) / 32768.
    if rate != RATE:
        x = signal.resample_poly(x, RATE, rate)
    n = int(.26 * RATE)
    x = np.pad(x[:n], (0, max(0, n - len(x))))
    x /= max(1.e-8, np.max(np.abs(x)))
    return x


def band(x, low, high):
    return signal.sosfilt(signal.butter(2, [low, high], "bandpass", fs=RATE, output="sos"), x)


def shifted(x, seconds):
    n = int(seconds * RATE)
    return np.r_[np.zeros(n), x[:len(x)-n]]


def decay(t, at, duration):
    d = t-at
    return np.where(d >= 0., np.exp(-np.maximum(d, 0.) / duration), 0.)


def step(material, take):
    rng = np.random.default_rng(2300 + take * 11 + ("stone", "dirt", "grass", "metal", "wood").index(material))
    raw = read_take(take)
    t = np.arange(len(raw)) / RATE
    noise = rng.standard_normal(len(raw))
    start = .008
    if material == "dirt":
        crunch = band(noise, 420, 4400)
        env = sum(.5 * decay(t, start + offs, .017) for offs in (.0, .018, .042, .069))
        x = .55 * band(raw, 80, 1700) + .51 * crunch * env
    elif material == "grass":
        rustle = band(noise, 900, 6500)
        envelope = sum(decay(t, start+offs, .023) for offs in (.0, .018, .054, .085))
        x = .38 * band(raw, 70, 1250) + .28 * rustle * envelope
    elif material == "metal":
        # Brief irregular contact resonances; not musical or sustained tones.
        x = .58 * band(raw, 220, 5700) + .26 * band(noise, 1900, 9000) * decay(t, start, .009)
        for freq in (410, 993, 1991, 3520):
            x += .13 * np.sin(2*np.pi * freq * (t-start) + rng.random()) * decay(t, start, .033)
        x += .13 * shifted(x, .035)
    elif material == "wood":
        knock = sum(np.sin(2*np.pi * f * t + rng.random()) * decay(t, start, .018)
                    for f in (135, 226, 515))
        x = .58 * band(raw, 85, 2500) + .11 * knock + .17 * band(noise, 500, 4500) * decay(t, start, .026)
    else:
        x = raw
    # Close-space early reflections, short enough for the current gait interval.
    inside = .87*x + .17*shifted(band(x, 160, 7000), .019) + .10*shifted(band(x, 100, 3800), .041)
    for y in (x, inside):
        n = int(.012 * RATE)
        y[:n] *= np.linspace(0, 1, n)
        n = int(.027 * RATE)
        y[-n:] *= np.linspace(1, 0, n)
    if material != "stone":
        write(f"step_{material}_outside_{take}", x)
    write(f"step_{material}_inside_{take}", inside)


def periodic_noise(rng, n, low, high):
    # Filtering in frequency domain gives truly circular, click-free loops.
    white = rng.standard_normal(n)
    f = np.fft.rfftfreq(n, d=1/RATE)
    mask = (1-np.exp(-(f/max(low, .001))**2)) * np.exp(-(f/high)**2)
    x = np.fft.irfft(np.fft.rfft(white) * mask, n=n)
    return x / max(1.e-8, np.sqrt(np.mean(x*x)))


def ambience(profile, seed):
    rng = np.random.default_rng(seed)
    n = RATE * 12
    def bed(lo, hi):
        return periodic_noise(rng, n, lo, hi)
    gust = 1.0 + .22*np.tanh(bed(.08, .65))
    drift = 1.0 + .13*np.tanh(bed(.07, .32))
    if profile == "dry":
        x = (.65*bed(70, 550) + .17*bed(430, 2500)) * gust
    elif profile == "stone_town":
        x = (.5*bed(44, 270) + .12*bed(210, 1700)) * drift + .06*bed(1600, 3800)
    elif profile == "green":
        # Leaf rustle / flowing water-like texture: broadband, no bird calls or music.
        x = .30*bed(55, 360)*drift + (.38*bed(350, 1800) + .12*bed(1800, 5500))*gust
    elif profile == "industrial":
        x = .72*bed(38, 160)*drift + .22*bed(145, 490) + .08*bed(480, 1600)
    else:
        x = .67*bed(47, 215)*drift + .1*bed(210, 770)
    write("ambient_" + profile, x, peak=.26)


for material in ("stone", "dirt", "grass", "metal", "wood"):
    for take in range(1, 5):
        step(material, take)
for i, profile in enumerate(("dry", "stone_town", "green", "industrial", "inside")):
    ambience(profile, 4770+i)
print("Created 36 surface/room foley takes and 5 original 12-second atmosphere loops.")
