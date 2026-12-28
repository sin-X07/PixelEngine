# 训练小镇与脚步声复核（2026-12-27 晚间）

[实机拖动对照和脚步试听](../build-evidence/town-real/show.html)　[改造前](../build-evidence/town-real/before/720/training-town-main.png)　[改造后](../build-evidence/town-real/after/720/training-town-main.png)　[训练卡片](../build-evidence/town-real/after/800/offline-mode-cards.png)

## 训练小镇

在单独启动的 Blender 5.2.3 LTS 实例中通过 Blender MCP 生成第四个菜单场景。修改前备份保存在 `build-evidence/town-real/backup/`。手工制作的建筑组件和道具配合扫描石材、灰泥、木材、屋瓦和路面。材质来源及许可见[模型来源](../assets/models/CREDITS.md)。没有更改可玩地图或其余三套菜单模型。

1. [局部试制的 Cycles 图](../build-evidence/town-real/pilot/training_town.png)与[游戏图](../build-evidence/town-real/pilot-ui/720/training-town-main.png)使用相同基准机位，垂直视场 56°，游戏含轻微相机晃动。试制时发现 Blender 导出器可能把唯一的 UV 通道写成负编号，游戏拒绝加载。修复后对每个图元的通道和每个扫描材质的贴图类型都做了断言。
2. 屋面瓦楞、雨槽、落水管、门窗分格、窗台花箱、枝叶、钟面、铁艺、路缘和排水格栅均有实体几何。第四场景使用独立的日照、天空、低粗糙度玻璃近似反射和小鸡接触阴影。GLB 带有颜色、切线空间法线和 ORM 通道。游戏实时生成灯光与阴影，Cycles 预览含间接光，两者有明暗差异。
3. 场地为 40 × 48 米。角色活动区 X 为 ±6.3 米、Y 为 −6.1 到 2.7 米，高 6.5 米。排除地板后体积检测无侵入。场景包含 1,801 个可编辑网格，1 台相机和 2 盏灯。GLB 共 258,336 个三角面、22 个材质、22 张内嵌图，其中 12 个材质包含完整表面通道。[可编辑文件](../tools/menu-scenes/training_town.blend)和[生成脚本](../tools/menu-scenes/training_town.py)已更新。发布版 GLB 为 176,959,620 字节，预览为 1920 × 1080。高精度版本加载和显存开销增加，未在低配设备测帧率。
4. [全场 QA](../build-evidence/town-real/final/qa.json)按物体记录三角面与警告。建筑按 1 毫米容差单独检查，包含细枝和叶尖的整场按 0.2 毫米复核。零错误、零悬浮、零共面闪烁。接受 542 条静态端面多边形警告（导出已三角化）、97 条重复平铺 UV 警告、20 条内部贴合背面警告和 1 条地基下沉至 −0.22 米警告。场景审计无缺图。MCP 已检查正面、斜视、顶部的实体和线框。离线重建的图像、索引和几何一致，四组 UV 浮点误差最大为 4.77 × 10⁻⁷。
5. 已编译游戏验收工具和发布版 EngineApp。游戏渲染器 1280 × 720 和 1280 × 800 检查第四场景、训练入口预览、独立存档和原入口切换，16 项通过。基于同一基准机位留存了改造前后截图。

## 单步音效

ElevenLabs Sound Effects 一次返回四条独立样本。生成记录见[音源说明](../assets/audio/CREDITS.md)。保留原始 MP3、原有过渡 WAV、原环境音和新样本下载文件。四条成品分别为 243、237、254、231 毫秒，44.1 kHz、单声道 16 位 PCM。按每条旧素材的全段 RMS 校准，误差不超过 0.01 dB。未改变 36 像素步距、静步、音量配置或听觉范围。真实外放和耳机听感尚未验证。

在暂存目录执行项目原脚本 `tools/prepare_environment_audio.py`。石板室外沿用四条新基础音，其余九种地表和声场组合共派生 36 条。只同步脚步文件，五条环境循环逐项比对旧版一致。环境音频测试 164 项和脚步声测试 20 项全部通过。源目录、测试版、发布版的 47 个文件通过[内容校验](../build-evidence/town-real/checksums.json)。
