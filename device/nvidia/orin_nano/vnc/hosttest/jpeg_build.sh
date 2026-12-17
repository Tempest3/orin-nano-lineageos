#!/usr/bin/env bash
# ON HOST. Builds the JPEG encoding test server (libvncserver patch 0003): libvncserver from the Lineage tree with
# JPEG, headers from the tree's libjpeg-turbo, linked against the host's libjpeg.so.62.
#   bash jpeg_build.sh <out dir>
#   <out>/jpegserver 5999 &     then: python3 -I jpeg_client.py 5999
set -euo pipefail
OUT=${1:?usage: jpeg_build.sh <out dir>}
HERE=$(cd "$(dirname "$0")" && pwd)
VNC=/run/media/tempest3/android_drive/main/src/lineage/external/libvncserver
JPEG=/run/media/tempest3/android_drive/main/src/lineage/external/libjpeg-turbo
mkdir -p "$OUT/jobj"
CFLAGS=(-O2 -g -I"$HERE" -I"$VNC/include" -I"$VNC/src/libvncserver" -I"$VNC/src/common" -I"$JPEG"
        -DLIBVNCSERVER_HAVE_LIBZ -DLIBVNCSERVER_HAVE_LIBJPEG -w)
objs=()
for f in main rfbserver rfbregion auth sockets stats corre hextile rre translate cutpaste httpd cursor font draw \
         selbox cargs ultra scale rfbssl_none zlib zrle zrleoutstream zrlepalettehelper tight; do
  gcc "${CFLAGS[@]}" -c "$VNC/src/libvncserver/$f.c" -o "$OUT/jobj/$f.o"; objs+=("$OUT/jobj/$f.o")
done
for f in turbojpeg vncauth sockets minilzo crypto_included sha1 d3des; do
  gcc "${CFLAGS[@]}" -c "$VNC/src/common/$f.c" -o "$OUT/jobj/common_$f.o"; objs+=("$OUT/jobj/common_$f.o")
done
gcc "${CFLAGS[@]}" -o "$OUT/jpegserver" "$HERE/jpegserver.c" "${objs[@]}" /usr/lib64/libjpeg.so.62 -lz -lpthread
echo "built: $OUT/jpegserver"
