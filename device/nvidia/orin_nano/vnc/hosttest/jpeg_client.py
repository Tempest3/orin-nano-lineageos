"""Host test client for libvncserver patch 0003 (RealVNC JPEG encoding 21).

Usage: python3 -I jpeg_client.py <port>
Checks:
  1. JPEG (21) full update: one rect, enc 21, a JFIF stream parsed to EOI, decodes to the pattern.
  2. JPEG incremental update: two separate rects, both enc 21, stream stays in sync.
  3. 8 bpp client asking for JPEG: falls back to ZRLE (16).
  4. Tight with a JPEG quality level still works (refactored SendJpegRect).
  5-7. Patch 0004: JPEG listed after ZRLE is still used; no JPEG listed keeps ZRLE; Tight first keeps Tight.
"""
import io
import socket
import struct
import sys
import zlib

from PIL import Image

W, H = 320, 240
fails = 0


def check(name, ok, detail=""):
    global fails
    print(("PASS " if ok else "FAIL ") + name + (f" ({detail})" if detail else ""))
    if not ok:
        fails += 1


class Conn:
    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=5)

    def read(self, n):
        b = b""
        while len(b) < n:
            c = self.s.recv(n - len(b))
            if not c:
                raise EOFError("server closed")
            b += c
        return b

    def send(self, b):
        self.s.sendall(b)

    def handshake(self, bpp32=True):
        assert self.read(12).startswith(b"RFB ")
        self.send(b"RFB 003.008\n")
        n = self.read(1)[0]
        types = self.read(n)
        assert 1 in types, types
        self.send(b"\x01")
        assert struct.unpack(">I", self.read(4))[0] == 0
        self.send(b"\x01")  # shared
        w, h = struct.unpack(">HH", self.read(4))
        self.read(16)
        name_len = struct.unpack(">I", self.read(4))[0]
        self.read(name_len)
        assert (w, h) == (W, H)
        if bpp32:  # little endian, R shift 16, G 8, B 0 (as RealVNC full colour)
            pf = struct.pack(">BBBBHHHBBB3x", 32, 24, 0, 1, 255, 255, 255, 16, 8, 0)
        else:  # RealVNC's first "64 colours" format: 8 bpp, depth 6
            pf = struct.pack(">BBBBHHHBBB3x", 8, 6, 0, 1, 3, 3, 3, 4, 2, 0)
        self.send(b"\x00\x00\x00\x00" + pf)

    def set_encodings(self, encs):
        self.send(struct.pack(">BxH", 2, len(encs)) + b"".join(struct.pack(">i", e) for e in encs))

    def request(self, incremental, x=0, y=0, w=W, h=H):
        self.send(struct.pack(">BBHHHH", 3, 1 if incremental else 0, x, y, w, h))

    def update_header(self):
        while True:
            t = self.read(1)[0]
            if t == 0:
                self.read(1)
                return struct.unpack(">H", self.read(2))[0]
            raise AssertionError(f"unexpected server message {t}")

    def rect_header(self):
        x, y, w, h, enc = struct.unpack(">HHHHi", self.read(12))
        return x, y, w, h, enc

    def read_jpeg(self):
        """Reads one JFIF stream from the socket by walking its markers, as a client must (no length prefix)."""
        out = bytearray(self.read(2))
        assert out == b"\xff\xd8", out
        while True:
            m = self.read(2)
            out += m
            assert m[0] == 0xFF, m
            code = m[1]
            if code == 0xD9:
                return bytes(out)
            seglen = struct.unpack(">H", self.read(2))[0]
            out += struct.pack(">H", seglen)
            out += self.read(seglen - 2)
            if code == 0xDA:  # start of scan: entropy-coded data until a non-stuffed, non-RST marker
                while True:
                    b = self.read(1)
                    if b != b"\xff":
                        out += b
                        continue
                    n = self.read(1)
                    if n == b"\x00" or 0xD0 <= n[0] <= 0xD7:
                        out += b + n
                        continue
                    out += b + n
                    if n[0] == 0xD9:
                        return bytes(out)
                    # another marker after the scan (not expected from baseline turbojpeg): keep walking
                    seglen = struct.unpack(">H", self.read(2))[0]
                    out += struct.pack(">H", seglen) + self.read(seglen - 2)
                    break


def expected_rg(x, y):
    return x * 255 // W, y * 255 // H


def max_rg_error(img, x0, y0):
    px = img.load()
    worst, where = 0, None
    for y in range(0, img.height, 3):
        for x in range(0, img.width, 3):
            r, g, _ = px[x, y]
            er, eg = expected_rg(x0 + x, y0 + y)
            e = max(abs(r - er), abs(g - eg))
            if e > worst:
                worst, where = e, (x, y, (r, g), (er, eg))
    if worst > 12:
        print(f"  worst pixel at {where}")
    return worst


port = int(sys.argv[1])

# 1 + 2: JPEG, full then incremental.
c = Conn(port)
c.handshake()
c.set_encodings([24, 22, 21, 15, 16, 0])  # RealVNC's order: ZRLE2, JRLE, JPEG, TRLE, ZRLE, raw
c.request(False)
n = c.update_header()
x, y, w, h, enc = c.rect_header()
check("full update: 1 rect", n == 1, f"nRects={n}")
check("full update: encoding 21", enc == 21, f"enc={enc}")
check("full update: whole screen", (x, y, w, h) == (0, 0, W, H), f"{(x, y, w, h)}")
data = c.read_jpeg()
img = Image.open(io.BytesIO(data))
img.load()
check("JPEG decodes", img.size == (W, H) and img.format == "JPEG", f"{img.size} {img.format}")
check("JPEG has DQT and DHT", b"\xff\xdb" in data and b"\xff\xc4" in data)
err = max_rg_error(img.convert("RGB"), 0, 0)
px = img.convert("RGB").load()
mean = sum(abs(px[x, y][0] - expected_rg(x, y)[0]) + abs(px[x, y][1] - expected_rg(x, y)[1])
           for y in range(H) for x in range(W)) / (2 * W * H)
# Q80 4:2:0 smears chroma at the pattern's sharp blue wrap (255 -> 0), so the worst pixel can be ~20 off.
check("pixels match (R/G gradient)", mean < 3 and err <= 40,
      f"mean error {mean:.2f}, max {err}, {len(data)} bytes vs {W*H*4} raw")

c.request(True)
n = c.update_header()
rects = []
for _ in range(n):
    x, y, w, h, enc = c.rect_header()
    check(f"incremental rect {(x, y, w, h)}: encoding 21", enc == 21, f"enc={enc}")
    img = Image.open(io.BytesIO(c.read_jpeg()))
    img.load()
    check(f"incremental rect {(x, y, w, h)}: size matches", img.size == (w, h), f"{img.size}")
    err = max_rg_error(img.convert("RGB"), x, y)
    check(f"incremental rect {(x, y, w, h)}: pixels", err <= 12, f"max error {err}")
    rects.append((x, y, w, h))
check("incremental update: 2 separate rects", sorted(rects) == [(10, 10, 40, 30), (200, 150, 40, 30)], f"{rects}")
c.request(True)  # stream still in sync after two JPEGs back to back
n = c.update_header()
check("next update parses", n >= 1, f"nRects={n}")
c.s.close()

# 3: 8 bpp client -> ZRLE fallback.
c = Conn(port)
c.handshake(bpp32=False)
c.set_encodings([24, 22, 21, 15, 16, 0])
c.request(False)
n = c.update_header()
x, y, w, h, enc = c.rect_header()
check("8 bpp client: falls back to ZRLE", n == 1 and enc == 16, f"nRects={n} enc={enc}")
zlen = struct.unpack(">I", c.read(4))[0]
raw = zlib.decompressobj().decompress(c.read(zlen))
check("8 bpp client: ZRLE payload inflates", len(raw) > 0, f"{zlen} -> {len(raw)} bytes")
c.s.close()

# 4: Tight + JPEG quality 9 (-23) still sends a JPEG subrect.
c = Conn(port)
c.handshake()
c.set_encodings([7, -23])
c.request(False)
n = c.update_header()
got_jpeg = False
for _ in range(n if n != 0xFFFF else 64):
    x, y, w, h, enc = c.rect_header()
    if enc == -224:  # LastRect
        break
    assert enc == 7, enc
    ctl = c.read(1)[0]
    if ctl >> 4 == 9:  # rfbTightJpeg
        length = 0
        for shift in (0, 7, 14):
            b = c.read(1)[0]
            length |= (b & 0x7F if shift < 14 else b) << shift
            if shift < 14 and not b & 0x80:
                break
        img = Image.open(io.BytesIO(c.read(length)))
        img.load()
        got_jpeg = img.size == (w, h)
    else:
        print(f"note: Tight subencoding {ctl >> 4} not parsed; stopping")
        break
check("Tight JPEG still works", got_jpeg)
c.s.close()


def first_encoding(encs):
    """Full update for a 32 bpp client with this SetEncodings list: the first rect's encoding."""
    c = Conn(port)
    c.handshake()
    c.set_encodings(encs)
    c.request(False)
    c.update_header()
    enc = c.rect_header()[4]
    c.s.close()
    return enc


# 5-7: libvncserver patch 0004, JPEG preferred when listed anywhere.
e = first_encoding([24, 15, 22, 16, 21, 0])  # RealVNC 2026-12-17: ZRLE picked over the rest
check("ZRLE listed before JPEG: JPEG preferred", e == 21, f"enc={e}")
e = first_encoding([24, 15, 22, 16, 0])
check("no JPEG listed: ZRLE stays", e == 16, f"enc={e}")
e = first_encoding([7, 16, 21, 0])
check("Tight listed first: Tight keeps priority", e == 7, f"enc={e}")

print("ALL PASS" if fails == 0 else f"{fails} FAILED")
sys.exit(1 if fails else 0)
