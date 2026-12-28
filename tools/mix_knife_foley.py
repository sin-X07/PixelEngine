"""Assemble game-ready mono knife cues from two original 48 kHz stereo foley reels."""
import argparse
import wave
from pathlib import Path

import numpy as np

# Draw: mechanical take, playback rate, second accent, delay (ms).
# Swing: air take, playback rate, secondary texture, delay (ms).
CUES = {
    "butterfly": (0,1.23,8,195, 0,1.26,8,73),
    "m9":        (1,.83,4,15, 1,.86,10,12),
    "skeleton":  (2,1.23,9,66, 8,1.22,2,36),
    "karambit":  (3,1.09,5,77, 3,1.24,11,26),
    "bowie":     (5,.75,2,103, 5,.98,9,31),
    "kukri":     (10,.78,6,126, 6,.94,5,27),
    "tanto":     (6,.96,1,64, 10,1.14,6,9),
    "stiletto":  (7,1.32,8,103, 2,1.18,11,4),
    "flip":      (8,1.02,3,78, 4,1.01,8,12),
    "gut":       (9,.91,2,26, 9,1.06,3,17),
    "survival":  (10,.97,4,55, 7,1.08,10,6),
    "dirk":      (1,.94,5,58, 11,.87,1,10),
    "puukko":    (4,1.08,7,30, 8,1.07,4,34),
    "cleaver":   (2,.76,10,60, 5,1.06,1,11),
    "kris":      (5,1.07,1,111, 0,1.02,7,13),
    "kunai":     (6,1.28,5,29, 2,1.03,9,4),
    "hunting":   (9,1.19,1,100, 3,1.08,10,7),
    "trench":    (10,.85,8,41, 6,1.15,11,43),
    "razor":     (7,.96,6,102, 11,1.25,4,2),
    "wakizashi": (1,.76,5,109, 7,.93,8,3),
}
RATE=48000

def takes(path):
    with wave.open(str(path),'rb') as f:
        assert (f.getframerate(),f.getnchannels(),f.getsampwidth())==(RATE,2,2)
        samples=np.frombuffer(f.readframes(f.getnframes()),'<i2').astype(float).reshape(-1,2).mean(axis=1)
    reel=[]
    for segment in samples.reshape(12,-1):
        peak=max(abs(segment))
        loud=np.flatnonzero(abs(segment)>peak*.016)
        reel.append(segment[max(0,loud[0]-280):loud[-1]+2600]/peak)
    return reel

def mix(bank,recipe,air):
    i,rate,accent,delay=recipe
    layers=[(bank[i],rate,0,1),(bank[accent],rate*.955,delay,.36 if air else .53)]
    if not air:
        layers.append((AIR[8],1.2*rate,0,.18))
    buf=np.zeros(int(.46*RATE))
    for source,pitch,ms,volume in layers:
        samples=np.interp(np.arange(0,len(source),pitch),np.arange(len(source)),source)
        start=ms*48
        length=min(len(samples),len(buf)-start)
        buf[start:start+length]+=samples[:length]*volume
    buf=buf[:np.flatnonzero(abs(buf)>.005)[-1]+850]
    buf[:96]*=np.linspace(0,1,96)
    buf[-1440:]*=np.linspace(1,0,1440)
    return (.79*32767*buf/max(abs(buf))).astype('<i2')

def write(path,data):
    with wave.open(str(path),'wb') as f:
        f.setparams((1,2,RATE,0,'NONE','not compressed'))
        f.writeframes(data.tobytes())

if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('draw_reel')
    parser.add_argument('swing_reel')
    parser.add_argument('--review',type=Path)
    args=parser.parse_args()
    DRAW=takes(args.draw_reel)
    AIR=takes(args.swing_reel)
    root=Path(__file__).resolve().parents[1]/'assets/audio/knives'
    root.mkdir(parents=True,exist_ok=True)
    review=[]
    for key, recipe in CUES.items():
        for kind,clip in [('draw',mix(DRAW,recipe[:4],False)),('swing',mix(AIR,recipe[4:],True))]:
            write(root/f'{key}_{kind}.wav',clip)
            review.append(np.pad(clip,(0,RATE//2-len(clip))))
    if args.review:
        write(args.review,np.concatenate(review))
