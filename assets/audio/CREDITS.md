# 音频素材授权与来源

`sfx_headshot.wav` 为使用 ElevenLabs Sound Effects v3 生成的闷实入体拟音，经低通、裁剪并转为单声道。拉栓反馈复用本目录的 `switch_sniper.wav`。

## 战术无线电与回合播报

投掷播报只发给本方，分别使用 `voice_radio_he.wav`、`voice_radio_smoke.wav`、`voice_radio_flash.wav`、`voice_radio_fire.wav` 和 `voice_radio_decoy.wav`。燃烧瓶和燃烧弹共用一条。队内广播间隔至少 1.25 秒，目标播报优先。
这些英文测试录音使用 ElevenLabs 免费方案生成，仅限非商业用途。[官方许可说明](https://elevenlabs.io/docs/help-center/legal/can-i-publish-the-content-i-generate-on-the-platform)规定，免费期生成的内容在升级后仍受原许可限制。商业发行前请在有商用许可的方案下重新生成并替换。非商用公开分享时按官方要求在标题中标注 elevenlabs.io 或 11.ai。

模型为 `eleven_v4`。投掷使用 Harry（`SOYHLrjzK2X1ezoPC6cr`），回合结算使用 Daniel（`onwK4e9ZLuTAKqWW03F9`）。保留游戏内中文字幕。原始素材与文件对应如下。

| 文件 | 台词 | ElevenLabs 生成 ID |
| --- | --- | --- |
| `voice_radio_he.wav` | Frag out! | `bB4FWTexQp8XUZUSX8g5` |
| `voice_radio_flash.wav` | Flash out! | `xkklYwJl8OsdVyJJZSvt` |
| `voice_radio_smoke.wav` | Smoke out! | `tSPFI9E6Oyd9GljROTgk` |
| `voice_radio_fire.wav` | Incendiary out! | `O8SDOKbFzRrBIk3H32tg` |
| `voice_radio_decoy.wav` | Decoy out! | `pdTQcnjb30U9xk2pf1ED` |
| `voice_round_t_win.wav` | Terrorists win. | `JtZpu83TR0Q7Tu0YlpXe` |
| `voice_round_ct_win.wav` | Counter-terrorists win. | `P1q6Xlv10ce49Y2SfPIY` |
| `voice_round_win.wav` | Round won. | `G7BJJGnrdLlz6PFTwWkp` |
| `voice_round_loss.wav` | Round lost. | `tgtHliJ5nR7JoksJwqx6` |

运行 `py tools/import_elevenlabs_radio.py --help` 查看输入约定。导入器用 FFmpeg 裁剪首尾、微调语速、带通滤波、压缩和统一响度。

回合结算按实际获胜阵营播放。T 方和 CT 方各使用一条 Daniel 的独立录音。旧版 `voice_round_win.wav` 和 `voice_round_loss.wav` 仅保留为历史素材。使用 `py tools/import_elevenlabs_radio.py <takes> --round-only` 可单独导入两条结算音频。
建议使用 44.1 kHz、16 位 PCM，单句控制在 1 秒左右。重新启动时载入，未提供的音频保持静音。
下包或拆包提示仍在播放时，回合播报会稍后响起。

## 枪声（`fire_*.wav`）

除 `fire_zeus.wav`（程序合成）外，全部由 **Freesound** 素材包
[“Real Gun Sounds” by areniporgen（pack 38798）](https://freesound.org/people/areniporgen/packs/38798/)
裁剪而来。以下记录原始素材和后续混音处理。

本轮使用仓库现有素材调整了 AK-47、M4A4、AUG、SCAR-20、SSG 08、MAG-7、短管霰弹枪、XM1014、双持贝瑞塔和 Five-SeveN。
处理包括单声道转换、低频清理、起音校正、分频混合、软限幅与尾部淡出，输出 44.1 kHz、16 位单声道 WAV。
AK-47 叠加了 Galil AR 的短起音，M4A4 叠加 FAMAS，SCAR-20 叠加 SG 553。三把霰弹枪混入 Nova 的低中频，短管还混入 MAG-7，MAG-7 混入 XM1014。AK-47 使用的 SIG 716 素材继续按下表 CC BY 4.0 署名。

| 素材 | 授权 | 链接 |
|---|---|---|
| Glock-19X | CC0 1.0 | https://freesound.org/s/828786/ |
| HK USP45 | CC0 1.0 | https://freesound.org/s/734062/ |
| SIG P220（外景） | CC0 1.0 | https://freesound.org/s/712085/ |
| Colt 1911 | CC0 1.0 | https://freesound.org/s/740897/ |
| Vektor CP1 | CC0 1.0 | https://freesound.org/s/712087/ |
| Glock-20SF | CC0 1.0 | https://freesound.org/s/734055/ |
| ASP Pistol | CC0 1.0 | https://freesound.org/s/734061/ |
| SIG P226 Legion | CC0 1.0 | https://freesound.org/s/711549/ |
| Desert Eagle | CC0 1.0 | https://freesound.org/s/712310/ |
| S&W M&P 9 | **CC BY 4.0** | https://freesound.org/s/692587/ |
| Colt Model 733 | CC0 1.0 | https://freesound.org/s/704511/ |
| HK MP7（消音） | CC0 1.0 | https://freesound.org/s/732250/ |
| Saiga MK-106 | CC0 1.0 | https://freesound.org/s/696023/ |
| Colt M4A1 SOCOM | CC0 1.0 | https://freesound.org/s/737569/ |
| FN SCAR-H | CC0 1.0 | https://freesound.org/s/702225/ |
| SIG 716 | **CC BY 4.0** | https://freesound.org/s/692584/ |
| Blaser Tactical 2 | CC0 1.0 | https://freesound.org/s/692209/ |
| McMillan TAC-50 | CC0 1.0 | https://freesound.org/s/737570/ |
| HK G3 | CC0 1.0 | https://freesound.org/s/712577/ |
| Remington 870 | CC0 1.0 | https://freesound.org/s/702672/ |

### 文件 → 素材对照

| 文件 | 素材 |
|---|---|
| `fire_glock18.wav` | Glock-19X |
| `fire_usp_s.wav`、`fire_ump45.wav` | HK USP45 |
| `fire_p2000.wav`、`fire_p90.wav` | SIG P220（外景） |
| `fire_dualberettas.wav` | Colt 1911 |
| `fire_p250.wav` | Vektor CP1 |
| `fire_fiveseven.wav` | Glock-20SF |
| `fire_tec9.wav` | ASP Pistol |
| `fire_cz75.wav` | SIG P226 Legion |
| `fire_deagle.wav` | Desert Eagle |
| `fire_r8revolver.wav` | S&W M&P 9（CC BY 4.0） |
| `fire_mac10.wav`、`fire_aug.wav` | Colt Model 733 |
| `fire_mp9.wav`、`fire_mp7.wav` | HK MP7（消音） |
| `fire_mp5sd.wav` | HK MP7（消音，额外低通） |
| `fire_galilar.wav` | Saiga MK-106 |
| `fire_famas.wav`、`fire_m4a4.wav` | Colt M4A1 SOCOM |
| `fire_m4a1s.wav` | Colt M4A1 SOCOM（额外低通） |
| `fire_sg553.wav`、`fire_scar20.wav` | FN SCAR-H |
| `fire_ak47.wav` | SIG 716（CC BY 4.0）和 Saiga MK-106 |
| `fire_negev.wav` | SIG 716（CC BY 4.0） |
| `fire_ssg08.wav` | Blaser Tactical 2 |
| `fire_awp.wav` | McMillan TAC-50 |
| `fire_g3sg1.wav`、`fire_m249.wav` | HK G3 |
| `fire_nova.wav`、`fire_xm1014.wav`、`fire_sawedoff.wav`、`fire_mag7.wav` | Remington 870 |
| `fire_zeus.wav` | 程序合成（白噪声 + 下滑音） |

CC BY 4.0 素材在使用时需保留署名。本项目通过本文件与
[`tools/ASSET_SPEC.md`](../../tools/ASSET_SPEC.md) 第 5 节进行署名。

## 切枪音效（`switch_*.wav`）

下表为原类别兜底素材，来自 **Freesound**，按原项目记录为 **CC0 1.0（公共领域）**。
裁剪为 44.1kHz / 16bit / 单声道、峰值 -1 dBFS。原始下载与候选素材见
`prev_assets/weapon_switch_sounds/`。

| 文件 | 素材 | 链接 |
|---|---|---|
| `switch_pistol.wav` | Pistol Draw Unholster by nioczkus | https://freesound.org/s/377145/ |
| `switch_smg.wav` | Rifle_Equip1 by BaggoNotes | https://freesound.org/s/784753/ |
| `switch_rifle.wav` | Generic Rifle Cock by GameWithBepis | https://freesound.org/s/561471/ |
| `switch_sniper.wav` | Barrett M82A1 Charging Handle by qubodup | https://freesound.org/s/855598/ |
| `switch_shotgun.wav` | Shotgun Pump by Dentrabert | https://freesound.org/s/673320/ |
| `switch_mg.wav` | Gun draw holster by huddwink | https://freesound.org/s/239959/ |
| `switch_knife.wav` | Knife Draw by neilsher | https://freesound.org/s/411741/ |
| `switch_grenade.wav` | Equip Item, Weapon or Armor (metallic) by harrisonlace | https://freesound.org/s/829499/ |
| `switch_c4.wav` | Equip Item, Weapon or Armor (metallic) by harrisonlace | https://freesound.org/s/829499/ |

42 个可装备武器和道具各自使用独立切换音效，加载时统一短时响度。上表仅作缺失素材时的类别兜底，原狙击拉栓声保持独立。未重新核实每段命名录音的录制型号和许可，公开发行前应核对来源。

Glock-18、MP5SD、Nova、M249、HE 和 C4 的新版音效由 `tools/prepare_equip_foley.py` 剪配，均为 44.1 kHz 单声道 PCM16。素材取自项目内的 `sfx_equip.mp3`、`sfx_pickup.wav`、对应枪械的换弹录音及 `knives/` 中 cleaver、puukko、dirk 的机械声。各段取样位置和混合比例见脚本。HE 未使用拔销声，C4 未使用安装或倒计时提示音。

## 主菜单音乐（`music_*.ogg`）

大厅播放器和设置页共用七首曲目。以下四首为本项目用 Sound 生成的原创器乐作品，未使用参考录音或现有歌曲。游戏使用 44.1 kHz 立体声 Ogg Vorbis 版本，导出时统一响度并整理了曲尾。《余烬》剪去了段落间的长静音。

| 文件 | 曲目 | 时长 | 风格 |
|---|---|---|---|
| `music_dawn.ogg` | 破晓时分 | 113.7s | 管弦与电子 |
| `music_neon.ogg` | 霓虹公路 | 120.0s | 合成器与电吉他 |
| `music_ember.ogg` | 余烬 | 105.4s | 器乐摇滚 |
| `music_tide.ogg` | 午夜潮汐 | 108.0s | 融合爵士 |

原有三首曲目按仓库记录为 **CC0 1.0**。

| 文件 | 曲目 | 时长 | 来源 |
|---|---|---|---|
| `music_menu.ogg` | Menu Music by wipics | 66.9s | https://opengameart.org/content/menu-music-1 |
| `music_menu_cyber.ogg` | Cyberpunk Menu Music by ZaninDevelopers | 12.8s | https://opengameart.org/content/cyberpunk-menu-music |
| `music_menu_calm.ogg` | Simple menu/background music loop by polosik | 119.8s | https://opengameart.org/content/simple-menubackground-music-loop |

- 播放器支持列表循环、单曲循环、暂停和拖动进度。进入对局时停止播放。
- 原始下载与 WAV 备选见 `prev_assets/menu_music/`。

## UI 音效（`ui_click_*.ogg` / `ui_hover.ogg`）

- 素材：**UI Audio** by Kenney（Kenney Vleugels）
- 来源：https://kenney.nl/assets/ui-audio
- 授权：CC0 1.0（公共领域，无需署名）
- 使用：
  - `ui_click_1.ogg` ← `click3.ogg`（默认，0.09s）
  - `ui_click_2.ogg` ← `click1.ogg`
  - `ui_click_3.ogg` ← `click2.ogg`
  - `ui_click_4.ogg` ← `click4.ogg`
  - `ui_click_5.ogg` ← `click5.ogg`
  - `ui_hover.ogg` ← `rollover2.ogg`（0.06s）
- 设置 → 音频 →「按钮音效」可切换 5 种点击声（切换时立即试听）。
- 原始压缩包：`prev_assets/ui_sounds/kenney_ui-audio.zip`
## 爆炸 / 匕首 / 燃烧音效（本次替换）

- 素材：**150 Combat Sound Effects** by untamedpixels（CC0 1.0 合集）
- 来源：https://opengameart.org/content/150-combat-sound-effects
- 原始压缩包：`prev_assets/combat_sfx/150gameeffectsounds.zip`
- 使用：
  - `fx_explosion.wav` ← `low_frequency_explosion_000`（高爆雷爆炸，2s）
  - `fx_decoy.wav` ← `explosion_crunch_000`（诱饵弹爆炸，0.78s）
  - `fx_ignite.wav` ← `Fire Spell Impact 1`（燃烧弹点燃）
  - `melee_knife.wav` ← `knife_slice`（匕首挥砍，0.51s）
- 授权：CC0 1.0，合集内为多位作者的 CC0 素材，无需署名（见包内 LICENSES.txt）。

## 其他音效

`reload_*`、`throw_*`、`fx_flash`、`fx_smoke`、`bomb_*`、`round_*`、`sfx_*`
为项目原有素材，本次只做了统一重命名，未改变内容。

## Footstep variants (2026-12-27)

Four new isolated shoe contacts generated with the project's ElevenLabs Sound Effects MCP connection, model `eleven_text_to_sound_v3`. Generation IDs in file order are thSGh1pPNPnkc5ZxkCa5, 06sezB4PG9TC506lKNuq, C7ZZksq2lsRN6PznZu8Z and u3BvLZjo9gn20QHc5BOV. The four `sfx_footstep_N.wav` takes are mono 44.1 kHz PCM. Leading silence was trimmed, sub-bass filtered and tails tapered. Each take matches the RMS of its predecessor. Original `sfx_footstep.mp3` retained. Confirm the applicable account's distribution rights before commercial release.

新增浅水、碎石、瓷砖、沙地四种脚步声。`tools/prepare_extra_steps.py` 将两段由 Sound 原创生成的靴底着地与水花录音和项目基础脚步混合。每种地面有室内和室外各四段音效，共 32 个 44.1 kHz 单声道 PCM16 文件。具体地面按地图的 Tiled 区域名选取。

## Surface footsteps and atmosphere (2026-12-27)

`tools/prepare_environment_audio.py` derives the 36 indoor/outdoor step files from these four takes. Outdoor stone uses the base takes directly. The five original 12-second procedural environment loops are unchanged.

## AK-specific switch foley (2026-12-27)

`switch_ak47.wav` is a 0.335-second edit using the project's existing `sfx_equip.mp3` and `sfx_pickup.wav` recordings. The original generic rifle clip `switch_rifle.wav` remains unchanged as the class fallback; the AK47-specific route uses only this new composite. No externally downloaded content or third-party generation was used. The source recordings remain unchanged, and the edit script and prior clip are backed up in `build-evidence/ak-switch-refine-20261227`.

## 2026-12-27 游戏音效重制（SSG08 / 匕首）

- `fire_ssg08.wav`：从项目现有已署名的 `fire_g3sg1.wav`、`fire_famas.wav`、`fire_awp.wav` 混音制作的独立 0.375 秒游戏音效，非新实录或 ElevenLabs 输出。来源文件未修改，旧版及流程备份见 `build-evidence/ssg08-audio-refine-20261227/`。
- `switch_knife_v2.wav`：项目现有 `switch_knife.wav`（Knife Draw / neilsher）、`sfx_equip.mp3` 与 `sfx_pickup.wav` 的短促处理组合，新版 0.300 秒；原素材保留。
- `melee_knife_1.wav`、`melee_knife_2.wav`、`melee_knife_3.wav`：原有 `melee_knife.wav`（knife_slice）剪辑和原创非音乐程序化宽带拟音组合，各 0.240 / 0.270 / 0.290 秒，作为游戏的三种独立挥刀音效，不含命中提示音。源素材保留；工具 `tools/prepare_knife_audio.py`，备份和 PCM 审计见 `build-evidence/knife-audio-20261227/`。
- `knives/*_draw.wav` 和 `knives/*_swing.wav` 用 Sound 生成的两组原创机械声与破风声制作。`tools/mix_knife_foley.py` 为每种刀型选取不同片段，调整速度与叠加时序，输出 20 对 48 kHz 单声道 PCM16 音效。命中反馈沿用游戏原有逻辑。
- 本轮未使用第三方音频生成服务或下载外部音源。

### 换弹音效游戏时长重制（2026-12-27）

28 个 `reload_*_timed.wav` 由项目现有已署名 `reload_*.mp3` 进行保留音高的时间调整或保留瞬态的拟音重剪；长而稀疏的音效增加少量项目原有 `sfx_equip.mp3` / `sfx_pickup.wav` 的纹理。非 ElevenLabs 新生成。44.1 kHz 单声道 PCM，长度按 WeaponDB 的游戏 `reloadTime` 匹配至单采样精度；实际尾音结束距目标不超过 50ms。原 MP3 全部未修改，5 个原本匹配的路由不替换。复现工具 `tools/retime_reload_sfx.py`、审计及源/输出 SHA256：`build-evidence/reload-audio-20261227/audit.csv`。
