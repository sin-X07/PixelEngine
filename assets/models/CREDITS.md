# 3D 模型来源与授权

## Quaternius — Toon Shooter Game Kit

- 文件：`menu/t.glb`、`menu/ct.glb`（T/CT 装饰角色，由 Quaternius 角色重命名/组合）
- 文件：`quaternius/Guns/AK.gltf`、`Pistol.gltf`、`Knife_1.gltf`（轮盘武器预览）
- 作者：Quaternius
- 来源：https://quaternius.com/packs/toonshootergamekit.html
- 授权：CC0 1.0（公共领域）
- 修改：仅重命名/组合为 T/CT 装饰角色与轮盘武器预览；未修改网格、骨骼或动画。

## 主菜单自定义配件（项目自制）

- 文件：`custom/cap.gltf`、`custom/glasses.gltf`、`custom/backpack.gltf`、`custom/chicken_hat.gltf`
- 来源：`tools/gen_menu_accessories.py` 程序化生成的低模几何体（纯色材质，无贴图）
- 授权：随项目发布，可自由修改
- 修改：如需调整造型，改脚本后重新生成即可

## 主菜单骨骼配饰与持续姿势衍生模型

- `menu/t.glb`、`menu/ct.glb` 基于上列 Quaternius 角色和武器几何，沿用 CC0 1.0。
- `menu/chicken.glb` 基于上列 Chickensoft / Thibaud Goiffon 模型，沿用 CC BY 4.0 署名。
- 衍生修改包括配饰、骨骼挂点、纯色材质和持续姿势，原始模型文件保留。
- 手部局部网格、独立掌骨和指节权重由 `tools/menu-models/hand_rig.py` 生成。`validate_hands.py` 检查两个人物全部武器姿势在循环内的手指表面相交。
- 可编辑源文件为 `tools/menu-models/CharacterLab.blend`，导出脚本为同目录的 `export_models.py`。
- 在仓库根目录运行 `blender --background --python tools/menu-models/export_models.py` 可重新生成三份 GLB，制作版本为 Blender 5.2.3 LTS。

## 主菜单盐市（dust_2）

盐市建筑、车辆、道具、棕榈和风动由本项目在 Blender 中制作。门漆、木纹、墙面、石灰、锈迹、布纹和铺地使用自制程序纹理，八张底色图与一张立面光照图集均嵌入 GLB。生成入口为 `tools/menu-scenes/create_scenes.py`，场景建造位于同目录的 `salt_market.py`。源文件及导出资产随项目发布。

## 主菜单雨历庭与靛蓝商旅院

雨历庭（`menu/scenes/ancient_ruins.glb`）的石历盘、雨滴悬饰、石刻、板根树与蕨类由本项目自制。靛蓝商旅院（`menu/scenes/mirage.glb`）的灰泥建筑、蓝瓦风塔、拱廊、织毯、穹顶与陶器同为原创。两套场景各含七张自制底色贴图，铺地含按场景几何烘焙的投影。编辑源与生成入口位于 `tools/menu-scenes/`，几何与贴图随项目发布。

## 说明

这些模型仅用于主菜单装饰。T/CT 不代表 Valve 的《反恐精英》角色，
不使用 CS2/CS:GO 的原版角色资产。

## Training Town menu environment

- Runtime: `menu/scenes/training_town.glb`; rendered preview: `menu/scenes/training_town.png`.
- Editable source: `tools/menu-scenes/training_town.blend`; deterministic authoring: `tools/menu-scenes/training_town.py`.
- PixelEngine courtyard, architecture, dial, training props, ironwork, pantiles and botanical geometry authored in Blender 5.2.3 with MCP for Blender. 1 Blender unit equals 1 m. Packed image textures and glTF ORM use the following CC0 scans, with tinted base color, linear data channels and OpenGL normal maps.
- [Paving Stones 151](https://ambientcg.com/view?id=PavingStones151) by ambientCG, 2K JPG set, [CC0 terms](https://docs.ambientcg.com/license/).
- Poly Haven 2K sets under [CC0](https://polyhaven.com/license/) include [Worn Plaster Wall](https://polyhaven.com/a/worn_plaster_wall), [Roof Tiles](https://polyhaven.com/a/roof_tiles), [Medieval Blocks 03](https://polyhaven.com/a/medieval_blocks_03) and [Wood Table 001](https://polyhaven.com/a/wood_table_001).
- The editable file contains all 22 runtime images. The staged source maps, packing cache and render comparison are under `build-evidence/town-real/` in the authoring workspace.
