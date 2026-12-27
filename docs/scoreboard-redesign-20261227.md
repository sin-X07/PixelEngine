# 战绩与结算视觉更新（2026-12-27）

## 参考方向

- Riot Games [Preview the future of VALORANT’s interface](https://playvalorant.com/en-gb/news/game-updates/preview-the-future-of-valorant-s-interface/)：突出关键结果和 MVP、明确层级，强化比赛情绪。
- Riot Games [VALORANT Patch Notes 13.06](https://playvalorant.com/en-us/news/game-updates/valorant-patch-notes-13-06/)：结算信息聚焦、清晰总结、便捷返回。
- [Apex Legends TDM 记分板示例](https://tracker.gg/checkpoint/articles/a-complete-guide-to-team-deathmatch-in-apex-legends)：阵营色区分及整齐对齐的个人排行。

采用原有 PixelEngine 深海军蓝、金属边缘与 T 橙 / CT 蓝徽标。仅参考信息架构和视觉层级，未下载或复制其他游戏的图片、字体、图标及布局素材。

## 实现

- 新的 Tab 实时战绩由统一列宽、交替底色、个人行和 MVP 强调构成；保留击杀、死亡、余额、存活状态、Ping / BOT 标签，新增由现有统计计算的 K/D。
- 自由死斗统一个人排行，不错误地显示 T / CT 分队；跑图和常规对抗仍使用现有规则。
- 结算面板以大号结果与比分为焦点，单独显示 MVP、个人三项数据和完整排名。保留退出、再来一局和返回房间操作；线上语义不改变。
- 统一地图与实时记分板几何，宽屏和 4:3 均为居中面板；结算宽屏双列，窄屏堆叠。
- 专项回归：--scoreboard-redesign，三种窗口比例、团队与死斗的实时及结算图示。

源码：PixelEngine/Graphics/MatchPanels.inc，相关接入位于 GameUI.hpp / GameUI.cpp、Engine.cpp 和 UiScale.hpp。仅 UI 显示，不修改游戏比分或击杀规则。

