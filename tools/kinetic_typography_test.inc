#include "Graphics/KineticTypography.hpp"

// Samples real GameUI entry points at fixed simulation-presentation ages.
// A hidden SDL window and software surface make the visual test headless.
static void TestKineticTypography() {
    using namespace KineticTypography;
    const Pose start = Sample(0.f,2.4f);
    const Pose reveal = Sample(.13f,2.4f);
    const Pose hold = Sample(.75f,2.4f);
    const Pose exit = Sample(2.27f,2.4f);
    check(start.opacity == 0.f && start.apertureX < .15f && start.fragmented,
          "kinetic title opens from a hidden aperture");
    check(reveal.fragmented && reveal.opacity > .8f && reveal.displacement > 0.f &&
          reveal.apertureY < 1.f && reveal.apertureX > start.apertureX,
          "kinetic title reveals offset horizontal slices");
    check(!hold.fragmented && hold.apertureX == 1.f && hold.apertureY == 1.f &&
          hold.displacement == 0.f && hold.seam == 0.f && hold.opacity == 1.f,
          "kinetic title settles into a continuous readable glyph run");
    check(exit.fragmented && exit.opacity < hold.opacity && exit.apertureY < hold.apertureY &&
          Sample(2.4f,2.4f).opacity == 0.f, "kinetic title exits through the aperture");
    check(AnnouncementLifetime("第 2 回合") == 2.f &&
          AnnouncementLifetime("Counter-Terrorists Win") == 2.4f,
          "round title uses existing announcement lifetimes");
    float lastX=0.f,lastY=0.f;
    bool monotonic=true, bounded=true;
    for(int i=0;i<=240;++i) {
        const float t=EntrySeconds*i/240.f;
        const auto f=Sample(t,2.4f);
        monotonic &= f.apertureX>=lastX-.00001f && f.apertureY>=lastY-.00001f;
        bounded &= std::isfinite(f.apertureX) && f.apertureX>=0.f && f.apertureX<=1.00001f &&
                   f.apertureY>=0.f && f.apertureY<=1.00001f &&
                   f.opacity>=0.f && f.opacity<=1.00001f;
        lastX=f.apertureX;lastY=f.apertureY;
    }
    check(monotonic && bounded,"kinetic timing is bounded and monotonic through entry");
    const auto a=Sample(.24f,2.4f), b=Sample(24.f/100.f,2.4f);
    check(a.apertureX==b.apertureX && a.displacement==b.displacement,
          "kinetic timing is deterministic independent of frame count");

    const std::filesystem::path dir="build-evidence/kinetic-typography-20261227";
    std::filesystem::create_directories(dir);
    SDL_InitSubSystem(SDL_INIT_VIDEO);
    constexpr int width=1280,height=720;
    SDL_Window* window=SDL_CreateWindow("Kinetic title review",0,0,width,height,SDL_WINDOW_HIDDEN);
    SDL_Surface* surface=SDL_CreateRGBSurfaceWithFormat(0,width,height,32,SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* output=surface?SDL_CreateSoftwareRenderer(surface):nullptr;
    check(window && output,"kinetic software-capture fixture initializes");
    if(window && output) {
        ImGuiUI ui;
        const bool initialized=ui.Initialize(window,output);
        check(initialized,"kinetic title uses production UI backend");
        if(initialized) {
            ImGui::GetIO().IniFilename=nullptr;
            ui.SetUiScale(height/1080.f);
            GameUI gui;
            gui.SetImGuiUI(&ui);
            CS2DRenderer renderer;
            renderer.Initialize(output,"assets/cs2d/maps",width,height);
            CS2DGame game;
            game.SetMatchMode(MatchMode::BombDefusal);
            const bool loaded=game.LoadMap(MapPath(),&renderer,true);
            check(loaded,"kinetic title rendered over the actual game map");
            if(loaded) {
                GameUI::InGameCtx live;
                live.playerTeam=Team::CT; live.mapName="沙漠 II";
                live.scoreT=4;live.scoreCT=6;live.roundNumber=10;live.aliveT=2;live.aliveCT=4;
                live.roundRemainingSec=43;live.objective=1;live.announcementAlpha=1.f;
                std::uint64_t hashes[5]={};
                auto hashArea=[&] {
                    auto* pixels=static_cast<const unsigned char*>(surface->pixels);
                    std::uint64_t hash=1469598103934665603ULL;
                    for(int y=height*32/100;y<height*44/100;++y) for(int x=width*23/100;x<width*77/100;++x)
                        for(int c=0;c<4;++c) {hash^=pixels[y*surface->pitch+x*4+c];hash*=1099511628211ULL;}
                    return hash;
                };
                auto frame=[&](const std::string& name, bool halftime, float time) {
                    for(int pass=0;pass<2;++pass) {
                        SDL_SetRenderDrawColor(output,28,35,40,255);SDL_RenderClear(output);
                        game.Render(width,height);
                        ui.BeginFrame();
                        if(halftime) {
                            GameUI::HalftimeCtx h;
                            h.elapsed=time;h.beforeScoreT=4;h.beforeScoreCT=8;
                            h.afterScoreT=8;h.afterScoreCT=4;
                            h.beforePlayerTeam=Team::CT;h.afterPlayerTeam=Team::T;
                            gui.DrawHalftimeOverlay(h);
                        } else gui.DrawInGame(live,&ui);
                        ui.EndFrame(); SDL_RenderPresent(output);
                    }
                    check(IMG_SavePNG(surface,(dir/(name+".png")).string().c_str())==0,
                          "kinetic animation sampled from production game UI");
                };
                const float samples[]={.08f,.18f,.43f,1.2f,2.27f};
                live.announcement="Counter-Terrorists Win";
                for(int i=0;i<5;++i) {
                    live.announcementRemaining=2.4f-samples[i];
                    live.announcementAlpha=std::clamp(live.announcementRemaining/.6f,0.f,1.f);
                    frame("round-win-"+std::to_string(i),false,0.f);hashes[i]=hashArea();
                }
                check(hashes[0]!=hashes[1] && hashes[1]!=hashes[2] && hashes[2]!=hashes[4],
                      "round title capture changes between slit, slices, hold and exit");
                live.announcement="第 11 回合"; live.announcementRemaining=1.83f;
                live.announcementAlpha=1.f;
                frame("round-start-slices",false,0.f);
                live.announcementRemaining=.95f;
                frame("round-start-hold",false,0.f);
                for(float t:{.18f,.88f,1.67f,2.55f})
                    frame("halftime-"+std::to_string(static_cast<int>(t*100)),true,t);
                live.announcement.clear();live.playerTeam=Team::None;
                live.dmStreak=3;live.kills=8;live.dmPersonalBest=3;
                live.dmStreakFeedback=1.87f;frame("deathmatch-streak-slices",false,0.f);
                live.dmStreakFeedback=1.15f;frame("deathmatch-streak-hold",false,0.f);

                ImFont* font=ui.GetFont(34);if(!font)font=ImGui::GetIO().FontDefault;
                check(font!=nullptr,"kinetic title resolves installed UI font");
                if(font) {
                    const Layout layout=Fit(font,34.f,
                        "Counter-Terrorists Win",160.f,50.f,280.f,1.f);
                    check(layout.textPos.x>=20.f && layout.textPos.x+layout.textSize.x<=300.f &&
                          layout.halfPlate<=140.f,"wide result label fits a narrow viewport");
                }
            }
        }
    }
    if(output)SDL_DestroyRenderer(output);
    if(surface)SDL_FreeSurface(surface);
    if(window)SDL_DestroyWindow(window);
}
