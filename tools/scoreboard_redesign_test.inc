// Rendering and responsive geometry checks for the real score/report surfaces.
static void TestScoreboardRedesign() {
    const std::filesystem::path dir="build-evidence/scoreboard-redesign-20261227";
    std::filesystem::create_directories(dir);
    SDL_InitSubSystem(SDL_INIT_VIDEO);
    for(const auto dimensions:{SDL_Point{1280,720},SDL_Point{1920,1080},SDL_Point{1024,768}}) {
        const int width=dimensions.x,height=dimensions.y;
        SDL_Window* window=SDL_CreateWindow("Match panel review",0,0,width,height,SDL_WINDOW_HIDDEN);
        SDL_Surface* surface=SDL_CreateRGBSurfaceWithFormat(0,width,height,32,SDL_PIXELFORMAT_RGBA32);
        SDL_Renderer* output=surface?SDL_CreateSoftwareRenderer(surface):nullptr;
        check(window&&output,"match panel review initializes");
        if(window&&output) {
            ImGuiUI ui;
            ui.Initialize(window,output);
            ImGui::GetIO().IniFilename=nullptr;
            ui.SetUiScale(std::min(width/1920.f,height/1080.f));
            GameUI gui;
            gui.SetImGuiUI(&ui);
            CS2DRenderer renderer;
            renderer.Initialize(output,"assets/cs2d/maps",width,height);
            CS2DGame game;
            game.SetMatchMode(MatchMode::BombDefusal);
            check(game.LoadMap(MapPath(),&renderer,true),"scoreboard review loads game map");
            CS2DOverlay overlay;
            GameUI::InGameCtx live;
            live.playerTeam=Team::CT; live.mapName="沙漠 II"; live.scoreT=7;live.scoreCT=11;
            live.roundNumber=19;live.roundRemainingSec=43;live.objective=1;
            live.aliveT=3;live.aliveCT=4;live.showScoreboard=true;live.kills=18;live.deaths=8;
            live.dmPersonalBest=5;
            const char* names[]={"银翼","长风","青锋","微光","星河","你","森林","山海","猎鹰","寒霜"};
            for(int i=0;i<10;++i) {
                GameUI::InGameCtx::ScoreRowView row;
                row.name=names[i];row.team=i<5?1:2;row.kills=23-i;row.deaths=i+5;row.money=3400+i*400;
                row.isPlayer=i==5;row.isBot=i!=5&&i!=2;row.alive=i!=1&&i!=4&&i!=7;
                if(!row.isBot)row.pingMs=i==2?120:18;
                live.scoreRows.push_back(row);
            }
            GameUI::MatchEndCtx result;
            result.playerTeam=2;result.playerTeamKnown=true;result.mapName=live.mapName;result.scoreT=7;
            result.scoreCT=13;result.winner=2;result.roundCount=20;result.rows=live.scoreRows;
            for(const std::string scene:{"live-team","live-ffa","result-team","result-ffa"}) {
                const bool ffa=scene.find("ffa")!=std::string::npos;
                const bool end=scene.find("result")!=std::string::npos;
                live.playerTeam=ffa?Team::None:Team::CT;
                result.deathmatch=ffa;
                overlay.showScoreboard=!end;
                for(int i=0;i<3;++i) {
                    SDL_SetRenderDrawColor(output,28,35,40,255);SDL_RenderClear(output);
                    game.Render(width,height);
                    if(!end)overlay.Render(&renderer,&game,width,height);
                    ui.BeginFrame();ImGui::GetIO().DeltaTime=.05f;
                    if(end)gui.DrawMatchEnd(result,{});
                    else gui.DrawInGame(live,&ui);
                    ui.EndFrame();SDL_RenderPresent(output);
                }
                const auto* panel=ImGui::FindWindowByName(end?"##matchEnd":"##Scoreboard");
                check(panel&&panel->WasActive&&panel->Size.x>0&&panel->Size.y>0,"score/report panel is drawn");
                if(panel) {
                    check(panel->Pos.x>=0&&panel->Pos.y>=0&&panel->Pos.x+panel->Size.x<=width+.1f&&
                          panel->Pos.y+panel->Size.y<=height+.1f,"score/report remains inside viewport");
                    if(!end)check(panel->Pos.x>ScoreboardMapSize(width,height)+16.f*height/1080,
                                  "scoreboard stays separated from Tab minimap");
                }
                const auto path=dir/(scene+"-"+std::to_string(width)+"x"+std::to_string(height)+".png");
                check(IMG_SavePNG(surface,path.string().c_str())==0,"score/report game-render screenshot saved");
            }
        }
        SDL_DestroyRenderer(output);SDL_FreeSurface(surface);SDL_DestroyWindow(window);
    }
}

