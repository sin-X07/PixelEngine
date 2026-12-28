// Included within CS2DGameTestAccess by buy_scope_test.cpp.
static void TestDeathmatchFeedback() {
    CS2DGame game;
    game.SetMatchMode(MatchMode::DeathMatch);
    if (!game.LoadMap(MapPath(),nullptr,true)) {check(false,"deathmatch feedback fixture");return;}
    auto& me=game.LocalActor();
    auto& actors=game.GetActors();
    if (actors.size()<5) {check(false,"deathmatch actors available");return;}
    auto purchased=[&](const auto& bot) {
        const auto gun=bot.weapons[0];
        return bot.alive && gun!=WeaponId::None && bot.weaponSlot==0 &&
               WeaponDB::IsWeaponInLoadout(game.LoadoutForTeam(bot.team),gun) &&
               bot.equipment[0].buyer==bot.id && bot.equipment[0].paid==WeaponDB::Get(gun).price &&
               bot.ammo==WeaponDB::Get(gun).magazine;
    };
    for(const auto& actor:actors)
        if(actor.IsBot()) check(purchased(actor),"Deathmatch bot buys and equips a legal primary at spawn");
    const auto previous=actors[1].equipment[0].id;
    actors[1].alive=false;
    actors[1].respawnTimer=.001f;
    game.UpdateMultiActor(.01f,{},nullptr);
    check(purchased(actors[1]) && actors[1].equipment[0].id!=previous,
          "Independent deathmatch respawn issues a new weapon receipt");
    CS2DSimulation::DroppedItem item;
    item.x=item.y=-500;
    item.id=WeaponId::Glock18;
    item.life=.04f;
    game.drops_={item};
    item.id=WeaponId::None;
    item.defuseKit=true;
    game.drops_.push_back(item);
    game.UpdateMultiActor(.02f,{},nullptr);
    check(game.GetDrops().size()==2,"Unexpired gear remains available");
    game.UpdateMultiActor(.03f,{},nullptr);
    check(game.GetDrops().empty(),"Expired guns and kits disappear in deathmatch");
    auto& view=game.ClientView();
    const auto& streak=view.GetDeathmatchStreak();
    check(streak.best==0 && streak.current==0,"new deathmatch resets streak");
    game.OnCombatantKilled(actors[1],nullptr,&me,WeaponId::AK47);
    check(streak.current==1 && streak.best==1 && streak.feedbackRemaining==0,"first kill starts streak without multi-kill flash");
    game.OnCombatantKilled(actors[2],nullptr,&me,WeaponId::AK47);
    check(streak.current==2 && streak.best==2 && streak.feedbackRemaining>0,"second kill starts consecutive-kill feedback");
    SimEvent duplicate{};
    duplicate.type=SimEventType::KillFeed;
    duplicate.actorId=me.id; duplicate.targetId=actors[2].id;
    duplicate.killEventId=game.GetKillFeed().front().id;
    view.ConsumeEvents({duplicate},game,nullptr);
    check(streak.current==2,"replayed network kill event does not double-count");
    view.BeginTick(CS2DClientView::DeathmatchStreakSeconds+.1f,game,nullptr);
    check(streak.current==2 && streak.feedbackRemaining==0,"timed feedback expires but streak stays");
    game.OnCombatantKilled(actors[3],nullptr,&actors[4],WeaponId::AK47);
    check(streak.current==2 && streak.best==2,"other players do not affect the local streak");
    game.OnCombatantKilled(me,nullptr,nullptr,WeaponId::None);
    check(streak.current==0 && streak.best==2 && streak.feedbackRemaining==0,"environmental death ends only current streak");
    game.OnCombatantKilled(actors[4],nullptr,&me,WeaponId::GrenadeHE);
    check(streak.current==0 && streak.best==2,"posthumous kill is not a streak kill");
    game.SpawnPlayer(me);
    game.SpawnPlayer(actors[1]);
    game.OnCombatantKilled(actors[1],nullptr,&me,WeaponId::AK47);
    check(streak.current==1 && streak.best==2,"respawn starts a new life streak");
    game.Reset();
    check(streak.current==0 && streak.best==0,"match restart clears session record");
    game.SetMatchMode(MatchMode::BombDefusal);
    game.Reset();
    game.drops_={item};
    game.UpdateMultiActor(.05f,{},nullptr);
    check(game.GetDrops().size()==1,"Round-based drops persist until round cleanup");
    const ActorId mine=game.GetLocalActorId();
    duplicate.actorId=mine; duplicate.targetId=mine==0?1:0; ++duplicate.killEventId;
    view.ConsumeEvents({duplicate},game,nullptr);
    check(streak.current==0 && streak.best==0,"bomb presentation does not track deathmatch streak");

    // Old records migrate without losing their existing badges; improved
    // records persist immediately independent of finished match history.
    const auto path=std::filesystem::absolute("dm-best-test-"+std::to_string(SDL_GetPerformanceCounter())+".txt");
    {std::ofstream old(path); old << "v1 4 22 250 1 0 1\n";}
    MatchHistory::PersonalBest best;
    best.Load(path.u8string());
    check(best.shortKills==4 && best.longKills==22 && best.bestDamage==250 && best.defuse &&
          !best.clutch && best.lineup && best.deathmatchStreak==0,"v1 personal-best file migrates without losing values");
    check(best.UpdateDeathmatchStreak(3) && !best.UpdateDeathmatchStreak(2) &&
          !best.UpdateDeathmatchStreak(3),"personal best only increases");
    best.Save(path.u8string());
    MatchHistory::PersonalBest loaded; loaded.Load(path.u8string());
    check(loaded.deathmatchStreak==3 && loaded.shortKills==4 && loaded.lineup && loaded.bestDamage==250,
          "v2 personal-best file persists the streak and old records");
    std::filesystem::remove(path);
}
