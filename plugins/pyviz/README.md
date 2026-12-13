# pyviz —— 媒体源(高级)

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

8 个模块（每个模块的右键菜单 = 对应 Python 脚本的 CLI 参数）：

`VU_Meter` / `Spectrum_2d` / `Spectrum3DAudacious` / `Oscilloscope` / `LoudMeter` / `ThrustMeter` / `TitleLineBar` / `ProgressBar`

全部 8 个模块都是**原生几何重画**（不调用 Python），数据来自内嵌媒体源解码出的真实 PCM：
VU 电平条 / 频谱（竖条·横条两态）/ 3D 透视底盘+纵深柱 / 示波器波形折线+余晖 / 响度三区条+目标线 /
低频推力 8 段表 / 标题条版式块 / 播放进度条（跟 `media_get_time` 真实走）。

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
渲染直接用它们：

- VU：`db_min` / `db_max`（电平标定）、`release`（回落速度，0~3 → 每帧衰减系数 0.08~0.42）、
  `peak_hold`（峰值线保持约 45 帧后缓慢下落）。
- 频谱：`bands`（实际分带数，8~96，直接改柱子条数）、`floor` / `gain`（dB 标定）、
  `legend`（画 -60/-30/-10 dB 刻度线）。
- 3D 频谱：`depth`（透视强度）、`grid`（底盘网格）、`gradient`（4 档配色）。
- 示波器：`points`（取样点数 64~256）、`trail`（0~2 层余晖）、`peak_line`（上下峰谷线）。
- 响度：`target`（目标 LUFS，画 0.5 处目标线）、`range`（显示范围）。
- 推力：`low_hz`（低频段位参考）、`attack`（起振平滑系数）。
- 标题条：`show_album`（左侧专辑块）、`show_time`（右侧时长块）。
- 进度条：`thick`（条厚）、`show_dot`（端点游标）。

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

- 模块右键只暴露每个脚本的**代表参数**（每模块 2~6 项），未覆盖全部 argparse 项。
- `TitleLineBar` 不画文字：OBS 插件侧没有字体接口，用色块表达版式位置；
  要真实文字需另挂 OBS 内置文本源。
- 云端只做到 `gcc -fsyntax-only` 与 `-c` 目标码级验证（x86_64 头 + simde），
  aarch64 的 `.so` 必须在平板 Termux 上编。
