    static void TestWeaponDamageAudit() {
        using namespace BodyGeometry;
        CS2DGame game;
        game.SetMatchMode(MatchMode::BombDefusal);
        if (!game.LoadMap(MapPath(), nullptr, true)) { check(false,"damage audit loads map"); return; }
        CS2DMapData open;
        open.mapWidth=open.mapHeight=400; open.tileWidth=open.tileHeight=8;
        game.world_->Build(open);
        game.visibility_.SetWorld(game.world_.get());
        ResizeBots(game,1);
        auto& shooter=game.LocalActor();
        auto& target=Bot(game,0);
        shooter.team=Team::CT; target.team=Team::T;
        shooter.x=500; shooter.y=500; target.x=target.y=2500;
        target.size=19.f; target.aimAngle=0.f; target.animState=CS2DGame::AnimState::Idle;
        target.weaponSlot=0;
        const auto& pose=Get(target.AppearanceKey(),game.ActorPoseSlot(target));
        const auto world=[&](Vec2 p){return Transform(p,target.x,target.y,target.size,target.EffectiveAim(),
            static_cast<int>(target.animState),target.animTimer);};
        const Vec2 center=world({0,0});
        const Vec2 head=world(pose.headCenter);
        const auto body=std::find_if(pose.samples.begin(),pose.samples.end(),[&](Vec2 p){
            const auto pt=world(p);
            return !HeadIntersection(pose,{pt.x-target.size,pt.y},{pt.x+target.size,pt.y},
                                      center,target.size,target.EffectiveAim()) &&
                    BodyIntersection(pose,pt,pt,center,target.size,target.EffectiveAim()).has_value();
        });
        check(body!=pose.samples.end(),"damage audit locates a native silhouette body ray separate from head");
        if(body==pose.samples.end())return;
        const Vec2 bodyPoint=world(*body);
        const auto expectedArmor=[](int raw,float pen,int armor){
            const int through=armor>0 ? int(std::lround(raw*pen)) : raw;
            const int absorbed=std::min(raw-through,2*armor);
            return std::pair<int,int>{raw-absorbed,(absorbed+1)/2};
        };
        int firearms=0;
        for(int id=int(WeaponId::Glock18);id<=int(WeaponId::Negev);++id) {
            const auto weapon=static_cast<WeaponId>(id);
            const auto& def=WeaponDB::Get(weapon);
            const bool supportsHead=weapon!=WeaponId::Zeus;
            ++firearms;
            check(def.id==weapon && def.damage>0 && def.armorPenetration>0 && def.armorPenetration<=1 &&
                def.rangeModifier>0 && def.rangeModifier<=1 && (def.headshotMultiplier>1)==supportsHead,
                (std::string(def.name)+" profile has valid game data").c_str());
            for (const bool aimHead:{false,true}) {
                const auto pt=aimHead?head:bodyPoint;
                const bool isHead=aimHead&&supportsHead;
                int lastRaw=100000;
                for(float fraction:{0.f,.25f,.55f,.85f}) {
                    const float range=def.range*fraction;
                    const Vec2 from{pt.x-range,pt.y};
                    const auto first=BodyIntersection(pose,from,pt,center,target.size,target.EffectiveAim());
                    check(first.has_value(),(std::string(def.name)+" ray intersects real silhouette").c_str());
                    if(!first)continue;
                    const float impactDistance=range*(*first);
                    const int raw=std::max(1,int(def.damage*(isHead?def.headshotMultiplier:1.f)*
                        std::pow(def.rangeModifier,impactDistance/500.f)));
                    check(raw<=lastRaw,(std::string(def.name)+" damage does not increase with distance").c_str());
                    lastRaw=raw;
                    for(const auto protection: {std::pair<int,bool>{0,false},{100,false},{100,true},{1,true}}) {
                        target.health=1000;target.armor=protection.first;target.helmet=protection.second;target.alive=true;
                        game.bullets_.clear();game.view_.hitMarkerTimer_=0;
                        game.FireBullet(from.x,from.y,0.f,def,shooter.id,shooter.team);
                        game.UpdateBullets((range+target.size+1)/def.bulletSpeed,nullptr);
                        const auto expected=expectedArmor(raw,def.armorPenetration,
                            isHead&&!protection.second?0:protection.first);
                        const std::string context=std::string(def.name)+(aimHead?" head ray":" body ray")+
                            " range "+std::to_string(int(range))+" armor "+std::to_string(protection.first)+
                            (protection.second?" helmet":" vest");
                        check(target.health==1000-expected.first && target.armor==protection.first-expected.second,
                            (context+" actual health and armor loss").c_str());
                        if(target.health!=1000-expected.first || target.armor!=protection.first-expected.second)
                            std::printf("  observed hpLoss=%d armorLoss=%d expected=%d/%d raw=%d traveled=%.5f\n",
                                1000-target.health,protection.first-target.armor,expected.first,expected.second,raw,impactDistance);
                        check(game.ClientView().HitMarkerHeadshot()==isHead &&
                            game.GetHitMarkerTimer()>0,(context+" correct hit classification").c_str());
                    }
                }
            }
        }
        check(firearms==34,"all 33 firearms plus the Zeus game item exercised");
        const auto damage=[&](WeaponId id,float distance,bool headshot,int armor){
            const auto& def=WeaponDB::Get(id);
            const auto amount=WeaponDB::ResolveProjectileDamage(id,int(def.damage),distance,headshot);
            return CS2DGame::ResolveArmorDamage(amount.amount,amount.armorPenetration,armor).healthDamage;
        };
        check(damage(WeaponId::USP_S,0,false,0)==35 && damage(WeaponId::USP_S,0,false,100)==18,
              "USP point-blank body is 35 unarmored and 18 armored");
        check(damage(WeaponId::USP_S,0,true,0)==140 && damage(WeaponId::USP_S,0,true,100)==71,
              "USP point-blank head is 140 without helmet and 71 with helmet");
        check(damage(WeaponId::USP_S,500,false,0)==31 && damage(WeaponId::USP_S,500,true,0)==127,
              "USP body and head share identical 500px retention");
        check(damage(WeaponId::Glock18,0,true,0)==120 && damage(WeaponId::P250,0,false,0)==38 &&
            damage(WeaponId::Deagle,0,false,0)==53,"pistol table no longer mixes separate damage revisions");
        check(damage(WeaponId::AK47,1000,true,100)>=100 && damage(WeaponId::M4A4,0,true,100)<100 &&
              damage(WeaponId::M4A1S,0,true,100)<100,"rifle headshot balance is preserved");
        check(damage(WeaponId::AWP,1000,false,100)>=100 && damage(WeaponId::SSG08,0,false,0)<100 &&
              damage(WeaponId::SSG08,1000,true,100)>=100,"AWP and SSG roles remain distinct");
        check(damage(WeaponId::Zeus,100,false,100)==255,"Zeus ignores armor, does not multiply head damage");
        check(damage(WeaponId::Nova,500,false,0)<damage(WeaponId::Nova,0,false,0) &&
              damage(WeaponId::MAG7,500,false,0)<damage(WeaponId::MAG7,0,false,0),
              "shotgun per-pellet body damage falls off at distance");
        check(WeaponDB::Get(WeaponId::GrenadeHE).damage==78 &&
            WeaponDB::ArmorPen(WeaponId::GrenadeHE)==.5f,"HE table matches existing 78-damage gameplay tuning");
        // Armor monotonicity and depletion: odd absorbed damage must not be double-rounded.
        for(int amount=1;amount<=350;++amount) {
            bool consistent=true;
            for(float pen:{0.f,.47f,.505f,.70f,.932f,1.f}) {
                int previous=amount;
                for(int armor=0;armor<=100;++armor) {
                    const auto actual=CS2DGame::ResolveArmorDamage(amount,pen,armor);
                    const auto expected=expectedArmor(amount,pen,armor);
                    consistent&=actual.healthDamage==expected.first && actual.armorLoss==expected.second &&
                        actual.healthDamage<=previous && actual.armorLoss<=armor;
                    previous=actual.healthDamage;
                }
            }
            check(consistent,"finite armor absorbs at most two damage per point, monotonically");
        }
    }
