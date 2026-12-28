#include "AudioManager.hpp"
#include "../CS2D/CS2DWorld.hpp"
#include "../CS2D/Visibility/VisibilityQuery.hpp"
#include "../CS2D/SoundEvents.hpp"
#include "../Core/PathUtils.hpp"
#include "../CS2D/Tuning.hpp"
#include <algorithm>
#include <iostream>
#include <cmath>
#include <cstring>

namespace {

constexpr int kOutdoorAmbienceChannel = kReservedChannels;
constexpr int kIndoorAmbienceChannel = kReservedChannels + 1;
constexpr std::array<const char*, static_cast<size_t>(FootstepSurface::Count)> kSurfaceNames{
    "stone", "dirt", "grass", "metal", "wood", "water", "gravel", "tile", "sand"};
constexpr std::array<const char*, 4> kAmbienceNames{"dry", "stone_town", "green", "industrial"};

float StepTransmission(const CS2DWorld& world, float x, float y, float dx, float dy) {
    const float length = std::hypot(dx, dy);
    if (length < 1.f) return 1.f;
    // Sample across a narrow corridor to soften transitions at door jambs.
    // Each contiguous barrier costs a fixed amount plus its thickness.
    const int count = int(std::ceil(length / 2.f));
    const float step = length / count;
    auto trace = [&](float offset) {
        const float ox = x - offset * dy / length, oy = y + offset * dx / length;
        float loss = 0;
        bool inside = false;
        for (int i = 0; i < count; ++i) {
            const float t = (i + .5f) / count;
            int row, col;
            world.WorldToTile(ox + t * dx, oy + t * dy, row, col);
            const bool wall = world.IsBlockingPlayer(row, col);
            if (wall) {
                const float density = world.IsBlockingBullet(row, col) ? 1.f : .4f;
                loss += density * ((inside ? 0.f : .42f) + .015f * step);
            }
            inside = wall;
        }
        return std::exp(-loss);
    };
    return .6f * trace(0) + .2f * (trace(-5) + trace(5));
}

void SDLCALL FilterStep(int, void* stream, int bytes, void* state) {
    static_cast<RoomResponse::FootstepFilter*>(state)->process(
        static_cast<int16_t*>(stream), bytes / (2 * sizeof(int16_t)));
}

// 武器 → 枪声素材。每把可射击武器一段「单发」录音：
// 每颗子弹都会触发一次，素材里若含连发会被听成多打了一枪。
struct WeaponFireAsset {
    WeaponId    id;
    const char* path;
};

const WeaponFireAsset kWeaponFireAssets[] = {
    // ---- 手枪 ----
    { WeaponId::Glock18,      "assets/audio/fire_glock18.wav" },
    { WeaponId::USP_S,        "assets/audio/fire_usp_s.wav" },
    { WeaponId::P2000,        "assets/audio/fire_p2000.wav" },
    { WeaponId::DualBerettas, "assets/audio/fire_dualberettas.wav" },
    { WeaponId::P250,         "assets/audio/fire_p250.wav" },
    { WeaponId::FiveSeven,    "assets/audio/fire_fiveseven.wav" },
    { WeaponId::Tec9,         "assets/audio/fire_tec9.wav" },
    { WeaponId::CZ75,         "assets/audio/fire_cz75.wav" },
    { WeaponId::Deagle,       "assets/audio/fire_deagle.wav" },
    { WeaponId::R8Revolver,   "assets/audio/fire_r8revolver.wav" },
    { WeaponId::Zeus,         "assets/audio/fire_zeus.wav" },

    // ---- 冲锋枪 ----
    { WeaponId::MAC10,        "assets/audio/fire_mac10.wav" },
    { WeaponId::MP9,          "assets/audio/fire_mp9.wav" },
    { WeaponId::MP7,          "assets/audio/fire_mp7.wav" },
    { WeaponId::MP5SD,        "assets/audio/fire_mp5sd.wav" },
    { WeaponId::UMP45,        "assets/audio/fire_ump45.wav" },
    { WeaponId::P90,          "assets/audio/fire_p90.wav" },

    // ---- 步枪 ----
    { WeaponId::GalilAR,      "assets/audio/fire_galilar.wav" },
    { WeaponId::FAMAS,        "assets/audio/fire_famas.wav" },
    { WeaponId::AK47,         "assets/audio/fire_ak47.wav" },
    { WeaponId::M4A4,         "assets/audio/fire_m4a4.wav" },
    { WeaponId::M4A1S,        "assets/audio/fire_m4a1s.wav" },
    { WeaponId::SG553,        "assets/audio/fire_sg553.wav" },
    { WeaponId::AUG,          "assets/audio/fire_aug.wav" },

    // ---- 狙击枪 ----
    { WeaponId::SSG08,        "assets/audio/fire_ssg08.wav" },
    { WeaponId::AWP,          "assets/audio/fire_awp.wav" },
    { WeaponId::SCAR20,       "assets/audio/fire_scar20.wav" },
    { WeaponId::G3SG1,        "assets/audio/fire_g3sg1.wav" },

    // ---- 霰弹枪 ----
    { WeaponId::Nova,         "assets/audio/fire_nova.wav" },
    { WeaponId::XM1014,       "assets/audio/fire_xm1014.wav" },
    { WeaponId::SawedOff,     "assets/audio/fire_sawedoff.wav" },
    { WeaponId::MAG7,         "assets/audio/fire_mag7.wav" },

    // ---- 机枪 ----
    { WeaponId::M249,         "assets/audio/fire_m249.wav" },
    { WeaponId::Negev,        "assets/audio/fire_negev.wav" },
};

// 武器类别 → 切枪音效。切到该类别任意一把武器时播放，
// 让「掏出步枪」和「掏出手枪」听起来不一样。
struct WeaponSwitchAsset {
    WeaponClass cls;
    const char* path;
};

const WeaponSwitchAsset kWeaponSwitchAssets[] = {
    { WeaponClass::Melee,      "assets/audio/switch_knife.wav" },
    { WeaponClass::Pistol,     "assets/audio/switch_pistol.wav" },
    { WeaponClass::SMG,        "assets/audio/switch_smg.wav" },
    { WeaponClass::Rifle,      "assets/audio/switch_rifle.wav" },
    { WeaponClass::Sniper,     "assets/audio/switch_sniper.wav" },
    { WeaponClass::Shotgun,    "assets/audio/switch_shotgun.wav" },
    { WeaponClass::MachineGun, "assets/audio/switch_mg.wav" },
    { WeaponClass::Grenade,    "assets/audio/switch_grenade.wav" },
    { WeaponClass::Bomb,       "assets/audio/switch_c4.wav" },
    // 电击枪没有独立切枪声，按手枪处理
    { WeaponClass::ZeusGun,    "assets/audio/switch_pistol.wav" },
};

// Every equipable weapon has a separate asset (42 distinct recordings).
const WeaponFireAsset kWeaponEquipAssets[] = {
    { WeaponId::Knife,            "assets/audio/switch_knife_v2.wav" },
    { WeaponId::Glock18,          "assets/audio/switch_glock18.wav" },
    { WeaponId::USP_S,            "assets/audio/switch_usp.wav" },
    { WeaponId::P2000,            "assets/audio/switch_p2000.wav" },
    { WeaponId::DualBerettas,     "assets/audio/switch_dualberettas.wav" },
    { WeaponId::P250,             "assets/audio/switch_p250.wav" },
    { WeaponId::FiveSeven,        "assets/audio/switch_fn57.wav" },
    { WeaponId::Tec9,             "assets/audio/switch_tec9.wav" },
    { WeaponId::CZ75,             "assets/audio/switch_cz75.wav" },
    { WeaponId::Deagle,           "assets/audio/switch_deagle.wav" },
    { WeaponId::R8Revolver,       "assets/audio/switch_r8.wav" },
    { WeaponId::Zeus,             "assets/audio/switch_zeus.wav" },
    { WeaponId::MAC10,            "assets/audio/switch_mac10.wav" },
    { WeaponId::MP9,              "assets/audio/switch_mp9.wav" },
    { WeaponId::MP7,              "assets/audio/switch_mp7.wav" },
    { WeaponId::MP5SD,            "assets/audio/switch_mp5sd.wav" },
    { WeaponId::UMP45,            "assets/audio/switch_ump45.wav" },
    { WeaponId::P90,              "assets/audio/switch_p90.wav" },
    { WeaponId::GalilAR,          "assets/audio/switch_galil.wav" },
    { WeaponId::FAMAS,            "assets/audio/switch_famas.wav" },
    { WeaponId::AK47,             "assets/audio/switch_ak47.wav" },
    { WeaponId::M4A4,             "assets/audio/switch_m4a4.wav" },
    { WeaponId::M4A1S,            "assets/audio/switch_m4a1.wav" },
    { WeaponId::SG553,            "assets/audio/switch_sg553.wav" },
    { WeaponId::AUG,              "assets/audio/switch_aug.wav" },
    { WeaponId::SSG08,            "assets/audio/switch_ssg08.wav" },
    { WeaponId::AWP,              "assets/audio/switch_awp.wav" },
    { WeaponId::SCAR20,           "assets/audio/switch_scar20.wav" },
    { WeaponId::G3SG1,            "assets/audio/switch_g3sg1.wav" },
    { WeaponId::Nova,             "assets/audio/switch_nova.wav" },
    { WeaponId::XM1014,           "assets/audio/switch_xm1014.wav" },
    { WeaponId::SawedOff,         "assets/audio/switch_sawedoff.wav" },
    { WeaponId::MAG7,             "assets/audio/switch_mag7.wav" },
    { WeaponId::M249,             "assets/audio/switch_m249.wav" },
    { WeaponId::Negev,            "assets/audio/switch_negev.wav" },
    { WeaponId::GrenadeHE,        "assets/audio/switch_grenade_he.wav" },
    { WeaponId::GrenadeFlash,     "assets/audio/switch_grenade_flash.wav" },
    { WeaponId::GrenadeSmoke,     "assets/audio/switch_grenade_smoke.wav" },
    { WeaponId::GrenadeMolotov,   "assets/audio/switch_grenade_molotov.wav" },
    { WeaponId::GrenadeIncendiary,"assets/audio/switch_grenade_incendiary.wav" },
    { WeaponId::GrenadeDecoy,     "assets/audio/switch_grenade_decoy.wav" },
    { WeaponId::C4,               "assets/audio/switch_c4_v2.wav" },
};
static_assert(std::size(kWeaponEquipAssets) == static_cast<size_t>(WeaponId::Count) - 1,
              "Every weapon needs an equip cue");

} // namespace

bool AudioManager::Initialize() {
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        std::cerr << "SDL 音频子系统初始化失败，游戏将静音运行: " << SDL_GetError() << std::endl;
        return false;
    }

    if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 512) < 0 &&
        Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 1024) < 0 &&
        Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 2048) < 0) {
        std::cerr << "SDL_mixer 音频设备打开失败，游戏将静音运行: " << Mix_GetError() << std::endl;
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }

    const int voices = Mix_AllocateChannels(kReservedChannels+2+48);
    int channels = 0;
    Uint16 format = 0;
    if (Mix_QuerySpec(&footstepHz_, &format, &channels) && format == AUDIO_S16SYS &&
        channels == 2 && voices > 0 && footstepHz_ > 0)
        footstepFilters_.resize(voices);
    // 0 为自动开火，1 为下包，2 为玩家拆包，3–11 为九名 BOT 拆包。
    // 过程音结束后保留通道归属，取消操作时不会停止其他新播放的声音。
    Mix_ReserveChannels(kReservedChannels+2);
    audioInitialized = true;
    IAudioSink::SetActive(this);

    int failedAudio = 0;
    auto loadChunk = [&failedAudio](const std::string& relPath, const char* name, double loudness=.16, bool softenPeaks=false) -> Mix_Chunk* {
        const std::string fullPath = PathUtils::ResolveProjectFile(relPath);
        Mix_Chunk* chunk = Mix_LoadWAV(fullPath.c_str());
        if (!chunk) {
            ++failedAudio;
            std::cerr << "  [Audio] 缺失: " << relPath << " (" << name << ")" << std::endl;
        }
        if (chunk) {
            // SDL_mixer decodes to the device's signed 16-bit PCM format.
            const size_t count = chunk->alen / sizeof(Sint16);
            double peak = 0.0, strongestWindow = 0.0;
            constexpr size_t window = 4410; // 50 ms, stereo at 44.1 kHz.
            for (size_t start = 0; start < count; start += window) {
                double energy = 0.0;
                const size_t end = std::min(count, start + window);
                for (size_t i = start; i < end; ++i) {
                    Sint16 sample;
                    std::memcpy(&sample, chunk->abuf + i * sizeof(sample), sizeof(sample));
                    const double value = sample / 32768.0;
                    energy += value * value;
                    peak = std::max(peak, std::abs(value));
                }
                strongestWindow = std::max(strongestWindow, std::sqrt(energy / (end - start)));
            }
            if (strongestWindow > 0.0001 && peak > 0.0) {
                const double gain = std::min({loudness / strongestWindow, (softenPeaks ? 1.65 : 0.85) / peak, 8.0});
                for (size_t i = 0; i < count; ++i) {
                    Sint16 sample;
                    std::memcpy(&sample, chunk->abuf + i * sizeof(sample), sizeof(sample));
                    double value = sample * gain / 32768.0;
                    // Keep the mechanical detail audible without clipping its short transients.
                    if (softenPeaks && std::abs(value) > .55)
                        value = std::copysign(.55 + .30 * std::tanh((std::abs(value) - .55) / .30), value);
                    sample = static_cast<Sint16>(std::lround(value * 32768.0));
                    std::memcpy(chunk->abuf + i * sizeof(sample), &sample, sizeof(sample));
                }
            }
        }
        return chunk;
    };

    const char* additionalPaths[] = {
        "assets/audio/sfx_death.wav",
        "assets/audio/pull_pin.wav",
        "assets/audio/bomb_explosion.wav",
        "assets/audio/bomb_planting.wav",
        "assets/audio/bomb_defusing_pliers.wav",
        "assets/audio/bomb_defusing_nopliers.wav",
        "assets/audio/reload_p2000_timed.wav",
        "assets/audio/reload_dualberettas_timed.wav",
        "assets/audio/reload_p250_timed.wav",
        "assets/audio/reload_fn57_timed.wav",
        "assets/audio/reload_tec9_timed.wav",
        "assets/audio/reload_cz75_timed.wav",
        "assets/audio/reload_r8_timed.wav",
        "assets/audio/reload_mac10_timed.wav",
        "assets/audio/reload_mp9_timed.wav",
        "assets/audio/reload_mp7_timed.wav",
        "assets/audio/reload_mp5sd_timed.wav",
        "assets/audio/reload_ump45_timed.wav",
        "assets/audio/reload_p90_timed.wav",
        "assets/audio/reload_famas_timed.wav",
        "assets/audio/reload_m4a4_timed.wav",
        "assets/audio/reload_sg553_timed.wav",
        "assets/audio/reload_aug_timed.wav",
        "assets/audio/reload_ssg08_timed.wav",
        "assets/audio/reload_scar20_timed.wav",
        "assets/audio/reload_g3sg1_timed.wav",
        "assets/audio/reload_xm1014_timed.wav",
        "assets/audio/reload_sawedoff_timed.wav",
        "assets/audio/reload_mag7_timed.wav",
        "assets/audio/reload_m249_timed.wav",
        "assets/audio/reload_negev_timed.wav",
    };
    for (size_t i = 0; i < std::size(additionalPaths); ++i) {
        const auto effect = static_cast<SoundEffect>(static_cast<int>(SoundEffect::DEATH) + i);
        const bool defuse = effect == SoundEffect::BOMB_DEFUSING || effect == SoundEffect::BOMB_DEFUSING_KIT;
        additionalSounds_[i] = loadChunk(additionalPaths[i], additionalPaths[i], .16, defuse);
    }
    additionalSounds_.back() = loadChunk("assets/audio/sfx_pickup.wav", "拾取");

    // ---- 界面 / 音乐 ----
    buttonHoverSound = loadChunk("assets/audio/ui_hover.ogg", "按钮悬停");
    {
        const char* clickPaths[5] = {
            "assets/audio/ui_click_1.ogg",
            "assets/audio/ui_click_2.ogg",
            "assets/audio/ui_click_3.ogg",
            "assets/audio/ui_click_4.ogg",
            "assets/audio/ui_click_5.ogg",
        };
        for (int i = 0; i < 5; ++i) {
            clickSounds_[i] = loadChunk(clickPaths[i], "按钮点击");
        }
    }

    // ---- 通用反馈 ----
    hitSound = loadChunk("assets/audio/sfx_hit.wav", "命中", .16, true);
    headshotSound = loadChunk("assets/audio/sfx_headshot.wav", "爆头");
    headshotHelmetSound = loadChunk("assets/audio/sfx_headshot_helmet.wav", "戴盔爆头");
    killSound = loadChunk("assets/audio/sfx_kill.mp3", "击杀");
    armorHitSound = loadChunk("assets/audio/sfx_armor_hit.wav", "护甲受击");
    dryFireSound = loadChunk("assets/audio/sfx_dryfire.wav", "空仓");
    footstepSound = loadChunk("assets/audio/sfx_footstep.mp3", "脚步");
    for (std::size_t i = 0; i < footstepVariations_.size(); ++i) {
        footstepVariations_[i] = loadChunk("assets/audio/sfx_footstep_" +
            std::to_string(i + 1) + ".wav", "footstep variation", .16, true);
    }
    footstepVariationIndex_ = 0;
    for (size_t surface = 0; surface < surfaceSteps_.size(); ++surface)
        for (size_t space = 0; space < 2; ++space) {
            // Outdoor stone deliberately keeps the standard source set.
            if (surface == 0 && space == 0) continue;
            for (size_t take = 0; take < 4; ++take)
                surfaceSteps_[surface][space][take] = loadChunk(
                    std::string("assets/audio/environment/step_") + kSurfaceNames[surface] +
                    (space ? "_inside_" : "_outside_") + std::to_string(take + 1) + ".wav",
                    "surface footstep", .16, true);
        }
    surfaceStepIndex_ = {};
    for (size_t i = 0; i < outdoorAmbience_.size(); ++i)
        outdoorAmbience_[i] = loadChunk(std::string("assets/audio/environment/ambient_") +
            kAmbienceNames[i] + ".wav", "outdoor ambience", .045);
    indoorAmbience_ = loadChunk("assets/audio/environment/ambient_inside.wav", "indoor ambience", .045);
    equipSound = loadChunk("assets/audio/sfx_equip.mp3", "购买装备");

    // ---- 战局事件 ----
    grenadeExplodeSound = loadChunk("assets/audio/fx_explosion.wav", "手雷爆炸");
    grenadeThrowSound   = loadChunk("assets/audio/throw_generic.mp3", "投掷出手");
    // 出手音效：优先用专用素材，缺失时回落到通用出手声
    throwHeSound    = loadChunk("assets/audio/throw_he.mp3", "高爆雷出手");
    if (!throwHeSound)    throwHeSound    = grenadeThrowSound;
    throwFlashSound = loadChunk("assets/audio/throw_flash.mp3", "闪光弹出手");
    if (!throwFlashSound) throwFlashSound = grenadeThrowSound;
    throwSmokeSound = loadChunk("assets/audio/throw_smoke.mp3", "烟雾弹出手");
    if (!throwSmokeSound) throwSmokeSound = grenadeThrowSound;
    flashSound          = loadChunk("assets/audio/fx_flash.mp3", "闪光弹");
    smokeSound          = loadChunk("assets/audio/fx_smoke.mp3", "烟雾弹");
    fireIgniteSound     = loadChunk("assets/audio/fx_ignite.wav", "燃烧弹点燃");
    decoyExplodeSound   = loadChunk("assets/audio/fx_decoy.wav", "诱饵弹爆炸");
    // 可选的本地视角播报。未安装配音时只显示文字。
    auto loadVoice = [&](const char* path) -> Mix_Chunk* {
        if (!PathUtils::FileExists(PathUtils::ResolveProjectFile(path))) return nullptr;
        return loadChunk(path, "回合播报", .18);
    };
    const char* calls[] = {"he", "flash", "smoke", "fire", "decoy"};
    for (int i = 0; i < 5; ++i)
        radio_[i] = loadVoice((std::string("assets/audio/voice_radio_") + calls[i] + ".wav").c_str());
    roundTWinSound = loadVoice("assets/audio/voice_round_t_win.wav");
    roundCTWinSound = loadVoice("assets/audio/voice_round_ct_win.wav");
    bombPlantSound      = loadChunk("assets/audio/bomb_planted.mp3", "下包");
    bombDefuseSound     = loadChunk("assets/audio/bomb_defused.mp3", "拆包");
    bombBeepSound       = loadChunk("assets/audio/bomb_beep.wav", "C4 滴答");
    daggerSound         = loadChunk("assets/audio/melee_knife.wav", "匕首攻击");
    for (int i = 1; i < Knives::count; ++i) {
        const auto& model = Knives::Get(i);
        knifeDraw_[i] = loadChunk(model.Sound(false), model.name, .14, true);
        knifeSwing_[i] = loadChunk(model.Sound(true), model.name, .16, true);
    }
    for (std::size_t i = 0; i < daggerVariations_.size(); ++i) {
        daggerVariations_[i] = loadChunk("assets/audio/melee_knife_" +
            std::to_string(i + 1) + ".wav", "knife attack variation", .16, true);
    }
    daggerVariationIndex_ = 0;

    // ---- 换弹音效 ----
    reloadGlockSound   = loadChunk("assets/audio/reload_glock.mp3",   "Glock 换弹");
    reloadUspSound     = loadChunk("assets/audio/reload_usp_timed.wav",     "USP 换弹");
    reloadDeagleSound  = loadChunk("assets/audio/reload_deagle.mp3",  "Deagle 换弹");
    reloadGalilSound   = loadChunk("assets/audio/reload_galil_timed.wav",   "Galil 换弹");
    reloadAk47Sound    = loadChunk("assets/audio/reload_ak47.mp3",    "AK47 换弹");
    reloadM4a1Sound    = loadChunk("assets/audio/reload_m4a1.mp3",    "M4A1 换弹");
    reloadShotgunSound = loadChunk("assets/audio/reload_shotgun_timed.wav", "霰弹枪换弹");
    reloadAwpSound     = loadChunk("assets/audio/reload_awp.mp3",     "AWP 换弹");

    // ---- 分武器枪声（单发）----
    for (const auto& asset : kWeaponFireAssets) {
        // 50 ms 窗口归一化会抵消文件本身的增益，单独提高 AK 的目标响度。
        const double target = asset.id == WeaponId::AK47 ? .26 : .20;
        weaponFire_[static_cast<size_t>(asset.id)] = loadChunk(asset.path, asset.path, target);
    }

    // ---- 独立切枪素材；保留类别兜底与原独立拉栓提示 ----
    for (const auto& asset : kWeaponEquipAssets) {
        weaponSwitchById_[static_cast<size_t>(asset.id)] = loadChunk(asset.path, asset.path, .16, true);
    }
    for (const auto& asset : kWeaponSwitchAssets) {
        const size_t idx = static_cast<size_t>(asset.cls);
        if (idx < weaponSwitch_.size()) {
            weaponSwitch_[idx] = loadChunk(asset.path, asset.path);
        }
    }

    if (failedAudio > 0) {
        std::cerr << "[Asset] 音效缺失 " << failedAudio
                  << " 项，请参照 tools/ASSET_SPEC.md 补齐" << std::endl;
    }

    UpdateVolumes();
    return true;
}

void AudioManager::Clean() {
    if (!audioInitialized) return;

    StopMusic();
    Mix_HaltChannel(-1);
    footstepFilters_.clear();
    roomClips_.clear();
    roomBytes_ = 0;
    acousticQuery_ = nullptr;
    indoor_ = false;
    for (auto*& chunk : additionalSounds_) {
        if (chunk) Mix_FreeChunk(chunk);
        chunk = nullptr;
    }

    if (backgroundMusic) { Mix_FreeMusic(backgroundMusic); backgroundMusic = nullptr; }
    if (buttonHoverSound) { Mix_FreeChunk(buttonHoverSound); buttonHoverSound = nullptr; }
    for (auto*& c : clickSounds_) {
        if (c) { Mix_FreeChunk(c); c = nullptr; }
    }
    if (daggerSound) { Mix_FreeChunk(daggerSound); daggerSound = nullptr; }
    for (auto* bank : {&knifeDraw_, &knifeSwing_}) {
        for (auto& clip : *bank) {
            if (clip) Mix_FreeChunk(clip);
            clip = nullptr;
        }
    }
    for (auto& clip : daggerVariations_) {
        if (clip) { Mix_FreeChunk(clip); clip = nullptr; }
    }
    daggerVariationIndex_ = 0;
    if (hitSound) { Mix_FreeChunk(hitSound); hitSound = nullptr; }
    if (headshotSound) { Mix_FreeChunk(headshotSound); headshotSound = nullptr; }
    if (headshotHelmetSound) { Mix_FreeChunk(headshotHelmetSound); headshotHelmetSound = nullptr; }
    if (killSound) { Mix_FreeChunk(killSound); killSound = nullptr; }

    // 战局事件（先释放可能回落引用 grenadeThrowSound 的专用出手音效，最后再释放并置空 grenadeThrowSound，杜绝 Double-Free）
    if (grenadeExplodeSound) { Mix_FreeChunk(grenadeExplodeSound); grenadeExplodeSound = nullptr; }
    if (equipSound) { Mix_FreeChunk(equipSound); equipSound = nullptr; }
    if (throwHeSound) {
        if (throwHeSound != grenadeThrowSound) Mix_FreeChunk(throwHeSound);
        throwHeSound = nullptr;
    }
    if (throwFlashSound) {
        if (throwFlashSound != grenadeThrowSound) Mix_FreeChunk(throwFlashSound);
        throwFlashSound = nullptr;
    }
    if (throwSmokeSound) {
        if (throwSmokeSound != grenadeThrowSound) Mix_FreeChunk(throwSmokeSound);
        throwSmokeSound = nullptr;
    }
    if (grenadeThrowSound) { Mix_FreeChunk(grenadeThrowSound); grenadeThrowSound = nullptr; }
    if (flashSound)          { Mix_FreeChunk(flashSound);          flashSound = nullptr; }
    if (smokeSound)          { Mix_FreeChunk(smokeSound);          smokeSound = nullptr; }
    if (fireIgniteSound)     { Mix_FreeChunk(fireIgniteSound);     fireIgniteSound = nullptr; }
    if (decoyExplodeSound)   { Mix_FreeChunk(decoyExplodeSound);   decoyExplodeSound = nullptr; }
    for (auto& clip : radio_) if (clip) { Mix_FreeChunk(clip); clip = nullptr; }
    if (roundTWinSound) { Mix_FreeChunk(roundTWinSound); roundTWinSound = nullptr; }
    if (roundCTWinSound) { Mix_FreeChunk(roundCTWinSound); roundCTWinSound = nullptr; }
    if (bombPlantSound)      { Mix_FreeChunk(bombPlantSound);      bombPlantSound = nullptr; }
    if (bombDefuseSound)     { Mix_FreeChunk(bombDefuseSound);     bombDefuseSound = nullptr; }
    if (bombBeepSound)       { Mix_FreeChunk(bombBeepSound);       bombBeepSound = nullptr; }
    if (footstepSound)       { Mix_FreeChunk(footstepSound);       footstepSound = nullptr; }
    for (auto& clip : footstepVariations_) {
        if (clip) { Mix_FreeChunk(clip); clip = nullptr; }
    }
    footstepVariationIndex_ = 0;
    for (auto& surface : surfaceSteps_) for (auto& space : surface)
        for (auto*& clip : space) if (clip) { Mix_FreeChunk(clip); clip = nullptr; }
    for (auto*& clip : outdoorAmbience_) if (clip) { Mix_FreeChunk(clip); clip = nullptr; }
    if (indoorAmbience_) { Mix_FreeChunk(indoorAmbience_); indoorAmbience_ = nullptr; }
    surfaceStepIndex_ = {};
    activeAmbience_ = AmbientProfile::Count;
    outdoorGain_ = indoorGain_ = 0.0f;
    ambiencePaused_ = false;
    if (armorHitSound)       { Mix_FreeChunk(armorHitSound);       armorHitSound = nullptr; }
    if (dryFireSound) { Mix_FreeChunk(dryFireSound); dryFireSound = nullptr; }

    // 换弹音效
    if (reloadGlockSound)   { Mix_FreeChunk(reloadGlockSound);   reloadGlockSound = nullptr; }
    if (reloadUspSound)     { Mix_FreeChunk(reloadUspSound);     reloadUspSound = nullptr; }
    if (reloadDeagleSound)  { Mix_FreeChunk(reloadDeagleSound);  reloadDeagleSound = nullptr; }
    if (reloadGalilSound)   { Mix_FreeChunk(reloadGalilSound);   reloadGalilSound = nullptr; }
    if (reloadAk47Sound)    { Mix_FreeChunk(reloadAk47Sound);    reloadAk47Sound = nullptr; }
    if (reloadM4a1Sound)    { Mix_FreeChunk(reloadM4a1Sound);    reloadM4a1Sound = nullptr; }
    if (reloadShotgunSound) { Mix_FreeChunk(reloadShotgunSound); reloadShotgunSound = nullptr; }
    if (reloadAwpSound)     { Mix_FreeChunk(reloadAwpSound);     reloadAwpSound = nullptr; }

    // 分武器枪声
    for (auto& chunk : weaponFire_) {
        if (chunk) { Mix_FreeChunk(chunk); chunk = nullptr; }
    }
    for (auto& chunk : weaponSwitchById_) {
        if (chunk) { Mix_FreeChunk(chunk); chunk = nullptr; }
    }
    for (auto& chunk : weaponSwitch_) {
        if (chunk) { Mix_FreeChunk(chunk); chunk = nullptr; }
    }

    Mix_CloseAudio();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    audioInitialized = false;
    if (IAudioSink::Active() == this) {
        IAudioSink::SetActive(nullptr);
    }
}

void AudioManager::PlayMusic(const std::string& filename) {
    if (!audioInitialized) return;
    playlistActive_ = false;
    StopEnvironmentAudio();

    if (backgroundMusic) {
        Mix_HaltMusic();
        Mix_FreeMusic(backgroundMusic);
        backgroundMusic = nullptr;
    }

    const std::string path = PathUtils::ResolveProjectFile(filename);
    backgroundMusic = Mix_LoadMUS(path.c_str());
    if (backgroundMusic) {
        UpdateVolumes();
        playlistActive_ = Mix_PlayMusic(backgroundMusic, 0) == 0;
        if (menuPaused_) Mix_PauseMusic();
        std::cout << "[Audio] 背景音乐: " << filename << std::endl;
    } else {
        std::cerr << "背景音乐加载失败: " << Mix_GetError() << std::endl;
    }
}

void AudioManager::PauseMusic() {
    if (audioInitialized) Mix_PauseMusic();
}

void AudioManager::ResumeMusic() {
    if (audioInitialized && !menuPaused_) Mix_ResumeMusic();
}

void AudioManager::StopMusic() {
    playlistActive_ = false;
    if (audioInitialized) Mix_HaltMusic();
}

void AudioManager::ToggleMenuMusic() {
    menuPaused_ = !menuPaused_;
    if (menuPaused_) PauseMusic();
    else if (IsMusicPlaying()) ResumeMusic();
    else PlayMusic(MusicTrackPath(musicTrack_));
}

void AudioManager::UpdateMenuMusic() {
    // Poll on the game thread. A deliberate StopMusic on match entry must
    // never be treated as a natural end of track.
    if (!audioInitialized || !playlistActive_ || menuPaused_ || IsMusicPlaying()) return;
    if (!repeatTrack_) musicTrack_ = (musicTrack_ + 1) % kMusicTrackCount;
    PlayMusic(MusicTrackPath(musicTrack_));
}

void AudioManager::SeekMenuMusic(float fraction) {
    const double duration = MusicDuration();
    if (duration > 0) Mix_SetMusicPosition(std::clamp(fraction, 0.f, .999f) * duration);
}

// ============================================================================
// 菜单 BGM / 按钮点击音效候选
// ============================================================================
namespace {
const char* const kMusicTrackNames[AudioManager::kMusicTrackCount] = {
    "破晓时分 · 交响",
    "霓虹公路 · 合成器",
    "余烬 · 摇滚",
    "午夜潮汐 · 爵士",
    "Menu Music（电子）",
    "Cyberpunk Menu（赛博）",
    "Calm Loop（安静）",
};
const char* const kMusicTrackPaths[AudioManager::kMusicTrackCount] = {
    "assets/audio/music_dawn.ogg",
    "assets/audio/music_neon.ogg",
    "assets/audio/music_ember.ogg",
    "assets/audio/music_tide.ogg",
    "assets/audio/music_menu.ogg",
    "assets/audio/music_menu_cyber.ogg",
    "assets/audio/music_menu_calm.ogg",
};
const char* const kClickSoundNames[AudioManager::kClickSoundCount] = {
    "点击 1（默认）",
    "点击 2",
    "点击 3",
    "点击 4",
    "点击 5",
};
} // namespace

const char* AudioManager::MusicTrackName(int index) {
    if (index < 0 || index >= kMusicTrackCount) return "";
    return kMusicTrackNames[index];
}

const char* AudioManager::MusicTrackPath(int index) {
    if (index < 0 || index >= kMusicTrackCount) return kMusicTrackPaths[0];
    return kMusicTrackPaths[index];
}

void AudioManager::SetMusicTrack(int index) {
    musicTrack_ = std::clamp(index, 0, kMusicTrackCount - 1);
}

const char* AudioManager::ClickSoundName(int index) {
    if (index < 0 || index >= kClickSoundCount) return "";
    return kClickSoundNames[index];
}

void AudioManager::SetClickSound(int index) {
    clickSoundIndex_ = std::clamp(index, 0, kClickSoundCount - 1);
}

// 效果 → 音频块（播放入口共用，避免 switch 重复）
Mix_Chunk* AudioManager::ChunkFor(SoundEffect effect) const {
    const int additional = static_cast<int>(effect) - static_cast<int>(SoundEffect::DEATH);
    if (additional >= 0 && additional < 31) return additionalSounds_[additional];
    if (effect >= SoundEffect::RADIO_HE && effect <= SoundEffect::RADIO_DECOY)
        return radio_[int(effect) - int(SoundEffect::RADIO_HE)];
    if (effect == SoundEffect::PICKUP) return additionalSounds_.back();
    if (effect == SoundEffect::DRYFIRE) return dryFireSound;
    switch (effect) {
        case SoundEffect::BUTTON_HOVER:     return buttonHoverSound;
        case SoundEffect::CLICK:
            return clickSounds_[static_cast<size_t>(
                std::clamp(clickSoundIndex_, 0, kClickSoundCount - 1))];
        case SoundEffect::DAGGER_FIRE:      return daggerSound;
        case SoundEffect::KATANA_SWING:     return daggerSound;
        case SoundEffect::HIT:              return hitSound;
        case SoundEffect::HEADSHOT:         return headshotSound ? headshotSound : hitSound;
        case SoundEffect::HEADSHOT_HELMET:  return headshotHelmetSound ? headshotHelmetSound : ChunkFor(SoundEffect::HEADSHOT);
        case SoundEffect::SNIPER_BOLT:      return weaponSwitch_[static_cast<size_t>(WeaponClass::Sniper)];
        case SoundEffect::KILL:             return killSound;

        case SoundEffect::GRENADE_THROW:   return grenadeThrowSound;
        case SoundEffect::THROW_HE:        return throwHeSound;
        case SoundEffect::THROW_FLASH:     return throwFlashSound;
        case SoundEffect::THROW_SMOKE:     return throwSmokeSound;
        case SoundEffect::EQUIP:            return equipSound;
        case SoundEffect::GRENADE_EXPLODE:  return grenadeExplodeSound;
        case SoundEffect::FLASH:        return flashSound;
        case SoundEffect::SMOKE:            return smokeSound;
        case SoundEffect::FIRE_IGNITE:      return fireIgniteSound;
        case SoundEffect::DECOY_EXPLODE:    return decoyExplodeSound;
        case SoundEffect::ROUND_T_WIN:        return roundTWinSound;
        case SoundEffect::ROUND_CT_WIN:       return roundCTWinSound;
        case SoundEffect::BOMB_PLANT:       return bombPlantSound;
        case SoundEffect::BOMB_DEFUSE:      return bombDefuseSound;
        case SoundEffect::BOMB_BEEP:        return bombBeepSound;
        case SoundEffect::FOOTSTEP:         return footstepSound;
        case SoundEffect::ARMOR_HIT:        return armorHitSound;

        case SoundEffect::RELOAD_GLOCK:      return reloadGlockSound;
        case SoundEffect::RELOAD_USP:        return reloadUspSound;
        case SoundEffect::RELOAD_DEAGLE:     return reloadDeagleSound;
        case SoundEffect::RELOAD_GALIL:      return reloadGalilSound;
        case SoundEffect::RELOAD_AK47:       return reloadAk47Sound;
        case SoundEffect::RELOAD_M4A1:       return reloadM4a1Sound;
        case SoundEffect::RELOAD_SHOTGUN:    return reloadShotgunSound;
        case SoundEffect::RELOAD_AWP:        return reloadAwpSound;

        default:                             return nullptr;
    }
}

Mix_Chunk* AudioManager::WeaponFireChunk(WeaponId id) const {
    const int idx = static_cast<int>(id);
    if (idx < 0 || idx >= static_cast<int>(weaponFire_.size())) return nullptr;
    return weaponFire_[static_cast<size_t>(idx)];
}

Mix_Chunk* AudioManager::NextFootstepChunk() {
    // Rotate takes, keeping playback independent of the simulation RNG.
    // Old asset remains a fallback if a new take is absent.
    for (std::size_t i = 0; i < footstepVariations_.size(); ++i) {
        const auto idx = footstepVariationIndex_++ % footstepVariations_.size();
        if (footstepVariations_[idx]) return footstepVariations_[idx];
    }
    return footstepSound;
}

Mix_Chunk* AudioManager::NextSurfaceStep(FootstepSurface surface, bool enclosed) {
    const size_t s = static_cast<size_t>(surface), space = enclosed ? 1 : 0;
    if (s >= surfaceSteps_.size() || (s == 0 && space == 0)) return NextFootstepChunk();
    auto& takes = surfaceSteps_[s][space];
    auto& index = surfaceStepIndex_[s][space];
    for (size_t i = 0; i < takes.size(); ++i)
        if (auto* chunk = takes[index++ % takes.size()]) return chunk;
    return NextFootstepChunk();
}

int AudioManager::PlayFootstepAt(FootstepSurface surface, bool enclosed, float x, float y,
                                 float lx, float ly, int channel) {
    constexpr float range = Tuning::FootstepHearRadius * Tuning::SpatialAudioRangeScale;
    const float dx = x - lx, dy = y - ly;
    if (!audioInitialized || std::hypot(dx, dy) >= range) return -1;
    const auto* world = roomEffects_ && acousticQuery_ ? acousticQuery_->World() : nullptr;
    const float transmission = world ? StepTransmission(*world, lx, ly, dx, dy) : 1.f;
    const auto gains = RoomResponse::FootstepPosition(dx, dy, range, transmission);
    auto* chunk = RoomVariant(NextSurfaceStep(surface, enclosed));
    if (!chunk) return -1;
    const int ch = Mix_PlayChannel(channel, chunk, 0);
    if (ch < 0) return -1;
    Mix_Volume(ch, int(gains.attenuation * effectsLevel_));
    Mix_SetPanning(ch, gains.left, gains.right);
    // SDL_mixer removes channel effects when playback ends or is replaced.
    if (static_cast<size_t>(ch) < footstepFilters_.size()) {
        auto& filter = footstepFilters_[ch];
        const bool bassHeavy = surface == FootstepSurface::Stone || surface == FootstepSurface::Wood;
        filter = RoomResponse::FootstepFilter(dx, dy, transmission, footstepHz_, bassHeavy);
        Mix_RegisterEffect(ch, FilterStep, nullptr, &filter);
    }
    return ch;
}

void AudioManager::PlaySurfaceFootstep(FootstepSurface surface, bool enclosed, float x, float y,
                                      float lx, float ly, bool spatial) {
    if (!audioInitialized) return;
    if (spatial) {
        PlayFootstepAt(surface, enclosed, x, y, lx, ly);
        return;
    }
    auto* chunk = RoomVariant(NextSurfaceStep(surface, enclosed));
    if (!chunk) return;
    const int channel = Mix_PlayChannel(-1, chunk, 0);
    if (channel < 0) return;
    Mix_Volume(channel, effectsLevel_);
    Mix_SetPanning(channel, 255, 255);
}

void AudioManager::ApplyEnvironmentVolumes() {
    if (!audioInitialized) return;
    Mix_Volume(kOutdoorAmbienceChannel, static_cast<int>(std::lround(effectsLevel_ * outdoorGain_)));
    Mix_Volume(kIndoorAmbienceChannel, static_cast<int>(std::lround(effectsLevel_ * indoorGain_)));
}

void AudioManager::UpdateEnvironmentAudio(AmbientProfile profile, bool enclosed, float dt) {
    if (!audioInitialized || ambiencePaused_) return;
    indoor_=enclosed;
    size_t index = static_cast<size_t>(profile);
    if (index >= outdoorAmbience_.size()) return;
    if (activeAmbience_ != profile) {
        Mix_HaltChannel(kOutdoorAmbienceChannel);
        outdoorGain_ = 0.0f;
        activeAmbience_ = profile;
    }
    auto startLoop = [](int channel, Mix_Chunk* chunk) {
        if (!chunk || Mix_Playing(channel)) return;
        Mix_Volume(channel, 0);
        Mix_SetPanning(channel, 255, 255);
        Mix_PlayChannel(channel, chunk, -1);
    };
    startLoop(kOutdoorAmbienceChannel, outdoorAmbience_[index]);
    startLoop(kIndoorAmbienceChannel, indoorAmbience_);
    const float smooth = 1.0f - std::exp(-std::max(0.0f, dt) * 3.5f);
    // Keep the atmospheric bed subtle and below intermittent directional cues.
    outdoorGain_ += ((enclosed ? .06f : .42f) - outdoorGain_) * smooth;
    indoorGain_ += ((enclosed ? .35f : .015f) - indoorGain_) * smooth;
    ApplyEnvironmentVolumes();
}

void AudioManager::PauseEnvironmentAudio(bool paused) {
    ambiencePaused_ = paused;
    if (!audioInitialized) return;
    if (paused) {
        Mix_Pause(kOutdoorAmbienceChannel);
        Mix_Pause(kIndoorAmbienceChannel);
    } else {
        Mix_Resume(kOutdoorAmbienceChannel);
        Mix_Resume(kIndoorAmbienceChannel);
    }
}

void AudioManager::StopEnvironmentAudio() {
    indoor_=false;
    if (audioInitialized) {
        Mix_HaltChannel(kOutdoorAmbienceChannel);
        Mix_HaltChannel(kIndoorAmbienceChannel);
    }
    activeAmbience_ = AmbientProfile::Count;
    outdoorGain_ = indoorGain_ = 0.0f;
    ambiencePaused_ = false;
}

Mix_Chunk* AudioManager::NextDaggerChunk() {
    // Rotate the short game foley variations independently of gameplay RNG.
    // Keep the original sound as a fallback for a missing replacement.
    for (std::size_t i = 0; i < daggerVariations_.size(); ++i) {
        const auto idx = daggerVariationIndex_++ % daggerVariations_.size();
        if (daggerVariations_[idx]) return daggerVariations_[idx];
    }
    return daggerSound;
}

Mix_Chunk* AudioManager::WeaponSwitchChunk(WeaponId id) const {
    const auto weaponIdx = static_cast<size_t>(id);
    if (id == WeaponId::None || weaponIdx >= weaponSwitchById_.size()) return nullptr;
    if (weaponSwitchById_[weaponIdx]) return weaponSwitchById_[weaponIdx];
    const size_t idx = static_cast<size_t>(WeaponDB::Get(id).cls);
    if (idx >= weaponSwitch_.size()) return nullptr;
    return weaponSwitch_[idx];
}

void AudioManager::PlaySound(SoundEffect effect, float volume) {
    const int channel = PlaySoundTracked(effect);
    if (channel >= 0) Mix_Volume(channel, static_cast<int>(effectsLevel_ * std::clamp(volume, 0.0f, 1.0f)));
}

void AudioManager::PlayWeaponFire(WeaponId id) {
    if (!audioInitialized) return;

    Mix_Chunk* targetChunk = WeaponFireChunk(id);
    if (!targetChunk) return;

    // 自动武器共用专用通道：新枪声覆盖上一发，避免通道耗尽后失声
    const bool autoWeapon = WeaponDB::Get(id).automatic;
    const int chan = Mix_PlayChannel(autoWeapon ? CHANNEL_AUTO_FIRE : -1,
                                     RoomVariant(targetChunk), 0);
    if (chan < 0) return;
    Mix_Volume(chan, effectsLevel_);
    Mix_SetPanning(chan, 255, 255);
}

void AudioManager::PlayKnife(int model, bool swing, int channel) {
    if (!audioInitialized) return;
    auto* clip = (swing ? knifeSwing_ : knifeDraw_)[Knives::Validated(model)];
    if (!clip) clip = swing ? NextDaggerChunk() : WeaponSwitchChunk(WeaponId::Knife);
    PlayChunkAt(clip, 0, 0, 0, 0, swing ? Tuning::HearKnifeRadius : Tuning::HearSwitchRadius, channel);
}

void AudioManager::PlayWeaponSwitch(WeaponId id) {
    if (!audioInitialized) return;

    Mix_Chunk* targetChunk = WeaponSwitchChunk(id);
    if (!targetChunk) return;

    const int chan = Mix_PlayChannel(-1, RoomVariant(targetChunk), 0);
    if (chan < 0) return;
    Mix_Volume(chan, effectsLevel_);
    Mix_SetPanning(chan, 255, 255);
}

void AudioManager::PlaySwitchOnChannel(WeaponId id,float x,float y,float lx,float ly,bool local,int channel) {
    PlayChunkAt(WeaponSwitchChunk(id),local?lx:x,local?ly:y,lx,ly,Tuning::HearSwitchRadius,channel);
}

Mix_Chunk *AudioManager::RoomVariant(Mix_Chunk *source, bool blocked) {
    if (!roomEffects_ || !source || (!blocked && !indoor_))
        return source;
    const int mode = int(indoor_) + 2 * int(blocked);
    for (auto &clip : roomClips_)
        if (clip.source == source && clip.mode == mode)
            return &clip.chunk;
    int hz = 0, channels = 0;
    Uint16 format = 0;
    if (!Mix_QuerySpec(&hz, &format, &channels) || format != AUDIO_S16SYS || channels != 2 ||
        source->alen % 4 || roomBytes_ + source->alen + size_t(hz) * 4 > 32u * 1024 * 1024)
        return source;
    auto pcm = RoomResponse::Render(reinterpret_cast<const int16_t *>(source->abuf), int(source->alen / 4), hz,
                                    indoor_, blocked);
    if (pcm.empty())
        return source;
    // Stable addresses until Mix_HaltChannel in Clean. No eviction under a playing channel.
    roomClips_.push_back({source, mode, std::move(pcm)});
    auto &clip = roomClips_.back();
    clip.chunk.abuf = reinterpret_cast<Uint8 *>(clip.pcm.data());
    clip.chunk.alen = Uint32(clip.pcm.size() * sizeof(int16_t));
    clip.chunk.volume = source->volume;
    roomBytes_ += clip.chunk.alen;
    return &clip.chunk;
}

int AudioManager::PlayChunkAt(Mix_Chunk* chunk, float sourceX, float sourceY,
                             float listenerX, float listenerY, float range, int channel) {
    range *= Tuning::SpatialAudioRangeScale;
    if (!audioInitialized || !chunk || (channel < 0 && std::hypot(sourceX-listenerX,sourceY-listenerY)>=range)) return -1;

    const bool blocked = roomEffects_ && acousticQuery_ && (sourceX != listenerX || sourceY != listenerY) &&
                         !acousticQuery_->HasLineOfSight(listenerX, listenerY, sourceX, sourceY);
    const int chan = Mix_PlayChannel(channel, RoomVariant(chunk, blocked), 0);
    if (chan < 0) return -1;

    PositionChannel(chan, sourceX, sourceY, listenerX, listenerY, 24.f, range);
    return chan;
}

void AudioManager::PositionChannel(int chan, float sourceX, float sourceY,
                                  float listenerX, float listenerY, float fullRange, float maxRange) {
    if (!audioInitialized || chan < 0 || !Mix_Playing(chan)) return;
    // ---- 声像：由「声源相对玩家的世界位置」决定 ----
    // 俯视视角镜头不做旋转，因此屏幕水平方向恒等于世界 +x。
    // 注意：这里刻意不使用玩家朝向，避免转身时左右声道跟着翻转。
    const float dx = sourceX - listenerX;
    const float dy = sourceY - listenerY;
    const auto gains = RoomResponse::Position(dx, dy, fullRange, maxRange);
    Mix_SetPanning(chan, gains.left, gains.right);
    Mix_Volume(chan, int(gains.attenuation * effectsLevel_));
}

void AudioManager::PlaySoundAt(SoundEffect effect, float sourceX, float sourceY,
                               float listenerX, float listenerY) {
    PlaySoundTrackedAt(effect, sourceX, sourceY, listenerX, listenerY);
}

void AudioManager::PlayTeammateShotAt(WeaponId id, float x, float y, float lx, float ly) {
    const int ch = PlayChunkAt(WeaponFireChunk(id), x, y, lx, ly, GunshotRadius(WeaponDB::Get(id)));
    if (ch >= 0) Mix_Volume(ch, static_cast<int>(std::lround(Mix_Volume(ch, -1) * .65)));
}

bool AudioManager::ObjectiveVoicePlaying() const {
    return audioInitialized && Mix_Playing(kObjectiveVoiceChannel) != 0;
}

void AudioManager::PlayWeaponFireAt(WeaponId id, float sourceX, float sourceY,
                                    float listenerX, float listenerY) {
    PlayChunkAt(WeaponFireChunk(id),sourceX,sourceY,listenerX,listenerY,GunshotRadius(WeaponDB::Get(id)));
}

void AudioManager::PlayWeaponSwitchAt(WeaponId id, float sourceX, float sourceY,
                                      float listenerX, float listenerY) {
    PlayChunkAt(WeaponSwitchChunk(id),sourceX,sourceY,listenerX,listenerY,Tuning::HearSwitchRadius);
}

void AudioManager::UpdateVolumes() {
    if (!audioInitialized) return;

    const int effectiveMaster = masterMuted ? 0 : masterVolume;
    const int musicLevel = effectiveMaster * musicVolume * MIX_MAX_VOLUME / 10000;
    const int newEffectsLevel = effectiveMaster * effectsVolume * MIX_MAX_VOLUME / 10000;

    const int oldEffectsLevel = effectsLevel_;
    effectsLevel_ = newEffectsLevel;
    Mix_VolumeMusic(musicLevel);
    if (newEffectsLevel == 0) {
        Mix_Volume(-1, 0);
    } else if (oldEffectsLevel > 0) {
        // 按比例缩放正在播放的通道音量，保留 3D 距离衰减
        const int numCh = Mix_AllocateChannels(-1);
        for (int ch = 0; ch < numCh; ++ch) {
            if (!Mix_Playing(ch)) continue;
            const int curVol = Mix_Volume(ch, -1);
            const int scaled = std::clamp(curVol * newEffectsLevel / oldEffectsLevel, 0, MIX_MAX_VOLUME);
            Mix_Volume(ch, scaled);
        }
    } else {
        Mix_Volume(-1, newEffectsLevel);
    }
    ApplyEnvironmentVolumes();
}

void AudioManager::SetMasterVolume(int vol) {
    masterVolume = std::clamp(vol, 0, 100);
    masterMuted = false;
    UpdateVolumes();
}

void AudioManager::SetMusicVolume(int vol) {
    musicVolume = std::clamp(vol, 0, 100);
    UpdateVolumes();
}

void AudioManager::SetEffectsVolume(int vol) {
    effectsVolume = std::clamp(vol, 0, 100);
    UpdateVolumes();
}

void AudioManager::ToggleMute() {
    masterMuted = !masterMuted;
    UpdateVolumes();
}

void AudioManager::SetMuted(bool mute) {
    masterMuted = mute;
    UpdateVolumes();
}

void AudioManager::StopEffects() {
    if (audioInitialized) Mix_HaltChannel(-1);
    StopEnvironmentAudio();
}

void AudioManager::StopChannel(int& channel) {
    if (channel < 0) return;
    if (audioInitialized) Mix_HaltChannel(channel);
    channel = -1;
}

void AudioManager::SetChannelPaused(int channel, bool paused) {
    if (!audioInitialized || channel < 0) return;
    if (paused) Mix_Pause(channel);
    else Mix_Resume(channel);
}

int AudioManager::PlaySoundTracked(SoundEffect effect, int channel) {
    if (!audioInitialized) return -1;
    Mix_Chunk* chunk = effect == SoundEffect::FOOTSTEP ? NextFootstepChunk() :
        (effect == SoundEffect::DAGGER_FIRE || effect == SoundEffect::KATANA_SWING)
            ? NextDaggerChunk() : ChunkFor(effect);
    if (!chunk) return -1;
    if (effect >= SoundEffect::RADIO_HE && effect <= SoundEffect::RADIO_DECOY) {
        if (ObjectiveVoicePlaying()) return -1;
        channel = kObjectiveVoiceChannel;
    }
    if (channel < 0 && (effect == SoundEffect::BOMB_DEFUSE || effect == SoundEffect::BOMB_PLANT ||
                        effect == SoundEffect::ROUND_T_WIN || effect == SoundEffect::ROUND_CT_WIN))
        channel = kObjectiveVoiceChannel;
    const int playingChannel = Mix_PlayChannel(channel, chunk, 0);
    if (playingChannel >= 0) {
        Mix_Volume(playingChannel, effectsLevel_);
        Mix_SetPanning(playingChannel, 255, 255);
    }
    return playingChannel;
}

static float SoundRange(SoundEffect effect) {
    float range = Tuning::HearReloadRadius;
    switch (effect) {
        case SoundEffect::PULL_PIN: case SoundEffect::THROW_HE: case SoundEffect::THROW_FLASH:
        case SoundEffect::THROW_SMOKE: case SoundEffect::GRENADE_THROW: range=Tuning::HearThrowRadius; break;
        case SoundEffect::KATANA_SWING: case SoundEffect::DAGGER_FIRE: range=Tuning::HearKnifeRadius; break;
        case SoundEffect::DEATH: range=Tuning::HearDeathRadius; break;
        case SoundEffect::DECOY_EXPLODE: range=Tuning::HearExplosionRadius; break;
        case SoundEffect::FOOTSTEP: range = Tuning::FootstepHearRadius; break;
        case SoundEffect::BOMB_PLANTING: range = Tuning::PlantHearRadius; break;
        case SoundEffect::BOMB_DEFUSING: case SoundEffect::BOMB_DEFUSING_KIT: range = Tuning::DefuseHearRadius; break;
        case SoundEffect::BOMB_PLANT: range = Tuning::HearPlantedRadius; break;
        case SoundEffect::BOMB_DEFUSE: range = Tuning::HearDefusedRadius; break;
        case SoundEffect::BOMB_BEEP: range = Tuning::HearBombBeepRadius; break;
        case SoundEffect::BOMB_EXPLODE: case SoundEffect::GRENADE_EXPLODE: range = Tuning::HearExplosionRadius; break;
        case SoundEffect::FLASH: range = Tuning::HearFlashRadius; break;
        case SoundEffect::SMOKE: case SoundEffect::FIRE_IGNITE: range = Tuning::HearSmokeRadius; break;
        default: break;
    }
    return range;
}

int AudioManager::PlaySoundTrackedAt(SoundEffect effect, float x, float y,
                                     float listenerX, float listenerY, int channel) {
    if (effect == SoundEffect::FOOTSTEP)
        return PlayFootstepAt(FootstepSurface::Stone, false, x, y, listenerX, listenerY, channel);
    if (effect == SoundEffect::DAGGER_FIRE || effect == SoundEffect::KATANA_SWING) {
        if (!audioInitialized || (channel < 0 && std::hypot(x-listenerX,y-listenerY) >=
            SoundRange(effect) * Tuning::SpatialAudioRangeScale))
            return -1;
        return PlayChunkAt(NextDaggerChunk(),x,y,listenerX,listenerY,SoundRange(effect),channel);
    }
    return PlayChunkAt(ChunkFor(effect),x,y,listenerX,listenerY,SoundRange(effect),channel);
}

void AudioManager::UpdateTrackedSoundAt(int channel, SoundEffect effect, float x, float y,
                                      float listenerX, float listenerY) {
    PositionChannel(channel, x, y, listenerX, listenerY, 24.0f,
                    SoundRange(effect) * Tuning::SpatialAudioRangeScale);
}
