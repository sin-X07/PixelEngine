    static void TestPracticeControlsPanel() {
        const auto previousBase=PathUtils::BaseDir();
        const auto directory=std::filesystem::absolute("build-evidence/training-panel");
        std::filesystem::create_directories(directory);
        PathUtils::SetBaseDir(directory.string());
        SDL_setenv("SDL_AUDIODRIVER","dummy",1);
        {
            Engine engine;
            const bool ready=engine.Initialize("practice controls acceptance",1280,720,false,false,1,false);
            check(ready,"practice controls production Engine initializes");
            if(ready) {
                ImGui::GetIO().IniFilename=nullptr;
                engine.coachOverride_=0;
                engine.sideChoicePending_=false;
                engine.sidePopupOpen_=false;
                engine.StartMatchWithMap(MatchMode::Practice,kMapCatalog[0].tmj,Team::CT);
                engine.currentState=PAUSED;
                engine.lastRenderedState_=PAUSED;
                engine.transitionKind_=Engine::TransitionKind::None;
                engine.Render();
                check(engine.cs2dGame->GetBotCount()==3,"real run-map entry initializes three passive BOTs");
                const auto* panel=ImGui::FindWindowByName("训练控制##practice_controls");
                const auto* vp=ImGui::GetMainViewport();
                check(panel && panel->Active && panel->DrawList->VtxBuffer.Size>100 &&
                      panel->Pos.x>=vp->WorkPos.x && panel->Pos.y>=vp->WorkPos.y &&
                      panel->Pos.x+panel->Size.x<=vp->WorkPos.x+vp->WorkSize.x+1 &&
                      panel->Pos.y+panel->Size.y<=vp->WorkPos.y+vp->WorkSize.y+1,
                      "pause menu displays training controls in actual rendered viewport");
                SDL_Texture* scene=engine.sceneTex_[1-engine.sceneWrite_];
                int w=0,h=0;
                bool ok=scene && SDL_QueryTexture(scene,nullptr,nullptr,&w,&h)==0;
                SDL_Surface* pixels=ok?SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32):nullptr;
                ok=pixels && SDL_SetRenderTarget(engine.renderer,scene)==0 &&
                    SDL_RenderReadPixels(engine.renderer,nullptr,SDL_PIXELFORMAT_RGBA32,pixels->pixels,pixels->pitch)==0 &&
                    IMG_SavePNG(pixels,(directory/"training-controls.png").string().c_str())==0;
                check(ok,"real training panel screenshot captured");
                if(pixels) SDL_FreeSurface(pixels);
                SDL_SetRenderTarget(engine.renderer,nullptr);
                engine.currentState=PLAYING;
                engine.lastRenderedState_=PLAYING;
                engine.Render();
                panel=ImGui::FindWindowByName("训练控制##practice_controls");
                check(panel && !panel->Active,"training control panel closes on resume and cannot intercept normal inputs");
                engine.Clean();
            }
        }
        PathUtils::SetBaseDir(previousBase);
    }
