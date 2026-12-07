# Hornet

桌面上的空洞骑士丝之歌 Hornet 宠物，基于 Qt 6 编写。

## 构建

本项目是非官方的粉丝作品，与 Team Cherry 无关。仓库中的 Hornet 贴图、动画、音效和从游戏读取的数据都取自《空洞骑士：丝之歌》，版权归 Team Cherry 所有，仅供个人、非商业用途。

1. 安装依赖（macOS，Apple Silicon）：

   ```sh
   brew install qt sdl2
   ```

2. 编译并运行：

   ```sh
   mkdir -p build && cd build
   qmake6 ../Hornet.pro
   make -j"$(sysctl -n hw.ncpu)"
   open Hornet.app
   ```

   编译产物（目标文件、moc、Makefile、`Hornet.app`）都在 `build/` 中，不会混进源码目录。

## 项目结构

```
Hornet.pro            qmake 工程
src/                  C++ 源码：窗口与渲染（widget）、物理（heromotion、platformworld）、
                      色彩（colorgrade）、音效（gameaudio）、键位、托盘、macOS 窗口层级
src/states/           状态机（statemachine、state）与各动作状态（待机、走、跳、冲刺、攻击、攀墙……）
assets/               从游戏生成的动画（*.webp）、数据（*.json）、音效（audio/）、图标；
                      assets/res.qrc 列出编译进应用的全部资源
tools/                素材生成脚本（Python，依赖见 tools/requirements.txt）与打包脚本
tests/                冒烟测试与动作行为审计
```

### （可选）从自己的游戏重新生成素材

游戏更新后，可以用本机安装的丝之歌重新生成全部素材（默认读取 Steam 安装位置，也可以把游戏的 `Data` 目录作为参数）：

```sh
brew install python@3.13
python3.13 -m venv .venv
.venv/bin/pip install -r tools/requirements.txt
PYTHON=.venv/bin/python sh tools/build_assets.sh
```

脚本依次生成音效与动作数据、各纹章动画、钟居、色彩预设、钟声和应用图标，全部写入 `assets/`，最后检查 `assets/res.qrc` 需要的文件是否全部存在。

## 操作

右键 Hornet，勾选“键鼠控制”后窗口会接收键盘输入。默认键位是 A/D 移动、空格跳跃、Shift 冲刺、J/K 普通攻击与变体、W/S 方向、L 格挡、E 缚丝、R 通用飞针牵引冲刺、1/2/3 纹章动作、H 进入/离开钟居。
“修改键位绑定…”可以为每个动作分别设置键盘键和鼠标键，也可以一键切换到“丝之歌默认键位”（方向键移动与瞄准、Z 跳跃、X 攻击、C 冲刺/疾跑、A 缚丝、S 飞针）。设置保存在应用设置中，下次启动仍然保留。Esc 固定退出键鼠控制。

### 与游戏一致的动作

动作、音效和时间都来自本机安装的 Silksong（`tools/build_game_audio.py` 生成 `crest-actions.json` 与 `audio/game/`）：

- 物理：Physics2D 重力 60 单位/秒²、`MAX_FALL_VELOCITY` 30、`RUN_SPEED` 8.25，以游戏的固定步长 0.02 秒推进。跳跃按 `JUMP_SPEED` 18.6 保持最多 `JUMP_STEPS` 步，至少 `JUMP_STEPS_MIN` 步后松开即速度减半；开始下落时进入空中悬停（`AIR_HANG_GRAVITY`，按住跳跃时以 `AIR_HANG_ACCEL` 恢复）；二段跳先限制下落速度为 10，再等 4 步后以 `JUMP_SPEED×1.1` 上升 4 步。连续 `BIG_FALL_TIME` 以终端速度下落后着地为重落地。
- 二段跳：按住跳跃时两段都有空中悬停——第一跳到顶点后以 `AIR_HANG_GRAVITY` 悬停，二段跳展开丝翼上升后在自己的顶点再悬停一次；菜单/自动模式的“二段跳”会像玩家一样按住跳跃，在第一段悬停结束时起二段跳。
- 冲刺：地面 `DASH_SPEED` 28 持续 `DASH_TIME` 0.1 秒、空中 `AIR_DASH_TIME` 0.02 秒，之后由疾跑接管（地面 28→20 单位/秒、空中 0.235 秒内趋向 12 单位/秒且无重力），冷却 `DASH_COOLDOWN` 0.425 秒。
  - 冲刺后不按住冲刺键时按 Sprint 状态机进入滑停（Do Sprint Skid → Skid End 1/2）：以 20 单位/秒向前滑行，每步减速 0.85（疾跑超过 0.3 秒为 0.95），共 0.25 秒；滑停中按方向键立即转为奔跑，跳跃或攻击也会打断。动画依次为 `Dash`、`Skid End 1`/`Skid End 2`、按住时 `Sprint`、空中 `Sprint Air` → `Sprint Air Loop`。
- 每个纹章使用自己的 HeroControllerConfig：攻击冷却（猎手 0.41、漫游者 0.30、收割者 0.50、野兽 0.39、巫妪 0.45、建筑师 0.45、萨满 0.50 秒）、普通/交替斩的轮换规则（`AttackRecoveryTime + ALT_ATTACK_RESET`）、下劈、冲刺攻击（`DashStabSpeed/Time/Steps`）和蓄力斩。蓄力需按住 `NAIL_CHARGE_TIME` 1.35 秒，0.3 秒时开始蓄力音效。
- 纹章专属动作按游戏 PlayMaker 状态机（Crest Attacks、Sprint、Nail Arts）的速度、减速、重力开关和附加重力逐步执行：收割者下劈为 v3 Down Slash、冲刺攻击为 Dash Upper；野兽下劈为旋球（下落时额外 90 的重力）、蓄力为 NeedleArt Dash；巫妪、建筑师、萨满的下劈和冲刺攻击各有自己的流程。
- 每次攻击同时播放 Hornet 语音表（`Attack Normal Hornet Voice`：70% 概率、0.2 秒冷却、不重复、公平加权）和该纹章斩击对象的 AudioSource 音效（含音高）；冲刺攻击、蓄力斩的音效按状态机时间点播放，蓄力斩的分段音效时间取自其 Animator 曲线。
- 飞针（Harpoon Dash 状态机）：在地面时先抬起 0.25 单位，全程关闭重力；准备 0.15 秒（语音 + `hornet_needle_dash`，速度在本段结束时清零），针瞬间出现在前方 9.25 单位处并带出丝线；投掷 0.15 秒后以 70 单位/秒冲刺 0.1 秒（448 点），接针 0.1 秒内每步减速为 0.75 倍继续滑行，针在接住时消失，不会飞回。空中结束时剩余水平速度按 `HarpoonDashEnd` 每秒衰减 4 倍，按方向键或转身即取消。前方 9 单位内有墙（屏幕边缘或窗口边框）时播放两次 `sword_terrain_temp`（击墙特效 0.75–1.25 音高、状态机 0.9–1.1），冲到墙边后直接贴墙。
- 格挡（Silk Specials）：语音 + `hornet_parry_prepare`，关闭重力，架势每步减速 0.775；地面使用 `Parry Stance Ground`/`Parry Recover Ground`，空中使用 `Parry Stance`/`Parry Recover`。`hero_parry` 只在真正格挡到攻击时才会响，桌宠没有敌人所以不会播放。
- 缚丝（Spell Control）：每个纹章都可以缚丝。语音表 `Bind Hornet Voice`、`hornet_bind_pt_1`、斗篷声，缚丝期间循环 `hornet_bind_loop`，结束时 `hornet_bind_pt_2`。普通纹章 1.2 秒（地面速度清零，空中每步减速 0.85），野兽为 Rage Bind（0.2 秒，地面先抬起 0.3 单位并以 15 单位/秒上升、减速 0.9），巫妪为 0.2 + 0.2 秒并播放藤蔓爆发声，萨满沿用自己的动画；结束时竖直速度限制为不高于 −0.25 并恢复重力。
- 游戏色彩：游戏里 Hornet 并不是以贴图原色显示的。她的着色器（`Sprites/Default-ColorFlash`，`IS_HERO`）先按场景环境光调整亮度，再用全局 `_HeroDesaturation = -(heroSaturationOffset + 0.5)` 把饱和度提高约 1.5 倍；之后整个画面经过摄像机的泛光（BloomOptimized：阈值 0.35、强度 0.43、1/4 分辨率模糊）和 ColorCorrectionCurves（RGB 曲线 + 饱和度，macOS 版在场景值上再加 0.4）。桌宠按同样的顺序处理每一帧，右键菜单“游戏色彩（场景滤镜）”可以选择取自不同场景的数值，或关闭恢复贴图原色；默认使用 The Marrow（bone_01），它的数值接近各场景的中位数。泛光会在 Hornet 周围留下很淡的光晕。唯一的偏离：场景曲线会把所有灰色调暖，桌面上没有场景衬托，银色的针会显得发粉，所以接近灰色的像素（针、面具、描边）保留调色后的亮度、去掉色偏，斗篷等彩色部分不受影响。每个动画的帧在后台线程处理，首次播放时尚未处理完的帧先只调整颜色、稍后补上泛光，不会拖慢动画。
- 所有声音由内置混音器播放：同时叠加多层，音高以改变播放速率实现（与 Unity 相同），Hornet 的语音占一个声道，新台词会打断旧台词。

勾选“显示在其他窗口上方”会保持窗口置顶，并在重启后记住选择；macOS 全屏空间也会尝试显示 Hornet。

### 攀爬窗口边框

macOS 上 Hornet 会把桌面上其他应用的窗口当作平台：窗口顶边可以站立（被前面窗口挡住的部分除外），窗口左右边是可以攀附的墙。

- 跑向窗口边框会抓住并向上攀爬，爬到顶部时翻上窗口顶边；空中碰到边框会贴墙下滑。
- 贴墙时按跳跃为蹬墙跳，按住朝墙方向或上为攀爬，按下加速下滑，按反方向松手。屏幕侧边可以一直爬到顶部，高处的窗口顶边也可以跳上去。
- 站在窗口上时窗口被拖动，Hornet 会随窗口一起移动；窗口关闭或最小化时她会落下。
- 拖拽 Hornet 松开后，如果她靠近窗口顶边或侧边，会先落在顶边或抓住侧边；否则会从松开的位置落到下方最近的平台上。
- 右键菜单“在窗口边框上攀爬和站立”可以关闭此功能（只使用屏幕底部和屏幕边缘）。只读取窗口位置和大小，不需要屏幕录制权限。

### 钟居

钟居动画使用带半透明边缘的无损 WebP。钟居画面由 `tools/build_home_scene.py` 从游戏的钟居场景（`Belltown_Room_Spare`）重建：按场景中每个物件的世界坐标、深度透视和绘制顺序合成，并显示已安装的家具——床、书桌与椅子、灯虫与任务清单、留声机、纪念品陈列架、温泉木桶、串灯、布幔和遗物装饰。Hornet 在床上的 `Hornet Lay Down` / `Hornet Sit Up` / `Sit Idle` 动作放在场景的 `bed/hornet` 位置，前景物件会正确遮挡。游戏中房屋周围的黑暗在桌面上改为透明，房间呈钟形轮廓。

“钟居：走回家休息”会让 Hornet 沿着平台走（必要时从窗口上跳下或翻过窗口）到钟居门口再进去，并播放钟声。点击 Hornet 会坐起，一段时间不动又会躺下。
键鼠控制时，站在门口按“上”或 H 也能进入；在钟居里按移动、跳跃、冲刺或 H 会走出门。“把钟居安放在当前位置并进入”会保存 Hornet 脚下的门口位置并立即显示钟居；靠近屏幕边缘时房间会向屏幕内调整以显示完整画面，离开时仍回到保存的位置。默认门口在屏幕右下方。

### 调整与从游戏读取数值

默认数值在 `assets/motion-config.json`（编译进资源）。在应用配置目录放一份同名文件（macOS：`~/Library/Preferences/HornetProtector/Hornet/motion-config.json`）会覆盖内置值，无需重新编译。
游戏数值、纹章动作程序和音效时间轴由下面的脚本从游戏读取，写入 `assets/crest-actions.json` 并导出 `assets/audio/game/*.wav`；挑战动画由第二个脚本渲染。游戏更新后重新运行，然后在 `build/` 中重新 `make`：

```sh
python3 tools/build_game_audio.py   # 默认读取 game_data/StreamingAssets/aa/StandaloneOSX
python3 tools/build_taunt.py
python3 tools/build_parry_bind.py   # 格挡（地面/空中）与各纹章缚丝动画
python3 tools/build_harpoon.py --output assets/harpoon_dash_common.webp  # 飞针动画与 harpoon-timeline.json
python3 tools/build_color_grade.py  # 场景色彩预设 color-grade.json（需要 scenes_scenes_scenes 场景包）
python3 tools/build_phased_moves.py # 冲刺/二段跳/下劈/冲刺攻击/蓄力斩的分段动画与 action-timelines.json
```

`build_phased_moves.py` 生成的动画按游戏切换剪辑的方式分段播放（`action-timelines.json` 记录每段的帧、时长和循环起点）：下劈依次为 `DownSpike Antic`、循环的 `DownSpike`（直到动作结束或落地），之后在空中播放 `Downspike Recovery`、落地则播放 `Downspike Recovery Land` 并锁定 `DOWNSPIKE_LAND_RECOVERY_TIME`；冲刺攻击按 Sprint 状态机的 Attack Antic / Attack Dash / Attack Recovery 时间切换 `Dash Attack Antic`、`Dash Attack`（叠加 `DashStabEffect`）和 `Dash Attack Recover`；二段跳以 22 FPS 完整播放 `Double Jump`（丝翼 + 前翻）再接 `Fall`、`Land`；蓄力斩在 `Slash_Charged` 的第一个触发帧启用纹章的 ChargeSlash 对象，按其 Animator 的精灵关键帧、位置、缩放和 DisableAfterTime 绘制斩击光弧（画布按光弧宽度加宽）。

`assets/motion-config.json` 只保留桌面相关的数值（精灵尺寸、攀爬窗口边框）；在其 `hero` 中写入 `runSpeed`、`gravity`、`jumpSpeed` 等键可以覆盖游戏值。应用设置中的 `Audio/masterVolume`（默认 0.5）控制整体音量。

“手柄控制”使用 SDL2 的 GameController 接口：左摇杆移动，A 跳跃（按住跳得更高）、B 冲刺（按住疾跑）、X/Y 攻击（按住 X 蓄力），
肩键对应格挡/缚丝，十字键对应方向攻击和纹章动作，Back 进入/离开钟居，按下左摇杆为飞针。没有连接手柄时不会影响键鼠模式。

菜单中的“挑战”就是游戏里的嘲讽（Silk Specials 状态机）：只能在地面上进行，播放 “Taunt” 动画（野兽纹章有自己的版本），并按游戏的时间叠加音效——开始时同时播放 `hornet_taunt_silk`、嘲讽语音（`Taunt Hornet Voice` 的 t1–t4，野兽纹章为 `Garama_beast_01–05`）和 `hornet_taunt`，动画触发帧播放 `sword_5`，下一个触发帧播放斗篷声（`small_movement_cloak`）。`Hornet_poshanka` 只在装备沙克拉之环时才会出现，因此不再用于普通挑战。

飞针（Clawline）的动画按游戏状态机绘制：准备（Harpoon Antic）和投掷（Harpoon Throw）各 3 帧、20 FPS，针在投掷开始时直接出现在前方 9.25 单位（592 点）并播放 `Harpoon Needle`/`Harpoon Thread`；冲刺 0.1 秒内针固定在原地，Hornet 冲向它；接针（Harpoon Catch）时针被收起。位移由 `assets/crest-actions.json` 中的 `needle_throw` 程序驱动，动画帧与同一物理时钟同步。


### 从游戏重新生成素材

把游戏的 `Data` 目录克隆到项目的 `game_data/`（APFS 克隆不占额外空间，已在 `.gitignore` 中）：

```sh
cp -cR "$HOME/Library/Application Support/Steam/steamapps/common/Hollow Knight Silksong/Hollow Knight Silksong.app/Contents/Resources/Data" game_data
G=game_data/StreamingAssets/aa/StandaloneOSX
python3 tools/build_harpoon.py --game-data $G --output assets/harpoon_dash_common.webp
python3 tools/build_home_scene.py --data $G
```

也可以用 Qt Creator 打开 `Hornet.pro`，选择 macOS Desktop kit 后运行。程序启动
后会显示在桌面上，并在菜单栏提供退出菜单。首次运行如遇到 macOS 的来源验证
提示，请在“系统设置 → 隐私与安全性”中允许打开。

Windows 的 `icon.rc`、MinGW 构建目录和 Qt Creator 用户配置不纳入仓库；macOS
使用资源文件中的 `assets/icon.png` 作为运行时与菜单栏图标，使用 `assets/icon.icns` 作为
Finder 和 Dock 的应用包图标。替换 `assets/icon.png` 后，运行
`sh tools/build_macos_icon.sh` 重新生成 `.icns`，再重新构建应用。

运行时动画使用本机 Steam 版 Silksong 资源导出的透明 Hornet 帧，不再用静态图片
平移来伪造动作；每个状态对应独立的逐帧动画。动画保存为无损 WebP（8 位 Alpha、毫秒级帧时长）：
GIF 只有 1 位透明和 255 色，会把斗篷、腿和细针的抗锯齿边缘变成锯齿。所有生成脚本共用
`tools/build_crest_sets.py` 的 `alpha_gif()`（历史名称，实际写入 .webp，并保证相同的相邻帧不会被合并）。
在 Retina / 4K 屏幕上，每帧按设备像素比平滑放大（与游戏对图集的双线性采样一致），不会出现 2×2 的像素块。
一次性动作（攻击、缚丝、嘲讽、格挡）按实际经过的时间选帧，动作时长与剪辑一致，不会因帧数多而拖长。

如果本机已通过 Steam 安装 Silksong，可用 `tools/extract_silksong_hornet.py`
从本地 Unity AssetBundle 导出真实 Hornet sprite：

```sh
python3 -m pip install UnityPy Pillow
python3 tools/extract_silksong_hornet.py \
  "$HOME/Library/Application Support/Steam/steamapps/common/Hollow Knight Silksong/Hollow Knight Silksong.app/Contents/Resources/Data"
```

导出的 282 个原始图集帧位于 `extracted/silksong_hornet/`，另外会从 `Hornet Cln`
角色集合导出 116 个带有 `idle`、`run`、`jump`、`evade` 等动作名称的帧到
`extracted/silksong_hornet/player/`。

### 修改后的运行回归检查

macOS arm64 在 `build/` 中编译完成后（例如运行一次 `sh tools/package_macos.sh`）可运行 `python3 tests/run_macos_smoke.py`。检查左右飞针的先出针后位移、完整牵引距离和动作退出，以及语音资源打包和钟居三个状态的实际渲染、进出。无声卡的 offscreen 环境只检查音频资源存在，不验证扬声器播放。

`python3 tests/run_behavior_audit.py` 对每个纹章的每个动作（菜单与默认键位两条路径）以及自动模式、演示连招、格挡反击、攀爬屏幕边缘与蹬墙跳、钟居进出逐一运行，在 1920×1080、2 倍像素比的虚拟屏幕上每 ~10 ms 记录状态、帧、脚的位置与速度、朝向、窗口位置和实际播放的音效，并检查：动作开始与结束都回到待机、动画不早于动作程序结束（不会在别的姿势下滑行）也不会长时间定格、待机姿势不漂移、窗口始终跟随脚的位置、每个固定音效都在 `assets/crest-actions.json` 的时间点播放。拖拽依赖真实鼠标按键状态，需在实际运行时检查。

## 发布

```sh
sh tools/package_macos.sh
```

生成 `dist/Hornet.app` 与 `dist/Hornet-<版本>.dmg`（版本号见 `Hornet.pro` 的 `VERSION`，Bundle ID 为 `com.hornetprotector.Hornet`）。脚本会：用 `macdeployqt` 把 Qt 框架、平台/WebP/多媒体插件和 SDL2 放进应用包，并补齐 macdeployqt 漏掉的依赖（QtDBus、libdbus、libbrotlicommon）；删除用不到的插件；检查包内每个二进制都只引用包内的库、没有指向 Homebrew 的路径或 rpath；做 ad-hoc 签名；最后无界面启动打包后的应用，确认它能持续运行、加载了包内的 WebP 插件、没有从 Homebrew 加载任何库，并且收到 SIGTERM 会正常退出。

签名是 ad-hoc 的（没有 Apple Developer ID，也未公证）：在其他 Mac 上第一次打开时需要在 Finder 中右键“打开”，或在“系统设置 → 隐私与安全性”中允许。正式分发如需双击即开，需要 Developer ID 签名并公证。
