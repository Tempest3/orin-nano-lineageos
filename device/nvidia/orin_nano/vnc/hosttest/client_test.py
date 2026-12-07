#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# End-to-end test of orinvnc's authentication + settings against the host test server (hostserver):
# VeNCrypt X509Plain, RSA-AES 128/256 (with TigerVNC's pipelining), VncAuth in compatibility mode, a large
# framebuffer update through each transport, the control-socket rules, the WATCH lock state and the lockout.
#   python3 -I client_test.py <path to hostserver>
import hashlib
import os
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import time

from cryptography.hazmat.primitives import cmac, hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

PORT = 5959
USER, DEFAULT_PW = "tempest3", "Orin-Lineage-VNC"
failures = 0


def check(cond, what):
    global failures
    print(("PASS " if cond else "FAIL ") + what)
    if not cond:
        failures += 1


# ---- EAX (reference construction, same as eax_test.py) ----
def omac(key, t, data):
    c = cmac.CMAC(algorithms.AES(key))
    c.update(bytes(15) + bytes([t]) + data)
    return c.finalize()


def eax_seal(key, nonce, aad, msg):
    n = omac(key, 0, nonce)
    h = omac(key, 1, aad)
    enc = Cipher(algorithms.AES(key), modes.CTR(n)).encryptor()
    ct = enc.update(msg) + enc.finalize()
    return ct, bytes(a ^ b ^ c for a, b, c in zip(n, h, omac(key, 2, ct)))


def eax_open(key, nonce, aad, ct, tag):
    n = omac(key, 0, nonce)
    h = omac(key, 1, aad)
    if bytes(a ^ b ^ c for a, b, c in zip(n, h, omac(key, 2, ct))) != tag:
        raise ValueError("EAX tag mismatch")
    dec = Cipher(algorithms.AES(key), modes.CTR(n)).decryptor()
    return dec.update(ct) + dec.finalize()


# ---- transports ----
class Plain:
    def __init__(self, sock):
        self.s = sock

    def send(self, data):
        self.s.sendall(data)

    def recv(self, n):
        out = b""
        while len(out) < n:
            chunk = self.s.recv(n - len(out))
            if not chunk:
                raise ConnectionError("closed")
            out += chunk
        return out


class Tls(Plain):
    pass  # an ssl.SSLSocket has the same interface


class Eax:
    def __init__(self, raw, send_key, recv_key):
        self.raw, self.sk, self.rk = raw, send_key, recv_key
        self.sn, self.rn, self.buf = 0, 0, b""

    def send(self, data):
        for i in range(0, max(len(data), 1), 8192):
            chunk = data[i:i + 8192]
            aad = struct.pack(">H", len(chunk))
            ct, tag = eax_seal(self.sk, self.sn.to_bytes(16, "little"), aad, chunk)
            self.sn += 1
            self.raw.send(aad + ct + tag)

    def recv(self, n):
        while len(self.buf) < n:
            aad = self.raw.recv(2)
            ln = struct.unpack(">H", aad)[0]
            ct = self.raw.recv(ln)
            tag = self.raw.recv(16)
            self.buf += eax_open(self.rk, self.rn.to_bytes(16, "little"), aad, ct, tag)
            self.rn += 1
        out, self.buf = self.buf[:n], self.buf[n:]
        return out


# ---- control socket ----
def control(path, line):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(path)
    s.sendall((line + "\n").encode())
    out = b""
    while True:
        b = s.recv(4096)
        if not b:
            break
        out += b
    s.close()
    return out.decode()


def status(path):
    lines = control(path, "STATUS").splitlines()
    return dict(l.split("=", 1) for l in lines[1:] if "=" in l)


# ---- RFB ----
def connect():
    s = socket.create_connection(("127.0.0.1", PORT), timeout=10)
    t = Plain(s)
    banner = t.recv(12)
    if banner != b"RFB 003.008\n":
        raise ValueError(f"banner {banner!r}")
    t.send(b"RFB 003.008\n")
    n = t.recv(1)[0]
    if n == 0:
        raise ConnectionError("no security types (refused)")
    types = list(t.recv(n))
    return s, t, types


def result(t):
    r = struct.unpack(">I", t.recv(4))[0]
    if r != 0:
        ln = struct.unpack(">I", t.recv(4))[0]
        return False, t.recv(ln).decode()
    return True, ""


def session(t, width_expected=640, key=None):
    """ClientInit/ServerInit, a key event, a full raw framebuffer update."""
    t.send(b"\x01")
    w, h = struct.unpack(">HH", t.recv(4))
    t.recv(16)
    name = t.recv(struct.unpack(">I", t.recv(4))[0]).decode()
    if key is not None:
        t.send(struct.pack(">BBHI", 4, 1, 0, key) + struct.pack(">BBHI", 4, 0, 0, key))
    t.send(struct.pack(">BBHHHH", 3, 0, 0, 0, w, h))
    msg = t.recv(4)
    nrects = struct.unpack(">H", msg[2:4])[0]
    total = 0
    for _ in range(nrects):
        x, y, rw, rh, enc = struct.unpack(">HHHHi", t.recv(12))
        if enc == 0:
            t.recv(rw * rh * 4)
            total += rw * rh
    return w == width_expected and h == 480 and total == w * h, name


def vencrypt(user, pw, ctl):
    s, t, types = connect()
    t.send(bytes([19]))
    ver = t.recv(2)
    t.send(b"\x00\x02")
    st = t.recv(1)[0]
    cnt = t.recv(1)[0]
    subs = [struct.unpack(">I", t.recv(4))[0] for _ in range(cnt)]
    t.send(struct.pack(">I", 262))
    ack = t.recv(1)[0]
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    tls = ctx.wrap_socket(s, server_hostname="orin")
    fp = hashlib.sha256(tls.getpeercert(binary_form=True)).hexdigest().upper()
    fp = ":".join(fp[i:i + 2] for i in range(0, len(fp), 2))
    tt = Tls(tls)
    tt.send(struct.pack(">II", len(user), len(pw)) + user.encode() + pw.encode())
    ok, reason = result(tt)
    info = dict(types=types, ver=ver, status=st, subs=subs, ack=ack, tls=tls.version(),
                fp_ok=fp == status(ctl)["tls_sha256"], ok=ok, reason=reason)
    return tt, info


def rsa_aes(sectype, user, pw):
    s, t, types = connect()
    t.send(bytes([sectype]))
    klen = 32 if sectype == 129 else 16
    H = (lambda d: hashlib.sha256(d).digest()) if sectype == 129 else (lambda d: hashlib.sha1(d).digest()[:16])
    Hfull = (lambda d: hashlib.sha256(d).digest()) if sectype == 129 else (lambda d: hashlib.sha1(d).digest())
    bits = struct.unpack(">I", t.recv(4))[0]
    size = (bits + 7) // 8
    sn, se = t.recv(size), t.recv(size)
    server_msg = struct.pack(">I", bits) + sn + se
    server_pub = rsa.RSAPublicNumbers(int.from_bytes(se, "big"), int.from_bytes(sn, "big")).public_key()
    ckey = rsa.generate_private_key(65537, 2048)
    nums = ckey.public_key().public_numbers()
    client_msg = struct.pack(">I", 2048) + nums.n.to_bytes(256, "big") + nums.e.to_bytes(256, "big")
    client_random = os.urandom(klen)
    enc = server_pub.encrypt(client_random, padding.PKCS1v15())
    # Pipelined like TigerVNC's client: key and random in one go, before reading the server's random.
    t.send(client_msg + struct.pack(">H", len(enc)) + enc)
    ln = struct.unpack(">H", t.recv(2))[0]
    server_random = ckey.decrypt(t.recv(ln), padding.PKCS1v15())
    send_key = H(server_random + client_random)  # client->server = server's receive key
    recv_key = H(client_random + server_random)
    e = Eax(t, send_key, recv_key)
    server_hash = e.recv(len(Hfull(b"")))
    hash_ok = server_hash == Hfull(server_msg + client_msg)
    e.send(Hfull(client_msg + server_msg))
    subtype = e.recv(1)[0]
    e.send(bytes([len(user)]) + user.encode() + bytes([len(pw)]) + pw.encode())
    ok, reason = result(e)
    return e, dict(types=types, bits=bits, hash_ok=hash_ok, subtype=subtype, ok=ok, reason=reason)


def vnc_des_response(challenge, pw):
    from Crypto.Cipher import DES  # pycrypto
    key = (pw.encode() + bytes(8))[:8]
    key = bytes(int(f"{b:08b}"[::-1], 2) for b in key)  # VNC reverses the bits of each key byte
    return DES.new(key, DES.MODE_ECB).encrypt(challenge)


def vncauth(pw):
    s, t, types = connect()
    t.send(b"\x02")
    ch = t.recv(16)
    t.send(vnc_des_response(ch, pw))
    ok, reason = result(t)
    return t, ok


def main():
    server = sys.argv[1]
    work = tempfile.mkdtemp(prefix="orinvnc-test-", dir=os.environ.get("TMPDIR"))
    ctl = os.path.join(work, "control")
    log = open(os.path.join(work, "server.log"), "w")
    proc = subprocess.Popen([server, os.path.join(work, "data"), str(PORT), ctl], stderr=log, stdout=log)
    try:
        for _ in range(100):
            if os.path.exists(ctl):
                break
            time.sleep(0.1)
        time.sleep(0.5)
        print(f"work dir: {work}")

        st = status(ctl)
        check(st.get("password_default") == "1" and st.get("lan") == "1" and st.get("full") == "0",
              "first start: default password, LAN on, limited mode")
        check(open(os.path.join(work, "data", "config")).read().find(DEFAULT_PW) < 0, "config holds no plaintext password")

        t, i = vencrypt(USER, DEFAULT_PW, ctl)
        check(i["types"] == [19, 129, 5], f"security types {i['types']} (VeNCrypt, RSA-AES-256, RSA-AES)")
        check(i["ver"] == b"\x00\x02" and i["status"] == 0 and i["subs"] == [262] and i["ack"] == 1,
              "VeNCrypt 0.2, only X509Plain offered and accepted")
        check(i["ok"] and i["fp_ok"], f"VeNCrypt login OK over {i['tls']}, certificate = STATUS fingerprint")
        ok, name = session(t, key=0x61)
        check(ok, f"VeNCrypt: ServerInit '{name}' + full 640x480 raw update through TLS")

        for sectype in (129, 5):
            e, i = rsa_aes(sectype, USER, DEFAULT_PW)
            check(i["hash_ok"] and i["subtype"] == 1 and i["ok"],
                  f"RSA-AES type {sectype}: server key {i['bits']} bits, hash OK, username+password, login OK")
            ok, _ = session(e, key=0x62)
            check(ok, f"RSA-AES type {sectype}: full 640x480 raw update through AES-EAX")
        time.sleep(0.3)
        check(status(ctl).get("keys") == "6", "key events arrived through all three transports")

        # Settings rules
        check(control(ctl, "FULL\t1").startswith("ERR"), "full control refused with the default password")
        check(control(ctl, f"CREDENTIALS\t{USER}\t{DEFAULT_PW}").startswith("ERR"), "default password cannot be set")
        check(control(ctl, f"CREDENTIALS\t{USER}\tshort").startswith("ERR"), "short password refused")
        newpw = "correct horse battery"
        check(control(ctl, f"CREDENTIALS\tadmin\t{newpw}") == "OK\n", "credentials changed")
        check(control(ctl, "FULL\t1").startswith("ERR"), "full control refused while LAN access is on")
        check(control(ctl, "LAN\t0") == "OK\n" and control(ctl, "FULL\t1") == "OK\n",
              "LAN off, then full control allowed")
        check(control(ctl, "LAN\t1") == "OK\n" and status(ctl)["full"] == "0", "LAN on turns full control off")
        control(ctl, "LAN\t0")

        _, i = vencrypt("admin", newpw, ctl)
        check(i["ok"], "VeNCrypt with the new credentials")
        _, i = rsa_aes(5, "admin", newpw)
        check(i["ok"], "RSA-AES with the new credentials")

        # Compatibility mode
        check(control(ctl, "COMPAT\t1\twrong password").startswith("ERR"), "compat mode needs the right password")
        check(control(ctl, f"COMPAT\t1\t{newpw}") == "OK\n", "compat mode on")
        time.sleep(0.5)  # the server re-registers its handlers in its loop
        s, t, types = connect()
        s.close()
        check(types == [19, 129, 5, 2], f"compat mode adds VncAuth: {types}")
        _, ok = vncauth(newpw[:8])
        check(ok, "VncAuth with the first 8 characters")
        check(control(ctl, "COMPAT\t0") == "OK\n", "compat mode off")
        time.sleep(0.5)
        s, t, types = connect()
        s.close()
        check(types == [19, 129, 5], "VncAuth gone again")

        # WATCH: lock state only while the app's connection is open
        w = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        w.connect(ctl)
        w.sendall(b"WATCH\n")
        check(w.recv(16) == b"OK\n", "WATCH accepted")
        w.sendall(b"LOCKED\t0\n")
        time.sleep(0.2)
        check(status(ctl)["unlocked_reported"] == "1", "unlocked while the app reports it")
        control(ctl, "LAN\t1")
        check(w.recv(64).startswith(b"CHANGED"), "watching app told about the change")
        w.close()
        time.sleep(0.2)
        check(status(ctl)["unlocked_reported"] == "0", "app gone: device counts as locked")

        # Wrong passwords and the lockout (last: it blocks 127.0.0.1)
        _, i = vencrypt("admin", "nope", ctl)
        check(not i["ok"] and i["reason"] == "Authentication failed", "wrong password refused with a reason")
        _, i = rsa_aes(129, "tempest3", newpw)
        check(not i["ok"], "wrong username refused")
        _, i = vencrypt("admin", "nope2", ctl)
        refused = False
        try:
            connect()
        except (ConnectionError, OSError, ValueError):
            refused = True
        check(refused, "3 failures: the address is blocked")
    finally:
        proc.terminate()
        proc.wait(5)
        log.close()
    print(f"{failures} failures; server log: {os.path.join(work, 'server.log')}")
    sys.exit(1 if failures else 0)


main()
