#pragma once
// Simulation-only raw IPv4 stack. All protocol callbacks run on the owner.
#define NO_SYS 1
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0
#define LWIP_DHCP 1
#define LWIP_ARP 1
#define LWIP_IPV4 1
#define LWIP_IPV6 0
#define LWIP_TCP 1
#define LWIP_UDP 1
#define LWIP_NETIF_LOOPBACK 1
#define LWIP_LOOPBACK_MAX_PBUFS 8
#define MEM_ALIGNMENT 8
#define MEM_SIZE (24*1024)
#define MEM_LIBC_MALLOC 0
#define MEMP_MEM_MALLOC 0
// No ISR or concurrent protocol entry in this single-owner test.
#define SYS_LIGHTWEIGHT_PROT 0
