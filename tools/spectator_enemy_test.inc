    static void SetupEnemySpectatorFixture(CS2DGame& game, Team localTeam, bool noTeammates=false, bool objective=false) {
        ClearBots(game);
        auto& local=game.actors_[0];
        local.team=localTeam;local.alive=false;local.health=0;
        local.x=500;local.y=600;
        const auto add=[&](Team team,int x,const char* name,bool alive=true,bool visible=true) {
            CS2DGame::Player a;
            a.team=team;a.x=float(x);a.y=600;a.aimAngle=3.14159265f;
            a.name=name;a.alive=alive;a.netVisible=visible;
            a.health=alive?75:0;a.armor=alive?45:0;
            AddBot(game,a);
        };
        const Team enemy=localTeam==Team::CT?Team::T:Team::CT;
        add(localTeam,700,"Ally-A",!noTeammates);
        add(localTeam,900,"Ally-B",!noTeammates);
        add(enemy,1300,"Enemy-A");
        add(enemy,1600,"Enemy-B");
        add(localTeam,1900,"Hidden ally",!noTeammates,false);
        add(localTeam,2100,"Dead ally",false);
        game.contactsT_.clear();game.contactsCT_.clear();
        game.bombCarrier_=kInvalidActorId;game.bombDropped_=false;
        game.bombPlanted_=objective;
        game.bombX_=1000;game.bombY_=650;
        game.view_.deathPresentation_={};
        game.SpectatorEnd();
        game.UpdateSpectatorState();
    }

    static void TestTeamOnlySpectatorState() {
        using Mode=CS2DGame::SpectateMode;
        CS2DGame game;
        game.SetMatchMode(MatchMode::BombDefusal);
        if(!game.LoadMap(MapPath(),nullptr,true)) {check(false,"teammate spectator map loads");return;}
        for(MatchMode mode:{MatchMode::BombDefusal,MatchMode::TeamElimination}) {
            game.SetMatchMode(mode);
            for(Team team:{Team::CT,Team::T}) {
                SetupEnemySpectatorFixture(game,team);
                check(game.GetSpectatedPlayer() && game.GetSpectatedPlayer()->team==team,"initial follow is own living team");
                bool legal=true, visitedA=false,visitedB=false;
                for(int direction:{1,-1})for(int i=0;i<16;++i) {
                    game.SpectatorCycle(direction);
                    const auto* p=game.GetSpectatedPlayer();
                    legal &= p && p->team==team && (p->id==1 || p->id==2);
                    visitedA |= p && p->id==1;visitedB |= p && p->id==2;
                }
                check(legal&&visitedA&&visitedB,"both cycle directions wrap exclusively through living visible teammates");
                game.view_.specTarget_=3; // stale/injected opposing target must never be observed
                check(!game.GetSpectatedPlayer() && !game.TakeOverSpectatedBot(),"injected enemy ID cannot provide view or takeover");
                game.UpdateSpectatorState();
                check(game.GetSpectatedPlayer() && game.GetSpectatedPlayer()->team==team,"stale enemy target is corrected to a teammate");
                game.SpectatorToggle();
                check(game.GetSpectateMode()==Mode::Free && !game.GetSpectatedPlayer(),"manual free camera remains available");
                VisibilityQuery::Observer observers[VisibilityQuery::kMaxObservers];
                const auto count=game.CollectFreeSpectateObservers(observers,VisibilityQuery::kMaxObservers);
                check(count==2 && observers[0].x==700 && observers[1].x==900,
                      "free spectator vision union contains only the two living visible teammates");
                game.SpectatorMoveFree(1,0,5.f);
                check(game.ListenerX()==900 && game.ListenerY()==600 &&
                      game.view_.specFreeX_!=game.ListenerX(),"free camera cannot move listening position off real teammates");
                const auto dots=CS2DOverlay::CollectRadarDots(game);
                check(std::none_of(dots.begin(),dots.end(),[](const auto& d){return d.x==1300||d.x==1600;}),
                    "free spectator radar does not expose unobserved opponents");
                game.SpectatorCycle(1);
                check(game.GetSpectatedPlayer() && game.GetSpectatedPlayer()->team==team,"mouse from free camera selects only own team");
                // With every teammate dead, no enemy is used as a fallback.
                SetupEnemySpectatorFixture(game,team,true,false);
                check(game.GetSpectateMode()==Mode::Free && !game.GetSpectatedPlayer(),"no living teammates gives free camera, not enemy follow");
                const auto empty=game.CollectFreeSpectateObservers(observers,VisibilityQuery::kMaxObservers);
                check(empty==0 && game.visibility_.ComputeVisibilityUnion(observers,empty,1300,600)==0,
                      "no living teammates grants no live vision, including from the corpse");
                game.SpectatorCycle(1);game.SpectatorCycle(-1);game.SpectatorToggle();
                check(!game.GetSpectatedPlayer() && game.GetSpectateMode()==Mode::Free,
                      "cycling and toggling after team elimination never reveals enemies");
                if(mode==MatchMode::BombDefusal) {
                    SetupEnemySpectatorFixture(game,team,true,true);
                    check(game.GetSpectateMode()==Mode::Bomb,"C4 stays the objective camera if own team is eliminated");
                    game.SpectatorCycle(1);game.SpectatorCycle(-1);game.SpectatorToggle();
                    check(game.GetSpectateMode()==Mode::Bomb&&!game.GetSpectatedPlayer(),
                          "active bomb camera cannot switch to enemies");
                    game.bombPlanted_=false;game.UpdateSpectatorState();
                    check(game.GetSpectateMode()==Mode::Bomb && game.ListenerX()==1000,
                          "existing C4 result camera is retained until new round");
                }
                game.actors_[0].alive=true;game.UpdateSpectatorState();
                check(game.GetSpectateMode()==Mode::None&&!game.IsSpectating(),"respawn clears spectator mode");
            }
        }
        game.SetMatchMode(MatchMode::DeathMatch);
        game.actors_[0].alive=false;game.SpectatorBegin();
        check(!game.IsSpectating(),"deathmatch remains independent waiting-for-respawn");
    }
