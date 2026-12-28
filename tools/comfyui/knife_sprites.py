"""Prepare paired sprite guides and run the local ComfyUI workflow.
Usage: D:/PixelEngine-AI/venv/Scripts/python.exe tools/comfyui/knife_sprites.py butterfly m9
The graph generates both views in one pass and applies the alpha matte in ComfyUI.
"""
from pathlib import Path
import argparse, json, shutil, time, urllib.request, urllib.error
import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
JOBS = ROOT/'build-evidence/knife-sdxl'
ART = JOBS/'prototypes'
PROMPTS = {
    "butterfly": "open butterfly balisong with two parallel perforated teal titanium handle rails, twin brass pivot screws and silver recurve blade",
    "m9": "heavy M9 bayonet, ribbed olive green grip, prominent muzzle ring guard, silver clip point with oval blade hole and saw spine",
    "skeleton": "skeletal one-piece silver spearpoint dagger, large open circular hole between blade and handle, angular open tang wrapped in scarlet cord",
    "karambit": "compact crescent karambit, hooked tiger claw blade curving downward, black sculpted finger grooves with golden brass pommel ring",
    "bowie": "oversized classic Bowie knife with a broad long clipped silver blade, brass crossguard, rich figured walnut handle",
    "kukri": "traditional kukri, big forward bent belly blade with a strong elbow and brass fittings, dark mahogany flared grip",
    "tanto": "modern angular tanto with a crisp chisel point, black coated blade bright silver grind, burnt orange G10 handle with black screws",
    "stiletto": "thin elegant Italian stiletto switchblade, slim polished needle blade, small swept metal guard and oxblood red pearlescent scales",
    "flip": "open modern folding knife with a deep royal blue anodized handle, round flipper pivot, wide shiny leaf blade with thumb hole",
    "gut": "skinning knife with a pronounced gut hook notch on the top near the tip of a broad silver blade, sand colored micarta grip with three pins",
    "survival": "survival knife, broad spear tip and serrated spine, olive and yellow paracord wrapped grip and dark guard",
    "dirk": "medieval knight dagger with long symmetrical diamond section steel blade, ornate golden cruciform guard, black leather grip and golden disc pommel",
    "puukko": "Finnish puukko, simple straight spine, satin steel scandi grind, curved curly blond birch grip with narrow copper spacer and no guard",
    "cleaver": "compact tactical cleaver with broad rectangular gunmetal blade, clipped upper corner with single round hole, grey carbon fiber handle with lime green liners",
    "kris": "keris dagger with a clearly undulating serpentine wavy blade and ornate copper ferrule on dark carved wood hilt",
    "kunai": "Japanese kunai, triangular black double-edged diamond blade with bright steel edges, purple wrapped grip and large steel pommel ring",
    "hunting": "modern harpoon point hunting knife with dramatic raised dorsal clip, brushed steel and bright sky blue contoured handle with white pins",
    "trench": "trench knife, bronze knuckle duster handle with four round finger holes under grip, straight pointed silver dagger blade",
    "razor": "unfolded straight barber razor, straight mirror steel rectangular hollow ground blade with rounded tip, narrow tapered black and ivory handle with small rivet",
    "wakizashi": "short Japanese wakizashi sword with very gently curved silver blade, distinct rounded dark tsuba guard and red diamond-wrapped black hilt"
}

# Pixel silhouettes for the game's horizontal inventory/overhead sprite pair.
def guides(key):
    rng = np.random.default_rng(725 + list(PROMPTS).index(key))
    canvas = np.full((512, 1024, 4), (123, 126, 131, 0), np.uint8)
    bounds = []
    for held in (False, True):
        frame = canvas[256*int(held):256*(1+int(held))]
        y, x = np.indices(frame.shape[:2])
        scale = .52 if held else 1.
        def pt(a, b):
            return (round(48+a), round(128+scale*b))
        def coord(points):
            return np.array([pt(a,b) for a,b in points],np.int32)
        def paint(mask, rgb, noise=1):
            valid = mask > 0
            source = np.asarray(rgb,dtype=float)
            if source.ndim==3:
                source = source[valid]
            frame[valid,:3] = np.clip(source+rng.normal(0, noise, (valid.sum(),1)),0,255).astype('uint8')
            frame[valid,3]=255
        def shape(points, color, grain=1, rounded=0):
            mask=cv2.fillPoly(np.zeros_like(x,np.uint8),[coord(points)],255)
            if rounded:
                kernel=cv2.getStructuringElement(cv2.MORPH_ELLIPSE,(rounded,rounded))
                mask=cv2.morphologyEx(mask,cv2.MORPH_OPEN,kernel)
            paint(mask,color,grain)
        def ellipse(a,b,w,h,col):
            cv2.ellipse(frame,pt(a,b),(round(w),max(1,round(h*scale))),0,0,360,(*col,255),-1,cv2.LINE_AA)
        def cut(a,b,w,h):
            cv2.ellipse(frame,pt(a,b),(round(w),max(1,round(h*scale))),0,0,360,(123,126,131,0),-1,cv2.LINE_AA)
        def ring(a,b,outer,inner,col):
            dx,dy=x-(a+48),(y-128)/scale-b
            radius=np.hypot(dx,dy)
            theta=np.arctan2(dy,dx)
            depth=(radius-inner)/(outer-inner)
            light=.9+.22*np.cos(2*theta+.3)+.09*np.sin(4*theta)
            light+=.45*np.exp(-((depth-.88)/.07)**2)
            light+=.45*np.sin(theta+.4)*np.exp(-((depth-.16)/.13)**2)
            light-=.38*((depth<.08)|(depth>.96))
            paint(radius<=outer,np.array(col)*light[...,None],3)
            cut(a,b,inner,inner)
        def pin(a,b=0,r=8):
            if held: return
            for size,col in [(r+2,(18,18,19)),(r,(180,180,177)),(r*.72,(101,100,98)),(r*.39,(16,15,14))]:
                ellipse(a,b,size,size,col)
        def bar(a,b,w,h,col,r=3):
            mask=np.zeros((256,1024),np.uint8)
            cv2.rectangle(mask,pt(a-w/2,b-h/2),pt(a+w/2,b+h/2),255,-1)
            if r>1:
                mask=cv2.morphologyEx(mask,cv2.MORPH_OPEN,cv2.getStructuringElement(cv2.MORPH_ELLIPSE,(r,r)))
            val=np.clip(((y-128)/scale-b)/h,-.5,.5)
            light=1.09-.95*np.abs(val)**1.5-.32*val+.37*np.exp(-((val+.32)/.06)**2)
            paint(mask,np.array(col)*light[...,None],3)
        # x, upper and lower edge. A blade's visible bevel is much narrower in the overhead view.
        shapes={
        'butterfly':[(401,-21,22),(472,-38,47),(539,-35,32),(600,-28,26),(681,-27,28),(754,-36,33),(826,-33,24),(928,-30,-29)],
        'm9':[(378,-58,58),(721,-58,58),(787,-30,50),(841,-18,35),(928,-6,-5)],
        'skeleton':[(370,-46,46),(452,-59,59),(579,-58,58),(798,-26,26),(928,-1,1)],
        'karambit':[(463,-79,3),(565,-87,-4),(665,-74,4),(756,-46,21),(837,-2,57),(887,44,83),(928,113,114)],
        'bowie':[(362,-56,56),(447,-64,70),(706,-64,76),(757,-41,70),(807,-35,55),(865,-44,24),(928,-65,-64)],
        'kukri':[(318,-48,20),(428,-67,16),(557,-74,30),(718,-48,82),(785,-29,92),(844,1,89),(928,76,77)],
        'tanto':[(410,-51,51),(809,-46,52),(928,-40,-39)],
        'stiletto':[(430,-32,32),(699,-26,26),(928,-1,1)],
        'flip':[(452,-42,43),(548,-65,61),(673,-53,57),(795,-30,40),(928,-2,0)],
        'gut':[(407,-48,52),(542,-63,62),(748,-76,51),(825,-82,33),(928,-31,-30)],
        'survival':[(397,-50,56),(709,-52,56),(802,-31,48),(928,-5,-4)],
        'dirk':[(329,-51,51),(400,-58,58),(793,-26,26),(928,-1,1)],
        'puukko':[(430,-44,45),(769,-44,42),(842,-43,21),(928,-37,-36)],
        'cleaver':[(381,-49,46),(469,-68,88),(873,-84,77),(928,-28,70)],
        'kris':[(341,-69,69)]+[(371+i*10,(-46+i*.73)+17*np.sin(i*.42),(46-i*.73)+17*np.sin(i*.42)) for i in range(55)]+[(928,-1,1)],
        'kunai':[(363,-26,26),(483,-105,105),(928,-1,1)],
        'hunting':[(408,-40,48),(525,-40,61),(626,-29,56),(762,-50,49),(796,-77,39),(928,-36,-35)],
        'trench':[(400,-64,14),(536,-69,19),(786,-51,1),(928,-26,-25)],
        'razor':[(436,-25,21),(532,-44,17),(571,-45,49),(902,-45,49),(928,-33,34)],
        'wakizashi':[(283,-30,41),(558,-35,36),(766,-47,21),(883,-59,6),(928,-68,-67)]}
        rows=shapes[key]
        a=rows[0][0]
        top=np.interp(x-48,*zip(*[(u,v) for u,v,w in rows]))
        bot=np.interp(x-48,*zip(*[(u,w) for u,v,w in rows]))
        if held:
            mid=(top+bot)*.5
            top=mid*.72-(bot-top)*.246
            bot=mid*.72+(bot-np.interp(x-48,*zip(*[(u,v) for u,v,w in rows])))*.246
        depth=((y-128)/scale-top)/np.maximum(1,bot-top)
        double=key in ('dirk','kunai','stiletto','skeleton','kris','trench')
        reflect=30*np.sin(x/64)+21*np.cos(x/105)+9*np.sin(x/26)
        light=np.where(depth < (.5 if double else .33),124+reflect,189-reflect*.76)
        if key in ('kunai','cleaver','tanto','survival','karambit'):
            light=light*.43
        light=np.where((depth>.938)|(depth<(.065 if double else .023)),228+reflect*.25,light)
        if held: light=np.where(depth<.5,189+reflect,light)
        paint((x>=a+48)&(x<=976)&(depth>=0)&(depth<=1),light[...,None]*np.array([.98,.997,1.035]),4)
        if key in ('m9','survival'):
            for u in range(a+103,a+297,14): cut(u,(-19 if held else -53),5,8)
        if key=='m9' and not held:
            shape([(424,-16),(636,-16),(656,-7),(636,3),(424,3)],(96,99,103),3,7)
            shape([(425,-2),(648,-6),(635,3),(425,3)],(188,191,194),2)
            cut(698,-5,32,11)
        if key=='gut' and not held:
            cut(766,-71,33,28)
            shape([(770,-93),(823,-82),(796,-63)],(141,146,150))
        if key=='cleaver' and not held: cut(851,-43,17,17)
        if key=='flip' and not held: cut(540,-27,17,17)
        dark=(39,42,44);silver=(146,151,157);brass=(163,124,74)
        if key=='butterfly':
            if held:
                bar(224,0,435,83,dark,18)
                bar(218,-8,414,35,(56,105,106),12)
                bar(209,16,394,8,(119,127,125))
            else:
                for sign in (-1,1):
                    bar(216,sign*24,429,43,(39,92,95),21)
                    bar(210,sign*40,376,3,(121,154,153))
                    for u in range(42,376,41):cut(u,sign*23,11,10)
                    ellipse(410,sign*24,19,19,dark)
                    pin(410,sign*24,13);pin(17,sign*24,6)
        elif key=='m9':
            bar(197,0,367,91,(70,73,51),26)
            for u in range(51,360,57):bar(u,0,17,101,(61,64,44),12)
            bar(16,0,29,106,dark,6)
            bar(387,-9,23,177 if not held else 122,dark)
            bar(388,-94 if not held else -59,35,22,dark)
            bar(385,74 if not held else 56,34,14,dark)
        elif key in ['skeleton','kunai','wakizashi','survival']:
            start=0
            if key in ['skeleton','kunai']:
                ring(46,0,44,25,silver if key=='skeleton' else (72,74,76))
                start=76
            last=a-51 if key=='skeleton' else a
            bar((start+last)/2,0,last-start,64,dark,10)
            color={'skeleton':(104,31,26),'kunai':(44,40,62),'wakizashi':(35,28,26),'survival':(61,67,43)}[key]
            for u in range(start+12,last-7,17):
                shape([(u-13,-34),(u+3,-35),(u+17,33),(u,34)],color,7)
                if key=='wakizashi' and not held and u%34<17:
                    shape([(u-6,0),(u+4,11),(u+14,0),(u+4,-11)],(159,86,53))
            if key=='skeleton':
                ring(a-10,0,63,40,silver)
            elif key=='wakizashi':
                bar(a,0,16,156,dark);bar(a+24,0,32,72,brass)
            elif key=='survival':bar(a,0,26,145,dark)
        elif key=='karambit':
            shape([(111,-77),(205,-97),(303,-104),(412,-98),(513,-78),(504,16),(393,-4),(248,0),(108,24)],dark,6,16)
            ring(76,-25,73,51,(150,113,66))
            if not held:
                for u in range(185,472,80):cut(u,7,32,32)
            for u in (155,293,446):pin(u,-55)
        else:
            c={'bowie':(97,53,32),'kukri':(80,38,24),'tanto':(158,66,27),'stiletto':(110,31,24),'flip':(37,70,109),'gut':(147,107,62),'dirk':(41,28,21),'puukko':(175,118,66),'cleaver':(48,51,53),'kris':(87,46,26),'hunting':(53,96,119),'razor':(38,34,28),'trench':(107,79,51)}[key]
            h={'stiletto':30,'razor':29,'dirk':34,'trench':36,'kukri':49}.get(key,46)
            off=-25 if key=='trench' else 0
            pts=[(0,-h*.75),(28,-h-4),(a*.68,-h),(a-19,-h*.9),(a+26,-h*.72),(a+18,h),(a-18,h),(a-73,h*.68),(77,h*.87),(20,h+9),(2,h*.73)]
            if key=='razor':pts=[(1,-6),(37,-26),(278,-38),(439,-29),(471,-24),(471,21),(280,17),(50,39),(2,27)]
            t=((y-128)/scale-off)/h
            val=1-.5*t*t+.45*np.exp(-((t+.64)/.14)**2)+.1*np.cos(x/52)
            if key in ('bowie','kukri','puukko','kris','stiletto'):
                val+=.095*np.sin(y*.79+np.sin(x/38)*2)+.06*np.sin(y*1.3+x/54)
            shape([(u,v+off) for u,v in pts],val[...,None]*np.array(c),5,18)
            if held:bar(a*.49,off-6,a*.88,11,silver if key in ('flip','tanto','razor') else c)
            for u in (44,a*.48,a-44):pin(u,off,8)
            if key in ('bowie','dirk','kris','kukri','puukko','stiletto'):
                bar(a,0,31,{'dirk':215,'kris':139,'puukko':94,'kukri':105}.get(key,156),brass if key!='stiletto' else silver,12)
                bar(17,0,26,2*h+5,brass if key!='stiletto' else silver,10)
            if key in ('flip','razor'):pin(a-6,0,20)
            if key=='trench':
                bar(a,0,24,187,brass,7)
                if not held:
                    bar(205,55,387,99,brass,44)
                    for u in range(72,385,89):cut(u,55,36,38)
        ys,xs=np.where(frame[...,3]>0)
        assert ys.min()>0 and ys.max()<255,key
        bounds.append((int(xs.min()-2),int(ys.min()-2+256*held),int(xs.max()-xs.min()+5),int(ys.max()-ys.min()+5)))
    return canvas, bounds

def workflow(key,root,seed):
    folder=root/'input/pixelengine-knives'
    folder.mkdir(parents=True,exist_ok=True)
    rgba,bounds=guides(key)
    outline=cv2.Canny(rgba[:,:,:3].copy(),64,128)
    outline=np.maximum(outline,cv2.Canny(rgba[:,:,3].copy(),64,128))
    cv2.imwrite(str(folder/(key+'.png')),cv2.cvtColor(rgba,cv2.COLOR_RGBA2BGRA))
    cv2.imwrite(str(folder/(key+'_edges.png')),outline)
    graph={}
    def node(i,cls,**inputs):
        graph[str(i)]={'class_type':cls,'inputs':inputs}
        return [str(i),0]
    ckpt=node(1,'CheckpointLoaderSimple',ckpt_name='sd_xl_base_1.0.safetensors')
    pos=node(2,'CLIPTextEncode',clip=['1',1],text='Photorealistic studio product photograph for a top down computer game, two horizontal views of the same '+PROMPTS[key]+', upper view side profile, lower view thin spine seen from above, realistic finely brushed steel, precise satin highlights, detailed physical handle textures, natural muted colors, neutral grey seamless studio background, soft box lighting, sharp focus')
    neg=node(3,'CLIPTextEncode',clip=['1',1],text='cartoon, anime, artwork, illustration, vector, painted, drawing, fantasy, gemstones, neon, text, characters, watermark, logos, writing, hands, people, sheath, blur, oversaturated, outline')
    cn=node(4,'ControlNetLoader',control_net_name='controlnet-canny-sdxl-1.0-fp16.safetensors')
    guide=node(5,'LoadImage',image='pixelengine-knives/'+key+'.png')
    edges=node(6,'LoadImage',image='pixelengine-knives/'+key+'_edges.png')
    cond=node(7,'ControlNetApplyAdvanced',positive=pos,negative=neg,control_net=cn,image=edges,strength=.88,start_percent=0.,end_percent=.97)
    latent=node(8,'VAEEncode',pixels=guide,vae=['1',2])
    sample=node(9,'KSampler',model=ckpt,positive=cond,negative=['7',1],latent_image=latent,seed=seed,steps=16,cfg=5.6,sampler_name='dpmpp_2m',scheduler='karras',denoise=.57)
    rgb=node(10,'VAEDecode',samples=sample,vae=['1',2])
    full=node(11,'JoinImageWithAlpha',image=rgb,alpha=['5',1])
    for i,(x,y,w,h) in enumerate(bounds):
        kind=['hud','held'][i]
        crop=node(12+i*2,'ImageCrop',image=full,x=x,y=y,width=w,height=h)
        node(13+i*2,'SaveImage',images=crop,filename_prefix=f'pixelengine-knives/{key}_{kind}')
    return graph

def run(key,args):
    graph=workflow(key,args.root,args.seed+list(PROMPTS).index(key))
    (JOBS/(key+'.json')).write_text(json.dumps(graph,indent=2))
    if args.guides_only:return
    local=urllib.request.build_opener(urllib.request.ProxyHandler({}))
    req=urllib.request.Request(args.url+'/prompt',data=json.dumps({'prompt':graph,'client_id':'pixelengine-knives'}).encode(),headers={'Content-Type':'application/json'})
    try:
        with local.open(req,timeout=30) as response: job=json.load(response)['prompt_id']
    except urllib.error.HTTPError as err:
        raise RuntimeError(err.read().decode()) from err
    for _ in range(1200):
        with local.open(args.url+'/history/'+job,timeout=15) as response: record=json.load(response).get(job)
        if record:break
        time.sleep(1)
    if not record or not record['status']['completed']: raise RuntimeError(str(record)[-2500:])
    for output,kind in [('13','hud'),('15','held')]:
        f=record['outputs'][output]['images'][0]
        src=args.root/'output'/f['subfolder']/f['filename']
        sprite=cv2.imread(str(src),cv2.IMREAD_UNCHANGED)
        assert sprite.shape[2]==4 and sprite[:,:,3].max()==255 and not sprite[0,:,3].any()
        shutil.copyfile(src,ART/(key+'_'+kind+'.png'))
    print('OK',key,flush=True)

if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('keys',nargs='*')
    parser.add_argument('--root',type=Path,default=Path('D:/PixelEngine-AI/ComfyUI'))
    parser.add_argument('--url',default='http://127.0.0.1:8188')
    parser.add_argument('--seed',type=int,default=761210)
    parser.add_argument('--guides-only',action='store_true')
    options=parser.parse_args()
    ART.mkdir(exist_ok=True,parents=True)
    JOBS.mkdir(exist_ok=True,parents=True)
    for model in options.keys or PROMPTS:
        run(model,options)

