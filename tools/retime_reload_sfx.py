from pathlib import Path
import csv, hashlib, re, subprocess, wave
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
AUDIO = ROOT / 'assets' / 'audio'
EVIDENCE = ROOT / 'build-evidence' / 'reload-audio-20261227'
SR = 44100
FPS = 100


def decode(path):
    raw = subprocess.check_output(['ffmpeg','-hide_banner','-loglevel','error','-i',str(path),
                                   '-ac','1','-ar',str(SR),'-f','f32le','-'])
    return np.frombuffer(raw, np.float32).astype(float)


def frames(x):
    n = SR // FPS
    return np.sqrt(np.mean(np.pad(x,(0,(-len(x))%n)).reshape(-1,n)**2,axis=1))


def active(x):
    r = frames(x)
    ids = np.flatnonzero(r > max(0.00025, 0.012 * np.max(r)))
    if not len(ids): raise ValueError('silent source or output')
    return ids[0]/FPS, (ids[-1]+1)/FPS


def fade(x, begin=.005, end=.015):
    x = x.copy()
    a=min(round(begin*SR),len(x)//2); b=min(round(end*SR),len(x)//2)
    if a: x[:a] *= np.linspace(0,1,a)
    if b: x[-b:] *= np.linspace(1,0,b)
    return x


def exact_length(x, n):
    # Atempo output can differ from its requested length by a few samples.
    return np.interp(np.linspace(0,len(x)-1,n), np.arange(len(x)), x)


def stretch(x, n):
    if len(x) == n: return x.copy()
    rate = len(x)/n
    # Preserve pitch, use cascades if needed, then correct sample count.
    rates=[]
    while rate < .5: rates.append(.5); rate/=.5
    while rate > 2.: rates.append(2.); rate/=2.
    rates.append(rate)
    filt=','.join(f'atempo={r:.9f}' for r in rates)
    y = subprocess.check_output(['ffmpeg','-hide_banner','-loglevel','error',
                '-f','f32le','-ar',str(SR),'-ac','1','-i','-','-af',filt,'-f','f32le','-'],
                input=x.astype('<f4').tobytes())
    y=np.frombuffer(y,np.float32).astype(float)
    if len(y)<2: return exact_length(x,n)
    return exact_length(y,n)


def trim(x):
    a,b = active(x)
    return fade(x[max(0,round((a-.018)*SR)):min(len(x),round((b+.018)*SR))])


def normalized(x, peak=.72):
    return x*(peak / max(np.max(np.abs(x)),1e-9))


def source_hash(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def plan():
    wd=(ROOT/'PixelEngine/CS2D/Weapons/WeaponDef.hpp').read_text(encoding='utf-8')
    view=(ROOT/'PixelEngine/CS2D/CS2DClientView.cpp').read_text(encoding='utf-8')
    routes=dict(re.findall(r'case WeaponId::(\w+): return SoundEffect::RELOAD_(\w+);',view))
    definitions={}
    for ident, args in re.findall(r'\{\s*WeaponId::(\w+),\s*"[^"]+",\s*WeaponClass::\w+,\s*WeaponSlotKind::\w+,\s*WeaponTeam::\w+,\s*([^"{}]+?)\s*"cs2d/sprites/',wd,re.S):
        values=[v.strip() for v in args.split(',')]
        if len(values)<10: continue
        try: duration=float(values[9].rstrip('f'))
        except ValueError: continue
        if duration>0: definitions[ident]=duration
    assert set(definitions)==set(routes), (set(definitions)-set(routes),set(routes)-set(definitions))
    return [(ident, routes[ident].lower(),duration) for ident,duration in definitions.items()]


def montage(x, wanted, fillers):
    # Re-time game Foley, not live-action mechanics. Segment between quiet
    # valleys to retain the character of brief impacts instead of drastically
    # slowing their attacks. Spread original sound fragments over the game
    # animation and fill the longest dead-air gaps with soft existing Foley.
    rms=frames(x)
    n=SR//FPS
    pieces=max(3,min(6,round(len(x)/SR/.26)))
    cuts=[0]
    for i in range(1,pieces):
        center=round(len(x)/n * i/pieces); radius=min(9,max(3,round(len(x)/n/pieces*.32)))
        lo=max(cuts[-1]//n+5,center-radius)
        hi=min(len(rms)-5,center+radius)
        if hi>lo: cuts.append((lo+np.argmin(rms[lo:hi]))*n)
    cuts.append(len(x))
    segments=[fade(x[i:j],.003,.006) for i,j in zip(cuts,cuts[1:]) if j-i>SR*.025]
    segs=[stretch(s,round(len(s)*1.12)) for s in segments]
    total=sum(len(s) for s in segs)
    available=wanted-total
    if len(segs)<2 or available<0: return stretch(x,wanted)
    gaps=[int(available/(len(segs)-1))]*(len(segs)-1)
    gaps[-1]+=available-sum(gaps)
    out=np.zeros(wanted)
    at=0
    for i,s in enumerate(segs):
        out[at:at+len(s)]=s
        at+=len(s)
        if i < len(gaps):
            gap=gaps[i]
            # Low-level incidental texture from two existing project sounds;
            # no independent source/generator, no repeated loud clicks.
            if gap/SR > .28:
                count=max(1,round(gap/SR/.45)-1)
                for j in range(count):
                    f=fillers[(i+j)%len(fillers)]
                    length=min(round(.16*SR), int(gap/(count+1)*.75),len(f))
                    if length > .035*SR:
                        # Use quieter tail of the existing generic movement recording.
                        lo=max(0,len(f)-length)
                        cue=fade(f[lo:lo+length],.006,.020)
                        cue=normalized(cue,.14*np.max(np.abs(x)))
                        offset=round((j+1)*gap/(count+1))-length//2
                        if 0<=offset and offset+length<=gap:
                            out[at+offset:at+offset+length]+=cue
            at+=gap
    return out


def main():
    EVIDENCE.mkdir(parents=True,exist_ok=True)
    rows=[]
    fades=[trim(decode(AUDIO/'sfx_equip.mp3')),trim(decode(AUDIO/'sfx_pickup.wav'))]
    for ident,stem,duration in plan():
        src=AUDIO/f'reload_{stem}.mp3'
        raw=decode(src)
        old_duration=len(raw)/SR
        old_active=active(raw)
        # Source clips already within 35 ms of the game timer are unchanged.
        if abs(duration-old_duration)<=.035:
            rows.append([ident,src.name,src.name,duration,old_duration,old_duration,
                         old_active[0],old_active[1],old_active[0],old_active[1],
                         'unchanged',source_hash(src),source_hash(src)])
            continue
        x=normalized(trim(raw))
        # Aim for completion 20 ms before the end, not padded dead air.
        n=round(duration*SR); lead=round(.014*SR); tail=round(.020*SR)
        wanted=n-lead-tail
        if len(x)/wanted>=.72:
            y=stretch(x,wanted)
            method='pitch-preserving re-time'
        else:
            y=montage(x,wanted,fades)
            method='transient-preserving Foley re-cut'
        out=np.zeros(n)
        out[lead:lead+wanted]=fade(y,.006,.012)
        out=normalized(out,.72)
        dst=AUDIO/f'reload_{stem}_timed.wav'
        with wave.open(str(dst),'wb') as wav:
            wav.setnchannels(1); wav.setsampwidth(2); wav.setframerate(SR)
            wav.writeframes(np.rint(out*32767).astype('<i2').tobytes())
        decoded=decode(dst); begin,end=active(decoded)
        assert abs(len(decoded)/SR-duration)<=1/SR, (ident,len(decoded)/SR,duration)
        assert end>=duration-.15, (ident,end,duration)
        assert np.max(np.abs(decoded))<.8
        rows.append([ident,src.name,dst.name,duration,old_duration,len(decoded)/SR,
                    old_active[0],old_active[1],begin,end,method,source_hash(src),source_hash(dst)])
    with (EVIDENCE/'audit.csv').open('w',encoding='utf-8',newline='') as f:
        w=csv.writer(f)
        w.writerow(['weapon_id','source','runtime','timer','old_seconds','new_seconds',
                    'old_active_start','old_active_end','new_active_start','new_active_end',
                    'method','source_sha256','output_sha256']);w.writerows(rows)
    print('audited',len(rows),'updated',sum(r[10]!='unchanged' for r in rows))
    for r in rows:
        print(f'{r[0]:16} {r[4]:.3f} -> {r[5]:.3f} target {r[3]:.2f}; active end {r[9]:.2f}; {r[10]}')


if __name__=='__main__': main()

