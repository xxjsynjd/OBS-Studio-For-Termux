# 改造 / 修复版滤镜（源码归档）

> 作者：**沈诗淳**（GitHub [`xxjsynjd`](https://github.com/xxjsynjd)）

这些是**在 upstream 插件基础上自行改造、修复、新增**的滤镜源码，都带作者署名头。上游版权归原作者，这里的改动只覆盖我改过的那部分。

| 目录 | 插件 | 性质 | 上游 |
|---|---|---|---|
| `freeze-filter/` | 冻结滤镜（暂停/快照/alpha 过渡） | 改造 | freeze-filter（MIT） |
| `detect-filter/` | 目标检测滤镜（OpenCV 5 + ONNX Runtime） | 改造 | obs-detect（GPL-2.0） |
| `mask-alpha/` | 掩膜 alpha 抠像滤镜 | 新增 | 复用 background-filter 的分割结果 |
| `background-filter-fix/` | 背景移除修复版 | 修复 | obs-backgroundremoval（GPL-2.0） |
| `yolo-mask/` | YOLO 掩膜抠像（检测框约束 + 羽化） | 自研 | — |

## 编译前需要

仓库里只放了我改动/新增的源文件，**不含上游的头文件与子模块**。要编得先把对应 upstream 源码取下来，再把这里的文件覆盖进去：

- `freeze-filter.c` 依赖 `freeze-filter.h`、`version.h`
- `detect-filter.cpp` 依赖 `detect-filter.h`、`consts.h`、`obs-utils/`、`ort-model/`、`yunet/`、`edgeyolo/`（另有 `FilterData.h` 已随仓库提供）
- `mask-alpha.c` 依赖 `background-filter.h`、`consts.h`、`security-utils.h`
- `background-filter-fix.cpp` 依赖 `background-filter.h`、`consts.h`、`obs-utils/`
- `yolo-mask.cpp` 自包含（只需要 OBS libobs 与 OpenCV/ORT）

Termux/aarch64 上直接用 Termux 的 clang 编，不能拿 glibc 交叉编出来的 .so（bionic ABI 不兼容）。
