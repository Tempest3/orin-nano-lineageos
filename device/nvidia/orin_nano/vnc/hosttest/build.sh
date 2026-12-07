#!/usr/bin/env bash
# ON HOST. Builds orinvnc's host tests (gcc + the host's OpenSSL, libvncserver from the Lineage tree) into OUT.
#   bash build.sh <out dir>
#   python3 -I eax_test.py <out>/eax_test
#   python3 -I client_test.py <out>/hostserver
set -euo pipefail
OUT=${1:?usage: build.sh <out dir>}
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/../src
VNC=/run/media/tempest3/android_drive/main/src/lineage/external/libvncserver
mkdir -p "$OUT/obj"

CFLAGS=(-O2 -g -I"$HERE" -I"$VNC/include" -I"$VNC/src/libvncserver" -I"$VNC/src/common"
        -DLIBVNCSERVER_HAVE_LIBZ -w)
for f in main rfbserver rfbregion auth sockets stats corre hextile rre translate cutpaste httpd cursor font draw \
         selbox cargs ultra scale rfbssl_none zlib zrle zrleoutstream zrlepalettehelper; do
  [ "$OUT/obj/$f.o" -nt "$VNC/src/libvncserver/$f.c" ] || gcc "${CFLAGS[@]}" -c "$VNC/src/libvncserver/$f.c" -o "$OUT/obj/$f.o"
done
for f in vncauth sockets minilzo crypto_included sha1 d3des; do
  [ "$OUT/obj/common_$f.o" -nt "$VNC/src/common/$f.c" ] || gcc "${CFLAGS[@]}" -c "$VNC/src/common/$f.c" -o "$OUT/obj/common_$f.o"
done

CXXFLAGS=(-std=c++17 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations -Wno-missing-field-initializers
          -I"$HERE" -I"$VNC/include")
g++ "${CXXFLAGS[@]}" -o "$OUT/eax_test" "$HERE/eax_test.cpp" "$SRC/Crypto.cpp" -lcrypto
g++ "${CXXFLAGS[@]}" -o "$OUT/hostserver" "$HERE/hostserver.cpp" "$SRC/Config.cpp" "$SRC/Control.cpp" \
    "$SRC/Crypto.cpp" "$SRC/Network.cpp" "$SRC/Security.cpp" "$SRC/Transport.cpp" "$OUT"/obj/*.o \
    -lssl -lcrypto -lz -lpthread
echo "built: $OUT/eax_test $OUT/hostserver"
