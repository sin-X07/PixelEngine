#include "CS2D/BattlefieldVfx.hpp"

// Use the production CS2DGame render path, actual map assets, actual existing
// presentation event queue, and the same camera/visibility as a player. Only
// the fixture event placement is staged; no gameplay configuration is changed.
static void TestBattlefieldMapEvidence() {
    constexpr int w=800,h=480;
    SDL_Surface* surface=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* output=surface?SDL_CreateSoftwareRenderer(surface):nullptr;
    check(output!=nullptr,"real-map VFX software renderer available");
    if(!output){if(surface)SDL_FreeSurface(surface);return;}
    std::filesystem::create_directories("build-evidence/battlefield-vfx");
    for(const auto& map:kMapCatalog) {
        if(std::string(map.id)!="dust_2" && std::string(map.id)!="ancient_ruins") continue;
        CS2DRenderer renderer;
        renderer.Initialize(output,"assets/cs2d/maps",w,h);
        CS2DGame game;
        game.SetRngSeed(91);game.SetMatchMode(MatchMode::Practice);
        const bool loaded=game.LoadMap(PathUtils::ResolveAppPath(map.tmj),&renderer,true);
        check(loaded,"representative bright/dark map loads for battlefield effects");
        if(!loaded)continue;
        const auto& world=game.GetWorld();
        const auto& vis=game.Visibility();
        auto freeAt=[&](float x,float y){int row=0,col=0;world.WorldToTile(x,y,row,col);return !world.IsBlockingPlayer(row,col);};
        struct Site{float x=0,y=0,dx=1,dy=0;int score=-1;} best;
        for(const auto& s:world.GetDeathmatchSpawnPoints()) for(int k=0;k<8;++k){
            const float ang=k*.78539816f,dx=std::cos(ang),dy=std::sin(ang);
            const float px=s.x-dx*67.f,py=s.y-dy*67.f;
            if(!freeAt(px,py) || !vis.HasLineOfSight(px,py,s.x,s.y))continue;
            const float gx=s.x-dx*16.f+dy*26.f,gy=s.y-dy*16.f-dx*26.f;
            const float hx=s.x-dx*8.f-dy*25.f,hy=s.y-dy*8.f+dx*25.f;
            if(!freeAt(gx,gy)||!freeAt(hx,hy)||!vis.HasLineOfSight(px,py,gx,gy)||!vis.HasLineOfSight(px,py,hx,hy))continue;
            int score=0;
            for(int i=0;i<16;++i){const float a=i*.39269908f;for(float radius:{22.f,40.f,58.f}) {
                const float tx=s.x+radius*std::cos(a),ty=s.y+radius*std::sin(a);
                if(freeAt(tx,ty)&&vis.HasLineOfSight(s.x,s.y,tx,ty)&&vis.HasLineOfSight(px,py,tx,ty))++score;
            }}
            if(score>best.score)best={s.x,s.y,dx,dy,score};
        }
        check(best.score>=16,"selected real-map visual fixture has open visible area");
        if(best.score<0)continue;
        auto& player=game.GetPlayer();
        player.x=best.x-best.dx*67.f;player.y=best.y-best.dy*67.f;
        game.SetAimTarget(best.x,best.y);game.SnapCameraToLocal();
        const auto render=[&](){SDL_SetRenderDrawColor(output,0,0,0,255);SDL_RenderClear(output);game.PrepareCamera(w,h,1.f);game.Render(w,h,false);SDL_RenderPresent(output);};
        auto read=[&](){std::vector<Uint8> bytes(static_cast<std::size_t>(w)*h*4);SDL_RenderReadPixels(output,nullptr,SDL_PIXELFORMAT_RGBA32,bytes.data(),4*w);return bytes;};
        // Settle before taking the matching camera baseline.
        render();render();const auto baseline=read();
        int phase=0;
        for(float age:{.035f,.13f,.26f}){
            game.ClearNetworkRoundFx();
            game.PushNetworkBlastFx(best.x,best.y,false);
            game.TickNetworkPresentation(age);
            CS2DSimulation::Grenade g;
            g.uid=13;g.x=best.x-best.dx*16.f+best.dy*(26.f+phase*3.f);g.y=best.y-best.dy*16.f-best.dx*(26.f+phase*3.f);
            g.vx=-best.dy*85.f+best.dx*75.f;g.vy=best.dx*85.f+best.dy*75.f;g.fuse=1.f;g.spin=age*350.f;
            game.ReplaceNetworkDynamicObjects({g},{},{},{},{});
            Presentation::BulletVisualSegment shot{};
            shot.id=17+phase;shot.impact=true;shot.weapon=WeaponId::Glock18;
            shot.toX=best.x-best.dx*8.f-best.dy*25.f;
            shot.toY=best.y-best.dy*8.f+best.dx*25.f;
            shot.fromX=shot.toX-best.dx*18.f;shot.fromY=shot.toY-best.dy*18.f;
            shot.remainingSeconds=.054f;game.PushNetworkBulletVisual(shot);
            render();const auto actual=read();
            std::size_t changed=0;for(std::size_t i=0;i<actual.size();i+=4){
                if(std::max({std::abs(int(actual[i])-int(baseline[i])),std::abs(int(actual[i+1])-int(baseline[i+1])),std::abs(int(actual[i+2])-int(baseline[i+2]))})>24)++changed;
            }
            check(changed>230,"visible production VFX contribute clear high-contrast map pixels");
            const std::string path=std::string("build-evidence/battlefield-vfx/")+map.id+"-phase-"+std::to_string(phase)+".png";
            check(IMG_SavePNG(surface,path.c_str())==0,"real-map animated VFX phase screenshot captured");
            std::printf("[VFX map evidence] %s phase=%d age=%.3fs changedPixels=%zu\n",map.id,phase,age,changed);
            ++phase;
        }
    }
    SDL_DestroyRenderer(output);SDL_FreeSurface(surface);
}

static void TestBattlefieldVfx() {
    using namespace BattlefieldVfx;
    check(EaseOut(0.f)==0.f && EaseOut(1.f)==1.f && EaseOut(.25f)>.25f,
          "VFX uses eased expansion with exact endpoints");
    const auto a=ImpactShard(17,2,.4f,0.f,true), b=ImpactShard(17,2,.4f,0.f,true), c=ImpactShard(18,2,.4f,0.f,true);
    check(a.angle==b.angle && a.reach==b.reach && a.opacity==b.opacity && (a.angle!=c.angle || a.reach!=c.reach),
          "impact particles are replay and lens deterministic, distinct between events");
    bool finite=true, bounded=true;
    for(int fps:{30,60,120,144}) for(int frame=0;frame<=fps;++frame) {
        const float t=float(frame)/fps;
        for(int i=0;i<kImpactShardCount;++i){const auto p=ImpactShard(42,i,t,0,true); finite &= std::isfinite(p.angle)&&std::isfinite(p.reach); bounded &= p.reach>=0 && p.reach<=9.5f && p.opacity>=0 && p.opacity<=1;}
        for(int i=0;i<kBlastEmberCount;++i){const auto p=BlastEmber(42,i,t,1.f,2.7f); finite &= std::isfinite(p.angle)&&std::isfinite(p.reach); bounded &= p.reach>=0 && p.reach<=165.f && p.opacity>=0 && p.opacity<=1;}
    }
    check(finite&&bounded && kMaxImpactBursts==48 && kMaxDecorativeBlasts==12,"VFX samples remain finite and bounded across 30–144 FPS");
    const auto p0=Shockwave(0,.65f,1),p1=Shockwave(.12f,.65f,1),p2=Shockwave(.65f,.65f,1);
    check(p0.radius<p1.radius && p1.radius<p2.radius && p2.opacity==0 && p2.haloOpacity==0,
          "shock-front expands and fades completely before the existing event expires");
    check(FlightRibbon(0).length==0 && FlightRibbon(120).length<=11.f && FlightRibbon(10000).length==FlightRibbon(120).length,
          "flight smear is short, cosmetic, and absent when stationary");
    SDL_Surface* surface=SDL_CreateRGBSurfaceWithFormat(0,540,360,32,SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* output=surface?SDL_CreateSoftwareRenderer(surface):nullptr;
    check(output!=nullptr,"battlefield VFX SDL geometry renderer initializes");
    if(!output){if(surface)SDL_FreeSurface(surface);return;}
    {
        CS2DRenderer renderer;
        renderer.Initialize(output,"assets/cs2d/maps",540,360);
        renderer.SetZoom(1.f);
        auto clear=[&](){SDL_SetRenderDrawColor(output,0,0,0,255);SDL_RenderClear(output);};
        auto energy=[&](){SDL_RenderPresent(output);long value=0;for(int y=0;y<surface->h;++y)for(int x=0;x<surface->w;++x)value+=static_cast<const Uint8*>(surface->pixels)[y*surface->pitch+x*4];return value;};
        clear(); renderer.DrawEffectGlow(270,180,24,{255,195,105,180});
        renderer.DrawEffectRing(270,180,48,4,{242,196,144,155});
        renderer.DrawEffectSegment(100,120,170,120,3,{255,130,60,0},{255,222,134,210});
        renderer.DrawGrenadeRibbon(200,250,120,0);const long visible=energy();
        check(visible>10000,"production SDL geometry draws glow, annulus, tapered streak and flight smear");
        renderer.SetVisibilityFilter([](float,float){return false;});clear();
        renderer.DrawEffectGlow(270,180,24,{255,195,105,180});renderer.DrawEffectRing(270,180,48,4,{242,196,144,155});
        renderer.DrawEffectSegment(100,120,170,120,3,{255,130,60,0},{255,222,134,210});renderer.DrawGrenadeRibbon(200,250,120,0);
        check(energy()==0,"new geometry contributes zero pixels under hidden-world filter");
        renderer.SetVisibilityFilter([](float x,float){return x<270.f;});clear();
        renderer.DrawEffectRing(245,180,48,4,{242,196,144,155});SDL_RenderPresent(output);
        long darkSide=0;for(int y=0;y<surface->h;++y)for(int x=271;x<surface->w;++x)darkSide+=static_cast<const Uint8*>(surface->pixels)[y*surface->pitch+x*4];
        check(energy()>0 && darkSide==0,"shockwave geometry clips hidden sectors rather than revealing through fog");
        renderer.SetVisibilityFilter({});
        SDL_SetRenderDrawColor(output,25,30,34,255);SDL_RenderClear(output);
        for(int i=0;i<3;++i) {
            const float t=.06f+i*.10f,x=90.f+i*180.f;
            const auto p=Shockwave(t,.65f,1.28f);
            renderer.DrawEffectGlow(x,94,p.haloRadius,{255,155,66,static_cast<Uint8>(164*p.haloOpacity)});
            renderer.DrawEffectRing(x,94,p.radius,p.width,{242,204,153,static_cast<Uint8>(118*p.opacity)});
            renderer.DrawEffectRing(x,94,p.radius*.72f,p.width*.58f,{255,159,77,static_cast<Uint8>(62*p.opacity)});
            for(int j=0;j<kBlastEmberCount;++j){const auto e=BlastEmber(7,j,t,.65f,1.28f);const float dx=std::cos(e.angle),dy=std::sin(e.angle);renderer.DrawEffectSegment(x+dx*(e.reach-e.streak),94+dy*(e.reach-e.streak),x+dx*e.reach,94+dy*e.reach,1.7f,{208,83,34,0},{255,203,121,static_cast<Uint8>(220*e.opacity)});}
            Presentation::BulletVisualSegment s{};s.id=7;s.fromX=x-40;s.fromY=225;s.toX=x;s.toY=225;s.impact=true;s.remainingSeconds=s.durationSeconds*(.75f-i*.24f);
            renderer.DrawBulletVisuals({s});
            renderer.DrawGrenadeRibbon(x,300,120,0);renderer.DrawEffectGlow(x,301,4.3f,{12,15,17,105});
        }
        SDL_RenderPresent(output);std::filesystem::create_directories("build-evidence/battlefield-vfx");
        check(IMG_SavePNG(surface,"build-evidence/battlefield-vfx/sampled-motion.png")==0,"VFX three-phase raster evidence written");
    }
    SDL_DestroyRenderer(output);SDL_FreeSurface(surface);
    TestBattlefieldMapEvidence();
}
