#pragma once
// Whether a socket address is out on the internet: not this computer, the local network, carrier NAT, link-local,
// multicast or reserved space. Downloads whose addresses come from other people (parcel music, link previews) connect
// only to such addresses, checked on the address each connection uses, so a redirect or a name that resolves to the
// LAN cannot reach a router's page or a local service.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstddef>

namespace prism {
inline bool public_address(int family,const sockaddr* address,std::size_t length)
{
    if (family==AF_INET && length>=sizeof(sockaddr_in)) {
        const auto ip=ntohl(reinterpret_cast<const sockaddr_in*>(address)->sin_addr.s_addr);
        const auto first=ip>>24,second=(ip>>16)&255;
        return !(!first || first==10 || first==127 || first>=224 ||
            (first==100 && second>=64 && second<=127) ||
            (first==169 && second==254) || (first==172 && second>=16 && second<=31) ||
            (first==192 && (second==0 || second==168)) || (first==198 && (second==18 || second==19)));
    }
    if (family==AF_INET6 && length>=sizeof(sockaddr_in6)) {
        const auto* ip=reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr.s6_addr;
        // Global unicast only, and not 6to4 (2002::/16), which carries an IPv4 address of any kind.
        return (ip[0]&0xe0)==0x20 && !(ip[0]==0x20 && ip[1]==0x02);
    }
    return false;
}
inline unsigned short address_port(int family,const sockaddr* address)
{
    return ntohs(family==AF_INET6 ? reinterpret_cast<const sockaddr_in6*>(address)->sin6_port : reinterpret_cast<const sockaddr_in*>(address)->sin_port);
}
}
