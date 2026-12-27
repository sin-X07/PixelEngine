    static void TestLoadingPolish() {
        using MatchLoading::Step;
        check(MatchLoading::Total == 6 && MatchLoading::Completed(Step::Prepare) == 0 &&
              MatchLoading::Completed(Step::Complete) == 6, "loading counts six genuine work milestones");
        check(MatchLoading::ZoomBackdropDarkness(0.f) == 0.f &&
              MatchLoading::ZoomPreviewDarkness(.5f) == 0.f &&
              MatchLoading::ZoomPreviewDarkness(1.f) == 1.f &&
              MatchLoading::RevealDarkness(0.f) == 1.f &&
              MatchLoading::RevealDarkness(1.f) == 0.f,
              "loading card stays visible in the first half of zoom and reveals continuously");
        const auto directory = std::filesystem::absolute("build-evidence/loading-polish");
        std::filesystem::create_directories(directory);
        const auto oldBase = PathUtils::BaseDir();
        PathUtils::SetBaseDir(directory.string());
        SDL_setenv("SDL_AUDIODRIVER","dummy",1);
        {
            Engine engine;
            const bool ready = engine.Initialize("map loading acceptance",1280,720,false,false,1,false);
            check(ready, "loading production engine initializes");
            if (ready) {
                ImGui::GetIO().IniFilename = nullptr;
                engine.coachOverride_ = 0;
                engine.Render();
                const int cachedWrite = engine.sceneWrite_;
                engine.BeginMatchLoad(MatchMode::BombDefusal, kMapCatalog[0].tmj, Team::CT);
                engine.Render();
                check(engine.sceneWrite_ == cachedWrite &&
                      engine.matchLoadPhase_ == Engine::MatchLoadPhase::Zoom,
                      "loading zoom uses immutable last scene without rerendering 3D menu");
                engine.matchLoadElapsed_ = engine.matchLoadZoomDuration_;
                engine.Render();
                check(engine.matchLoadPhase_ == Engine::MatchLoadPhase::FadeIn &&
                      engine.matchLoadElapsed_ == 0.f && engine.matchLoadMapStarted_ &&
                      engine.matchLoadStep_ == Step::Complete && engine.currentState == PLAYING,
                      "real map loading completes and starts fade at zero without idle hold");
                check(engine.sideChoicePending_ && !engine.sidePopupOpen_ && engine.IsTransitionActive(),
                      "loading protects gameplay until side picker is visible");
                SDL_Texture* captured = engine.sceneTex_[1-engine.sceneWrite_];
                int w=0, h=0;
                bool ok = captured && SDL_QueryTexture(captured, nullptr, nullptr, &w, &h)==0;
                SDL_Surface* pixels = ok ? SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32) : nullptr;
                ok = pixels && SDL_SetRenderTarget(engine.renderer,captured)==0 &&
                     SDL_RenderReadPixels(engine.renderer,nullptr,SDL_PIXELFORMAT_RGBA32,pixels->pixels,pixels->pitch)==0 &&
                     IMG_SavePNG(pixels,(directory/"complete.png").string().c_str())==0;
                check(ok, "loading completion card rendered to a real scene texture");
                if (pixels) SDL_FreeSurface(pixels);
                SDL_SetRenderTarget(engine.renderer,nullptr);
                engine.Render();
                check(engine.sceneTex_[1-engine.sceneWrite_] == captured &&
                      engine.matchLoadPhase_ == Engine::MatchLoadPhase::FadeIn,
                      "loading snapshot survives fade for a continuous crossfade");
                engine.matchLoadElapsed_ = engine.matchLoadFadeDuration_;
                engine.Render();
                check(engine.matchLoadPhase_ == Engine::MatchLoadPhase::None && engine.sidePopupOpen_,
                      "loading opens the existing side picker only after fade");
                engine.Clean();
            }
        }
        PathUtils::SetBaseDir(oldBase);
    }

