#pragma once
#include <SDL2/SDL.h>
#include <SDL_mixer.h>
#include <array>
#include <list>
#include <vector>
#include <cstdint>
#include <string>
#include "../Core/IAudioSink.hpp"
#include "../Core/Types.hpp"
#include "RoomResponse.hpp"

// ============================================================================
// AudioManager —— 音效播放
//
// 命名约定（assets/audio/）：
//   ui_*     按钮等界面音        music_*  背景音乐
//   fire_*   枪声（每把枪一发）   reload_* 换弹
//   melee_*  近战                throw_*  投掷出手
//   fx_*     爆炸/闪光/烟雾       bomb_*   下包拆包
//   round_*  回合事件            sfx_*    命中/击杀/脚步等通用反馈
//
// 枪声一律是「一次开火对应一段单发素材」，不使用连发录音：每发射出一颗
// 子弹都会调用一次 PlayWeaponFire，素材里的第二声会变成凭空多出的一枪。
// ============================================================================

class AudioManager : public IAudioSink {
private:
    std::array<Mix_Chunk*, 32> additionalSounds_{};
    std::array<Mix_Chunk*, static_cast<size_t>(WeaponId::Count)> weaponSwitchById_{};
    bool audioInitialized = false;
    const VisibilityQuery *acousticQuery_ = nullptr;
    bool roomEffects_ = true, indoor_ = false;
    struct RoomClip {
        Mix_Chunk *source;
        int mode;
        std::vector<int16_t> pcm;
        Mix_Chunk chunk{};
    };
    std::list<RoomClip> roomClips_;
    size_t roomBytes_ = 0;
    Mix_Chunk *RoomVariant(Mix_Chunk *source, bool blocked = false);
    Mix_Music* backgroundMusic = nullptr;
    Mix_Chunk* buttonHoverSound = nullptr;
    // 按钮点击音效候选：设置界面可切换
    std::array<Mix_Chunk*, 5> clickSounds_{};
    int clickSoundIndex_ = 0;
    int musicTrack_ = 0;
    bool playlistActive_ = false, menuPaused_ = false, repeatTrack_ = false;
    Mix_Chunk* daggerSound = nullptr;
    std::array<Mix_Chunk*, 3> daggerVariations_{};
    std::array<Mix_Chunk*, Knives::count> knifeDraw_{}, knifeSwing_{};
    std::size_t daggerVariationIndex_ = 0;
    Mix_Chunk* hitSound = nullptr;
    Mix_Chunk* headshotSound = nullptr;
    Mix_Chunk* headshotHelmetSound = nullptr;
    Mix_Chunk* killSound = nullptr;

    // 战局事件音效
    Mix_Chunk* grenadeExplodeSound = nullptr;
    Mix_Chunk* equipSound         = nullptr;
    Mix_Chunk* grenadeThrowSound  = nullptr;
    Mix_Chunk* throwHeSound        = nullptr;
    Mix_Chunk* throwFlashSound     = nullptr;
    Mix_Chunk* throwSmokeSound     = nullptr;
    Mix_Chunk* flashSound = nullptr;
    Mix_Chunk* smokeSound = nullptr;
    Mix_Chunk* fireIgniteSound = nullptr;
    Mix_Chunk* decoyExplodeSound = nullptr;
    Mix_Chunk* radio_[5]{};
    Mix_Chunk* roundTWinSound = nullptr;
    Mix_Chunk* roundCTWinSound = nullptr;
    Mix_Chunk* bombPlantSound = nullptr;
    Mix_Chunk* bombDefuseSound = nullptr;
    Mix_Chunk* bombBeepSound = nullptr;
    Mix_Chunk* footstepSound = nullptr;
    std::array<Mix_Chunk*, 4> footstepVariations_{};
    std::size_t footstepVariationIndex_ = 0;
    using SurfaceTakes = std::array<Mix_Chunk*, 4>;
    std::array<std::array<SurfaceTakes, 2>, static_cast<size_t>(FootstepSurface::Count)> surfaceSteps_{};
    std::array<std::array<std::size_t, 2>, static_cast<size_t>(FootstepSurface::Count)> surfaceStepIndex_{};
    std::array<Mix_Chunk*, static_cast<size_t>(AmbientProfile::Count)> outdoorAmbience_{};
    Mix_Chunk* indoorAmbience_ = nullptr;
    AmbientProfile activeAmbience_ = AmbientProfile::Count;
    float outdoorGain_ = 0.0f, indoorGain_ = 0.0f;
    bool ambiencePaused_ = false;
    Mix_Chunk* NextSurfaceStep(FootstepSurface surface, bool enclosed);
    std::vector<RoomResponse::FootstepFilter> footstepFilters_;
    int footstepHz_ = 0;
    int PlayFootstepAt(FootstepSurface surface, bool enclosed, float x, float y,
                       float lx, float ly, int channel = -1);
    void ApplyEnvironmentVolumes();
    Mix_Chunk* armorHitSound = nullptr;
    Mix_Chunk* dryFireSound = nullptr;

    // 换弹音效
    Mix_Chunk* reloadGlockSound   = nullptr;
    Mix_Chunk* reloadUspSound     = nullptr;
    Mix_Chunk* reloadDeagleSound  = nullptr;
    Mix_Chunk* reloadGalilSound   = nullptr;
    Mix_Chunk* reloadAk47Sound    = nullptr;
    Mix_Chunk* reloadM4a1Sound    = nullptr;
    Mix_Chunk* reloadShotgunSound = nullptr;
    Mix_Chunk* reloadAwpSound     = nullptr;

    // 分武器枪声：按 WeaponId 索引，每把枪对应一段单发素材
    std::array<Mix_Chunk*, static_cast<size_t>(WeaponId::Count)> weaponFire_{};

    // 切枪类别兜底；已配置武器优先使用 weaponSwitchById_。
    std::array<Mix_Chunk*, 10> weaponSwitch_{};

    // 效果 → 音频块（两个播放入口共用，避免 switch 重复）
    Mix_Chunk* ChunkFor(SoundEffect effect) const;
    Mix_Chunk* NextFootstepChunk();
    Mix_Chunk* NextDaggerChunk();
    Mix_Chunk* WeaponFireChunk(WeaponId id) const;
    Mix_Chunk* WeaponSwitchChunk(WeaponId id) const;
    int PlayChunkAt(Mix_Chunk* chunk, float sourceX, float sourceY,
                     float listenerX, float listenerY, float range, int channel = -1);
    void PositionChannel(int channel, float sourceX, float sourceY,
                         float listenerX, float listenerY, float fullRange, float maxRange);

    // 当前生效的通道音量（0..MIX_MAX_VOLUME），供 3D 音效与单通道重置使用
    int effectsLevel_ = MIX_MAX_VOLUME;

    int masterVolume = DefaultMasterVolume;
    int musicVolume = DefaultMusicVolume;
    int effectsVolume = DefaultEffectsVolume;
    bool masterMuted = false;

public:
    void SetAcousticQuery(const VisibilityQuery* query) override { acousticQuery_=query; }
    void SetSpatialEffects(bool on){roomEffects_=on;}
    static constexpr int DefaultMasterVolume = 100;
    static constexpr int DefaultMusicVolume = 40;
    static constexpr int DefaultEffectsVolume = 100;
    AudioManager() = default;
    ~AudioManager() { Clean(); }

    bool Initialize();
    void Clean();

    void PlayMusic(const std::string& filename);
    void PauseMusic();
    void ResumeMusic();
    void StopMusic();
    void StopEffects();
    bool HasRoundVoice(Team winner) const {
        return winner == Team::T ? roundTWinSound != nullptr : winner == Team::CT && roundCTWinSound != nullptr;
    }
    bool IsMusicPlaying() const {
        return audioInitialized && Mix_PlayingMusic() != 0;
    }

    // ---- 菜单 BGM 候选（设置界面切换）----
    static constexpr int kMusicTrackCount = 7;
    void UpdateMenuMusic();
    void ToggleMenuMusic();
    void SeekMenuMusic(float fraction);
    bool MenuMusicPaused() const { return menuPaused_; }
    bool RepeatTrack() const { return repeatTrack_; }
    void SetRepeatTrack(bool repeat) { repeatTrack_ = repeat; }
    double MusicPosition() const { return playlistActive_ ? Mix_GetMusicPosition(backgroundMusic) : 0; }
    double MusicDuration() const { return playlistActive_ ? Mix_MusicDuration(backgroundMusic) : 0; }
    static const char* MusicTrackName(int index);
    static const char* MusicTrackPath(int index);
    void SetMusicTrack(int index);
    int  GetMusicTrack() const { return musicTrack_; }

    // ---- 按钮点击音效候选 ----
    static constexpr int kClickSoundCount = 5;
    static const char* ClickSoundName(int index);
    void SetClickSound(int index);
    int  GetClickSound() const { return clickSoundIndex_; }

    void PlaySound(SoundEffect effect, float volume = 1.0f) override;
    void PlayKnife(int model, bool swing, int channel = -1) override;
    int PlaySoundTracked(SoundEffect effect, int channel = -1) override;
    void StopChannel(int& channel) override;
    void SetChannelPaused(int channel, bool paused) override;
    int PlaySoundTrackedAt(SoundEffect effect, float x, float y, float listenerX, float listenerY, int channel = -1) override;
    void UpdateTrackedSoundAt(int channel, SoundEffect effect, float x, float y,
                              float listenerX, float listenerY) override;
    // 3D 音效：声像由声源的世界位置相对听者决定（与听者朝向无关）
    void PlaySoundAt(SoundEffect effect, float sourceX, float sourceY,
                     float listenerX, float listenerY) override;
    void PlaySurfaceFootstep(FootstepSurface surface, bool enclosed, float x, float y,
                            float lx, float ly, bool spatial) override;
    void UpdateEnvironmentAudio(AmbientProfile profile, bool enclosed, float dt) override;
    void PauseEnvironmentAudio(bool paused) override;
    void StopEnvironmentAudio() override;

    // 枪声：每开一枪调用一次，素材必须是单发
    void PlayWeaponFire(WeaponId id) override;
    bool ObjectiveVoicePlaying() const override;
    void PlayTeammateShotAt(WeaponId id, float x, float y, float lx, float ly) override;
    void PlayWeaponFireAt(WeaponId id, float sourceX, float sourceY,
                          float listenerX, float listenerY) override;

    // 切枪：优先使用该武器的独立素材，未配置时使用类别兜底。
    void PlaySwitchOnChannel(WeaponId,float,float,float,float,bool,int) override;
    void PlayWeaponSwitch(WeaponId id) override;
    void PlayWeaponSwitchAt(WeaponId id, float sourceX, float sourceY,
                            float listenerX, float listenerY) override;

    void UpdateVolumes();

    void SetMasterVolume(int vol);
    void SetMusicVolume(int vol);
    void SetEffectsVolume(int vol);
    void ToggleMute();
    void SetMuted(bool mute);

    int GetMasterVolume() const { return masterVolume; }
    int GetMusicVolume() const { return musicVolume; }
    int GetEffectsVolume() const { return effectsVolume; }
    bool IsMuted() const { return masterMuted; }
    bool IsInitialized() const { return audioInitialized; }
};
