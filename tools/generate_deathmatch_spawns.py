"""Generate editable, deterministic deathmatch-only spawns over the nine game maps.

Reads current collision geometry, never modifies existing objects or gameplay
regions, and writes matching 1x runtime / 2x editor Tiled point layers.
All original maps and audit data are saved inside the PixelEngine workspace.
"""
from pathlib import Path
import copy, csv, json, math, random, shutil
import numpy as np
import cv2
from scipy.spatial.distance import pdist
from PIL import Image, ImageDraw

ROOT=Path(__file__).resolve().parents[1]
MAPS=ROOT/'assets/cs2d/maps'
ART=ROOT/'assets/cs2d/tilesets'
EVID=ROOT/'build-evidence/deathmatch-spawns-20261227'
NAMES=('dust_2','mirage','ancient_ruins','inferno','cache','cobblestone','reactor','riverside','freight')
N=48
GRID=4
SAFETY=20.0

def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))

def layers_of(ls):
    for layer in ls:
        yield layer
        yield from layers_of(layer.get('layers', []))

def clean_doc(doc):
    # Preserve all previous Tiled objects/properties exactly; remove only prior generated layer.
    doc['layers']=[l for l in doc['layers'] if l.get('name')!='spawn_dm']
    return doc

def ids(doc):
    ls=list(layers_of(doc['layers']))
    return max([int(l.get('id',0)) for l in ls]+[0]),max([int(o.get('id',0)) for l in ls for o in l.get('objects',[])]+[0])

def mask_for(doc):
    tw,th=doc['tilewidth'],doc['tileheight']
    w,h=doc['width']*tw,doc['height']*th
    assert w%GRID==0 and h%GRID==0
    free=np.ones((h//GRID,w//GRID),np.uint8)
    mode=next((x.get('value') for x in doc.get('properties',[]) if x.get('name')=='collisionMode'),'cover')
    for obj in next(l for l in doc['layers'] if l['name'].lower()=='collisions')['objects']:
        assert not obj.get('rotation',0) and not obj.get('ellipse') and not obj.get('polygon')
        x,y,ow,oh=(obj[k] for k in ('x','y','width','height'))
        if ow<=0 or oh<=0:continue
        if mode=='center':
            left,top,right,bottom=x,y,x+ow,y+oh
        else:
            left=math.floor(x/tw)*tw;top=math.floor(y/th)*th
            right=(math.floor((x+ow-.001)/tw)+1)*tw
            bottom=(math.floor((y+oh-.001)/th)+1)*th
        x0=max(0,math.floor(left/GRID));y0=max(0,math.floor(top/GRID))
        x1=min(free.shape[1],math.ceil(right/GRID));y1=min(free.shape[0],math.ceil(bottom/GRID))
        if x1>x0 and y1>y0:free[y0:y1,x0:x1]=0
    # Solid padding counts the edge of the map as a wall too.
    padded=np.pad(free,1)
    dist=cv2.distanceTransform(padded,cv2.DIST_L2,cv2.DIST_MASK_PRECISE)[1:-1,1:-1]*GRID
    # Conservative 8-world-unit clearance for the actor hull's traversal.
    n, labels, stats, _=cv2.connectedComponentsWithStats(np.uint8(dist>=8),connectivity=4)
    assert n>1
    main=int(np.argmax(stats[1:,cv2.CC_STAT_AREA]))+1
    eligible=(labels==main)&(dist>=SAFETY)
    assert np.count_nonzero(eligible)>N
    return w,h,free,dist,labels,main,eligible

def choose(n,doc):
    w,h,free,dist,labels,main,eligible=mask_for(doc)
    ys,xs=np.nonzero(eligible)
    points=np.column_stack((xs*GRID+GRID//2,ys*GRID+GRID//2)).astype(np.int32)
    clear=dist[ys,xs].astype(np.float64)
    # Farthest-point sampling covers separated rooms and corridors instead of
    # clustering random samples at the bases. A fixed first seed is reproducible.
    rng=random.Random(n+'-dm')
    high=np.flatnonzero(clear>=np.percentile(clear,65))
    first=high[rng.randrange(len(high))]
    take=[int(first)]
    delta=points-points[first]
    best=np.sum(delta.astype(np.float64)**2,axis=1)
    for i in range(N-1):
        score=best*(1+.04*np.minimum(clear,80)/80)
        idx=int(np.argmax(score))
        assert best[idx]>0
        take.append(idx)
        delta=(points-points[idx]).astype(np.float64)
        best=np.minimum(best,np.sum(delta**2,axis=1))
    chosen=points[take]
    assert len(set(map(tuple,chosen)))==N
    # Statistics are measured within the safely reachable playable component.
    c=clear[take]
    info={'map':n,'width':w,'height':h,'count':len(chosen),'min_spacing':round(float(pdist(chosen).min()),1),
          'min_clearance_world_units':float(c.min()),'max_nearest_distance':round(float(np.sqrt(best.max())),1),
          'main_share_of_eligible_area':round(float(np.count_nonzero(eligible)/max(1,np.count_nonzero(dist>=SAFETY))),4)}
    return chosen,info

def layer(points,scale,layerid,objectid):
    items=[]
    for i,(x,y) in enumerate(points):
        items.append({'id':objectid+i,'name':f'DM {i+1:02d}','point':True,'rotation':0,
                      'type':'spawn_dm','visible':True,'x':int(x*scale),'y':int(y*scale),
                      'width':0,'height':0})
    return {'color':'#ff60d8ef','draworder':'topdown','id':layerid,'name':'spawn_dm',
            'objects':items,'opacity':1,'type':'objectgroup','visible':True,'x':0,'y':0}

def snap(n,points,info):
    img=Image.open(ART/f'{n}.png').convert('RGB')
    img.thumbnail((560,520))
    # Existing map art maps exactly to the world rect.
    draw=ImageDraw.Draw(img)
    for x,y in points:
        px=x*img.width/info['width'];py=y*img.height/info['height']
        draw.ellipse((px-3.5,py-3.5,px+3.5,py+3.5),fill=(45,230,230),outline=(8,30,36),width=1)
    return img

def run():
    EVID.mkdir(parents=True,exist_ok=True)
    audit=[]
    canvas=Image.new('RGB',(1680,1680),(23,27,31))
    draw=ImageDraw.Draw(canvas)
    for i,n in enumerate(NAMES):
        runtime=MAPS/f'{n}.tmj';edit=MAPS/f'{n}_edit.tmj'
        docs=[clean_doc(read(runtime)),clean_doc(read(edit))]
        assert docs[1]['width']*docs[1]['tilewidth']==2*docs[0]['width']*docs[0]['tilewidth']
        assert docs[1]['height']*docs[1]['tileheight']==2*docs[0]['height']*docs[0]['tileheight']
        chosen,info=choose(n,docs[0]);audit.append(info)
        layerid=max(max(ids(d)[0]+1,d.get('nextlayerid',1)) for d in docs)
        objectid=max(max(ids(d)[1]+1,d.get('nextobjectid',1)) for d in docs)
        for path,doc,scale in zip((runtime,edit),docs,(1,2)):
            backup=EVID/'original'/path.name
            backup.parent.mkdir(parents=True,exist_ok=True)
            if not backup.exists():shutil.copy2(path,backup)
            before=copy.deepcopy(doc)
            doc['layers'].append(layer(chosen,scale,layerid,objectid))
            doc['nextlayerid']=layerid+1;doc['nextobjectid']=objectid+len(chosen)
            tmp=path.with_suffix('.tmj.dm-new')
            tmp.write_text(json.dumps(doc,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
            tmp.replace(path)
            # No gameplay layers or existing properties may have changed.
            # Compare against the current pre-generation version, not the
            # initial backup, so later Tiled edits are preserved on reruns.
            old=before;new=clean_doc(read(path))
            for k in ('nextlayerid','nextobjectid'):
                old.pop(k,None);new.pop(k,None)
            assert old==new,path
        im=snap(n,chosen,info);x=(i%3)*560+(560-im.width)//2;y=(i//3)*560+28
        canvas.paste(im,(x,y));draw.text(((i%3)*560+8,(i//3)*560+4),f'{n}  |  {N} DM points',fill='white')
        print(info,flush=True)
    canvas.save(EVID/'nine-map-dm-spawns.jpg',quality=92)
    (EVID/'audit.json').write_text(json.dumps(audit,indent=2),encoding='utf-8')
    with (EVID/'audit.csv').open('w',newline='',encoding='utf-8') as out:
        writer=csv.DictWriter(out,fieldnames=audit[0]);writer.writeheader();writer.writerows(audit)

if __name__=='__main__':run()

