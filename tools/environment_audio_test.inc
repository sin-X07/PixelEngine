    if (argc > 1 && std::string(argv[1]) == "--environment-audio") {
        using E = AmbientProfile;
        using S = FootstepSurface;
        // Validate actual Tiled map data; each named indoor/outdoor region
        // changes a classified material/room from the real map's image ID.
        struct MapProbe { const char* id; const char* inside; const char* outside; E profile; };
        const MapProbe probes[] = {
            {"ancient_ruins","Cave","Outside_B",E::Green},
            {"dust_2","Tunnel","Outside_Long",E::Dry},
            {"mirage","B_Apts","Top_Mid",E::Dry},
            {"inferno","Apartments","Garden",E::StoneTown},
            {"cache","Warehouse","Outside_B",E::Industrial},
            {"cobblestone","Tower","Tree",E::StoneTown},
            {"reactor","Cooling","Yard",E::Industrial},
            {"riverside","Canal_Tunnel","Park",E::Green},
            {"freight","Workshop","Outer_Track",E::Industrial},
        };
        for (auto probe : probes) {
            std::string path = std::string("assets/cs2d/maps/")+probe.id+".tmj";
            CS2DMapData data;
            CS2DWorld world;
            const bool loaded = TMJParser::Parse(PathUtils::ResolveProjectFile(path), data) && world.Build(data);
            check(loaded,"Environment audio map parses");
            if (!loaded) continue;
            for (auto desired : {probe.inside,probe.outside}) {
                const bool expectedInside = desired == probe.inside;
                bool located = false;
                for (const auto& area : world.GetAreas()) {
                    if (area.name != desired) continue;
                    for (const auto& r : area.rects) {
                        for (float u : {.25f,.5f,.75f}) for (float v : {.25f,.5f,.75f}) {
                            const float x = r.x+r.width*u, y=r.y+r.height*v;
                            if (world.FindAreaAt(x,y) != area.name) continue;
                            const auto sample = EnvironmentAudio::At(world,x,y);
                            if (sample.enclosed==expectedInside && sample.profile==probe.profile) located=true;
                        }
                    }
                }
                std::printf("Acoustic map %s, region %s: %s\n",probe.id,desired, located?"found":"not found");
                check(located,"Real named Tiled region selects expected acoustic space and profile");
            }
        }
        check(EnvironmentAudio::Describe("riverside.png","Garden").surface==S::Grass &&
              EnvironmentAudio::Describe("freight.png","Boxcar").surface==S::Metal &&
              EnvironmentAudio::Describe("inferno.png","Apartments").surface==S::Wood &&
              EnvironmentAudio::Describe("dust_2.png","Mid").surface==S::Dirt &&
              EnvironmentAudio::Describe("dust_2.png","Outside_Long").surface==S::Sand &&
              EnvironmentAudio::Describe("freight.png","Outer_Track").surface==S::Gravel &&
              EnvironmentAudio::Describe("riverside.png","Canal_Tunnel").surface==S::Water &&
              EnvironmentAudio::Describe("mirage.png","Kitchen").surface==S::Tile &&
              EnvironmentAudio::Describe("unknown.png","").surface==S::Stone,
              "Nine distinct material classifications and safe custom-map fallback");
        SDL_setenv("SDL_AUDIODRIVER","dummy",1);
        AudioManager audio;
        check(audio.Initialize(),"Environment mixer initializes");
        if (!audio.IsInitialized()) return 1;
        std::vector<Mix_Chunk*> clips;
        audio.SetMasterVolume(100);
        audio.SetEffectsVolume(100);
        auto playingEffectChannel = []() {
            for(int ch=kReservedChannels+2; ch<Mix_AllocateChannels(-1); ++ch)
                if(Mix_Playing(ch)) return ch;
            return -1;
        };
        for (int surface=0;surface<static_cast<int>(S::Count);++surface) {
            const auto material=static_cast<S>(surface);
            for (bool inside : {false,true}) {
                for (int i=0;i<4;++i) {
                    Mix_HaltChannel(-1);
                    audio.PlaySurfaceFootstep(material,inside,100,0,0,0,i%2!=0);
                    int ch=playingEffectChannel();
                    auto* clip=ch>=0?Mix_GetChunk(ch):nullptr;
                    check(clip && clip->alen >= 44100*.18*4 && clip->alen<=44100*.28*4,
                          "Surface footstep has single-impact decoded PCM");
                    if (!clip) continue;
                    bool unique = true;
                    for (auto* prior : clips)
                        if (prior==clip || (prior->alen==clip->alen &&
                            std::memcmp(prior->abuf,clip->abuf,clip->alen)==0)) unique=false;
                    check(unique,"Independent material/space/take PCM identity");
                    clips.push_back(clip);
                    check(i%2 ? Mix_Volume(ch,-1)>0 && Mix_Volume(ch,-1)<MIX_MAX_VOLUME :
                          Mix_Volume(ch,-1)==MIX_MAX_VOLUME,"Local/spatial footstep distance gain retained");
                }
            }
        }
        Mix_HaltChannel(-1);
        audio.PlaySurfaceFootstep(S::Metal,true,Tuning::FootstepHearRadius*.90f,0,0,0,true);
        check(Mix_Playing(-1)==0,"Surface step outside configured scaled range stays silent");
        // Same 128 px path through an opening, one thin wall, thick masonry, or two walls.
        CS2DMapData corridor;
        corridor.mapWidth=24;
        corridor.mapHeight=12;
        corridor.tileWidth=corridor.tileHeight=8;
        ObjectLayerDef walls;
        walls.name="collisions";
        walls.objects={{"","",48,24,8,16},{"","",48,48,32,16},
                       {"","",48,72,8,16},{"","",88,72,8,16}};
        corridor.objectLayers.push_back(walls);
        CS2DWorld corridorWorld;
        check(corridorWorld.Build(corridor),"Footstep test corridor builds");
        VisibilityQuery acoustics;
        acoustics.SetWorld(&corridorWorld);
        audio.SetAcousticQuery(&acoustics);
        auto level=[&](float y,bool reverse=false) {
            Mix_HaltChannel(-1);
            audio.PlaySurfaceFootstep(S::Metal,false,reverse?16:144,y,reverse?144:16,y,true);
            const int ch=playingEffectChannel();
            return ch<0 ? -1 : Mix_Volume(ch,-1);
        };
        const int clear=level(12),thin=level(32),thick=level(56),doubleWall=level(80);
        std::printf("Footstep mixer levels: clear %d, thin %d, thick %d, double %d\n",
                    clear,thin,thick,doubleWall);
        check(thin>0 && thin<clear*.7f && thick>0 && thick<thin && doubleWall>0 && doubleWall<thick,
              "Footsteps attenuate with wall thickness and number of crossings");
        check(level(80,true)==doubleWall,"Footstep wall loss is reciprocal");
        audio.SetSpatialEffects(false);
        check(level(80)==clear,"Disabling room effects bypasses wall attenuation");
        audio.SetSpatialEffects(true);
        audio.SetAcousticQuery(nullptr);
        Mix_HaltChannel(-1);
        constexpr int outdoor = kReservedChannels, indoor = kReservedChannels+1;
        std::vector<Mix_Chunk*> loops;
        for(auto profile : {E::Dry,E::StoneTown,E::Green,E::Industrial}) {
            audio.UpdateEnvironmentAudio(profile,false,1.f);
            auto* a = Mix_GetChunk(outdoor);
            check(a && Mix_Playing(outdoor) && a->alen==44100*12*4 &&
                  std::find(loops.begin(),loops.end(),a)==loops.end(),"Unique decoded map atmosphere loop");
            loops.push_back(a);
            check(Mix_Playing(indoor) && Mix_Volume(outdoor,-1)>Mix_Volume(indoor,-1) &&
                  Mix_Volume(outdoor,-1)<MIX_MAX_VOLUME/2,"Outdoor space uses subtle outdoor-dominant bed");
        }
        audio.UpdateEnvironmentAudio(E::Industrial,true,1.f);
        check(Mix_Volume(indoor,-1)>Mix_Volume(outdoor,-1) &&
              Mix_Volume(indoor,-1)<MIX_MAX_VOLUME/2,"Interior crossfades to subdued room bed");
        audio.SetMuted(true);
        check(Mix_Volume(outdoor,-1)==0 && Mix_Volume(indoor,-1)==0,"Master mute silences both loops");
        audio.SetMuted(false);
        check(Mix_Volume(indoor,-1)>0 && Mix_Volume(indoor,-1)<MIX_MAX_VOLUME/2,"Unmute restores subtle gain");
        audio.PauseEnvironmentAudio(true);
        check(Mix_Paused(outdoor) && Mix_Paused(indoor),"Pause freezes both ambience loops");
        audio.PauseEnvironmentAudio(false);
        check(!Mix_Paused(outdoor) && !Mix_Paused(indoor),"Resume unpauses ambience");
        audio.StopEffects();
        check(Mix_Playing(outdoor)==0 && Mix_Playing(indoor)==0,"Leaving match stops both loops");
        for (int track=0;track<AudioManager::kMusicTrackCount;++track) {
            audio.SetMusicTrack(track);
            audio.PlayMusic(AudioManager::MusicTrackPath(track));
            check(audio.IsMusicPlaying() && audio.MusicDuration()>(track<4?100:1),
                  "Menu music decodes with a valid duration");
        }
        audio.ToggleMenuMusic();
        check(Mix_PausedMusic() && audio.MenuMusicPaused(),"Menu player pauses");
        audio.ToggleMenuMusic();
        audio.SeekMenuMusic(.5f);
        check(!Mix_PausedMusic() && std::abs(audio.MusicPosition()-.5*audio.MusicDuration())<1.,
              "Menu player resumes and seeks");
        Mix_HaltMusic();
        audio.UpdateMenuMusic();
        check(audio.IsMusicPlaying() && audio.GetMusicTrack()==0,"End of playlist wraps to opening theme");
        audio.SetRepeatTrack(true);
        Mix_HaltMusic();
        audio.UpdateMenuMusic();
        check(audio.IsMusicPlaying() && audio.GetMusicTrack()==0,"Single track repeats");
        audio.StopMusic();
        audio.UpdateMenuMusic();
        check(!audio.IsMusicPlaying(),"Match entry stops the playlist");
        audio.Clean();
        std::printf("Environment audio: %d passed, %d failed\n",g_pass,g_fail);
        return g_fail?1:0;
    }
