# 2026-12-27 换弹、鸟狙与匕首音效重制

- 审计 33 个可换弹武器的 WeaponDB 游戏 reloadTime 和实际解码时长。保留原本匹配的 5 个路由，28 个不匹配路由通过保留音高的重定时或拟音重剪生成 *_timed.wav 并切换运行时加载。所有旧 MP3 保留，换弹逻辑、时长、取消规则及价格等游戏数据不变。旧 Negev 1.338 秒→4.80 秒，M249 2.248→4.50 秒，AUG 0.693→2.05 秒。SDL 实际解码的 33 个路由全部与游戏计时相差不超过 50ms，且本地与空间声使用相同音频。
- SSG08（鸟狙）更换为 375ms 独立游戏枪声，原版及素材来源、生成脚本见 build-evidence/ssg08-audio-refine-20261227/。
- 匕首：新增 300ms 切刀声与三个 240/270/290ms 攻击声，轮换播放，保留旧文件作为备用；无额外命中声，空间衰减与当前 85% 距离比例保持。工具 tools/prepare_knife_audio.py，备份与 SHA256 见 build-evidence/knife-audio-20261227/。
- 本次均为项目原有已授权音频的重新制作/拟音混合，未使用 ElevenLabs 或第三方生成服务。音源说明已补充至 assets/audio/CREDITS.md。
- 回归：reload-audio 102/102，dagger-audio 16/16，switch-audio 170/170，audio-balance 92/92，spatial-range 50/50，footstep-audio 20/20，gameplay-polish 394/394，pixelsim_event_test 138/138。发布版 EngineApp、PixelServer 编译成功，新/替换 33 个音频在源、build-tests、build-release 的 SHA256 对应一致。日志 build-evidence/audio-refine-20261227/。

