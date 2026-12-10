#!/data/data/com.termux/files/usr/bin/bash
# 把 ~/obs-build 里编好的东西打成 deb。用法：bash packaging/build-deb.sh
set -e

SRC_BUILD="${SRC_BUILD:-$HOME/obs-build}"
PKGROOT="${PKGROOT:-$HOME/obs-deb}"
OUT="${OUT:-$HOME/obs-studio_33.0.3_aarch64.deb}"
HERE="$(cd "$(dirname "$0")" && pwd)"

echo "==> 清理打包根 $PKGROOT"
rm -rf "$PKGROOT"
mkdir -p "$PKGROOT"

echo "==> DESTDIR 安装"
DESTDIR="$PKGROOT" make -C "$SRC_BUILD" install

echo "==> 修权限（dpkg 对属主和权限比较挑）"
cd "$PKGROOT"
find . -type d -exec chmod 755 {} \;
find . -type f ! -path "./DEBIAN/*" -exec chmod 644 {} \;
chmod 755 data/data/com.termux/files/usr/bin/obs
find . -name "*.so*" -exec chmod 755 {} \;

echo "==> 放控制文件"
mkdir -p ./DEBIAN
cp "$HERE/DEBIAN/control" ./DEBIAN/control
[ -f "$HERE/DEBIAN/postinst" ] && cp "$HERE/DEBIAN/postinst" ./DEBIAN/postinst && chmod 755 ./DEBIAN/postinst

echo "==> 打包 -> $OUT"
dpkg-deb --build . "$OUT"
ls -lh "$OUT"