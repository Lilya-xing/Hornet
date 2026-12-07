# 中文菜单用词

纹章名称参照[中文版纹章图鉴](https://www.gamersky.com/handbook/202509/2009250.shtml)中展示的名称：猎手、漫游者、收割者、野兽、巫妪、建筑师、萨满。该图鉴发布于 2025-09-05；“巫妪”与部分中文维基使用的“女巫”存在差异，本项目采用图鉴中的“巫妪”，不据此声称已核对最新游戏版本的全部译文。

动作术语参考[漫游者纹章](https://hkss.huijiwiki.com/wiki/漫游者纹章)、[织针](https://hkss.huijiwiki.com/wiki/织针)和[战斗](https://hkss.huijiwiki.com/wiki/战斗_(丝之歌))：下劈、蓄力斩、缚丝、向上攻击。

## 动画描述与技能名称

- `duck.gif` 来源为 `lookdown`，因此菜单写“向下看”，不写“下蹲”。
- `defence.gif` 来源为 `parry_stance` / `parry_recover`，菜单写“格挡姿态”。当前桌宠的点击回调切换到 `back.gif`（转身动画），因此不将其标为完整的“十字绣”技能或“格挡反击”。
- `SlashAlt` 显示为“普通攻击（另一式）”；不同纹章的 `UpSlash` 统一显示为“向上攻击”。
- 纹章专属片段使用描述性名称：墙斩、冲刺上挑、旋转下劈、旋转冲刺、飞针冲刺、反击斩、下劈追击、冲刺追击、钻击、蓄力钻击。这些不是已核实的官方招式名称。
- `v3 Down Slash` 显示为“下劈（变体）”，不把内部版本号当作招式名称。
- `NeedleArt Dash` 显示为“针艺冲刺（野兽专属）”，与所有纹章共用的飞针牵引冲刺分开。
- 通用“飞针牵引冲刺”使用源文件的 `Harpoon` 射针、牵引冲刺、接回动作，所有纹章共用；野兽的 `NeedleArt Dash` 是另一种纹章专属突进。
- 下劈是否带位移按源文件的纹章配置处理：猎手、漫游者、野兽、巫妪、萨满带下劈推进；收割者和建筑师保留原地下劈。

动画映射可在 `assets/crest-manifest.json` 与 `tools/build_pet_sprites.py` 中追溯；通用飞针素材由 `Harpoon` 源动画重新合成，下劈使用源 `DownSpike` 本体帧。状态切换仍由同一套攻击状态处理。

## 源文件功能对照

- 挑战模块使用源文件中的 `Challenge Strong` / `Challenge Talk` 动作；野兽纹章只从 `Garama_beast_01–05` 播放嘎拉玛，其他纹章从 `hornet_taunt`、`hornet_taunt_silk`、`Hornet_poshanka_01–04` 中随机播放普通挑衅语音。`Garama_weak_follow_up/collapse` 保留为受击收尾音效，不混入挑战池。
- “钟居”对应源文件中的 `bellhouse` 图集和 `belltown` 场景。当前使用图集中的钟壳、内壁、软床和地面图层合成房间画面，并使用 `Belltown House Anim` 的 `Hornet Lay Down` 动作；进入钟居会停止自动行为、停在屏幕底部并播放 `Bell_deep` 钟声，再次勾选即可恢复。
