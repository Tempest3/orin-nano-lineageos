// SPDX-License-Identifier: GPL-2.0-or-later
// orinvnc: listening sockets and who may connect (IPv4 only).
//  LAN access off: listen on 127.0.0.1 and on the Tailscale address only (as before).
//  LAN access on:  listen on 0.0.0.0, but accept only loopback, Tailscale (100.64.0.0/10 on both ends) and
//                  private-range pairs (10/8, 172.16/12, 192.168/16, 169.254/16 on both ends) - never a
//                  connection to or from a public address.
#pragma once

#include <netinet/in.h>

#include <string>
#include <vector>

#include "Security.h"

namespace orinvnc {

bool isLoopback(in_addr_t a);
bool isTailscale(in_addr_t a);
bool isPrivateLan(in_addr_t a);
std::string ipString(in_addr_t a);

// The Tailscale address: on the named interface if one is set, else the first IPv4 address in 100.64.0.0/10.
in_addr_t tailscaleAddress(const std::string& interface);
// Private-range IPv4 addresses of the up interfaces, "iface=ip" (for the settings screen).
std::vector<std::string> lanAddresses();

int listenOn(in_addr_t addr, int port);

// Decides whether an accepted connection may proceed; false = close it.
bool classifyConnection(int fd, bool lanOn, Origin* origin, in_addr_t* peer);

}  // namespace orinvnc
