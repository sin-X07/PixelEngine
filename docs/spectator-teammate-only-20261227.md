# 队友限定观战（2026-12-27，用户 17:15 确认）
 
用户要求禁止敌方观战以保护游戏平衡。原单机入口曾显式启用双方跟随及全图自由观察。本次完全移除此开关与渲染/雷达旁路；没有增加任何敌方切换捷径。
 
- 爆破与团队歼灭：单机和联机都只跟随本阵营存活、可见的队友。鼠标左右键双向循环，跳过敌人、阵亡、未同步和无效角色。失效或注入的敌方目标无法被读取或接管。
- Space/WASD 自由镜头仍可平移；实时角色、弹道、地面物品及效果限制在存活队友视锥并集。未观察到的烟雾与其动态孔洞不凭空揭示。无存活队友时无视觉观察者，即阵亡位置也不是额外观察者。
- 自由视角雷达仅使用本队和已有队伍情报；空间声音监听绑定到最近的真实存活队友，而非平移的摄像机。保留既有无队友时的监听回退与 C4 专属镜头。
- 爆破全队阵亡后仍保留原本 C4 客观镜头直至新回合，不可切换敌人；死斗等待复活规则不变。
- 修正观战输入上下文，使被动 HUD 不再吞左键；显示「队友共享视野／切换队友」提示。
 
实际 Windows Engine 单机入口、SDL 左右键和 HUD 悬停截图均验收。--spectator-camera 88、--smoke-acceptance 43、--weapon-damage-audit 3115、--gameplay-polish 397、--experience 2383、pixelnet_e2e_test 147、pixelsim_event_test 210；总计 6383 通过、0 失败。EngineApp 与 PixelServer release 构建成功（17:20:49/17:20:50）。证据：build-evidence/spectator-enemy-20261227（日志及原版本备份）、build-tests/build-evidence/spectator-teammate-20261227/restricted-free-view.png。
 
此前 docs/gameplay-next-20261227.md 的离线双方全图观察规则已被本规则取代。
