# 2026-12-27 游戏体验、战绩界面与战场动效

## 用户确认范围

- 跑图训练：默认三名被动 BOT，可增加、删除、移动、固定/移动、自动复活；Esc 暂停界面提供无限弹药、清场和重置。无持久化多点或投掷收藏功能；原纸靶训练保留。
- 死斗：连续击杀 HUD 提示及跨对局个人最佳纪录，兼容旧存档。
- 九图环境音：按现有地图区域区分地面材质、室内外，脚步材质变体 36 个、环境循环 5 个，共 41 个 PCM 音效；原始四个基础脚步保留。基础脚步后续由 ElevenLabs 更新时，运行 `tools/prepare_environment_audio.py` 重生成派生音效并同步资源。
- 地图载入：真实阶段进度、缓存菜单画面缩放、加载完成卡片连续淡入，取消硬等待；阵营选择在加载淡入后显示，不再被网络清理误清。
- 观战（17:15 用户最新要求覆盖早期版本）：单机及联机均只允许跟随存活队友；Space/WASD 自由平移采用队友共享视野与听音，禁止敌方视角及全图透视。C4 镜头及 F2 保留。详见 spectator-teammate-only-20261227.md。
- 实时战绩与最终结算：统一深 slate / steel 调色，T 暖色、CT 冷色；清楚的比分、击杀、死亡、K/D、MVP、本人高亮；死斗单独个人排名。保持原操作和规则。
- 动效：原创分片遮罩字形、横向光阑、扫描边线与停留/收束，接入回合开始、胜利、中场换边、连杀。上传的动效示例 4.94 秒，采用分层字形和横向裂变：仅借鉴视觉原理，不复制原标识、视频或音频。
- 战场：短时非对称撞击火花、墙面尘光、投掷物飞行拖影/接触阴影、双层冲击波与余烬。只改变呈现，遵守原视野、烟雾裁剪、数量上限，不改变模拟规则与伤害。

## 设计参考（仅借鉴层级、可读性与运动设计）

- [Riot Games: Preview the future of VALORANT's interface](https://playvalorant.com/en-gb/news/game-updates/preview-the-future-of-valorant-s-interface/)
- [Riot Games: VALORANT Patch Notes 13.06](https://playvalorant.com/en-us/news/game-updates/valorant-patch-notes-13-06/)
- [Apex Legends TDM UI example](https://tracker.gg/checkpoint/articles/a-complete-guide-to-team-deathmatch-in-apex-legends)
- [Manuel does Motion: Lines Text Reveal](https://www.youtube.com/watch?v=8xqtiVLjfps)
- [Game UI Motion: Timing, Amount of Change, and Easing](https://gameanimation.info/en/archives/5418)
- [Game Developer: Squeezing more juice out of your game design](https://www.gamedeveloper.com/design/squeezing-more-juice-out-of-your-game-design-)

音效由原有许可素材与本地原创非音乐合成制作，没有购买额外项目；参考视觉未直接导入其他游戏素材。

## 验收入口

`gameplay_tests --training / --deathmatch-feedback / --environment-audio / --loading-polish / --spectator-camera / --scoreboard-redesign / --kinetic-typography / --battlefield-vfx`。
补充 `--gameplay-polish`、`--footstep-audio`、`--spatial-range`、`--immersive-hud`、`--spotlight-menu`、`--experience`；`pixelsim_event_test`、`area_control_test`、`pixelnet_e2e_test`。

实际渲染采样位于 `build-tests/build-evidence/` 对应专项目录，逐项日志位于 `build-evidence/gameplay-next-20261227/`。

最终 Windows 构建：14 个客户端专项/回归执行共 3,492 个通过、0 失败（其中 experience 2,342）；`pixelsim_event_test` 210、`area_control_test` 124、`pixelnet_e2e_test` 147 均通过；合计 3,973 个检查。`build-release/EngineApp.exe` 与 `PixelServer.exe` 构建成功，环境音效 41/41 个运行时资源 SHA-256 与源文件一致。实际界面验证支持 1280×720、1920×1080、1024×768，战场动效在 Dust2 和 Ancient 实图多时间采样。截图和动效关键帧概览在 QA 证据目录中。
