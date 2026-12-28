"""Training Town menu environment. Blender X/right Y/depth Z/up, metres.
Run in a dedicated Blender 5.2 process with --factory-startup and -P.
Assets are staged under build-evidence/town-real/final for review.
The editable project contains every packed image needed for reconstruction.
"""
import bpy, math, random, json, struct, sys
from pathlib import Path
import numpy as np
import bmesh
from mathutils import Vector
from collections import defaultdict
ROOT=Path(__file__).resolve().parents[2]
SRC=ROOT/'tools/menu-scenes'
EVIDENCE=ROOT/'build-evidence/town-real'
PILOT=globals().get('pilot',False)
OUT=EVIDENCE/('pilot' if PILOT else 'final')
OUT.mkdir(exist_ok=True,parents=True)
rng=random.Random(773)
materials={}
counts=defaultdict(int)
def color(c): return tuple((v/255)**2.2 for v in c)+(1,)
# Run inside the dedicated local Blender process. Pack glTF data channels from CC0 scans.
def prepare():
    folder=EVIDENCE/'materials'
    cache=EVIDENCE/'packed'
    cache.mkdir(exist_ok=True)
    # A clean checkout can reuse the embedded PNGs without downloading scans.
    packed_source=SRC/'training_town.blend'
    if not folder.is_dir() and packed_source.is_file():
        with bpy.data.libraries.load(str(packed_source),link=False) as (data,out):
            out.images=list(data.images)
        for image in out.images:
            if not image or not image.packed_file:continue
            path=cache/Path(image.filepath).name
            if not path.exists():path.write_bytes(image.packed_file.data)
            bpy.data.images.remove(image)
    def read(name):
        im=bpy.data.images.load(str(folder/name))
        im.colorspace_settings.name='Non-Color'
        a=np.empty((im.size[1],im.size[0],4),np.float32)
        im.pixels.foreach_get(a.ravel())
        bpy.data.images.remove(im)
        return a
    def write(name,a):
        im=bpy.data.images.new(name,width=a.shape[1],height=a.shape[0],alpha=False,is_data=True)
        im.pixels.foreach_set(a.ravel())
        im.file_format='PNG';im.filepath_raw=str(cache/(name+'.png'));im.save()
        bpy.data.images.remove(im)
    for kind,source in sources.items():
        if kind not in active:continue
        p='PavingStones151_2K-JPG_'
        if not (cache/(kind+'_ORM.png')).exists():
            if kind=='pave':
                orm=read(p+'AmbientOcclusion.jpg')
                orm[:,:,1]=read(p+'Roughness.jpg')[:,:,0]
            else:orm=read(source+'_arm.png')
            orm[:,:,2]=0
            write(kind+'_ORM',orm)
            normal=read(p+'NormalGL.jpg' if kind=='pave' else source+'_nor_gl.png')
            write(kind+'_N',normal)
        keys=[k for k,v in finish.items() if v[0]==kind and not (cache/(k+'_BC.png')).exists()]
        if keys:
            albedo=read(p+'Color.jpg' if kind=='pave' else source+'_Diffuse.jpg')
            rgb=albedo[:,:,:3]
            avg=rgb.mean(axis=(0,1),dtype=np.float64)
            luma=rgb.mean(axis=2)
            rel=luma/luma.mean()
            for key in keys:
                tint=np.array(finish[key][1],dtype=np.float32)/255
                surface=np.empty_like(albedo)
                surface[:,:,3]=1
                variation=(rgb/np.maximum(.06,avg)-rel[:,:,None])*.4
                grain=np.maximum(.08,rel[:,:,None]+variation)
                surface[:,:,:3]=np.clip(tint*grain**(.59 if kind=='wood' else .93),.04,.96)
                write(key+'_BC',surface)
sources={'pave':'PavingStones151','masonry':'medieval_blocks_03','plaster':'worn_plaster_wall','roof':'roof_tiles','wood':'wood_table_001'}
finish={'paving':('pave',(145,141,130)),'masonry':('masonry',(143,128,108)),'stone':('masonry',(196,183,158)),
        'cream':('plaster',(226,211,173)),'rose':('plaster',(201,126,95)),'ochre':('plaster',(224,167,91)),
        'roof':('roof',(160,84,52)),'roof_cool':('roof',(115,70,49)),
        'teal':('wood',(54,100,94)),'teal_dark':('wood',(34,60,56)),
        'wood':('wood',(144,99,62)),'wood_dark':('wood',(81,60,43))}
active={'pave','masonry','plaster'} if PILOT else set(sources)
def mat(name,c,kind='plain',rough=.83):
    m=bpy.data.materials.new('M_'+name)
    m.diffuse_color=color(c)
    tree=m.node_tree
    bs=next(n for n in tree.nodes if n.type=='BSDF_PRINCIPLED')
    bs.inputs['Base Color'].default_value=color(c)
    bs.inputs['Roughness'].default_value=rough
    if name in ('iron','brass'):bs.inputs['Metallic'].default_value=1
    materials[name]=m
    if name not in finish or finish[name][0] not in active:return m
    kind=finish[name][0]
    def tex(label,y,data=True):
        path=EVIDENCE/'packed'/(label+'.png')
        im=bpy.data.images.load(str(path),check_existing=True)
        im.colorspace_settings.name='Non-Color' if data else 'sRGB'
        if not im.packed_file:im.pack()
        t=tree.nodes.new('ShaderNodeTexImage');t.image=im;t.location=(-900,y)
        return t.outputs['Color']
    link=tree.links.new
    link(tex(name+'_BC',440,False),bs.inputs['Base Color'])
    normal=tree.nodes.new('ShaderNodeNormalMap');normal.location=(-400,-330)
    normal.inputs['Strength'].default_value={'pave':1.1,'plaster':.58,'masonry':.8,'wood':.5,'roof':1.0}[kind]
    link(tex(kind+'_N',-350),normal.inputs['Color']);link(normal.outputs[0],bs.inputs['Normal'])
    split=tree.nodes.new('ShaderNodeSeparateColor');split.location=(-480,65)
    link(tex(kind+'_ORM',50),split.inputs[0])
    link(split.outputs[1],bs.inputs['Roughness']);link(split.outputs[2],bs.inputs['Metallic'])
    group=bpy.data.node_groups.get('glTF Material Output')
    if not group:
        group=bpy.data.node_groups.new('glTF Material Output','ShaderNodeTree')
        group.interface.new_socket(name='Occlusion',in_out='INPUT',socket_type='NodeSocketFloat')
    ao=tree.nodes.new('ShaderNodeGroup');ao.node_tree=group;ao.location=(-210,520)
    link(split.outputs[0],ao.inputs[0])
    return m

def validate_channels(path):
    # Joining objects whose first material has no UV can leave Blender's active layer index at -1.
    raw=path.read_bytes()
    count=struct.unpack_from('<I',raw,12)[0]
    doc=json.loads(raw[20:20+count])
    assert all('TEXCOORD_0' in p['attributes'] for m in doc['meshes'] for p in m['primitives'])
    for mat in doc['materials']:
        for group in [mat,mat.get('pbrMetallicRoughness',{})]:
            for key,t in group.items():
                if not key.endswith('Texture'):continue
                if t.get('texCoord')==-1:t['texCoord']=0
                assert t.get('texCoord',0)==0
        if mat['name'][2:] in finish and finish[mat['name'][2:]][0] in active:
            assert {'normalTexture','occlusionTexture'}<=mat.keys()
            assert {'baseColorTexture','metallicRoughnessTexture'}<=mat['pbrMetallicRoughness'].keys()
    blob=json.dumps(doc,separators=(',',':')).encode()
    blob+=b' '*((-len(blob))%4)
    path.write_bytes(raw[:8]+struct.pack('<II',len(raw)+len(blob)-count,len(blob))+raw[16:20]+blob+raw[20+count:])
    return doc

def grove(x,y,c):
    """Tapered branches and individual folded leaves, with attached foliage at twig nodes."""
    groups=defaultdict(lambda:[[],[]])
    def stem(a,b,r,tip,n=7):
        vertices,faces=groups['wood_dark']
        z=(b-a).normalized()
        u=z.orthogonal().normalized();v=z.cross(u)
        ix=len(vertices)
        for p,size in ((a,r),(b,tip)):
            for k in range(n):
                t=math.tau*k/n
                vertices.append(tuple(p+size*(u*math.cos(t)+v*math.sin(t))))
        faces.extend([tuple(range(ix,ix+n)),tuple(range(ix+n,ix+2*n))])
        for k in range(n):
            i,j=ix+k,ix+(k+1)%n
            faces.append((i,j,j+n,i+n))
    def leaf(p,z,length,key):
        vertices,faces=groups[key]
        i=len(vertices)
        d=z.normalized()*length
        u=d.orthogonal().normalized()
        v=d.normalized().cross(u)
        t=rng.uniform(0,math.tau)
        w=(math.cos(t)*u+math.sin(t)*v)*length*.19
        n=(math.cos(t)*v-math.sin(t)*u)*length*.047
        mid=p+d*.48
        vertices.extend(tuple(v) for v in (p,mid+w,mid+n,mid-w,mid-n,p+d))
        for k in range(4):
            a=i+1+k;b=i+1+(k+1)%4
            faces.extend([(i,a,b),(i+5,b,a)])
    root=Vector((x,y,.485));axis=Vector((x+.08,y-.04,1.24))
    stem(root,axis,.145,.097,13)
    spine=Vector((x-.05,y+.03,2.1))
    stem(axis,spine,.107,.067,12)
    for i in range(13):
        a=i*2.39996+rng.random()*.21
        p=axis.lerp(spine,.15+.85*i/13)
        d=Vector((math.cos(a),math.sin(a),0))
        end=p+d*rng.uniform(.42,.88)+Vector((0,0,.95+.63*i/13))
        mid=p.lerp(end,.49)+Vector((-.105,.067,-.10))
        stem(p,mid,.058,.044);stem(mid,end,.048,.029)
        for j in range(6):
            t=a+rng.uniform(-1.8,1.8)
            start=mid.lerp(end,(j+.2)/6)
            tip=start+Vector((math.cos(t)*.52,math.sin(t)*.52,rng.uniform(.27,.89)))
            stem(start,tip,.025,.010,6)
            for l in range(7):
                v=tip.lerp(start,.54*l/7)
                b=l*2.4+t
                h=Vector((math.cos(b),math.sin(b),rng.uniform(-.55,1.25)))
                q=v+h*rng.uniform(.19,.39)
                stem(v,q,.009,.003,5)
                for k in range(9):
                    b+=2.4
                    u=Vector((math.cos(b),math.sin(b),rng.uniform(-1,1)))+.48*h
                    leaf(v.lerp(q,(k+.35)/9),u,rng.uniform(.118,.238),rng.choices(['leaf','leaf_dark','leaf_light'],[4,3,2])[0])
    for i in range(140):
        a=rng.uniform(0,math.tau)
        p=Vector((x+rng.uniform(-.58,.58),y+rng.uniform(-.58,.58),.528))
        leaf(p,Vector((math.cos(a),math.sin(a),rng.uniform(.4,1.85))),rng.uniform(.12,.32),rng.choice(['leaf','leaf_light','leaf_dark']))
    for k,(v,f) in groups.items():
        obj('Olive_'+k,v,f,k,c)
def ironwork(x,y,z,width,c):
    box('Balcony_slab',x,y-.368,z,width+.24,.84,.14,'stone',c,.016)
    for dx in [-width*.34,width*.34]:
        rod('Balcony_corbel',(x+dx,y-.08,z-.46),(x+dx,y-.689,z-.052),.048,'iron',c,8)
    for t in range(2):
        level=z+(.19 if t==0 else .922)
        rod('Rail',(x-width/2,y-.727,level),(x+width/2,y-.727,level),.024,'iron',c,10)
        for sign in [-1,1]:
            px=x+sign*width*.5
            rod('Return_rail',(px,y-.73,level),(px,y+.01,level),.023,'iron',c,10)
    for px in np.linspace(x-width/2,x+width/2,15):
        rod('Baluster',(px,y-.727,z+.058),(px,y-.727,z+.932),.014,'iron',c,8)
        if abs(px-x)<.53:
            rod('Rail_collar',(px,y-.727,z+.40),(px,y-.727,z+.53),.031,'iron',c,8,.019)
def tiled_roof(x,y,w,d,h,rise,key,c):
    front=y-d/2-.33
    half=d/2+.33
    # The slope faces the viewer. Rolled pantiles cast a broken shadow along the eaves.
    cross=[(front,h-.055),(y,h+rise),(y+half,h-.055),(y+half,h-.18),(y,h+rise-.14),(front,h-.18)]
    n=len(cross)
    roofv=[(xx,yy,zz) for xx in (x-w/2-.27,x+w/2+.27) for yy,zz in cross]
    faces=[tuple(range(n)),tuple(range(n,2*n))]+[(i,(i+1)%n,(i+1)%n+n,i+n) for i in range(n)]
    ob=obj('Terracotta_pitch',roofv,faces,key,c,bevel=.014)
    for f in ob.data.polygons:
        if abs(f.normal.z)>.45:
            for j in f.loop_indices:
                v=ob.data.vertices[ob.data.loops[j].vertex_index].co
                ob.data.uv_layers.active.data[j].uv=(v.x/2.96,(v.y-y)*1.14/2.96)
    for dx in (-w/2,w/2):
        # Close the gable ends on the narrow lanes.
        v=[(x+dx+t,yy,zz) for t in (-.065,.065) for yy,zz in [(y-d/2,h-.05),(y,h+rise-.055),(y+d/2,h-.05)]]
        obj('Roughcast_gable',v,[(0,1,2),(3,5,4),(0,3,4,1),(1,4,5,2),(2,5,3,0)],'cream',c)
    for xx in np.linspace(x-w/2-.20,x+w/2+.2,round((w+.4)/.197)):
        rod('Pan_tile',(xx,front-.08,h-.039),(xx,y+.02,h+rise+.001),.055,key,c,10,.048)
    rod('Coping',(x-w/2-.29,y,h+rise),(x+w/2+.29,y,h+rise),.10,'roof',c,18)
    box('Fascia',x,front+.045,h-.165,w+.585,.14,.14,'wood_dark',c,.009)
    for xx in np.linspace(x-w*.48,x+w*.48,round(w/.43)):
        box('Rafter',xx,front+.23,h-.205,.115,.59,.166,'wood',c,.01)
    rod('Gutter',(x-w*.5-.16,front-.039,h-.138),(x+w*.5+.16,front-.039,h-.138),.067,'iron',c)
    px=x+(w*.5-.195)*(1 if x<0 else -1)
    rod('Drain_neck',(px,front-.04,h-.134),(px,front+.241,h-.59),.052,'iron',c)
    rod('Drain_pipe',(px,front+.24,.18),(px,front+.24,h-.564),.047,'iron',c)
    for z in (.38,2.31,h-.72):
        rod('Drain_band',(px,front+.24,z),(px,front+.24,z+.052),.058,'brass',c,12)
    for i in range(6):
        box('Quoin',x-w/2+.13,front+.334,.58+i*.365,.28 if i%2 else .42,.113,.347,'stone',c,.014)

def col(name):
    c=bpy.data.collections.new(name);bpy.context.scene.collection.children.link(c);return c
def obj(name,vertices,faces,key,collection,uvscale=.55,bevel=0):
    counts[name]+=1;name=f'SM_{name}_{counts[name]:03d}'
    me=bpy.data.meshes.new(name);me.from_pydata(vertices,[],faces);me.update()
    bm=bmesh.new();bm.from_mesh(me);bmesh.ops.recalc_face_normals(bm,faces=list(bm.faces));bm.to_mesh(me);bm.free()
    ob=bpy.data.objects.new(name,me);collection.objects.link(ob);me.materials.append(materials[key])
    if key in finish:
        uvscale={'paving':1/3.7,'stone':1/2.8,'masonry':1/3,'cream':1/4.5,'rose':1/3.6,'ochre':1/4.3,'roof':1/3.7,'roof_cool':1/3.7}.get(key,.58)
    uv=me.uv_layers.new(name='Menu surface')
    for f in me.polygons:
        n=f.normal;axis=max(range(3),key=lambda i:abs(n[i]))
        a,b=((1,2),(0,2),(0,1))[axis]
        for j in f.loop_indices:
            v=me.vertices[me.loops[j].vertex_index].co
            uv.data[j].uv=(v[a]*uvscale,v[b]*uvscale)
    if bevel:
        mod=ob.modifiers.new('Beveled silhouette','BEVEL');mod.width=bevel;mod.segments=2;mod.limit_method='ANGLE';mod.harden_normals=True
    return ob
def box(name,x,y,z,w,d,h,key,c,bevel=0,uvscale=.55):
    v=[(x+a*w/2,y+b*d/2,z+q*h/2) for q in (-1,1) for b in (-1,1) for a in (-1,1)]
    faces=[(0,2,3,1),(4,5,7,6),(0,1,5,4),(2,6,7,3),(0,4,6,2),(1,3,7,5)]
    return obj(name,v,faces,key,c,uvscale,bevel)
def extrude(name,points,yf,yb,key,c,bevel=0):
    n=len(points);v=[(x,y,z) for y in (yf,yb) for x,z in points];faces=[tuple(range(n)),tuple(range(n,2*n))]+[(i,(i+1)%n,(i+1)%n+n,i+n) for i in range(n)]
    return obj(name,v,faces,key,c,.55,bevel)
def rod(name,a,b,r,key,c,n=16,r2=None):
    a,b=Vector(a),Vector(b);axis=(b-a).normalized();u=axis.orthogonal().normalized();v=axis.cross(u)
    vertices=[tuple(p+(u*math.cos(math.tau*i/n)+v*math.sin(math.tau*i/n))*radius) for p,radius in ((a,r),(b,r if r2 is None else r2)) for i in range(n)]
    faces=[tuple(range(n)),tuple(range(n,2*n))]+[(i,(i+1)%n,(i+1)%n+n,i+n) for i in range(n)]
    return obj(name,vertices,faces,key,c,.6)
def ico(name,x,y,z,sx,sy,sz,key,c):
    bm=bmesh.new();bmesh.ops.create_icosphere(bm,subdivisions=1 if name.startswith('Geranium') else 2,radius=1)
    if name.startswith('Geranium'):
        from mathutils import Euler
        spin=Euler((rng.uniform(-.55,.55),rng.uniform(-.55,.55),rng.uniform(-3,3))).to_matrix()
        for v in bm.verts:v.co=spin@v.co
    for v in bm.verts:v.co=(x+v.co.x*sx,y+v.co.y*sy,z+v.co.z*sz)
    bm.verts.ensure_lookup_table();vertices=[tuple(v.co) for v in bm.verts];faces=[[v.index for v in f.verts] for f in bm.faces];bm.free()
    return obj(name,vertices,faces,key,c,.5)
def arch(name,x,y,spring,r,key,c):
    for i in range(13):
        a=math.pi*i/13+.018;b=math.pi*(i+1)/13-.018
        o=r+.20
        pts=[(x+k*math.cos(t),spring+k*math.sin(t)) for k,ts in ((o,[a,(a+b)/2,b]),(r,[b,(a+b)/2,a])) for t in ts]
        extrude(name,pts,y-.09,y+.09,key,c,.012)
def window(x,y,z,w,h,c,shutter=True):
    box('Window_recess',x,y-.05,z,w+.13,.12,h+.13,'dark',c,.015)
    box('Glass',x,y-.125,z,w-.12,.035,h-.10,'glass',c)
    for x0 in (x-w*.5,x+w*.5):
        box('Window_frame',x0,y-.17,z,.10,.09,h+.20,'stone',c,.012)
    for zh in (z-h*.5,z+h*.5):
        box('Window_frame',x,y-.17,zh,w+.12,.09,.10,'stone',c,.01)
    box('Mullion',x,y-.168,z,.055,.06,h,'wood',c)
    box('Transom',x,y-.170,z,w,.065,.055,'wood',c)
    box('Sill',x,y-.24,z-h*.5-.10,w+.39,.35,.13,'stone',c,.016)
    if shutter:
        for sign in (-1,1):
            px=x+sign*(w*.5+.27)
            box('Shutter',px,y-.18,z,.43,.10,h+.11,'teal',c,.012)
            for k in range(13):
                box('Shutter_louver',px,y-.241,z+(k-6)*h*.070,.345,.042,h*.051,'teal',c,.004)
            for dz in [-h*.38,h*.38]:
                box('Shutter_strap',px,y-.269,z+dz,.31,.022,.036,'iron',c)
            for dx in [-.188,.188]:
                box('Shutter_stile',px+dx,y-.237,z,.05,.044,h+.078,'teal_dark',c)
    for dz in [-h*.258,h*.258]:
        box('Glazing_bar',x,y-.157,z+dz,w-.075,.039,.024,'wood_dark',c)
    box('Window_coping',x,y-.204,z+h*.5+.107,w+.318,.245,.107,'stone',c,.011)
def door(x,y,w,h,c,key='teal'):
    box('Door_recess',x,y-.05,h*.5,w+.25,.13,h+.22,'dark',c,.015)
    box('Door_leaf',x,y-.13,h*.5+.0075,w,.07,h-.015,key,c,.015)
    for i in range(5):box('Door_stile',x+(i-2)*w*.19,y-.185,h*.5,.024,.045,h-.14,'teal_dark' if key=='teal' else 'wood_dark',c)
    for z in (.45,h-.43):box('Door_rail',x,y-.19,z,w,.045,.095,key,c)
    for side in (-1,1):box('Door_jamb',x+side*(w/2+.09),y-.17,h*.5,.22,.22,h+.15,'stone',c,.018)
    box('Door_lintel',x,y-.17,h+.12,w+.62,.24,.23,'stone',c,.018)
    box('Door_step',x,y-.37,.05,w+.65,.64,.11,'stone',c,.016)
    rod('Door_knob',(x+w*.29,y-.15,1.02),(x+w*.29,y-.30,1.02),.047,'iron',c,12)
def house(x,y,w,d,h,key,c,roof='roof',store=False,doorx=None):
    front=y-d*.5
    box('House_core',x,y,h/2+.0075,w,d,h-.015,key,c,.035)
    # Warm stone foundation and shallow facade belt courses.
    box('Masonry_plinth',x,y,.18,w+.12,d+.12,.36,'masonry',c,.018)
    for z in (2.68,h-.12):
        if z<h-.08:box('Facade_belt',x,front-.095,z,w+.04,.22,.14,'stone',c,.018)
    # Gable roof, contrasting ridge and eaves.
    rh=.30+w*.17
    tiled_roof(x,y,w,d,h,rh+.5,roof,c)
    for k in range(3):
        rod('Chimney_pot',(x+w*.22+.18*(k-1),y+.65,h+rh*.62+.47),(x+w*.22+.18*(k-1),y+.65,h+rh*.62+.84),.084,'roof',c,12,.064)
    # Roof chimney, woodwork and roof coping.
    box('Chimney',x+w*.22,y+.65,h+rh*.62,.46,.44,.85,'masonry',c,.018)
    box('Chimney_cap',x+w*.22,y+.65,h+rh*.62+.47,.63,.61,.11,'stone',c,.02)
    door(doorx if doorx is not None else x,front,1.05,2.15,c,'wood' if store else 'teal')
    count=max(2,int(w/1.9))
    for i in range(count):
        xx=x+(i-(count-1)/2)*w/(count+.15)
        balcony=(i==(0 if x<0 else count-1))
        zz=3.616+(h-4.75)*.43
        window(xx,front,zz,.83,1.63 if balcony else 1.29,c)
        if balcony:ironwork(xx,front,zz-1.04,1.76,c)
    if abs(x)>8:
        inner=x+(-1 if x>0 else 1)*w/2
        for k in range(2):
            for level in [1.34,3.73]:
                yy=y+(k-.5)*2.18
                sign=-1 if x>0 else 1
                box('Lane_surround',inner+sign*.035,yy,level,.145,1.12,1.65,'stone',c,.018)
                box('Lane_window',inner+sign*.12,yy,level,.048,.92,1.42,'glass',c)
                box('Lane_lintel',inner+sign*.12,yy,level+.77,.22,1.25,.18,'stone',c,.02)
                box('Lane_bar',inner+sign*.15,yy,level,.05,.05,1.47,'wood_dark',c)
                for dz in (-.34,.34):box('Lane_division',inner+sign*.16,yy,level+dz,.049,.93,.034,'wood',c)

    if w>4.4:
        for xx in (x-w*.31,x+w*.31):window(xx,front,1.47,.60,.86,c,False)
def target(x,y,z,c):
    # Freestanding decorative youth sports range board, outside movement area.
    for xx in (x-.42,x+.42):
        box('Display_leg',xx,y,.88,.105,.18,1.52,'wood',c,.012)
        box('Display_foot',xx,y,.065,.18,.54,.14,'wood_dark',c,.014)
    box('Display_crossbrace',x,y,1.08,1.21,.15,.11,'wood_dark',c,.012)
    box('Target_board',x,y-.15,z,1.3,.112,1.45,'wood',c,.02)
    box('Target_insert',x,y-.217,z,1.15,.029,1.28,'paper',c,.008)
    for idx,(radius,key) in enumerate(((.51,'dark'),(.435,'paper'),(.36,'red'),(.285,'paper'),(.21,'teal'),(.13,'paper'),(.062,'red'))):
        rod('Target_ring',(x,y-.227-idx*.005,z),(x,y-.241-idx*.005,z),radius,key,c,40)
def planter(x,y,c):
    box('Planter_basin',x,y,.24,1.5,1.45,.48,'masonry',c,.025)
    box('Planter_soil',x,y,.50,1.35,1.30,.07,'earth',c)
    for s in (-1,1):
        box('Planter_edge',x+s*.71,y,.51,.13,1.47,.15,'stone',c,.025)
        box('Planter_edge',x,y+s*.70,.51,1.42,.13,.15,'stone',c,.025)
    grove(x,y,c)
    # leaf mesh and trunk share one root
def build():
    # Only the dedicated empty Blender process launched for this task is modified.
    s=bpy.context.scene
    assert not bpy.data.is_dirty and ((s.get('menu_environment')=='training_town' and bpy.app.background) or (not bpy.data.filepath and len(s.objects)==3)), 'Use a dedicated factory-startup process'
    prepare()
    for ob in list(s.objects):bpy.data.objects.remove(ob,do_unlink=True)
    for existing in list(s.collection.children):bpy.data.collections.remove(existing)
    bpy.data.orphans_purge(do_recursive=True)
    s.name='Training Town';s['menu_environment']='training_town';s['menu_scene_origin']='X right, Y depth, Z up; unit metre'
    s.unit_settings.system='METRIC';s.unit_settings.scale_length=1
    s.frame_start=0;s.frame_end=120;s.render.fps=30
    architecture=col('01_Architecture');ground=col('02_Courtyard');props=col('03_Training_Props');green=col('04_Greens');rig=col('05_Camera_Light')
    for name,c,kind,rough in [
        ('cream',(220,200,164),'plaster',.85),('ochre',(210,164,100),'plaster',.87),('rose',(190,121,101),'plaster',.87),
        ('stone',(172,162,145),'masonry',.88),('masonry',(141,137,119),'masonry',.89),('paving',(151,152,137),'pave',.90),
        ('roof',(135,76,55),'roof',.83),('roof_cool',(95,116,114),'roof',.84),('teal',(71,119,118),'wood',.77),
        ('teal_dark',(39,71,72),'wood',.86),('wood',(139,105,67),'wood',.82),('wood_dark',(80,62,43),'wood',.87),
        ('dark',(42,53,57),'plain',.88),('glass',(26,40,48),'plain',.094),('iron',(57,68,67),'plain',.45),
        ('paper',(226,216,185),'plain',.95),('red',(172,62,46),'plain',.75),('leaf',(76,106,46),'plain',.89),
        ('leaf_dark',(41,70,38),'plain',.90),('leaf_light',(156,167,79),'plain',.88),('earth',(88,82,54),'plaster',.95),
        ('brass',(198,157,85),'plain',.46),('paint',(223,198,113),'plain',.86),('water',(90,147,157),'plain',.35)]:
        mat(name,c,kind,rough)
    box('Continuous_level_courtyard',0,0,-.12,40,48,.20,'paving',ground,0,.25)
    # Rear and side architecture leave X +-6.3, Y -6.1..2.7 completely open.
    house(-5.65,8.70,4.8,5.0,4.75,'ochre',architecture)
    house(4.95,8.95,5.4,5.0,5.20,'cream',architecture,'roof_cool',True)
    house(-10.0,4.75,4.9,5.0,5.15,'rose',architecture)
    house(10.1,5.9,5.6,5.0,5.45,'ochre',architecture)
    # Central hall: stone portal and town clock tower, silhouette unlike existing desert scenes.
    x=-.28;y=10.5;front=7.95;w=5.0;h=5.15
    box('Guildhall_core',x,y,h*.5+.0075,w,5.10,h-.015,'cream',architecture,.035)
    box('Guildhall_plinth',x,front,.20,w+.12,.20,.40,'masonry',architecture,.016)
    box('Guildhall_upper_band',x,front-.10,3.15,w+.12,.28,.20,'stone',architecture,.02)
    box('Guildhall_cornice',x,front-.10,5.12,w+.18,.35,.23,'stone',architecture,.025)
    r=.82;spring=1.74
    outline=[(x-r,.03),(x+r,.03)]+[(x+r*math.cos(t),spring+r*math.sin(t)) for t in np.linspace(0,math.pi,17)]
    extrude('Arched_portal',outline,front-.19,front-.06,'teal_dark',architecture,.012)
    for side in (-1,1):
        box('Portal_jamb',x+side*(r+.10),front-.25,spring*.5,.2,.22,spring,'stone',architecture,.016)
    arch('Portal_voussoir',x,front-.25,spring,r,'stone',architecture)
    box('Portal_step',x,front-.49,.058,2.25,.78,.13,'stone',architecture,.025)
    rod('Portal_center',(x,front-.205,.20),(x,front-.205,2.36),.018,'wood_dark',architecture,8)
    for xx in (x-1.53,x+1.53):window(xx,front,3.92,.76,1.13,architecture)
    # Clock tower above the town hall.
    box('Clock_tower',x,10.00,6.13,2.02,2.7,2.05,'rose',architecture,.035)
    box('Clock_border',x,8.63,6.38,2.20,.21,.16,'stone',architecture,.02)
    rod('Clock_brass',(x,8.56,5.91),(x,8.49,5.91),.63,'brass',architecture,48)
    rod('Clock_dial',(x,8.515,5.91),(x,8.41,5.91),.53,'paper',architecture,48)
    for i in range(12):
        a=math.tau*i/12
        rod('Clock_tick',(x+math.cos(a)*.41,8.407,5.91+math.sin(a)*.41),(x+math.cos(a)*.47,8.407,5.91+math.sin(a)*.47),.02,'dark',architecture,8)
    rod('Clock_hand',(x,8.40,5.91),(x-.19,8.40,6.12),.026,'dark',architecture,8)
    rod('Clock_hand',(x,8.395,5.91),(x+.38,8.395,5.99),.017,'dark',architecture,8)
    extrude('Clock_roof',[(x-1.2,7.14),(x,8.24),(x+1.2,7.14)],8.39,11.67,'roof_cool',architecture,.035)
    # Copper lantern, weather vane, dial trim, archivolts.
    for dx in (-.895,.895):
        box('Clock_pilaster',x+dx,8.58,6.2,.152,.20,1.945,'stone',architecture,.013)
    for level,wide in [(5.261,2.07),(6.898,2.19),(7.063,2.37)]:
        box('Clock_cornice',x,9.959,level,wide,2.946,.114,'stone',architecture,.01)
    for i in range(60):
        a=i*math.tau/60
        if i%5:rod('Minute',(x+.48*math.cos(a),8.403,5.91+.48*math.sin(a)),(x+.50*math.cos(a),8.403,5.91+.50*math.sin(a)),.007,'iron',architecture,6)
    for dx in (-1,1):
        rod('Barge_board',(x+dx*1.2,8.373,7.13),(x,8.373,8.236),.052,'wood_dark',architecture)
    rod('Finial',(x,8.55,8.105),(x,8.55,8.849),.027,'iron',architecture,10)
    ico('Gilt_orb',x,8.55,8.346,.101,.101,.101,'brass',architecture)
    rod('Vane',(x-.32,8.55,8.695),(x+.36,8.55,8.695),.014,'iron',architecture,8)
    extrude('Arrow',[(x-.34,8.695),(x-.19,8.77),(x-.19,8.62)],8.54,8.56,'brass',architecture)
    for dx in (-1,1):
        for k in range(10):
            box('Pier',x+dx*2.315,front-.075,.56+.449*k,.295 if k%2 else .414,.195,.428,'stone',architecture,.014)
    for i in range(12):
        dx=(i-5.5)*.128
        height=spring+math.sqrt(r*r-dx*dx)-.04
        box('Oak_portal',x+dx,front-.205,.065+height*.5,.12,.045,height-.13,'wood',architecture,.007)
    # Sunken side drains at the street edge, outside the play apron.
    for side in (-1,1):
        for j in range(13):
            yy=j*.775-5.75
            box('Curb',side*6.84,yy,.018,.451,.759,.153,'stone',ground,.017)
        for j in range(4):
            yy=j*1.96-3.90
            box('Drain_bed',side*6.476,yy,-.03,.244,.807,.040,'dark',ground)
            for k in range(9):
                box('Grate',side*6.476,yy+(k-4)*.088,.001,.24,.032,.044,'iron',ground)
    # Decorative sports targets housed behind low rear boundary. No training geometry obstructs the menu arena.
    for xx,yy in ((-3.19,5.12),(2.58,5.35)):target(xx,yy,1.39,props)
    for xx in (-6.19,6.44):planter(xx,4.82,green)
    planter(-8.43,-5.85,green)
    for px in [-5.7,4.67]:
        y0=6.20 if px<0 else 6.45
        for dz in [.63,1.70]:
            box('Hinge',px,y0-.228,dz,.62,.030,.064,'iron',props,.009)
            for dx in (-.235,0,.235):rod('Stud',(px+dx,y0-.235,dz),(px+dx,y0-.265,dz),.023,'brass',props,10)
    for dx in [-.485,.485]:
        for z0 in (.39,1.5,1.97):
            box('Gate_hinge',x+dx,front-.241,z0,.56,.045,.078,'iron',architecture,.006)
            for off in (-.19,.19):rod('Gate_pin',(x+dx+off,front-.26,z0),(x+dx+off,front-.28,z0),.025,'brass',architecture,10)
        rod('Latch',(x+dx*.36,front-.215,1.05),(x+dx*.36,front-.36,1.05),.045,'brass',architecture,14)

    # Low rear curbs and small side seating. No props within protected arena envelope.
    for xx in (-7.6,7.6):
        box('Bench_seat',xx,3.8,.56,1.64,.45,.14,'wood',props,.024)
        for ss in (-1,1):box('Bench_support',xx+ss*.57,3.8,.28,.29,.34,.54,'stone',props,.018)
        for j in range(3):box('Bench_back',xx,4.05,.78+j*.13,1.65,.09,.09,'wood',props,.015)
    for xx in (-4.53,4.34):
        rod('Lamp_post',(xx,5.58,.08),(xx,5.58,3.10),.065,'iron',props,14,.045)
        rod('Lamp_base',(xx,5.58,.04),(xx,5.58,.32),.19,'stone',props,16,.13)
        box('Lamp_lantern',xx,5.58,3.20,.30,.30,.35,'paper',props,.025)
        box('Lamp_cap',xx,5.58,3.40,.40,.40,.13,'iron',props,.025)
        for ix in (-1,1):
            for iy in (-1,1):rod('Lamp_frame',(xx+ix*.145,5.58+iy*.145,3.02),(xx+ix*.145,5.58+iy*.145,3.4),.022,'iron',props,8)
    # Courtyard overhead service lines with porcelain insulators.
    for level in (4.98,5.12):
        path=[(px,5.6+.08*px,level-.85+.85*(px/9)**2) for px in np.linspace(-9,9,27)]
        for a,b in zip(path,path[1:]):rod('Span',a,b,.009,'iron',props,6)
    # Geranium boxes sit on the outer window sills.
    for xx,yy,zz in [(-8.861,2.25,3.32),(8.798,3.40,3.48),(-6.766,6.2,2.82),(6.21,6.45,2.99)]:
        box('Terra_box',xx,yy-.392,zz,1.12,.35,.23,'roof',green,.025)
        box('Terra_lip',xx,yy-.40,zz+.106,1.164,.38,.075,'roof_cool',green,.014)
        for dx in [-.366,.366]:
            box('Terra_strap',xx+dx,yy-.302,zz-.094,.045,.588,.098,'iron',green,.005)
        for k in range(16):
            px=xx+rng.uniform(-.503,.503);py=yy-rng.uniform(.26,.51);z=zz+rng.uniform(.341,.504)
            rod('Stem',(px,py,zz+.096),(px,py,z),.008,'leaf_dark',green,6)
            for l in range(3):
                ico('Geranium_leaf',px+rng.uniform(-.048,.048),py,z-.08-l*.016,.091,.084,.058,rng.choice(['leaf','leaf_dark','leaf_light']),green)
            if k%3:
                ico('Geranium',px,py,z,.055,.054,.064,'red',green)
    # Camera mirrors game menu focal envelope, not needed for GLB.
    cd=bpy.data.cameras.new('Menu_Preview');cam=bpy.data.objects.new('Menu_Preview',cd);rig.objects.link(cam)
    cam.location=(0,-8,1.05);cam.rotation_euler=(Vector((0,0,.95))-cam.location).to_track_quat('-Z','Y').to_euler();cd.sensor_fit='VERTICAL';cd.lens=cd.sensor_height/(2*math.tan(math.radians(28)));s.camera=cam
    s.world=bpy.data.worlds.new('Training Town sky');s.world.use_nodes=True
    bg=next(n for n in s.world.node_tree.nodes if n.type=='BACKGROUND');bg.inputs['Color'].default_value=(.46,.61,.86,1);bg.inputs['Strength'].default_value=.85
    for name,kind,loc,power,clr in (('Afternoon_sun','SUN',(-11.2,-2.7,13.8),4.35,(1,.89,.73)),('Sky_fill','AREA',(1,-10,11),880,(1,.90,.81))):
        ld=bpy.data.lights.new(name,kind);ld.energy=power;ld.color=clr
        if kind=='AREA':ld.shape='DISK';ld.size=12
        else:ld.angle=.06
        ob=bpy.data.objects.new(name,ld);rig.objects.link(ob);ob.location=loc;ob.rotation_euler=(Vector((0,5,0))-ob.location).to_track_quat('-Z','Y').to_euler()
    s.render.engine='CYCLES';s.render.resolution_x=1280;s.render.resolution_y=720;s.render.resolution_percentage=100;s.render.image_settings.file_format='PNG';s.render.filepath=str(OUT/'training_town.png')
    s.view_settings.view_transform='AgX'
    # All objects with solid geometry lie outside character and chicken movement except the floor.
    bpy.context.view_layer.update()
    findings=[]
    for ob in s.objects:
        if ob.type!='MESH' or ob.name.startswith('SM_Continuous'):continue
        verts=[ob.matrix_world@Vector(bb) for bb in ob.bound_box]
        lo=[min(v[i] for v in verts) for i in range(3)];hi=[max(v[i] for v in verts) for i in range(3)]
        if lo[0]<6.3 and hi[0]>-6.3 and lo[1]<2.7 and hi[1]>-6.1 and hi[2]>.02 and lo[2]<6.5:findings.append(ob.name)
    assert not findings,findings
    s['clearance_validated']=True
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type=='VIEW_3D':area.spaces.active.region_3d.view_perspective='CAMERA'
    # Keep each editable pivot at the centre of the component base.
    for o in s.objects:
        if o.type!='MESH':continue
        coords=np.empty(len(o.data.vertices)*3,dtype=np.float32)
        o.data.vertices.foreach_get('co',coords)
        coords.shape=(-1,3)
        low=coords.min(axis=0)
        origin=(low+coords.max(axis=0))*.5
        origin[2]=low[2]
        o.location=origin
        o.data.vertices.foreach_set('co',(coords-origin).ravel())
        o.data.update()
    s.cycles.samples=72;s.cycles.use_denoising=True;s.cycles.max_bounces=6
    s.cycles.adaptive_threshold=.025;s.render.resolution_x=1920;s.render.resolution_y=1080
    s.render.filepath='//training_town.png'
    bpy.context.view_layer.update()
    assert bpy.ops.wm.save_as_mainfile(filepath=str(OUT/'training_town.blend'),compress=True)=={'FINISHED'}
    verify(s)
    export(s)

def verify(s):
    skills=Path.home()/'.codex/skills'
    sys.path[:0]=[str(skills/('blender-'+k)/'scripts') for k in ('asset-qa','scene-setup')]
    import qa_check,scene_audit
    audit=scene_audit.run()
    (OUT/'audit.json').write_text(json.dumps(audit,default=str))
    # The blade tips taper to fractions of a millimetre. Check buildings separately at 1 mm.
    structure=qa_check.run(objects=[o.name for o in s.objects if o.type=='MESH' and not o.name.startswith(('SM_Olive','SM_Geranium','SM_Stem'))],profile='game')
    (OUT/'structure.json').write_text(json.dumps(structure,default=str))
    assert structure['pass'],structure['errors'][:4]
    qa=qa_check.run(profile='game',max_tris=800000,eps=.0002)
    (OUT/'qa.json').write_text(json.dumps(qa,default=str))
    print('QA',qa['pass'],len(qa['errors']),qa['errors'][:6],len(qa['warnings']),flush=True)
    assert qa['pass'], 'see qa.json'

def export(s):
    # Export a single static mesh from copies, retaining all editable items in original.
    sys.path.insert(0,str(SRC));import salt_market
    s['static_object']='Training Town architecture';s['static_geometry']='Training Town static mesh'
    salt_market.export(OUT/'training_town.glb',legacy_limits=False)
    doc=validate_channels(OUT/'training_town.glb')
    count=sum(o.type=='MESH' for o in s.objects)
    tris=sum(sum(len(p.vertices)-2 for p in o.data.polygons) for o in s.objects if o.type=='MESH')
    print('TRAINING_TOWN_COMPLETE',json.dumps({'objects':count,'triangles_prebevel':tris,'materials':len(doc['materials']),'glb_bytes':(OUT/'training_town.glb').stat().st_size,'clearance_validated':s['clearance_validated']}))

if __name__=='__main__':build()

