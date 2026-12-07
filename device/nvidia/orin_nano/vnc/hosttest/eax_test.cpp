// SPDX-License-Identifier: GPL-2.0-or-later
// Host test for orinvnc's AES-EAX (src/Crypto.cpp), driven by eax_test.py (compares with pycryptodome).
// stdin: one case per line, "key nonce aad msg" in hex ("-" = empty); stdout: "ciphertext tag" in hex, or "FAIL".
#include <iostream>
#include <sstream>
#include <string>

#include "../src/Crypto.h"

using namespace orinvnc;

static Bytes unhex(const std::string& s) {
    Bytes b;
    if (s == "-") return b;
    for (size_t i = 0; i + 1 < s.size(); i += 2) b.push_back(static_cast<uint8_t>(std::stoi(s.substr(i, 2), nullptr, 16)));
    return b;
}

int main() {
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string k, n, a, m;
        in >> k >> n >> a >> m;
        const Bytes key = unhex(k), nonce = unhex(n), aad = unhex(a), msg = unhex(m);
        AesEax enc, dec;
        Bytes ct(msg.size()), pt(msg.size());
        uint8_t tag[16];
        bool ok = enc.init(key.data(), key.size()) && dec.init(key.data(), key.size()) &&
                  enc.seal(nonce.data(), aad.data(), aad.size(), msg.data(), msg.size(), ct.data(), tag) &&
                  dec.open(nonce.data(), aad.data(), aad.size(), ct.data(), ct.size(), tag, pt.data()) && pt == msg;
        if (ok) {  // a flipped tag bit must be rejected
            tag[3] ^= 1;
            ok = !dec.open(nonce.data(), aad.data(), aad.size(), ct.data(), ct.size(), tag, pt.data());
            tag[3] ^= 1;
        }
        if (!ok) {
            std::cout << "FAIL\n";
            continue;
        }
        std::cout << (ct.empty() ? "-" : hex(ct.data(), ct.size())) << " " << hex(tag, 16) << "\n";
    }
    return 0;
}
