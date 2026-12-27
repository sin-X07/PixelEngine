"""Original Training Town menu environment. Blender X/right Y/depth Z/up, metres."""
import bpy, math, random, json, struct, sys
from pathlib import Path
import numpy as np
import bmesh
from mathutils import Vector
from collections import defaultdict
ROOT=Path(__file__).resolve().parents[2]
OUT=ROOT/'assets/models/menu/scenes'
SRC=Path(__file__).parent
EVIDENCE=ROOT/'build-evidence/training-town-20261227'
rng=random.Random(773)
materials={}
counts=defaultdict(int)
def color(c): return tuple((v/255)**2.2 for v in c)+(1,)
def mat(name,c,kind='plain',rough=.83):
    m=bpy.data.materials.new('M_'+name); m.diffuse_color=color(c)
    m.use_nodes=True
    bs=next(n for n in m.node_tree.nodes if n.type=='BSDF_PRINCIPLED')
    bs.inputs['Base Color'].default_value=color(c)
    bs.inputs['Roughness'].default_value=rough
    if kind!='plain':
        n=256 if kind!='pave' else 512
        y,x=np.mgrid[0:n,0:n].astype(np.float32)/n
        noise=np.random.default_rng(773+len(materials)*43).random((n,n)).astype(np.float32)
        cloudy=(np.sin(x*math.tau*3+np.cos(y*math.tau*4))*.029+np.cos(y*math.tau*7+x*math.tau*2)*.016)
        if kind=='pave':
            row=np.floor(y*6); xx=x*5+(row%2)*.5; u=xx%1;v=(y*6)%1
            vj=(np.sin(xx*math.tau*13+y*math.tau*13)*.005)
            dist=np.minimum(np.minimum(u,1-u),np.minimum(v+vj,1-v-vj))
            joint=np.clip(dist*45,0,1)
            variation=.88+.17*np.sin(np.floor(xx)*6.3+row*5.31)
            shade=(.52+.49*joint)*variation + cloudy + (noise-.5)*.055
        elif kind=='roof':
            row=np.floor(y*10); xx=x*7+(row%2)*.5
            seam=np.minimum(xx%1,1-xx%1)
            shade=(.94+cloudy+(noise-.5)*.05)*(.7+.3*np.clip(seam*24,0,1))*(.75+.25*np.clip((y*10)%1*12,0,1))
        elif kind=='wood':
            shade=.90+.08*np.sin(x*math.tau*28+np.sin(y*math.tau*3)*2)+cloudy+(noise-.5)*.05
        elif kind=='masonry':
            row=np.floor(y*6); xx=x*4+(row%2)*.5
            dist=np.minimum(np.minimum(xx%1,1-xx%1),np.minimum((y*6)%1,1-(y*6)%1))
            shade=(.64+.36*np.clip(dist*50,0,1))*(.93+.1*np.sin(np.floor(xx)*3.7+row*1.91))+(noise-.5)*.07+cloudy
        else:
            shade=.96+cloudy+(noise-.5)*.055
        rgb=np.clip(np.array(c,dtype=np.float32)[None,None,:]/255*shade[:,:,None],0,1)
        rgba=np.ones((n,n,4),np.float32);rgba[:,:,:3]=rgb
        im=bpy.data.images.new('T_'+name+'_BC',width=n,height=n,alpha=False)
        im.pixels.foreach_set(rgba.ravel());im.file_format='PNG';im.filepath_raw=str(EVIDENCE/(name+'_BC.png'));im.save();im.pack()
        tex=m.node_tree.nodes.new('ShaderNodeTexImage');tex.image=im
        m.node_tree.links.new(tex.outputs['Color'],bs.inputs['Base Color'])
    materials[name]=m;return m
def col(name):
    c=bpy.data.collections.new(name);bpy.context.scene.collection.children.link(c);return c
def obj(name,vertices,faces,key,collection,uvscale=.55,bevel=0):
    counts[name]+=1;name=f'SM_{name}_{counts[name]:03d}'
    me=bpy.data.meshes.new(name);me.from_pydata(vertices,[],faces);me.update()
    bm=bmesh.new();bm.from_mesh(me);bmesh.ops.recalc_face_normals(bm,faces=list(bm.faces));bm.to_mesh(me);bm.free()
    ob=bpy.data.objects.new(name,me);collection.objects.link(ob);me.materials.append(materials[key])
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
    bm=bmesh.new();bmesh.ops.create_icosphere(bm,subdivisions=2,radius=1)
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
            for k in range(5):
                box('Shutter_louver',px,y-.248,z+(k-2)*h*.16,.36,.045,.045,'teal_dark',c)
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
    extrude('Gabled_roof',[(x-w/2-.22,h+.02),(x,h+rh),(x+w/2+.22,h+.02)],
        front-.30,y+d/2+.31,roof,c,.035)
    rod('Ridge',(x,front-.27,h+rh+.035),(x,y+d/2+.28,h+rh+.035),.075,roof,c,12)
    for ux in (x-w/2-.18,x+w/2+.18):
        box('Eave',ux,y,h,w*.04+.15,d+.56,.16,'wood_dark',c,.012)
    # Roof chimney, woodwork and roof coping.
    box('Chimney',x+w*.22,y+.65,h+rh*.62,.46,.44,.85,'masonry',c,.018)
    box('Chimney_cap',x+w*.22,y+.65,h+rh*.62+.47,.63,.61,.11,'stone',c,.02)
    door(doorx if doorx is not None else x,front,1.05,2.15,c,'wood' if store else 'teal')
    count=max(2,int(w/1.9))
    for i in range(count):
        xx=x+(i-(count-1)/2)*w/(count+.15)
        window(xx,front,3.67,.68,1.08,c)
    if w>4.4:
        for xx in (x-w*.31,x+w*.31):window(xx,front,1.47,.60,.86,c,False)
def target(x,y,z,c):
    # Freestanding decorative youth sports range board, outside movement area.
    for xx in (x-.42,x+.42):
        box('Display_leg',xx,y,.88,.105,.18,1.52,'wood',c,.012)
        box('Display_foot',xx,y,.065,.18,.54,.14,'wood_dark',c,.014)
    box('Display_crossbrace',x,y,1.08,1.21,.15,.11,'wood_dark',c,.012)
    box('Target_board',x,y-.15,z,1.3,.14,1.45,'wood',c,.02)
    box('Target_insert',x,y-.23,z,1.15,.025,1.28,'paper',c,.008)
    for idx,(radius,key) in enumerate(((.51,'dark'),(.435,'paper'),(.36,'red'),(.285,'paper'),(.21,'teal'),(.13,'paper'),(.062,'red'))):
        rod('Target_ring',(x,y-.237-idx*.013,z),(x,y-.262-idx*.013,z),radius,key,c,40)
def planter(x,y,c):
    box('Planter_basin',x,y,.24,1.5,1.45,.48,'masonry',c,.025)
    box('Planter_soil',x,y,.50,1.35,1.30,.07,'earth',c)
    for s in (-1,1):
        box('Planter_edge',x+s*.71,y,.51,.13,1.47,.15,'stone',c,.025)
        box('Planter_edge',x,y+s*.70,.51,1.42,.13,.15,'stone',c,.025)
    rod('Tree_trunk',(x,y,.51),(x+.06,y,2.65),.105,'wood_dark',c,12,.055)
    for i in range(7):
        a=math.tau*i/7; end=(x+math.cos(a)*.7,y+math.sin(a)*.67,2.7+rng.random()*.28)
        rod('Tree_branch',(x,y,1.70+rng.random()*.4),end,.045,'wood_dark',c,10,.018)
    for i in range(21):
        a=rng.random()*math.tau;rad=.7*math.sqrt(rng.random());s=rng.uniform(.34,.65)
        ico('Olive_canopy',x+math.cos(a)*rad,y+math.sin(a)*rad,2.35+rng.uniform(.05,1.05),s,s*.88,s*.79,rng.choice(['leaf','leaf_light','leaf_dark']),c)
def build():
    # Only the dedicated empty Blender process launched for this task is modified.
    s=bpy.context.scene
    for ob in list(s.objects):bpy.data.objects.remove(ob,do_unlink=True)
    for existing in list(s.collection.children):bpy.data.collections.remove(existing)
    s.name='Training Town';s['menu_environment']='training_town';s['menu_scene_origin']='X right, Y depth, Z up; unit metre'
    s.unit_settings.system='METRIC';s.unit_settings.scale_length=1
    s.frame_start=0;s.frame_end=120;s.render.fps=30
    architecture=col('01_Architecture');ground=col('02_Courtyard');props=col('03_Training_Props');green=col('04_Greens');rig=col('05_Camera_Light')
    for name,c,kind,rough in [
        ('cream',(220,200,164),'plaster',.85),('ochre',(210,164,100),'plaster',.87),('rose',(190,121,101),'plaster',.87),
        ('stone',(172,162,145),'masonry',.88),('masonry',(141,137,119),'masonry',.89),('paving',(151,152,137),'pave',.90),
        ('roof',(135,76,55),'roof',.83),('roof_cool',(95,116,114),'roof',.84),('teal',(71,119,118),'wood',.77),
        ('teal_dark',(39,71,72),'wood',.86),('wood',(139,105,67),'wood',.82),('wood_dark',(80,62,43),'wood',.87),
        ('dark',(42,53,57),'plain',.88),('glass',(64,102,113),'plain',.33),('iron',(57,68,67),'plain',.45),
        ('paper',(226,216,185),'plain',.95),('red',(172,62,46),'plain',.75),('leaf',(89,122,66),'plain',.89),
        ('leaf_dark',(54,95,56),'plain',.90),('leaf_light',(133,151,83),'plain',.88),('earth',(88,82,54),'plaster',.95),
        ('brass',(198,157,85),'plain',.46),('paint',(223,198,113),'plain',.86),('water',(90,147,157),'plain',.35)]:
        mat(name,c,kind,rough)
    box('Continuous_level_courtyard',0,0,-.12,40,48,.20,'paving',ground,0,.25)
    # Rear and side architecture leave X +-6.3, Y -6.1..2.7 completely open.
    house(-5.65,8.70,4.8,5.0,4.75,'ochre',architecture)
    house(4.95,8.95,5.4,5.0,4.90,'cream',architecture,'roof_cool',True)
    house(-10.0,4.75,4.9,5.0,5.5,'rose',architecture)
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
    # Decorative sports targets housed behind low rear boundary. No training geometry obstructs the menu arena.
    for xx in (-3.00,2.12,3.68):target(xx,5.25,1.48,props)
    for xx in (-5.9,6.3):planter(xx,4.25,green)
    # Low rear curbs and small side seating. No props within protected arena envelope.
    for xx in (-7.6,7.6):
        box('Bench_seat',xx,3.8,.56,1.64,.45,.14,'wood',props,.024)
        for ss in (-1,1):box('Bench_support',xx+ss*.57,3.8,.28,.29,.34,.54,'stone',props,.018)
        for j in range(3):box('Bench_back',xx,4.05,.78+j*.13,1.65,.09,.09,'wood',props,.015)
    for xx in (-4.8,4.95):
        rod('Lamp_post',(xx,6.2,.08),(xx,6.2,3.10),.065,'iron',props,14,.045)
        rod('Lamp_base',(xx,6.2,.04),(xx,6.2,.32),.19,'stone',props,16,.13)
        box('Lamp_lantern',xx,6.2,3.20,.30,.30,.35,'paper',props,.025)
        box('Lamp_cap',xx,6.2,3.40,.40,.40,.13,'iron',props,.025)
        for ix in (-1,1):
            for iy in (-1,1):rod('Lamp_frame',(xx+ix*.145,6.2+iy*.145,3.02),(xx+ix*.145,6.2+iy*.145,3.4),.022,'iron',props,8)
    # Low-planter decorating flowers at the side of the courtyard.
    for xx,yy in ((-7.1,6.15),(7.46,7.65),(-3.93,7.12)):
        rod('Flowerpot',(xx,yy,.04),(xx,yy,.53),.29,'roof',green,20,.35)
        rod('Pot_rim',(xx,yy,.52),(xx,yy,.60),.37,'roof',green,20)
        for j in range(5):
            a=math.tau*j/5; ex=xx+math.cos(a)*.25;ey=yy+math.sin(a)*.25;z=.72+rng.random()*.24
            rod('Plant_stem',(xx,yy,.53),(ex,ey,z),.020,'leaf_dark',green,8)
            ico('Plant_leaves',ex,ey,z,.16,.15,.19,'leaf',green)
            ico('Flower_cluster',ex,ey,z+.13,.09,.085,.08,'red',green)
    # Camera mirrors game menu focal envelope, not needed for GLB.
    cd=bpy.data.cameras.new('Menu_Preview');cam=bpy.data.objects.new('Menu_Preview',cd);rig.objects.link(cam)
    cam.location=(0,-8,1.05);cam.rotation_euler=(Vector((0,0,.95))-cam.location).to_track_quat('-Z','Y').to_euler();cd.sensor_fit='VERTICAL';cd.lens=cd.sensor_height/(2*math.tan(math.radians(28)));s.camera=cam
    s.world=bpy.data.worlds.new('Training Town sky');s.world.use_nodes=True
    bg=s.world.node_tree.nodes.get('Background');bg.inputs['Color'].default_value=(.30,.46,.65,1);bg.inputs['Strength'].default_value=.65
    for name,kind,loc,power,clr in (('Afternoon_sun','SUN',(-10,-9,13),2.5,(1,.89,.73)),('Sky_fill','AREA',(1,-10,11),1300,(.72,.85,1))):
        ld=bpy.data.lights.new(name,kind);ld.energy=power;ld.color=clr
        if kind=='AREA':ld.shape='DISK';ld.size=12
        else:ld.angle=.06
        ob=bpy.data.objects.new(name,ld);rig.objects.link(ob);ob.location=loc;ob.rotation_euler=(Vector((0,5,0))-ob.location).to_track_quat('-Z','Y').to_euler()
    s.render.engine='BLENDER_EEVEE';s.render.resolution_x=1280;s.render.resolution_y=720;s.render.resolution_percentage=100;s.render.image_settings.file_format='PNG';s.render.filepath=str(EVIDENCE/'training_town.png')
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
    bpy.ops.wm.save_as_mainfile(filepath=str(SRC/'training_town.blend'))
    # Export a single static mesh from copies, retaining all editable items in original.
    sys.path.insert(0,str(SRC));import salt_market
    s['static_object']='Training Town architecture';s['static_geometry']='Training Town static mesh'
    doc=salt_market.export(OUT/'training_town.glb',legacy_limits=False)
    count=sum(o.type=='MESH' for o in s.objects)
    tris=sum(sum(len(p.vertices)-2 for p in o.data.polygons) for o in s.objects if o.type=='MESH')
    print('TRAINING_TOWN_COMPLETE',json.dumps({'objects':count,'triangles_prebevel':tris,'materials':len(doc['materials']),'glb_bytes':(OUT/'training_town.glb').stat().st_size,'clearance_findings':findings}))

if __name__=='__main__':build()

