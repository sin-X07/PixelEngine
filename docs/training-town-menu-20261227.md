# 训练小镇主菜单与离线模式卡片（2026-12-27）

- 离线训练页：短时赛/标准赛同为 Steel 样式，无默认金色强调；按钮只保留模式名称。5v5、抢5/抢13、半场局数、奖励、无限重生、30分钟与全图无限购等规则统一移入卡片正文，取消预览图规则徽章。
- 训练卡片由独立第四个实时 Menu3D 场景生成预览，不再重复 Dust2。场景在主菜单右下角可选择「训练小镇」；独立保存该场景的小鸡数量及选择，原三场景选择及九张玩法地图保持不变。
- 模型经本地 Blender MCP 实际建模、导出、灯光相机渲染。可编辑源 `tools/menu-scenes/training_town.blend`，生成流程 `tools/menu-scenes/training_town.py`，运行时 GLB 与 1280×720 PNG 位于 `assets/models/menu/scenes/`。最终 GLB 3,689,120 字节，约 42k 评估三角面及 22 个材质。Blender 资产 QA 通过，0 几何错误/0 z-fighting/0 悬浮；保留有意平铺 UV 等非错误警告。
- 1280×720、1280×800 的真实游戏菜单渲染、第四场景选择/独立配置及九图目录验收 16/16；地图选择、加载到最后一张图的 spotlight 验收通过；gameplay-polish 394/394。最终资源源文件、build-tests、build-release SHA-256 一致。
- 真实 UI 截图：`build-tests/build-evidence/training-town-menu/`；Blender MCP、render、QA 日志：`build-evidence/training-town-20261227/`；编译和运行验收：`build-evidence/training-town-menu-20261227/`。

