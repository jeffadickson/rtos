// Hosted, single-owner proof of concept. Real lwIP stack, captured frames.
#include "rtos_io_services.hpp"
#include <cassert>
#include <cstring>
#include <cstdlib>
extern "C" {
#include "lwip/init.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/timeouts.h"
#include "netif/ethernet.h"
}
static_assert(LWIP_VERSION_MAJOR==2 && LWIP_VERSION_MINOR==2 && LWIP_VERSION_REVISION==1);
using namespace rtos;
using Service=io::NetworkService<1>;
static Service service;
static netif nic;
static bool pending, inject;
static unsigned arp, udp, syn, discover;
static uint32_t now;
extern "C" u32_t sys_now(void) { return now; }

// Return backpressure to the stack instead of retaining a borrowed pbuf.
static err_t output(netif*,pbuf* p) {
    Service::Request frame{};
    if (pending || p->tot_len>sizeof(frame.bytes)) return ERR_MEM;
    frame.length=pbuf_copy_partial(p,frame.bytes,p->tot_len,0);
    if (service.submit(0,frame)!=io::Status::ok) return ERR_IF;
    pending=true;
    return ERR_OK;
}
static err_t configure(netif* n) {
    n->name[0]='n'; n->name[1]='x';
    n->mtu=1500;
    n->hwaddr_len=6;
    n->hwaddr[0]=2;
    n->hwaddr[5]=1;
    n->flags=NETIF_FLAG_BROADCAST|NETIF_FLAG_ETHARP|NETIF_FLAG_ETHERNET;
    n->output=etharp_output;
    n->linkoutput=output;
    return ERR_OK;
}
static bool input(void*,const uint8_t* bytes,size_t length) {
    auto* p=pbuf_alloc(PBUF_RAW,static_cast<u16_t>(length),PBUF_POOL);
    if (!p) return false;
    if (pbuf_take(p,bytes,static_cast<u16_t>(length))==ERR_OK &&
        nic.input(p,&nic)==ERR_OK) return true;
    pbuf_free(p);
    return false;
}
static net::Io rx(void*,uint8_t* out,size_t cap,size_t* n) {
    if (!inject) return net::Io::empty;
    inject=false;
    // Who has 10.0.0.1? Sender 10.0.0.2.
    const uint8_t request[]{
        255,255,255,255,255,255, 2,0,0,0,0,2, 8,6,
        0,1,8,0,6,4,0,1, 2,0,0,0,0,2,10,0,0,2,
        0,0,0,0,0,0,10,0,0,1};
    assert(cap>=sizeof request);
    std::memcpy(out,request,sizeof request);
    *n=sizeof request;
    return net::Io::ok;
}
static net::Io tx(void*,const uint8_t* f,size_t n) {
    assert(n>=42 && f[12]==8);
    if (f[13]==6 && f[21]==2 && f[41]==2) ++arp;
    if (f[13]==0 && f[23]==17) {
        if (f[36]==0 && f[37]==67 && n>284 && f[282]==53 && f[284]==1) ++discover;
        if (f[36]==0x12 && f[37]==0x34 && n==46 && !std::memcmp(f+42,"test",4)) ++udp;
    }
    if (f[13]==0 && f[23]==6 && n>=54 && (f[47]&2) && f[37]==80) ++syn;
    return net::Io::ok;
}
static void poll() {
    now+=10;
    sys_check_timeouts();
    service.step(2);
    if (pending) {
        io::Status result{};
        assert(service.collect(0,result)==io::Status::ok && result==io::Status::ok);
        pending=false;
    }
}
int main() {
    std::srand(42);
    lwip_init();
    auto yes=[](void*){return true;};
    assert(service.initialize({nullptr,rx,tx,yes},input,nullptr,{nullptr,yes,yes}));
    assert(service.grant(0));
    ip4_addr_t local, mask, peer, zero{};
    IP4_ADDR(&local,10,0,0,1);
    IP4_ADDR(&peer,10,0,0,2);
    IP4_ADDR(&mask,255,255,255,0);
    assert(netif_add(&nic,&local,&mask,&zero,nullptr,configure,ethernet_input));
    netif_set_default(&nic);
    netif_set_link_up(&nic);
    netif_set_up(&nic);
    poll();
    inject=true;
    poll();
    assert(arp==1);
    auto* u=udp_new();
    auto* payload=pbuf_alloc(PBUF_TRANSPORT,4,PBUF_RAM);
    assert(u && payload && pbuf_take(payload,"test",4)==ERR_OK);
    assert(udp_sendto(u,payload,&peer,0x1234)==ERR_OK);
    pbuf_free(payload);
    udp_remove(u);
    poll();
    assert(udp==1);
    auto* client=tcp_new();
    assert(client && tcp_connect(client,&peer,80,nullptr)==ERR_OK);
    poll();
    assert(syn==1);
    tcp_abort(client);
    poll();
    netif_set_addr(&nic,&zero,&zero,&zero);
    assert(dhcp_start(&nic)==ERR_OK);
    poll();
    assert(discover==1);
    dhcp_stop(&nic);
    dhcp_cleanup(&nic);
    netif_remove(&nic);
}
