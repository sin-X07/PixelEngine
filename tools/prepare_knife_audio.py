"""Original game foley edits for the knife, from existing licensed project audio.
No external samples, generated music, or other providers are used.
Existing clips remain unmodified as backups/fallbacks.
"""
from pathlib import Path
import subprocess, wave, shutil, json, hashlib
import numpy as np
from scipy import signal

REPO = Path(__file__).resolve().parents[1]
AUDIO = REPO / "assets/audio"
EVIDENCE = REPO / "build-evidence/knife-audio-20261227"
RATE = 44100

def read(name):
    return np.frombuffer(subprocess.check_output([
        "ffmpeg", "-v", "error", "-i", str(AUDIO/name),
        "-f","f32le","-ac","1","-ar",str(RATE),"-"
    ]), dtype="<f4").astype(np.float64)

def cut_active(src, seconds):
    n = min(len(src), round(seconds * RATE))
    power = np.cumsum(np.r_[0.0, src*src])
    start = int(np.argmax(power[n:]-power[:-n]))
    return src[start:start+n].copy()

def resample_duration(a, seconds):
    return signal.resample(a, max(2, round(RATE * seconds)))

def band(x, low, high):
    return signal.sosfiltfilt(signal.butter(3,[low,high],btype='bandpass',fs=RATE,output='sos'), x)

def fade(x, attack=.003, release=.028):
    x=x.copy()
    a=min(len(x)//2,round(attack*RATE)); b=min(len(x)//2,round(release*RATE))
    if a: x[:a]*=np.linspace(0.,1.,a)
    if b: x[-b:]*=np.linspace(1.,0.,b)
    return x

def norm(x, peak=.76):
    return x * peak/max(np.max(np.abs(x)),1e-8)

def add(out, src, start, gain):
    i=round(start*RATE); n=min(len(src),len(out)-i)
    if n>0:out[i:i+n]+=gain*src[:n]

def write(name, out):
    out=np.tanh(out*1.25)
    out=norm(fade(out, .003, .025))
    out=np.rint(out*32767).astype("<i2")
    path=AUDIO/name
    with wave.open(str(path),"wb") as f:
        f.setparams((1,2,RATE,len(out),"NONE","not compressed"))
        f.writeframes(out.tobytes())
    return {'file':name,'duration':len(out)/RATE,'sha256':hashlib.sha256(out.tobytes()).hexdigest(),
            'peak':float(np.max(np.abs(out.astype(float)))/32768)}

def main():
    EVIDENCE.mkdir(parents=True, exist_ok=True)
    for n in ("switch_knife.wav","melee_knife.wav"):
        path=EVIDENCE/n
        if not path.exists():shutil.copy2(AUDIO/n,path)
    draw=read("switch_knife.wav")
    swing=read("melee_knife.wav")
    equip=read("sfx_equip.mp3")
    pickup=read("sfx_pickup.wav")
    results=[]
    # A crisp, brief generic draw/handling sound with delicate metallic texture.
    out=np.zeros(round(.30*RATE))
    base=norm(band(resample_duration(cut_active(draw,.24),.18), 350,8500),.7)
    add(out,fade(base,.007,.040),.012,.68)
    detail=norm(band(resample_duration(cut_active(equip,.11),.084),400,7800),.7)
    add(out,fade(detail,.003,.035),.125,.31)
    detail2=norm(band(resample_duration(cut_active(pickup,.08),.05),450,9200),.5)
    add(out,fade(detail2,.004,.022),.211,.19)
    results.append(write("switch_knife_v2.wav",out))
    # Individual airy pass-by sounds are formed from the existing source and
    # independently seeded broadband foley textures, without adding hit cues.
    for i,duration in enumerate((.24,.27,.29),1):
        rng=np.random.default_rng(291200+i)
        t=np.arange(round(duration*RATE))/RATE
        out=np.zeros(len(t))
        source=norm(band(resample_duration(cut_active(swing,.32),duration*.78),180,7800),.70)
        add(out,fade(source,.012,.042),.012,.52)
        center=duration*(.38+i*.04)
        width=duration*.20
        env=np.exp(-.5*((t-center)/width)**2)
        noise=band(rng.normal(size=len(t)),320+40*i,4600+300*i)
        noise=norm(noise*env,.43)
        out+=noise
        detail=norm(band(rng.normal(size=len(t)),1900,8500),.19)
        out+=detail*np.exp(-.5*((t-center+.018)/(width*.65))**2)
        results.append(write(f"melee_knife_{i}.wav",out))
    (EVIDENCE/"audit.json").write_text(json.dumps(results,indent=2),encoding="utf8")
    for row in results:print(row)
if __name__=="__main__":main()

