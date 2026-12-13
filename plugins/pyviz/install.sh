#!/data/data/com.termux/files/usr/bin/sh
# pyviz 媒体源(高级) 安装脚本（Termux / aarch64 / OBS 33.x）
set -e

PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
HERE="$(cd "$(dirname "$0")" && pwd)"

if [ ! -f "$HERE/pyviz.so" ]; then
	echo "找不到 pyviz.so，请在本包解压目录里运行" >&2
	exit 1
fi

mkdir -p "$PREFIX/lib/obs-plugins" "$PREFIX/share/obs/obs-plugins/pyviz"
cp -f "$HERE/pyviz.so" "$PREFIX/lib/obs-plugins/pyviz.so"
cp -rf "$HERE/data/." "$PREFIX/share/obs/obs-plugins/pyviz/"

echo "已安装："
echo "  $PREFIX/lib/obs-plugins/pyviz.so"
echo "  $PREFIX/share/obs/obs-plugins/pyviz/"
echo
echo "源列表右键的「编辑界面布局...」需要前端补丁："
echo "  cd ~/obs-studio && git apply patches/obs-frontend.diff && cd ~/obs-build && make obs-studio -j4"
echo "  cp ~/obs-build/frontend/obs \$PREFIX/bin/obs"
echo
echo "重启 OBS：pkill -x obs; DISPLAY=:0 nohup obs &"
