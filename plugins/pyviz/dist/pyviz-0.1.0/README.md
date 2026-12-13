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
| 布局编辑器 | `pyviz-editor.cpp` | Qt 对话框：模块拖拽/缩放/右键参数；导出 `pyviz_open_layout_editor` |
| 前端注入 | `~/obs-studio/frontend/widgets/OBSBasic_SceneItems.cpp` | `CreateSourcePopupMenu` 里加菜单项，`dlsym` 取编辑器入口 |
| 数据 | `data/solid.effect`、`data/locale/*.ini` | 纯色矩形 effect、中英文案 |

8 个模块（每个模块的右键菜单 = 对应 Python 脚本的 CLI 参数）：

`VU_Meter` / `Spectrum_2d` / `Spectrum3DAudacious` / `Oscilloscope` / `LoudMeter` / `ThrustMeter` / `TitleLineBar` / `ProgressBar`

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

## 五、布局编辑器

- 打开方式：属性页 `编辑界面布局...` 按钮；或源列表右键 `编辑界面布局...`。
- 每个模块一个矩形，坐标归一化（0~1），可拖动位置。
- **右下角 18px 为缩放手柄**：按住拖拽改宽高（相当于把模块当普通窗口拉大小），
  光标变 `SizeFDiagCursor`；拖别的区域是移动。
- **像普通窗口一样**：拖块内 = 移动，拖四个角 / 四条边 = 缩放（光标随边角变化；
  四角 18px、四边 7px 判定带宽；x/y/w/h 都做了越界钳制）。
- 右键（画布上直接右键模块，或左侧列表项右键）：脚本参数（数值/开关系项）+
  `位置与尺寸…`（X/Y/宽/高 精确输入）+ `显示 / 隐藏该模块` + `全部复位为默认`。
- 拖完自动存盘：`save()` 里 `dlsym(RTLD_DEFAULT, "obs_frontend_save")`，有就立刻写场景集合，
  所以拖完直接关 OBS 不会回退。
- 皮肤跟随 OBS 当前主题：构造时 `setStyleSheet(qApp->styleSheet())`。
- 勾选状态以 `obs_source_get_settings()` 回填，`QSignalBlocker` 防止构造期误写。

## 六、随缩放自适应

渲染不依赖固定像素，全部按当前矩形尺寸算：

- `render_vu()`：`w >= h * 1.6` → 横向电平条，否则竖向电平柱（峰值刻度一起转向）。
- `render_spectrum()`：`w > h * 1.6` → 竖条频谱，否则横条频谱（低频在左/下）。
- 结论：把模块拉成"面包条"就是横向，拉成"竖条"就是竖向，不需要手动切模式。

## 七、构建（平板 Termux / aarch64）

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

重启：`pkill -x obs` 后 `DISPLAY=:0 nohup obs &`。
日志：`~/.config/obs-studio/logs/<时间>.txt`，关键行 `[pyviz]`。

## 八、已知限制

- 频谱分带按 48 kHz 假设切分，44.1 kHz 素材会有轻微频率偏移（未按实际采样率修正）。
- 编辑器目前只覆盖 OBS"变换"的一部分（位置/尺寸）；旋转、裁剪、九宫格对齐尚未做。
- 模块右键菜单只挑每个脚本的代表参数，未覆盖全部 argparse 项。
