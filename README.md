# OBS Studio for Termux(aarch64)

> 迁移平台作者：**沈诗淳**(GitHub [`xxjsynjd`](https://github.com/xxjsynjd))· 全网ID「信息技术疑难解答」· 2006年生 · 江苏商贸职业学院

> 仓库名就叫 **OBS-Studio-For-Termux**。曾经被改名成 `PATVVT · OBS Edition` 导致不好找，已改回；旧链接由GitHub自动跳转。
>
> **pyviz(音频可视化输入源「媒体源(高级)」)已拆到独立仓库**：https://github.com/xxjsynjd/Python-Audio-to-Video-Visualizer-Tools-OBS-Edition
> 本仓库只留OBS本体相关：源码补丁、Termux缺的输入源(termux-camera/termux-mic/pulse-system-audio)、打包与deb。
> **改造 / 修复 / 自研的五个滤镜已各自拆成独立仓库**：
> [obs-freeze-filter](https://github.com/xxjsynjd/obs-freeze-filter) ·
> [obs-detect-filter](https://github.com/xxjsynjd/obs-detect-filter) ·
> [obs-mask-alpha](https://github.com/xxjsynjd/obs-mask-alpha) ·
> [obs-background-filter-fix](https://github.com/xxjsynjd/obs-background-filter-fix) ·
> [obs-yolo-mask](https://github.com/xxjsynjd/obs-yolo-mask)

> 缩写 **PATVVT · OBS Edition**。仓库原名 `OBS-Studio-For-Termux`，GitHub 已重命名，旧链接会自动跳转。
>
> 一句话：把 `xxjsynjd/Python` 里那套音频可视化脚本，连同OBS原版媒体源的能力，装进一个OBS输入源(显示名 **媒体源(高级)**，源ID `pyviz_source`)。

把OBS Studio 33.0.3搬到Android/Termux(aarch64，无root)的源码补丁、自建输入源插件，以及编译好的deb包。

Termux官方源里的 `obs-studio` 是给x86-64编的，在ARM设备上直接 `Segmentation fault`(`ELF 64-bit LSB pie executable, x86-64`)。这个仓库就是把33.0.3的源码真正编成aarch64能跑的样子，并把 Android 上缺的三块输入补上。

## 实测环境

| 项目 | 值 |
|---|---|
| 设备 | 小米平板 2410CRP4CC |
| 系统 | Android(无root) |
| 环境 | Termux+X11(Termux:X11/VNC)，aarch64 |
| OBS | 33.0.3(tag `33.0.3`)，版本串 `OBS Studio - 33.0.3-modified` |
| 安装体积 | deb 5.7MB/展开31MB |

## 四个自建输入源

| 插件 | 源 ID | 说明 |
|---|---|---|
| `termux-camera` | `termux_camera_source` | 后台线程按fps调 `termux-camera-photo` 落JPEG，libjpeg按1/4 DCT解码，转 BGRA 后 `obs_source_output_video`。带全黑帧过滤(无预览连续拍照时传感器会偶发黑帧) |
| `termux-mic` | `termux_mic_source` | 分段调 `termux-microphone-record` 录m4a，ffmpeg解成s16le 48k双声道送入OBS |
| `pulse-system-audio` | `pulse_system_audio_source` | `parec --device=OpenSL_ES_sink.monitor` 读系统播放的混音（内录），s16 转 float planar |
| `remote-camera` | `remote_camera_source` | **网络取流**：手机当服务端推JPEG，OBS当客户端拉流。支持MJPEG over HTTP与裸TCP(`[4字节长度][JPEG]`)。配套手机端App见 `android/` |

三个插件都注册成core module，随主包装在 `lib/obs-modules/core/`。

## 目录结构

```
plugins/            四个自建插件的源码(整目录丢进obs-studio/plugins/)
server/             Termux端MJPEG服务端脚本(给远端摄像头当服务端用)
patches/            10个unified diff，对OBS 33.0.3打
packaging/          DEBIAN/control与打包脚本
dist/               编译好的deb与CamStream APK
android/            手机端服务端App工程(Camera2+内置HTTP管理面)
dist/extras/        依赖表里的归档件(libva、pciutils留档、control原文、README)
source/             整棵已打补丁的obs-studio源码(tar.gz，16M，不含.git)
build-notes/        最后一次安装日志、CMake关键配置快照
docs/               改动清单(11处补丁的成因)、四个依赖的编译方法
```

不想打补丁的话，直接用 `source/obs-studio-33.0.3-termux-已打补丁源码.tar.gz`，解开就是编好的状态。

```bash
tar xzf source/obs-studio-33.0.3-termux-已打补丁源码.tar.gz
# 得到obs-studio/，里面就是打过10个补丁+已放入三个插件的树
```

### 插件内直接改服务端参数

「远端摄像头」源的属性面板里，除地址和缩放外还有一组「服务端」下拉：摄像头、分辨率、JPEG 质量、采集模式、帧率上限、画面方向。选中即通过 `GET /api/config?<key>=<value>` 下发到CamStream，服务端会重启采集，画面断一两秒后插件自动重连。下拉框选完会回到「保持不变」，所以它不会覆盖你在网页端调过的值。

## 远端摄像头（多机位）

> 这套(Android服务端+OBS取流插件)已经独立成仓库：[xxjsynjd/CamStream](https://github.com/xxjsynjd/CamStream)，本仓库只作归档。

手机装个服务端App(或直接用仓库里的 `server/termux-mjpeg-server.py`)，平板上的OBS加一个「远端摄像头（网络取流）」源，地址填服务端即可。

| 服务端 | 填进OBS的地址 | 说明 |
|---|---|---|
| `server/termux-mjpeg-server.py` | `http://<手机IP>:8080/video` | 仓库自带，Termux一条命令起服务；受 `termux-camera-photo` 限制约0.5fps |
| IP Webcam（Android App） | `http://<手机IP>:8080/video` | App内点Start server，同一个路径 |
| mjpg-streamer / motion | `http://<ip>:<port>/?action=stream` | 任何吐 `multipart/x-mixed-replace` 的都能接 |
| 自写服务端 | `tcp://<ip>:9000` | 每帧 `[4字节大端长度][JPEG]`，最省协议开销 |

源属性里可调「解码缩放」：`1/2` 是默认值，4K流用 `1/4` 能把解码CPU砍掉四分之三。断流后自动2秒退避重连。

服务端示例(手机Termux)：

```bash
pkg install python termux-api
python server/termux-mjpeg-server.py            # 后摄，8080 端口
CAM_ID=1 python server/termux-mjpeg-server.py   # 前摄
```

## 手机端App(CamStream)

`android/` 是一套不依赖gradle的Android工程，用Camera2+ `ImageReader(YUV_420_888)` 持续取帧、App内转NV21压JPEG，内置 HTTP 服务端托管数据面和管理面。

装 `dist/CamStream-1.5.apk`，打开授权相机，点「启动服务」，屏幕会直接给两个地址：

| 用途 | 地址 |
|---|---|
| OBS 拉流 | `http://<手机IP>:8080/video` |
| 管理界面 | `http://<手机IP>:8080/`(手机浏览器或电脑都能开) |

管理界面里能改：摄像头(前/后)、分辨率(480p/720p/1080p/最高)、JPEG 质量、采集模式(yuv/jpeg)、帧率上限(5~30)、端口。改完立刻生效，采集会重启一下。状态区显示实时帧率、分辨率、在客户端数、单帧大小、运行时长。

预览、状态、改参数全走同一端口：`/video` 是 MJPEG，`/api/status` 是状态JSON，`/api/config` 改参数，`/snapshot` 单张快照。

自己重新打包(需要JDK 17+Android SDK 34)：

```bash
cd android
JAVA_HOME=~/jdk17 ANDROID_HOME=~/android-sdk bash build.sh
# 产出 out/CamStream-1.5.apk
```

打包走 aapt2 → javac → d8 → zipalign → apksigner 五步，不碰 gradle，也不用联网拉依赖。

### 踩过的坑：设备错误4

把 JPEG 输出塞进 `TEMPLATE_RECORD` 的重复请求，部分HAL会直接回 `ERROR_CAMERA_DEVICE(4)` 并关掉设备，表现为相机指示灯亮一下就灭、一帧都拿不到。日志里是「打开成功 → 0.5~1秒 → 设备错误4」的循环。

正确做法是走 `YUV_420_888` + `TEMPLATE_PREVIEW`，取帧后自己转 NV21 再 `YuvImage.compressToJpeg`，并按目标帧率丢帧限流。HAL直出JPEG只作可选项(小米平板2410CRP4CC上不可用)。

日志默认写 `/sdcard/CamStream/camstream.log`（需授予「所有文件访问权限」，否则退回应用专属目录），也可以直接 `/api/log` 在线看。

## 快速安装(只想用的话)

按顺序装，先依赖后主程序：

```bash
pkg install x11-repo && pkg install pulseaudio ffmpeg qt6-qtbase qt6-qtsvg mesa libx11 libxcb libx264 \
    libcurl libjansson libjpeg-turbo libva libdrm libandroid-shmem fontconfig freetype glib libsrt \
    librist librnnoise luajit speexdsp python zlib libv4l libwayland libxkbcommon alsa-lib

dpkg -i dist/libudev-zero_1.0.4_aarch64.deb
dpkg -i dist/libpci_3.15.0_aarch64.deb
dpkg -i dist/libvpl_2.15.0_aarch64.deb
dpkg -i dist/ffnvcodec_13.1_all.deb
dpkg -i dist/obs-studio_33.0.3_aarch64.deb
dpkg -i dist/obs-freeze-filter_0.3.5_aarch64.deb     # 可选
```

启动：`obs`(需要X11环境，如Termux:X11或VNC桌面)。

## 从源码构建

前提：装了依赖(见上)和 `clang`、`cmake`、`make`、`python`，并且准备了一份simde头文件(`$HOME/deps-ext/simde`)。

```bash
# 1. 取源码
git clone --depth 1 --branch 33.0.3 https://github.com/obsproject/obs-studio.git ~/obs-studio

# 2. 打补丁(顺序无所谓，互不重叠)
cd ~/obs-studio
for p in /path/to/OBS-Studio-For-Termux/patches/*.patch; do patch -p1 < "$p"; done

# 3. 放进三个插件
cp -r /path/to/OBS-Studio-For-Termux/plugins/* plugins/

# 4. 配置
cmake -S . -B ~/obs-build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_SYSTEM_NAME=Linux \
  -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DCMAKE_C_COMPILER=$PREFIX/bin/clang \
  -DCMAKE_CXX_COMPILER=$PREFIX/bin/clang++ \
  -DCMAKE_HAVE_LIBC_PTHREAD=1 \
  -DENABLE_BROWSER=OFF -DENABLE_WEBSOCKET=OFF -DENABLE_VLC=OFF \
  -DENABLE_TERMUX_CAMERA=ON -DENABLE_TERMUX_MIC=ON -DENABLE_PULSE_SYSTEM_AUDIO=ON \
  -DENABLE_REMOTE_CAMERA=ON \
  -DSIMDe_INCLUDE_DIR=$HOME/deps-ext/simde

# 5. 编
make -C ~/obs-build -j4

# 6. 打包
bash packaging/build-deb.sh
```

`packaging/build-deb.sh` 会做三件容易踩坑的事：`DESTDIR` 安装、修权限(目录755/文件644/ `bin` 与 `*.so*` 755)、`dpkg-deb --build`。

## 补丁清单

| # | 文件 | 解决的问题 |
|---|---|---|
| 01 | `cmake/common/osconfig.cmake` | CMake把Termux的host报成 `Android`，OBS无此分支导致 `include(compilerconfig)` 失败 |
| 02 | `cmake/common/helpers_common.cmake` | 缺browser子模块时 `check_obs_browser()` 直接FATAL_ERROR |
| 03 | `plugins/CMakeLists.txt` | 加 `ENABLE_BROWSER`/`ENABLE_WEBSOCKET`开关、`OS_TERMUX_SKIP_MODULES` 跳过清单、三个自建插件的注册 |
| 04 | `libobs/util/platform.c` | bionic没有C11的 `timespec_get` |
| 05 | `libobs/util/threading-posix.c` | `os_set_thread_name()` 只在 `__GLIBC__` 下实现，Android 上函数体为空触发 `-Werror` |
| 06 | `libobs-opengl/gl-x11-egl.c` | Android EGL头把 `EGLNativeWindowType` 定义成 `struct ANativeWindow*`，传 `xcb_window_t` 编译不过 |
| 07 | `plugins/linux-v4l2/v4l2-output.c` | bionic既无 `versionsort` 也无 `strverscmp`，自写自然排序 |
| 08 | `plugins/linux-capture/CMakeLists.txt` | Termux的 `sys/shm.h` 把 `shmget` 宏替换成 `libandroid_shmget`，不链接就加载失败 |
| 09 | `plugins/linux-capture/xcomposite-input.c` | OBS 33只剩EGL后端，Termux的mesa EGL不支持 `EGL_NATIVE_PIXMAP_KHR`；另Firefox把内容画在覆盖父窗口的子窗口里 |
| 10 | `plugins/obs-nvenc/CMakeLists.txt` | 自测子目录与ffnvcodec 13.1的NVML头结构体冲突 |

补丁09是这套里最折腾的一个，处理方式：

- `gs_texture_create_from_pixmap` 返回NULL时退回CPU路径，`XGetImage` 取像素后 `gs_texture_set_image`，限流约15fps
- 枚举窗口的子窗口，挑"可见且覆盖面积≥90%"的最大者作为实际采集目标(Firefox、Chrome这类自绘窗口的顶层是空的)

## 已知限制

- **窗口采集是CPU回退**，约15fps，4K窗口会吃CPU。有GPU直通的设备可以试着改回EGL纹理路径
- **相机上限约0.55 fps**：`termux-camera-photo` 单张要1.6~1.9秒，这是API本身的限制；加上无预览连续拍照会偶发全黑帧(已做丢弃，但会丢帧)
- **麦克风是分段录m4a**，段接缝有几十到几百毫秒断音。改走 `parec --device=OpenSL_ES_source` 读PCM可以去掉接缝，但没做
- 相机源 `tmp_path` 是固定路径，多实例并发会互相覆盖
- `rtmp-services` 的远程配置拉不到(TLS错误)，但内置服务列表可用
- 平板直连GitHub会 `TLS unexpected eof`，源码得先在本机克隆再推过去

## 许可

补丁与自建插件跟随OBS Studio的GPL-2.0。仓库不含OBS主体源码，只放diff和新增文件。