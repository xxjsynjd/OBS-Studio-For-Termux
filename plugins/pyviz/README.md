# pyviz —— 媒体源(高级)

**Python Audio to Video Visualizer Tools · OBS Edition（PATVVT · OBS Edition）** 的插件本体。

把 **xxjsynjd/Python 音频可视化脚本** 做成一个 OBS 输入源，并把 **OBS 原版媒体源（`ffmpeg_source`）** 的能力整体融进来。

- 源显示名：`媒体源(高级)`
- 源 ID：`pyviz_source`
- 图标：OBS 默认三角形（不额外注册）
- 源列表右键：`编辑界面布局...`（前端补丁注入，见下）

## 一、结构

| 部分 | 文件 | 说明 |
|---|---|---|
| 源实现 | `pyviz.c` | 注册源、音频回调、FFT、8 个可视化模块渲染、内嵌媒体源、属性页 |
| 布局编辑器 | `pyviz-editor.cpp` | Qt 对话框：模块拖拽/缩放/右键参数/旋转/裁剪/对齐；导出 `pyviz_open_layout_editor` |
| 前端注入 | `~/obs-studio/frontend/widgets/OBSBasic_SceneItems.cpp` | `CreateSourcePopupMenu` 里加菜单项，`dlsym` 取编辑器入口 |
| 数据 | `data/solid.effect`、`data/locale/*.ini` | 纯色矩形 effect、中英文案 |

13 个模块（每个模块的右键菜单 = 对应 Python 脚本的 CLI 参数）：

`VU_Meter` / `Spectrum_2d` / `Spectrum3DAudacious` / `Oscilloscope` / `LoudMeter` / `ThrustMeter` /
`TitleLineBar` / `ProgressBar` / `NoiseGateMeter` / `PhaseMeter` / `PitchMeter` / `SpeakerMeter` / `VibrationMeter`

全部 13 个模块都是**原生几何重画**（不调用 Python），数据来自内嵌媒体源解码出的真实 PCM：
VU 分段电平条 / 频谱（竖条·横条两态，可对数或线性）/ 3D 透视底盘+纵深柱 / 示波器波形折线+余晖 /
响度三区条+目标线 / 低频推力分段表 / 标题条版式块 / 播放进度条（跟 `media_get_time` 真实走）/
噪声门（开/关门限双线+状态灯+滞回） / 相位指针（相邻样本归一化相关） / 音高（4× 降采样自相关估 F0） /
扬声器（低频 sub 与高频 tweet 能量对比） / 振动环（lowpass 能量点亮环形 24 段）。

## 二、音频从哪来（对照 `plugins/obs-ffmpeg/obs-ffmpeg-source.c`）

原版媒体源的音频**不是桌面音频**，而是它自己解码出来的 PCM：

```
mp_media 解码 → ffmpeg_source_get_audio() → obs_source_output_audio(s->source, a)
```

因此 pyviz 的做法是：内部建一个**真实的** `ffmpeg_source` 实例（名 `pyviz-内核媒体`），
在它身上 `obs_source_add_audio_capture_callback(on_audio)`，分析的就是这段真实 PCM。
只有媒体没开或加载失败时，才回退到"枚举一个带音频输出的源"兜底。

- 视频画面：同一实例在 `pyviz_render()` 里先画，铺在可视化模块下层（可关）。
- 该实例用 `obs_source_create_private()` 建，**不会**被写进场景集合、也不会出现在混音器（否则每次重启都会多出一个 `pyviz-内核媒体 2`）。
- 首次渲染时补一次 `obs_source_media_restart()`，解决"创建后没 open、不出版面"。
- `get_defaults()` 里把这些键的默认值也补上（与原版一致），避免属性页首次读成 0
  把 `buffering_mb` 压到 1、`speed_percent` 压到 10、`hw_decode` 变成关。

媒体参数（`hw_decode` / `buffering_mb` / `speed_percent` / `reconnect_delay_sec` /
  `color_range` / `ffmpeg_options` 等）用 `obs_data_apply()` 整体透传给内嵌实例，
  默认值与原版 `get_defaults` 一致。

媒体状态/时长/进度通过 `OBS_SOURCE_CONTROLLABLE_MEDIA` 整套接口透传：
`media_play_pause` / `media_restart` / `media_stop` / `media_get_state` /
`media_get_duration` / `media_get_time`。

## 三、画面填充（`media_fit`）

| 值 | 行为 |
|---|---|
| 0 | 拉伸铺满（会变形） |
| 1 | 等比适应（留黑边） |
| 2 | 等比裁剪铺满（默认，等价 CSS `object-fit: cover`） |

## 四、属性页的两个坑（已修）

1. **即时 update**：OBS 属性页每敲一个字都会 `update`，导致切歌变"边打边重播"。
   → `obs_properties_set_flags(p, OBS_PROPERTIES_DEFER_UPDATE)`，只有点"确定"才生效。
2. **点取消后回到旧值**：取消时前端会用旧设置再 `update` 一次，看起来像"文件被还原"。
   → `get_properties()` 里记录打开属性页时的快照（`snap_*`），`sync_media()` 里比对
   "incoming == 快照 ≠ 已应用" → 判定为取消回退，直接保持当前播放不动（日志
   `检测到取消回退，保持当前播放不变`）。

## 五、布局编辑器（按 OBS 变换语义）

- 打开方式：属性页 `编辑界面布局...` 按钮；或源列表右键 `编辑界面布局...`。
- 每个模块一个矩形，坐标归一化（0~1）。
- **像普通窗口一样**：拖块内 = 移动，拖四个角 / 四条边 = 缩放（光标随边角变化；
  四角 18px、四边 7px 判定带宽；x/y/w/h 都做了越界钳制，拖起来不漂移）。
- 右键（画布上直接右键模块，或左侧列表项右键）：
  - 脚本参数（数值/开关系项），改完立刻 `obs_source_update`；
  - `位置与尺寸…`（X/Y/宽/高 精确输入，备用路径）；
  - `旋转` → `0° / 90° / 180° / 270°`；
  - `对齐到画布` → 九宫格（左上…右下，边距 2%）；
  - `裁剪（左/上/右/下）…`（0~0.45，比例）；
  - `铺满画布`、`显示 / 隐藏该模块`、`全部复位为默认`。
- 拖完自动存盘：`save()` 里 `dlsym(RTLD_DEFAULT, "obs_frontend_save")`，有就立刻写场景集合，
  所以拖完直接关 OBS 不会回退。
- 皮肤跟随 OBS 当前主题：构造时 `setStyleSheet(qApp->styleSheet())`。
- 勾选状态以 `obs_source_get_settings()` 回填，`QSignalBlocker` 防止构造期误写。

### 旋转与裁剪在渲染里的口径（对照 `libobs/obs-source.c:2609`）

OBS 自己的旋转是 `gs_matrix_rotaa4f(0,0,-1, RAD(deg))`（轴 -1、角度用弧度）。pyviz 照抄：

- 以模块内框中心为锚点，`translate → rotate → translate(-cw/2,-ch/2)`；
- 90°/270° 时**内容宽高互换再画**（`cw=ih, ch=iw`），旋转后正好填满内框，**不做非等比拉伸**，
  所以横条频谱转 90° 会变成真正的竖条形态，而不是被压扁；
- 裁剪 = 绘制区收到内框（`ix/iy/iw/ih`），模块按内框重画，等价 OBS crop 的观感；
- 数学已用 4×4 矩阵离线校验（横条 400×100、竖条 80×600、方块 300×300 × 4 个角度，
  12/12 组旋转后包围盒与原内框完全重合）。

## 六、随缩放自适应

渲染不依赖固定像素，全部按当前矩形尺寸算：

- `render_vu()`：`w >= h * 1.6` → 横向电平条，否则竖向电平柱（峰值刻度一起转向）。
- `render_spectrum()`：`w > h * 1.6` → 竖条频谱，否则横条频谱（低频在左/下）。
- 其余模块（示波器/推力表/进度条/响度条）同样按 `w/h` 比值换向或等比缩放。
- 结论：把模块拉成"面包条"就是横向，拉成"竖条"就是竖向，不需要手动切模式。

## 七、参数真的生效

模块右键改的脚本参数会写进源设置（`<模块id>_<参数名>`），`load_settings()` 读进 `d->mp[][]`，
渲染一律用 `par(d, 模块id, 参数名)` **按名字取值**（参数表顺序调整不影响渲染）。

参数键名与各脚本 argparse 对齐（`--db-min` → `db_min` 等），只排除字符串类型（`--font` / `--preset` /
`--color` / `--output` 这类在 OBS 里没有意义的项）：

- VU：`db_min` / `db_max` / `release` / `release_db` / `window` / `seg` / `peak_hold` / `peak_release` / `legend`
- Spectrum_2d：`bands`(8~96，直接改柱子条数) / `fmin` / `fmax` / `linear` / `db_min` / `db_max` / `release` / `release_db`
- Spectrum3DAudacious：`bars` / `rows` / `fmin` / `fmax` / `db_min` / `db_max` / `hue_offset`
- Oscilloscope：`points` / `line_width` / `scale` / `show_peaks`
- LoudMeter：`lufs_target` / `release` / `peak_hold` / `window`
- ThrustMeter：`window` / `release` / `peak_hold` / `seg`
- TitleLineBar：`font_size` / `resolution`
- ProgressBar：`thickness` / `width_ratio` / `y_ratio` / `show_time` / `show_countdown`
- NoiseGateMeter：`open_db` / `close_db` / `hold_ms` / `window`
- PhaseMeter：`window` / `decay` / `scale`
- PitchMeter：`fmin` / `fmax` / `threshold` / `energy_gate`
- SpeakerMeter：`sub_max` / `tweet_min`
- VibrationMeter：`radius` / `lowpass` / `window` / `release` / `peak_hold`

频谱分带已按**真实采样率**切分（`obs_get_audio()` → `audio_output_get_info()->samples_per_sec`），
上界取 `min(16 kHz, 0.45·sr)`，44.1 kHz 素材不再整体偏移。

## 八、构建（平板 Termux / aarch64）

```bash
cd ~/obs-build
make pyviz -j4
cp plugins/pyviz/pyviz.so $PREFIX/lib/obs-plugins/pyviz.so
# 数据文件
cp -r ~/obs-studio/plugins/pyviz/data/* $PREFIX/share/obs/obs-plugins/pyviz/
```

前端补丁需要单独编主程序（改了 `OBSBasic_SceneItems.cpp`）：

```bash
cd ~/obs-build && make obs-studio -j4
cp frontend/obs $PREFIX/bin/obs
```

重启：`pkill -x obs`（先删 `~/.config/obs-studio/.sentinel` 免得弹"异常关闭"），
再 `DISPLAY=:0 nohup obs &`。日志：`~/.config/obs-studio/logs/<时间>.txt`，关键行 `[pyviz]`。

## 九、已知限制

- 字符串类型参数（`--font` / `--preset` / `--color` / `--output`）没有进菜单：OBS 侧没有对应语义。
- `TitleLineBar` / `PitchMeter` 不画文字：OBS 插件侧没有字体接口，用色块与位置表达；
  要真实文字需另挂 OBS 内置文本源。
- 相位表在单声道素材上是"相邻样本归一化相关"的近似（真双声道相关需要 `audio->data[1]`，混音后不可得）。
- 云端只做到 `gcc -fsyntax-only` 与 `-c` 目标码级验证（x86_64 头 + simde），
  aarch64 的 `.so` 必须在平板 Termux 上编。

## 13 模块的绘制与参数（v0.4）

每个模块的画面不再用占位图形，而是**按仓库里同名脚本的绘制逻辑逐行重画**，参数键名与默认值也照各脚本的 argparse 对齐：

| 模块 | 对照脚本 | 关键参数（默认值照脚本） |
|---|---|---|
| vu | `VU_Meter.py` | 8 档 COLOR_STOPS 渐变、逐行取色、LED 网格线、3px 白峰线、`release 0.5s/release_db 20`、`peak_release 1.2s` |
| spec2d | `Spectrum_2d.py` | `bands 96`、对数频段、渐变柱 |
| spec3d | `Spectrum_3d.py` | 透视/俯仰/柱深，`pitch/yaw/persp` 移植脚本默认 |
| osc | `Oscilloscope.py` | `points/line-width/scale/show-peaks/peak-lines/grid`，荧光青折线 + 峰谷红/蓝水平线 |
| loud | `LoudMeter.py` | `release 0.5/peak-hold 1.5/window 400/lufs-target -14`，三段底色 + 5 条刻度(-36/-24/-14/-9/-6) |
| thrust | `ThrustMeter.py` | `window 40/release 0.4/peak-hold 1.2/seg 4`，圆角 RAIL + 五档渐变 + 分格线 |
| title | `TitleLineBar.py` | 两行文本，`font-size 36`（点阵只能 ASCII） |
| progress | `ProgressBar.py` | `thickness 14/width-ratio 0.8/y-ratio 0.5`，胶囊 + 白圆头 + mm:ss |
| noisegate | `NoiseGateMeter.py` | `open -30/close -36/hold 120/window 30`，大圆指示 + 三段标尺 + 门限线 |
| phase | `PhaseMeter.py` | `window 30/decay 0.82/scale 0.38`，三同心圆 + 相位点 + CORRELATION 条 |
| pitch | `PitchMeter.py` | `fmin 80/fmax 1000/frame-ms 60/threshold 0.08/hold-ms 150/energy-gate -50/width-ratio 0.9/window-sec 8`，半音网格 + 音名 + 红曲线 + 白点 + 笔尖 |
| speaker | `SpeakerMeter.py` | `sub-max 200/tweet-min 4000`，低频同心圆亮度 + 高音三角锥 |
| vibration | `VibrationMeter.py` | `radius 220/lowpass 120/window 50/release 0.5/peak-hold 1.5`，半圆刻度 + 指针 + 峰值 |

渲染层新增：`pv_begin/pv_flush` 顶点色批处理（`data/poly.effect`，technique `Poly`）+ `pv_tri/pv_rect2/pv_disc/pv_band/pv_line/pv_rrect` 图元；文字用 `font_bits.h` 16×16 点阵（`draw_text` 惰性建纹理）。频谱/波形/电平全部来自 `on_audio` 收到的真实 PCM，不做任何伪造。

## spec3d 画面元素 / 云台 / 蒙版（v0.5）

对照 `Spectrum3DAudacious.py` 的 `render()` 补齐：

- **底盘网格** `spec3d_grid`：格子数跟随 `bars × rows`，纵线 `bands+1` 条、横线 `rows+1` 条，线色＝当前渐变同色 `shade(0.32)`，与脚本 `--grid` 一致。
- **五种渐变** `spec3d_gradient`：`linear (x+1)/2` / `radial √(x²+yn²)/√2` / `reflected |x|` / `diamond (|x|+|yn|)/2` / `angular atan2(yn,x)/2π`；另有 `hue_reverse`（t 取负）与 `flip_freq`（x_c 反号）。
- **纵深透明蒙版** `mask_wb`：近端 alpha=1、远端 alpha=0（脚本 `white-to-black` 预设）；三点 `mask_near/mask_far/mask_mid` 可调，按 PS 色标中点语义两段线性插值。
- **云台三轴** `rot_x/rot_y/rot_z`：按脚本 `project()` 的欧拉顺序 X→Y→Z 绕场景旋转。
- 绘制顺序改为先远后近（`jj = n_used-1 → 0`），修正远排整片盖掉近排的问题；顶点增加 NaN/Inf 过滤。
- 参数容器上限由 12 扩到 32，修掉第 13 项以后（`osc_period/yaw_offset/persp/x_span/depth/scale_*/y_offset`）被读成 0 的问题。

## 对象层（`--image-add` / `--text-add`）

属性页「对象层 1/2/3」每槽可放一张图或一段文本，语义照脚本 `_compose_object/_paint_object`：

| 参数 | 含义 |
|---|---|
| `kind` | 0 关 / 1 图像 / 2 文本 |
| `path` / `text` | 图像绝对路径 / 文本（点阵只支持 ASCII） |
| `x y z` | 归一化位置，`y` 是纵深（0 近 1 远），`z` 是高度 |
| `scale` | 图像宽度占画布比；`size` 文本字号 |
| `alpha` | 透明度 |
| `thick` | 挤出厚度，`solid` 让图像也挤出 |
| `rot_x rot_y rot_z` | 对象自身三轴，`rot_z` 为屏幕平面内旋转 |
| `clip` | 被柱条遮挡（在背景批次后画） |
| `float` | 贴到最前，不参与遮挡（脚本 text-float） |

贴图在渲染线程惰性加载；文本用内嵌 16×16 点阵。文本的 `rot-z` 走屏幕平面内矩阵旋转（对应脚本 `im.rotate(rot-z)`，正值逆时针），可直接放进关键帧做旋转动画。

### 模块层级（`layer_<模块id>`）

13 个模块共用一套叠放次序，和对象层的 `layer` 是同一套语义：数值越大越靠前，`-50..50`，默认等于模块索引（VU=0 → Vibration=12），也就是老版本的固定顺序。

- 属性页每个模块分组的第一项就是 `层级 layer`，改大就叠到别的模块之上
- 布局编辑器里右键模块 → `层级：N（点击修改）` 直接输入数字，紧跟着四个平铺菜单项：`向上一级`、`向下一级`、`置为顶级`、`置为底级`
  - 这四项按"级"移动：先把开启模块按 (层级, 索引) 排成一条序列，再挪动一格或挪到两端，最后把序列重新编成连续层号，所以"一级"是真的越过一个模块，不会因为层号有空洞而卡住
- 编辑器画布本身也按这个顺序叠画，所以重开编辑器看到的重叠关系和 OBS 输出一致
- 同层时按模块索引排，不受修改先后影响
- 右键还有 `恢复默认位置与尺寸`（一键写回 DEF_RECT），块被拖成细条/压扁时用它还原

对象层（`obj<N>_layer`）决定的是 spec3d **内部**对象与柱条的前后；spec3d 自身在 13 个模块里的位置由 `layer_spec3d` 决定，对象随之整体上下移动。

### 布局编辑器：吸附线 / 停靠吸附

「界面编辑器」窗口左下角有两个开关：

- **开启吸附线**（默认开）：拖动整块时把模块的 左/中/右、上/中/下 吸附到画布四边与 1/2 中线，阈值 8px（按视口换算）。命中时画一条青色虚线贯穿画布，松手即消失。
- **停靠吸附**（默认关）：在吸附线的基础上，把**其他已开启模块**的左/中/右、上/中/下也加入吸附目标，拖过去就无缝贴靠（间隙 0），适合做并排/上下堆叠的模块组。

两个开关都只作用于「拖动整块」（移动），拖四角/四边缩放不做吸附，避免改尺寸时被卡住。关掉「开启吸附线」等于关闭全部吸附。

### 对象层级系统（layer）

每个对象槽多了一项 `层级 layer`（-50..50，整数）和一个 `图层名`，属性页顶部会显示一行「层级总览（后→前）」，点开就能看到当前叠放次序。

- `layer < 0`：画在频谱柱条之前，会被柱条遮挡（等价于旧的 `clip`）
- `layer >= 0`：压在柱条之上，越大越靠前
- 同一侧按数值升序绘制，数值大的盖住数值小的；数值相同则按槽号 1→2→3
- `贴到最前（text-float）` 仍是最高优先级：勾上就无视 layer，永远最后画

每个对象槽另有四个按钮，改完即时生效（直接写 `obj<N>_layer` 并刷新源）：`置顶` = 当前最大层 +1，`置底` = 当前最小层 -1，`上移一层`/`下移一层` = ±1。

兼容旧场景：`layer` 没被用户设过时，按旧 `clip` 语义推算（clip 勾着 → `-(N+1)` 放柱条后，否则 `N`），所以老布局不会因为新增字段而跳到最前面。

## 关键帧轨道（`-kp/-kt/-ktp/-kcb/-k-*`）

每个对象一栏多行文本，一行一帧：

```
0 b:0.25,0.1,0.25,1 x=-0.3,y=0.2,rot-z=0
3 l x=0.3,y=0.2,rot-z=180
```

- 第一列秒数，第二列类型：`l` 线性 / `b:x1,y1,x2,y2` 贝塞尔（cubic-bezier，缺省为 `0.25,0.1,0.25,1`）。
- 属性可用 `x y z scale alpha thick size rot-x rot-y rot-z`，逗号分隔。
- 与脚本 `_sample_keyframes` 同语义：每帧先从静态基线重置，段间曲线由**后一帧**类型决定，早于首帧取首帧、晚于末帧取末帧；时间源是内置媒体源的播放时间（秒）。

## 本轮修掉的 bug

- **模块矩形载入错误**：`load_settings` 里“宽高为 0 就回退默认布局”的判断被误写进 `r` 循环内，读完 `x` 就把四项全刷成默认，导致 `rect_*_0`（左边界）永远取默认值 —— 模块位置整体偏移、看起来像“画错位置”。现改为读满 4 个值后再判断。
- **振动表指针不动**：`VibrationMeter` 的能量是 dB，插件没做脚本的 `clip((db+50)/50,0,1)` 归一化，指针长期贴 0。已补归一化，并按 `peak_hold` 增加白色峰值三角。
- **振动表几何**按脚本重画：270° 表盘（-135°→+135°）、28 段刻度（每 4 段加粗）、指针长 0.75R、中心红点、3 层随振幅呼吸的外圈、百分比在 0.45R、标签在表盘下方。
- **喇叭表**按脚本重画：低音/高音各自的波纹环（能量过 0.30/0.40 才起环，逐帧老化）、盆体按能量鼓起 1+0.12e、盆面亮度 `40+90e`、防尘帽、超阈值溢出光、号角梯形外框；位置照脚本 `W/4` 与 `3W/4`，半径 `min(W,H)*0.20` 与 `*0.13`。
- **噪声门刻度**：字号按 1080 基准缩放并封顶 13px，标尺随高度收；相邻刻度文字重叠时自动跳过，不再出现 `-60` 糊满屏或 `-30/-20` 挤成一团。
- **FFT 点数** `1024 → 2048`，更接近脚本默认的 `--fft-size 4096` 的频率分辨率。
