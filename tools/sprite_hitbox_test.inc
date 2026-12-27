    static void TestNativeSpriteHitboxes() {
        using namespace BodyGeometry;
        constexpr int W = HitResolution;
        const auto load = [](const char* name) {
            SDL_Surface* raw = IMG_Load(PathUtils::ResolveProjectFile(name).c_str());
            SDL_Surface* rgba = raw ? SDL_ConvertSurfaceFormat(raw,SDL_PIXELFORMAT_RGBA32,0) : nullptr;
            if(raw) SDL_FreeSurface(raw);
            return rgba;
        };
        SDL_Surface* body = load("assets/cs2d/sprites/player_sheet.png");
        SDL_Surface* head = load("assets/cs2d/sprites/player_sheet_head.png");
        SDL_Surface* outline = load("assets/cs2d/sprites/player_sheet_outline.png");
        bool ready = body && head && outline && body->w == W*CharacterFrames::Columns && body->h == W*2;
        check(ready,"native sprite, refined head and outline atlas load from actual runtime assets");
        if(!ready) { if(body)SDL_FreeSurface(body);if(head)SDL_FreeSurface(head);if(outline)SDL_FreeSurface(outline);return; }
        auto pixel = [&](SDL_Surface* atlas,int row,int col,int x,int y) {
            return static_cast<const unsigned char*>(atlas->pixels)[(row*W+y)*atlas->pitch+(col*W+x)*4+3];
        };
        const int slots[] = {0,1,2};
        for(int row=0;row<2;++row) for(int col=0;col<3;++col) {
            const auto& pose=Get(row,slots[col]);
            bool bodyMatches = true, headMatches = true, noOutlineHit = true, subset = true;
            int bodyCount=0,headCount=0,oldFalsePositive=0,oldFalseNegative=0;
            for(int y=0;y<W;++y) for(int x=0;x<W;++x) {
                const bool expectedBody = pixel(body,row,col,x,y) >= AlphaCutoff;
                const bool expectedHead = pixel(head,row,col,x,y) >= AlphaCutoff && expectedBody;
                const bool previousBody = pixel(body,row,col,(x/8)*8+4,(y/8)*8+4)>=32;
                bodyMatches &= pose.BodyAt(x,y)==expectedBody;
                headMatches &= pose.HeadAt(x,y)==expectedHead;
                subset &= !pose.HeadAt(x,y) || pose.BodyAt(x,y);
                if(pixel(outline,row,col,x,y)>=AlphaCutoff) noOutlineHit &= !pose.BodyAt(x,y);
                bodyCount+=expectedBody;headCount+=expectedHead;
                oldFalsePositive+=previousBody&&!expectedBody;
                oldFalseNegative+=!previousBody&&expectedBody;
            }
            std::printf("  atlas row=%d column=%d opaque=%d head=%d old extra=%d old missed=%d\n",
                row,col,bodyCount,headCount,oldFalsePositive,oldFalseNegative);
            check(bodyMatches && bodyCount>50000 && oldFalsePositive>0 && oldFalseNegative>0,
                "all 262144 native body pixels exactly match alpha threshold, repair old overshoot and gaps");
            check(headMatches && subset && headCount>15000 && headCount<bodyCount,
                "all 262144 native head pixels match refined mask and stay inside actual actor");
            check(noOutlineHit,"decorative outline outside the silhouette cannot be hit");
            check(pose.HeadAt(pose.headCenter),"computed head center belongs to refined head mask");

            for(float aim : {0.f,.71f,1.57f,2.41f,3.14f,5.39f}) {
                const float size=19.f, anchorX=359.f, anchorY=405.f, age=.045f;
                const int animation=2; // verify same transient recoil displacement as renderer
                auto world = [&](float x,float y) {
                    return Transform({x,y},anchorX,anchorY,size,aim,animation,age);
                };
                const auto center = world(0,0);
                const auto sampler=FastSampler::Make(row,slots[col],anchorX,anchorY,size,aim,animation,age);
                bool occupancy=true, rayBody=true, rayHead=true;
                for(int y=0;y<W;++y) for(int x=0;x<W;++x) {
                    Vec2 w=world((x+.5f)/W-.5f,(y+.5f)/W-.5f);
                    occupancy &= sampler.Contains(w.x,w.y)==pose.BodyAt(x,y);
                }
                for(int i=0;i<W;++i) for(bool vertical : {false,true}) for(bool reverse : {false,true}) {
                    int firstBody=-1,firstHead=-1;
                    for(int j=0;j<W;++j) {
                        int q=reverse?W-1-j:j, x=vertical?i:q, y=vertical?q:i;
                        if(firstBody<0 && pose.BodyAt(x,y)) firstBody=q;
                        if(firstHead<0 && pose.HeadAt(x,y)) firstHead=q;
                        if(firstBody>=0 && firstHead>=0) break;
                    }
                    float line=(i+.5f)/W-.5f, lo=reverse?.6f:-.6f, hi=-lo;
                    const Vec2 a=vertical?world(line,lo):world(lo,line);
                    const Vec2 b=vertical?world(line,hi):world(hi,line);
                    const auto bodyHit=BodyIntersection(pose,a,b,center,size,aim);
                    const auto headHit=HeadIntersection(pose,a,b,center,size,aim);
                    auto exact=[&](const std::optional<float>& hit,int first) {
                        if(first<0) return !hit;
                        if(!hit) return false;
                        const float edge=(first+(reverse?1.f:0.f))/W-.5f;
                        return std::abs(*hit-(edge-lo)/(hi-lo))<.000025f;
                    };
                    rayBody &= exact(bodyHit,firstBody);
                    rayHead &= exact(headHit,firstHead);
                }
                check(occupancy,"rotated sprite sampler matches every native pixel, including recoil offset");
                check(rayBody,"exact swept body ray matches native row/column first pixel in both directions");
                check(rayHead,"exact swept head ray matches native row/column first pixel in both directions");
                bool allDiagonal=true;
                for(int n=0;n<48;++n) {
                    // Independent reference: split parameter space at every
                    // native grid boundary, then query each interval midpoint.
                    const Vec2 a{-.61f, -.49f+float((n*37)%99)/100.f};
                    const Vec2 b{.62f, -.48f+float((n*73+13)%97)/100.f};
                    std::vector<double> breaks{0.,1.};
                    double dx=b.x-a.x,dy=b.y-a.y;
                    for(int i=0;i<=W;++i) {
                        const double u=double(i)/W-.5;
                        const double tx=(u-a.x)/dx,ty=dy!=0?(u-a.y)/dy:-1.;
                        if(tx>0&&tx<1)breaks.push_back(tx);
                        if(ty>0&&ty<1)breaks.push_back(ty);
                    }
                    std::sort(breaks.begin(),breaks.end());
                    std::optional<double> bodyRef,headRef;
                    for(size_t j=0;j+1<breaks.size();++j) {
                        double t=(breaks[j]+breaks[j+1])*.5;
                        int x=int(std::floor((a.x+dx*t+.5)*W)),y=int(std::floor((a.y+dy*t+.5)*W));
                        if(!bodyRef && pose.BodyAt(x,y))bodyRef=breaks[j];
                        if(!headRef && pose.HeadAt(x,y))headRef=breaks[j];
                        if(bodyRef&&headRef)break;
                    }
                    const auto bw=world(b.x,b.y),aw=world(a.x,a.y);
                    const auto bh=BodyIntersection(pose,aw,bw,center,size,aim),hh=HeadIntersection(pose,aw,bw,center,size,aim);
                    auto match=[](auto actual,auto expected){return bool(actual)==bool(expected)&&(!actual||std::abs(*actual-*expected)<.000035);};
                    allDiagonal &= match(bh,bodyRef)&&match(hh,headRef);
                }
                check(allDiagonal,"diagonal swept rays match independently enumerated native-pixel intervals");
            }
        }
        SDL_FreeSurface(body); SDL_FreeSurface(head); SDL_FreeSurface(outline);

        CS2DGame game;
        game.SetMatchMode(MatchMode::BombDefusal);
        if(!game.LoadMap(MapPath(),nullptr,true)) { check(false,"sprite hitbox actual simulation loads map"); return; }
        CS2DMapData open;
        open.mapWidth=open.mapHeight=100; open.tileWidth=open.tileHeight=8;
        game.world_->Build(open); game.visibility_.SetWorld(game.world_.get());
        ResizeBots(game,1);
        auto& player=game.LocalActor(); auto& target=Bot(game,0);
        player.team=Team::CT; target.team=Team::T;
        player.x=300;player.y=300;target.x=400;target.y=400;target.size=19.f;
        target.aimAngle=.77f;target.animState=CS2DGame::AnimState::Shoot;target.animTimer=.06f;
        target.weaponSlot=0;
        const auto& pose=Get(target.AppearanceKey(),0);
        Vec2 extra{}, missed{}, headPoint{}, nearHead{};bool gotExtra=false,gotMiss=false,gotHead=false,gotNear=false;
        const auto localPt=[](int x,int y){return Vec2{(x+.5f)/W-.5f,(y+.5f)/W-.5f};};
        for(int y=0;y<W&&! (gotExtra&&gotMiss&&gotHead&&gotNear);++y) for(int x=0;x<W;++x) {
            const bool old=pose.alpha[(y/8)*Resolution+x/8]>=32;
            if(!gotExtra&&old&&!pose.BodyAt(x,y)) { extra=localPt(x,y);gotExtra=true; }
            if(!gotMiss&&!old&&pose.BodyAt(x,y)&&!pose.HeadAt(x,y)) { missed=localPt(x,y);gotMiss=true; }
            if(!gotHead&&pose.HeadAt(x,y)) { headPoint=localPt(x,y);gotHead=true; }
            if(!gotNear&&pose.BodyAt(x,y)&&!pose.HeadAt(x,y)&&x+1<W&&pose.HeadAt(x+1,y)) { nearHead=localPt(x,y);gotNear=true; }
        }
        check(gotExtra && gotMiss && gotHead && gotNear,"real sprite has old false edges and adjacent body/head pixels");
        auto shot=[&](Vec2 p) {
            target.health=200;target.armor=0;target.helmet=false;target.alive=true;
            game.bullets_.clear();game.view_.hitMarkerTimer_=0;
            const Vec2 w=Transform(p,target.x,target.y,target.size,target.EffectiveAim(),
                                    static_cast<int>(target.animState),target.animTimer);
            game.FireBullet(w.x,w.y,target.aimAngle,WeaponDB::Get(WeaponId::M4A4),player.id,player.team);
            // A sub-pixel game projectile isolates this particular pixel from its neighbours.
            game.bullets_.back().maxDist=target.size/W*.1f;
            game.UpdateBullets(.01f,nullptr);
            return target.health;
        };
        if(gotExtra) check(shot(extra)==200,"actual bullet misses a transparent pixel previously counted by coarse hitbox");
        if(gotMiss) check(shot(missed)<200 && !game.ClientView().HitMarkerHeadshot(),"actual bullet hits a thin opaque body pixel previously missed");
        if(gotHead) check(shot(headPoint)<200 && game.ClientView().HitMarkerHeadshot(),"actual bullet resolves the native head mask edge as headshot");
        if(gotNear) check(shot(nearHead)<200 && !game.ClientView().HitMarkerHeadshot(),"adjacent body pixel is not a headshot");

        Vec2 historicalOnly{},currentOnly{};bool oldFound=false,newFound=false;
        const auto& currentPose=Get(target.AppearanceKey(),2);
        for(int y=0;y<W;++y)for(int x=0;x<W;++x) {
            if(!oldFound&&pose.BodyAt(x,y)&&!currentPose.BodyAt(x,y)) {historicalOnly=localPt(x,y);oldFound=true;}
            if(!newFound&&!pose.BodyAt(x,y)&&currentPose.BodyAt(x,y)) {currentOnly=localPt(x,y);newFound=true;}
        }
        check(oldFound&&newFound,"different equipment silhouettes have both historical-only and current-only pixels");
        target.weaponSlot=2;
        const auto historic=CS2DSimulation::LagActorPose{target.id,target.x,target.y,target.size,target.EffectiveAim(),
            target.collisionAngle,static_cast<int>(target.animState),target.animTimer,target.AppearanceKey(),0};
        game.SetLagCompensation([&](float,std::vector<CS2DSimulation::LagActorPose>& out){out={historic};return true;},1);
        auto historicalShot=[&](Vec2 p) {
            target.health=200;target.armor=0;target.alive=true;
            game.bullets_.clear();
            const auto w=Transform(p,historic.x,historic.y,historic.size,historic.aimAngle,historic.animState,historic.animTimer);
            game.FireBullet(w.x,w.y,historic.aimAngle,WeaponDB::Get(WeaponId::M4A4),player.id,player.team);
            auto& b=game.bullets_.back();b.maxDist=target.size/W*.1f;b.hasLagComp=true;b.lagCompTick=1;
            game.UpdateBullets(.01f,nullptr);
            return target.health;
        };
        if(oldFound)check(historicalShot(historicalOnly)<200 && target.weaponSlot==2,
            "lag compensation uses historical sprite pose, not equipped frame at arrival");
        if(newFound)check(historicalShot(currentOnly)==200 && target.weaponSlot==2,
            "lag compensation rejects current-only silhouette pixel in historical frame");
        game.SetLagCompensation({},0);
    }
