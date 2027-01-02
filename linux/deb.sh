#!/bin/sh
# deb.sh BUILD VERSION: packs BUILD/blcit and its helper as a .deb and as a plain .tar.gz. Called by "make deb".
set -e
o=$1 v=$2 n=blcit_$2_amd64 d=$1/$n; rm -rf "$d"
install -Dm755 "$o/blcit" "$d/usr/bin/blcit"; strip "$d/usr/bin/blcit"
install -Dm755 "$o/blcit-box" "$d/usr/lib/blcit/blcit-box"; strip "$d/usr/lib/blcit/blcit-box"
install -Dm644 blcit.desktop "$d/usr/share/applications/blcit.desktop"
install -Dm644 blcit.xml "$d/usr/share/mime/packages/blcit.xml"
install -Dm644 blcit.png "$d/usr/share/icons/hicolor/256x256/apps/blcit.png"
install -Dm644 ../LICENSE "$d/usr/share/doc/blcit/copyright"
install -Dm644 MOVING.md "$d/usr/share/doc/blcit/MOVING.md"
mkdir -p "$d/DEBIAN"
cat > "$d/DEBIAN/control" <<C
Package: blcit
Version: $v
Architecture: amd64
Maintainer: joherasys <joherasys@users.noreply.github.com>
Installed-Size: $(du -sk "$d/usr" | cut -f1)
Depends: libc6 (>= 2.35), libgtk-3-0 (>= 3.24) | libgtk-3-0t64, libssl3 | libssl3t64, libarchive13 (>= 3.6) | libarchive13t64
Suggests: clamav-daemon, webp-pixbuf-loader, heif-gdk-pixbuf
Section: utils
Priority: optional
Homepage: https://github.com/joherasys/BLCIT
Description: encrypted vault for files, with viewers inside
 BLCIT keeps files in one encrypted vault file and opens tables, text and
 pictures without writing them to the disk. Compressed files open like
 folders; a locked-down helper does the unpacking. It opens the same .blcit files
 as BLCIT 2 for Windows.
C
dpkg-deb --root-owner-group -Zxz --build "$d" "$o/$n.deb"
tar -C "$d/usr" --owner=0 --group=0 --transform "s,^,blcit-$v/," -czf "$o/blcit-$v-linux-x64.tar.gz" bin lib share
