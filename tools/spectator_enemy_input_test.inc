    static void TestTeamOnlySpectatorInput() {
        const auto base=PathUtils::BaseDir();
        const auto directory=std::filesystem::absolute("build-evidence/spectator-teammate-20261227");
        std::filesystem::create_directories(directory);
        PathUtils::SetBaseDir(directory.string());
        SDL_setenv("SDL_AUDIODRIVER","dummy",1);
        SDL_InitSubSystem(SDL_INIT_VIDEO);
        {
            Engine engine;
            engine.window=SDL_CreateWindow("Team-only spectator acceptance",0,0,1280,720,SDL_WINDOW_HIDDEN);
            engine.renderer=SDL_CreateRenderer(engine.window,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_TARGETTEXTURE);
            check(engine.renderer!=nullptr,"teammate spectator actual Engine renderer initializes");
            if(!engine.renderer){PathUtils::SetBaseDir(base);return;}
            engine.imGuiUI->Initialize(engine.window,engine.renderer);
            ImGui::GetIO().IniFilename=nullptr;
            engine.weaponIconCache_->Initialize(engine.renderer);
            engine.gameUI->SetWeaponIconCache(engine.weaponIconCache_.get());
            engine.cs2dRenderer->Initialize(engine.renderer,"assets/cs2d/maps",1920,1080);
            const bool started=engine.StartMatchWithMap(MatchMode::BombDefusal,"assets/cs2d/maps/dust_2.tmj",Team::CT);
            check(started,"normal offline map entry");
            if(!started){PathUtils::SetBaseDir(base);return;}
            engine.transitionKind_=Engine::TransitionKind::None;
            engine.currentState=PLAYING;engine.lastRenderedState_=PLAYING;
            engine.ResizeLogicalViewport(1280,720);
            auto& game=*engine.cs2dGame;
            CS2DGameTestAccess::SetupEnemySpectatorFixture(game,Team::CT);
            auto mouse=[&](Uint8 button,bool down){
                SDL_Event focus{};focus.type=SDL_WINDOWEVENT;focus.window.event=SDL_WINDOWEVENT_FOCUS_GAINED;
                SDL_PushEvent(&focus);
                ImGui::GetCurrentContext()->HoveredId=123;
                SDL_Event e{};e.type=down?SDL_MOUSEBUTTONDOWN:SDL_MOUSEBUTTONUP;e.button.button=button;
                SDL_PushEvent(&e);engine.HandleInput();
                ImGui::GetCurrentContext()->HoveredId=0;
            };
            auto click=[&](Uint8 button){mouse(button,true);mouse(button,false);};
            check(game.GetSpectatedPlayer() && game.GetSpectatedPlayer()->name=="Ally-A","real Engine follows teammate");
            click(SDL_BUTTON_LEFT);
            check(engine.inputManager->gameplayContext && game.GetSpectatedPlayer() &&
                  game.GetSpectatedPlayer()->name=="Ally-B","left click cycles eligible teammate despite passive HUD hover");
            bool safe=true;
            for(auto button:{SDL_BUTTON_LEFT,SDL_BUTTON_RIGHT})for(int i=0;i<10;++i){
                click(button);
                safe &= game.GetSpectatedPlayer() && game.GetSpectatedPlayer()->team==Team::CT;
            }
            check(safe,"actual SDL input never selects T during CT offline spectator");
            game.SpectatorToggle();
            engine.cs2dRenderer->SetFrameDelta(1.f/60.f);
            game.PrepareCamera(engine.logicalW_,engine.logicalH_,1.f);engine.Render();
            check(game.GetSpectateMode()==CS2DGame::SpectateMode::Free,"actual renderer keeps restricted manual free camera");
            auto* scene=engine.sceneTex_[1-engine.sceneWrite_];
            int w=0,h=0;
            if(scene)SDL_QueryTexture(scene,nullptr,nullptr,&w,&h);
            check(scene && w>0 && h>0,"real teammate-view scene rendered");
            if(scene && w>0 && h>0) {
                auto* previous=SDL_GetRenderTarget(engine.renderer);
                SDL_SetRenderTarget(engine.renderer,scene);
                SDL_Surface* image=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
                const bool saved=image && SDL_RenderReadPixels(engine.renderer,nullptr,SDL_PIXELFORMAT_RGBA32,image->pixels,image->pitch)==0 &&
                    IMG_SavePNG(image,(directory/"restricted-free-view.png").string().c_str())==0;
                check(saved,"restricted free-view screenshot captured");
                if(image)SDL_FreeSurface(image);
                SDL_SetRenderTarget(engine.renderer,previous);
            }
            CS2DGameTestAccess::SetupEnemySpectatorFixture(game,Team::T,true,false);
            for(int i=0;i<6;++i)click(SDL_BUTTON_RIGHT);
            check(game.GetSpectateMode()==CS2DGame::SpectateMode::Free && !game.GetSpectatedPlayer(),
                  "actual Engine with no living team never follows CT");
            CS2DGameTestAccess::SetupEnemySpectatorFixture(game,Team::T,true,true);
            click(SDL_BUTTON_LEFT);click(SDL_BUTTON_RIGHT);
            check(game.GetSpectateMode()==CS2DGame::SpectateMode::Bomb && !game.GetSpectatedPlayer(),
                  "actual Engine does not escape objective camera to the enemy");
        }
        PathUtils::SetBaseDir(base);
    }
