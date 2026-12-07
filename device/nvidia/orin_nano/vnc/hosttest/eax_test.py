#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Checks orinvnc's AES-EAX (eax_test binary) against
#  - the test vectors of the EAX paper (Bellare, Rogaway, Wagner 2004, appendix), and
#  - a reference EAX built from the `cryptography` package's CMAC and AES-CTR, on random cases.
#   python3 -I eax_test.py <path to eax_test binary>
import os
import random
import subprocess
import sys

from cryptography.hazmat.primitives import cmac
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

# (msg, key, nonce, header, ciphertext||tag) from the EAX paper.
VECTORS = [
    ("", "233952DEE4D5ED5F9B9C6D6FF80FF478", "62EC67F9C3A4A407FCB2A8C49031A8B3", "6BFB914FD07EAE6B",
     "E037830E8389F27B025A2D6527E79D01"),
    ("F7FB", "91945D3F4DCBEE0BF45EF52255F095A4", "BECAF043B0A23D843194BA972C66DEBD", "FA3BFD4806EB53FA",
     "19DD5C4C9331049D0BDAB0277408F67967E5"),
    ("1A47CB4933", "01F74AD64077F2E704C0F60ADA3DD523", "70C3DB4F0D26368400A10ED05D2BFF5E", "234A3463C1264AC6",
     "D851D5BAE03A59F238A23E39199DC9266626C40F80"),
]


def omac(key, t, data):
    c = cmac.CMAC(algorithms.AES(key))
    c.update(bytes(15) + bytes([t]) + data)
    return c.finalize()


def eax(key, nonce, aad, msg):
    n = omac(key, 0, nonce)
    h = omac(key, 1, aad)
    enc = Cipher(algorithms.AES(key), modes.CTR(n)).encryptor()
    ct = enc.update(msg) + enc.finalize()
    tag = bytes(a ^ b ^ c for a, b, c in zip(n, h, omac(key, 2, ct)))
    return ct, tag


def h(b):
    return b.hex() if b else "-"


cases = [(bytes.fromhex(k), bytes.fromhex(n), bytes.fromhex(a), bytes.fromhex(m)) for m, k, n, a, _ in VECTORS]
for i in range(400):
    klen = random.choice([16, 32])
    mlen = random.choice([0, 1, 15, 16, 17, 31, 32, 33, 100, 4095, 4096, 4097, 8192, 20000, random.randint(0, 9000)])
    cases.append((os.urandom(klen), os.urandom(16), os.urandom(random.choice([0, 2, 16, 33])), os.urandom(mlen)))

inp = "".join(f"{h(k)} {h(n)} {h(a)} {h(m)}\n" for k, n, a, m in cases)
out = subprocess.run([sys.argv[1]], input=inp, capture_output=True, text=True, check=True).stdout.splitlines()

bad = 0
for i, ((k, n, a, m), line) in enumerate(zip(cases, out)):
    ct, tag = eax(k, n, a, m)
    expected = f"{h(ct)} {tag.hex()}"
    if i < len(VECTORS):
        paper = VECTORS[i][4].lower()
        if (ct + tag).hex() != paper:
            print(f"reference EAX disagrees with paper vector {i}")
            bad += 1
    if line != expected:
        print(f"case {i} (key {len(k)}, msg {len(m)}): mismatch")
        bad += 1
print(f"{len(cases)} cases ({len(VECTORS)} paper vectors), {bad} mismatches" +
      ("" if len(out) == len(cases) else f", output short ({len(out)})"))
sys.exit(1 if bad or len(out) != len(cases) else 0)
