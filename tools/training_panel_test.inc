    static void TestPracticeBotTargets() {
        using Drill = CS2DSimulation::Drill;
        for (const auto& map : kMapCatalog) {
            CS2DGame game;
            game.SetRngSeed(941);
            game.SetMatchMode(MatchMode::Practice);
            if (!game.LoadMap(PathUtils::ResolveAppPath(map.tmj),nullptr,true)) {
                check(false,"training BOT map loads"); continue;
            }
            check(game.GetBotCount()==0,"empty pure practice sim remains supported");
            for(int i=0;i<3;++i) check(game.AddPracticeBotNearby(),map.id);
            const auto targets=game.PracticeData().bots;
            check(targets.size()==3 && game.GetBotCount()==3,"three real passive targets spawn");
            if(targets.size()!=3) continue;
            for(const auto& target:targets) {
                const auto* bot=game.FindActor(target.id);
                check(bot && bot->IsBot() && bot->alive && bot->team!=game.LocalActor().team &&
                      game.CanPlaceActorAt(*bot,bot->x,bot->y),"practice target uses real actor collision and opposite sprite");
            }
            const int hp=game.LocalActor().health;
            for(int f=0;f<45;++f) game.StepActors(1.f/60.f,{});
            bool passive=game.LocalActor().health==hp;
            for(const auto& t:targets) {
                const auto* bot=game.FindActor(t.id);
                passive &= bot && bot->x==t.anchor.x && bot->y==t.anchor.y && bot->shootAnimTimer==0;
            }
            check(passive,"fixed BOTs stand still and never shoot player");
            check(!game.AddPracticeBotAt({-50,-10}),"out-of-map aim placement rejected");
            check(game.SetPracticeBotsMoving(true),"moving BOT setting enabled");
            bool moved=false,safe=true;
            for(int f=0;f<100;++f) {
                game.StepActors(1.f/60.f,{});
                for(const auto& t:targets) if(const auto* bot=game.FindActor(t.id)) {
                    moved |= std::hypot(bot->x-t.anchor.x,bot->y-t.anchor.y)>3.f;
                    safe &= game.CanPlaceActorAt(*bot,bot->x,bot->y);
                }
            }
            check(moved && safe,"moving practice targets animate without crossing map collision");
            game.SetPracticeBotsMoving(false);
            const auto victimId=targets.front().id;
            auto* victim=game.FindActor(victimId);
            const auto drops=game.GetDrops().size();
            check(victim && game.ApplyDamage(*victim,1000,1.f),"practice target receives simulated damage");
            if(victim) game.CS2DSimulation::OnCombatantKilled(*victim,&game.LocalActor(),WeaponId::M4A4);
            check(victim && !victim->alive && !game.GetKillFeed().empty() && game.GetDrops().size()==drops &&
                  game.LocalActor().kills==1,"target death feeds practice feedback without weapon drops");
            for(int f=0;f<100;++f) game.StepActors(1.f/60.f,{});
            check(victim && victim->alive && victim->health==100 && victim->x==targets.front().anchor.x &&
                  victim->y==targets.front().anchor.y,"target automatically respawns at its stored anchor");
            check(game.RemovePracticeBot(targets.back().id) && game.GetBotCount()==2,"delete target releases actor slot");
            check(game.MovePracticeBot(victimId,targets.back().anchor),"selected target can be repositioned");
            check(game.FindActor(victimId)->x==targets.back().anchor.x &&
                  game.FindActor(victimId)->y==targets.back().anchor.y,"repositioned target uses requested anchor");
            const auto& p=game.LocalActor();
            const float x=p.x,y=p.y;
            check(game.PracticeCommand(Drill::Range) && game.GetBotCount()==0 &&
                  game.PracticeData().bots.size()==2,"paper range suspends run-map targets");
            check(game.PracticeCommand(Drill::Range) && game.GetBotCount()==2 &&
                  game.LocalActor().x==x && game.LocalActor().y==y,"paper range exit restores run-map targets and player");
            auto& player=game.LocalActor();
            player.SetSlotWeapon(0,WeaponId::M4A4);
            player.weaponSlot=0; player.LoadAmmoFromSlot();
            player.ammo=1;
            check(game.SetPracticeInfiniteAmmo(true) && player.ammo==player.maxAmmo,"infinite ammo refills current magazine");
            const auto ammo=player.ammo;
            player.shootCooldown=0; player.prevMouseDown=false;
            game.CS2DSimulation::UpdatePlayerShooting(player,1.f/60,true,player.x+100,player.y);
            check(player.ammo==ammo,"infinite ammo fires without consuming magazine");
            game.SetPracticeInfiniteAmmo(false);
            player.shootCooldown=0; player.prevMouseDown=false;
            game.CS2DSimulation::UpdatePlayerShooting(player,1.f/60,true,player.x+100,player.y);
            check(player.ammo==ammo-1,"normal ammunition consumption restored");
            check(!game.ApplyDamage(player,1000,1.f) && player.health==hp,"practice player stays invulnerable");
            check(game.ResetPractice() && game.PracticeData().bots.empty() && game.GetBotCount()==0 &&
                  !game.PracticeData().infiniteAmmo && !game.PracticeData().botsMoving,"reset clears BOTs and setting overrides");
            // Stop after the ninth target and do not allocate outside the actor-slot contract.
            for(int i=0;i<CS2DSimulation::MaxPracticeBots;++i) game.AddPracticeBotNearby();
            check(game.GetBotCount()<=CS2DSimulation::MaxPracticeBots &&
                  game.GetActors().size()<=kMaxActors && !game.AddPracticeBotAt({-1,-1}),"practice target count stays within safe actor capacity");
        }
        CS2DGame match;
        match.SetMatchMode(MatchMode::BombDefusal);
        if(match.LoadMap(MapPath(),nullptr,true)) {
            const int before=match.GetBotCount();
            check(!match.AddPracticeBotNearby() && !match.SetPracticeInfiniteAmmo(true) &&
                  !match.SetPracticeBotsMoving(true) && !match.ResetPractice() && match.GetBotCount()==before,
                  "practice controls cannot mutate competitive matches");
        }
    }
