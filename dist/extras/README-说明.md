# OBS 依赖包（Termux / aarch64）

编译 OBS Studio 33.0.3 时补齐的本地包，以及一个参考留档的官方包。

| 文件 | 大小 | 说明 | 状态 |
|---|---|---|---|
| libudev-zero_1.0.4_aarch64-udev设备库.deb | 17K | libudev 轻量实现：libudev.so.1 + libudev.h + libudev.pc | 已装(dpkg 已注册) |
| libpci_3.15.0_aarch64-PCI设备库.deb | 52K | pciutils 源码编出：libpci.so.3.15.0 + pci/*.h + libpci.pc | 已装(dpkg 已注册) |
| libva_2.24.1-1_aarch64-VAAPI视频加速.deb | 178K | x11 仓库官方包 | 已装 |
| pciutils_3.15.0-1_aarch64-PCI工具集-仅lspci不含libpci.deb | 455K | 官方包，只有 lspci/setpci 静态二进制，不含 libpci | 参考留档 |
| obs-studio_33.0.3-control-控制文件.txt | 1.5K | OBS 包的 DEBIAN/control 草稿，Depends 已按实际环境校正 | 待用 |

## 依赖关系（已逐项验证 12/12 通过）

libc++ · libudev-zero · libpci · libva · libdrm · libjpeg-turbo ·
pulseaudio · ffmpeg · qt6-qtbase · libx264 · libcurl · libjansson

## 打包时踩过的坑

1. 此环境没有名为 `libc` 的包，C++ 运行时包名是 `libc++`。
2. JSON 库包名是 `libjansson`，不是 `jansson`。
3. libpci 初版把 pci.ids.gz 打进包里，与 pciutils 官方包冲突（dpkg 拒绝覆盖），
   已从包内移除，改用 pciutils 提供的那份。
4. libudev-zero 初版写了不存在的 libc 依赖，导致 "leaving unconfigured"，已删。
5. 两个自编译包的软链接都是相对链接：libpci.so -> libpci.so.3 -> libpci.so.3.15.0，
   libudev.so -> libudev.so.1。

## 追加（NVENC / QSV 依赖）
- ffnvcodec_13.1_all-NVENC头文件.deb
  nv-codec-headers 13.1.15.1.2，纯头文件包（ffnvcodec/nvEncodeAPI.h + dynlink_*.h + ffnvcodec.pc），
  给 OBS 的 obs-nvenc / obs-avenc 编译用，无运行库、无 Depends。Architecture: all。
- libvpl_2.15.0_aarch64-VPL编解码接口库.deb
  intel/libvpl 2.15.0 源码编译，提供 libvpl.so.2.15 + include/vpl/*.h + vpl.pc + cmake 配置，
  供 Intel QSV 硬编。Depends: libc++（ldd 实测只有 libc++_shared）。约 219K。

## 追加（OBS 本体已打包）
- obs-studio_33.0.3_aarch64-主程序已汉化含三插件.deb
  OBS Studio 33.0.3 整树编译产物：bin/obs + bin/obs-ffmpeg-mux + lib/libobs*.so + 17 个核心模块
  + share/obs 数据（主题、locale 含简体中文）。压缩后 5.7M，安装后约 31M。
  Depends 已按 ldd 实测填写，注意 libvpl / libpci / libudev-zero 需先装本目录里的对应 deb。

## 追加（OBS 本体已打包）
- obs-studio_33.0.3_aarch64-主程序含三插件.deb
  bin/obs + bin/obs-ffmpeg-mux + lib/libobs*.so + 17 个核心模块 + share/obs 数据（含简体中文 locale）。
  压缩 5.7M / 安装后约 31M。Depends 按 ldd 实测填写。

## 追加（插件独立成包）
- obs-freeze-filter_0.3.5_aarch64-冻结滤镜独立插件.deb（8K，Depends: obs-studio）
  第三方插件，装为 legacy plugin：lib/obs-plugins/obs-freeze-filter.so
  + share/obs/obs-plugins/obs-freeze-filter/{effects,locale}。
  与主包解耦，可单独 dpkg -r 卸载；源码树里对应 ENABLE_FREEZE_FILTER=OFF 默认关闭。
