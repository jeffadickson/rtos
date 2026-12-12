// NXR-SIM-AMP-003. Reproduce with the amp_restart CTest target.
#include "rtos_amp_link.hpp"
#include <barrier>
#include <cassert>
#include <cstring>
#include <random>
#include <thread>
#include <type_traits>

using Link=rtos::amp::AmpLink<uint32_t,8>;
using Result=Link::Result;
using Session=Link::Session;

static void boundaries() {
    Link link{},other{};
    Session a,b;
    uint32_t drops{},value=9;
    assert(link.begin(2,a)==Result::invalid);
    assert(link.connect(a,drops)==Result::invalid);
    assert(link.begin(0,a)==Result::ok);
    assert(other.send(a,7)==Result::invalid);
    assert(link.receive(a,value)==Result::waiting && value==9);
    for (unsigned n=0;n<32;++n) assert(link.connect(a,drops)==Result::waiting);
    assert(link.begin(1,b)==Result::ok);
    assert(link.connect(a,drops)==Result::waiting);
    assert(link.connect(b,drops)==Result::ok);
    // The early sender must not lose a current packet during peer join.
    assert(link.send(b,123)==Result::ok);
    assert(link.connect(a,drops)==Result::ok && drops==0);
    assert(link.receive(a,value)==Result::ok && value==123);
    assert(link.receive(a,value)==Result::empty && value==123);

    // Reboot the writer with the old outbound ring full. Its peer's
    // previous acknowledgement can only apply after the new generation.
    for (unsigned i=0;i<8;++i) assert(link.send(b,i)==Result::ok);
    assert(link.begin(1,b)==Result::ok);
    assert(link.connect(a,drops)==Result::waiting);
    assert(link.connect(b,drops)==Result::ok);
    assert(link.send(b,987)==Result::full);
    assert(link.connect(a,drops)==Result::ok && drops==8);
    assert(link.send(b,987)==Result::ok && link.receive(a,value)==Result::ok && value==987);

    // Damage the first outbound head in a quiescent retained page.
    // The first two control words are followed by a 32-byte aligned ring.
    const uint32_t impossible=9;
    static_assert(alignof(Link)==32);
    std::memcpy(reinterpret_cast<unsigned char*>(&link)+32,&impossible,sizeof impossible);
    assert(link.send(a,7)==Result::corrupt);
    assert(link.receive(b,value)==Result::corrupt && value==987);
    assert(link.connect(b,drops)==Result::corrupt && drops==0);

    // Simulate a retained control word near exhaustion without billions
    // of boots. The first word of this standard-layout image is generation.
    static_assert(std::is_standard_layout_v<Link> && std::is_trivially_copyable_v<Link>);
    const uint32_t before=UINT32_MAX-2;
    std::memcpy(static_cast<void*>(&link),&before,sizeof before);
    assert(link.begin(0,a)==Result::ok && a.generation()==UINT32_MAX-1);
    assert(link.begin(0,a)==Result::exhausted);
    assert(link.begin(0,a)==Result::exhausted);
    assert(link.status(a)==Result::invalid && link.status(b)==Result::exhausted);
    assert(link.connect(b,drops)==Result::exhausted);
}

static void replay() {
    Link link{};
    Session s[2];
    std::mt19937 random(0x52455354);
    uint32_t drops{},expected[2]{},out{};
    for (unsigned i=0;i<2;++i) assert(link.begin(i,s[i])==Result::ok);
    for (unsigned round=0;round<10000;++round) {
        const unsigned first=random()%2;
        const auto early=link.connect(s[first],drops);
        assert(early==Result::waiting || early==Result::ok);
        assert(drops<=expected[first]);
        expected[first]-=drops;
        for (unsigned j=0;j<2;++j) {
            const auto i=first^j^1u;
            assert(link.connect(s[i],drops)==Result::ok && drops==expected[i]);
            expected[i]=0;
        }
        for (unsigned i=0;i<2;++i) {
            const uint32_t count=random()%9;
            for (uint32_t j=0;j<count;++j)
                assert(link.send(s[i],round*16+j)==Result::ok);
            if (count==8) assert(link.send(s[i],0)==Result::full);
            const uint32_t consumed=random()%(count+1);
            for (uint32_t j=0;j<consumed;++j)
                assert(link.receive(s[i^1],out)==Result::ok && out==round*16+j);
            expected[i^1]=count-consumed;
        }
        const unsigned reset=1+random()%3;
        for (unsigned i=0;i<2;++i) if (reset&(1u<<i)) {
            const auto old=s[i];
            assert(link.begin(i,s[i])==Result::ok);
            assert(link.send(old,0)==Result::invalid);
            assert(link.receive(old,out)==Result::invalid);
        }
        for (unsigned i=0;i<2;++i) if (!(reset&(1u<<i))) {
            out=456;
            assert(link.send(s[i],8)==Result::changed);
            assert(link.receive(s[i],out)==Result::changed && out==456);
        }
    }
}

// Independent senders reset while the other side is posting. Each value
// encodes the endpoint generations, not a copy of transport metadata.
static void concurrent() {
    Link link{};
    std::barrier sync(2);
    auto endpoint=[&](unsigned id) {
        Session s;
        for (unsigned n=0;n<20000;++n) {
            // Reunite periodically even on hosts that would otherwise run
            // the entire producer before scheduling the consumer.
            if (n%256==0) sync.arrive_and_wait();
            if (n%(id ? 97 : 113)==0) assert(link.begin(id,s)==Result::ok);
            uint32_t drops{},value{};
            const auto joined=link.connect(s,drops);
            if (joined==Result::waiting || joined==Result::changed) continue;
            assert(joined==Result::ok);
            const auto sent=link.send(s,(s.generation()<<16)|s.peer_generation());
            assert(sent==Result::ok || sent==Result::full || sent==Result::changed);
            const auto received=link.receive(s,value);
            if (received==Result::ok)
                assert(value==((s.peer_generation()<<16)|s.generation()));
            else assert(received==Result::empty || received==Result::changed);
        }
    };
    std::thread peer(endpoint,1);
    endpoint(0);
    peer.join();
}

int main() {
    boundaries();
    replay();
    concurrent();
}
