// NXR-SERVICE-006/007. Hosted negative, randomized and concurrent checks.
#include "rtos_io_amp.hpp"
#include "rtos_io_dma.hpp"
#include "rtos_flash_mocks.hpp"
#include <cassert>
#include <random>
#include <thread>
#include <atomic>

using namespace rtos;
using io::Status;
using Code=storage::FsResult;
using Files=io::FileService<storage::JournalFs<12,8,128>,3,64>;
using Network=io::NetworkService<3,64>;
using Bridge=io::Gateway<Files,Network,64>;

static void slots() {
    io::Slots<unsigned,unsigned,2> q;
    decltype(q)::Ticket t{};
    unsigned n=123;
    assert(q.submit(2,7)==Status::invalid && !q.restart(2));
    assert(q.collect(0,n)==Status::pending && n==123);
    assert(q.submit(0,7)==Status::ok && q.submit(1,8)==Status::ok);
    assert(q.take(t,n) && t.client==0 && n==7);
    assert(q.restart(0) && q.submit(0,9)==Status::ok);
    assert(!q.finish(t,123) && q.collect(0,n)==Status::pending);
    assert(q.take(t,n) && t.client==1 && n==8 && q.finish(t,16));
    assert(q.submit(1,8)==Status::busy && q.collect(1,n)==Status::ok && n==16);
    assert(q.take(t,n) && t.client==0 && n==9 && !q.take(t,n));
}

static void media() {
    storage::mocks::SerialNorMock<12,8,128> chip;
    storage::SerialNorAdapter nor;
    chip.reset_erased();
    assert(nor.initialize(chip.spi_bus(),12,8,128));
    Files files;
    assert(files.mount({})==Code::invalid);
    assert(files.mount(nor.backend())==Code::ok);
    Files::Request q{};
    assert(files.submit(0,q)==Status::denied);
    assert(!files.grant(3,1,1) && files.grant(0,1,0));
    q.op=io::FileOp::write;
    assert(files.submit(0,q)==Status::denied);
    assert(files.grant(0,1,1));
    std::mt19937 rng(0x494f5343);
    bool present=false;
    uint8_t expected{};
    for (unsigned i=0;i<12000;++i) {
        q.op=static_cast<io::FileOp>(rng()%5);
        q.file=rng()%6==0 ? 32 : 0;
        q.length=rng()%7==0 ? 65 : unsigned(q.op==io::FileOp::write);
        q.bytes[0]=static_cast<uint8_t>(rng());
        const auto s=files.submit(0,q);
        if (q.file || q.length>64 || unsigned(q.op)>2) {
            assert(s==Status::invalid && !files.step());
            continue;
        }
        const auto sent=q.bytes[0];
        q.bytes[0]^=255;
        Files::Reply r{};
        assert(s==Status::ok && files.step() && files.collect(0,r)==Status::ok);
        if (q.op==io::FileOp::write) {
            assert(r.result==Code::ok);
            expected=sent;
            present=true;
        } else {
            assert(r.result==(present ? Code::ok : Code::not_found));
            if (q.op==io::FileOp::remove) present=false;
            else if (present) assert(r.length==1 && r.bytes[0]==expected);
        }
        if (i%127==0) assert(files.mount(nor.backend())==Code::ok);
        if (i%4==0) {
            auto rc=files.maintain();
            assert(rc==Code::ok || rc==Code::no_space);
        }
    }
}

struct Mac {
    bool up=true, can_stop=false;
    unsigned stops{}, starts{}, sent{};
    net::Io rx=net::Io::empty, tx=net::Io::ok;
    void bind(Network& service) {
        net::Mac m{this,
            [](void* p,uint8_t*,size_t,size_t*) { return static_cast<Mac*>(p)->rx; },
            [](void* p,const uint8_t*,size_t) {
                auto& mac=*static_cast<Mac*>(p);
                ++mac.sent;
                return mac.tx;
            },
            [](void* p) { return static_cast<Mac*>(p)->up; }};
        io::Recovery hooks{this,
            [](void* p) { auto& a=*static_cast<Mac*>(p); ++a.stops; return a.can_stop; },
            [](void* p) { auto& a=*static_cast<Mac*>(p); ++a.starts; a.up=true; return true; }};
        assert(service.initialize(m,[](void*,const uint8_t*,size_t){return true;},nullptr,hooks,2));
    }
};

static void network() {
    Network service;
    Mac mac;
    mac.bind(service);
    Network::Request q{};
    assert(service.submit(0,q)==Status::invalid);
    q.length=65;
    assert(service.submit(0,q)==Status::invalid);
    q.length=14;
    assert(service.submit(0,q)==Status::denied && service.grant(0));
    auto send=[&](Status expected) {
        Status r{};
        assert(service.submit(0,q)==Status::ok && service.step(1));
        assert(service.collect(0,r)==Status::ok && r==expected);
    };
    mac.tx=net::Io::error;
    send(Status::failed);
    send(Status::offline);
    assert(mac.stops==1 && !mac.starts && mac.sent==1);
    mac.can_stop=true;
    mac.tx=net::Io::ok;
    mac.rx=net::Io::error;
    send(Status::offline);
    assert(mac.sent==1);
    mac.rx=net::Io::empty;
    send(Status::ok);
    mac.up=false;
    send(Status::offline);
    send(Status::offline);
    send(Status::ok);
    assert(service.recoveries()==3 && mac.sent==3);
    mac.tx=net::Io::busy;
    send(Status::busy);
    send(Status::busy);
    mac.tx=net::Io::ok;
    send(Status::ok);
    assert(service.recoveries()==4 && mac.sent==6);

    // A single owner drains three concurrent producers with no overwrite.
    for (unsigned i=0;i<3;++i) assert(service.grant(i));
    std::atomic<unsigned> done{};
    auto producer=[&](unsigned id) {
        for (unsigned i=0;i<5000;++i) {
            assert(service.submit(id,q)==Status::ok);
            Status r{};
            while (service.collect(id,r)==Status::pending) std::this_thread::yield();
            assert(r==Status::ok);
        }
        ++done;
    };
    std::thread a(producer,0),b(producer,1),c(producer,2);
    while (done!=3) if (!service.step(2)) std::this_thread::yield();
    a.join(); b.join(); c.join();
    assert(mac.sent==15006);
}

static void descriptors() {
    using D=io::TxDescriptors<1,80,64>;
    D d;
    struct Model { D::Ticket t{}; const uint8_t* p{}; bool publish{}; } m;
    D::Backend ops{&m,
        [](void*,uint8_t* p,size_t n){return n==128 && uintptr_t(p)%64==0;},
        [](void* p,D::Ticket t,const uint8_t* bytes,size_t) {
            auto& state=*static_cast<Model*>(p);
            state.t=t; state.p=bytes;
            return state.publish;
        }};
    uint8_t frame[64]{42};
    assert(d.send(ops,nullptr,64)==net::Io::error);
    assert(d.send(ops,frame,64)==net::Io::error && !d.complete(m.t));
    m.publish=true;
    assert(d.send(ops,frame,64)==net::Io::ok);
    const auto stale=m.t;
    frame[0]=77;
    assert(d.send(ops,frame,64)==net::Io::busy && m.p[0]==42);
    d.quiesced();
    assert(d.send(ops,frame,64)==net::Io::ok && m.p[0]==77);
    assert(!d.complete(stale) && d.complete(m.t) && !d.complete(m.t));
}

static void inbound() {
    using Rx=io::RxDescriptor<64,64>;
    Rx rx;
    struct Model { uint32_t ticket{}; bool valid{}; } m;
    Rx::Backend ops{&m,
        [](void*,uint8_t*,size_t n){ return n==64; },
        [](void* ctx,uint32_t ticket,uint8_t* p,size_t) {
            static_cast<Model*>(ctx)->ticket=ticket;
            p[0]=42;
            return true;
        },
        [](void* ctx,uint8_t*,size_t){return static_cast<Model*>(ctx)->valid;}};
    uint8_t out[64]{99};
    assert(rx.arm({})==net::Io::error && rx.arm(ops)==net::Io::ok);
    const auto old=m.ticket;
    assert(rx.arm(ops)==net::Io::busy);
    rx.quiesced();
    assert(rx.arm(ops)==net::Io::ok);
    assert(rx.complete(old,64,out,64)==net::Io::empty);
    assert(rx.complete(m.ticket,64,out,64)==net::Io::error && out[0]==99);
    m.valid=true;
    assert(rx.arm(ops)==net::Io::ok);
    assert(rx.complete(m.ticket,65,out,64)==net::Io::error && out[0]==99);
    assert(rx.arm(ops)==net::Io::ok);
    assert(rx.complete(m.ticket,64,out,64)==net::Io::ok && out[0]==42);
}

static void peer() {
    Files files;
    Network net;
    Mac mac;
    mac.bind(net);
    assert(net.grant(1));
    Bridge gateway;
    Bridge::Link link{};
    Bridge::Link::Session s{};
    using R=Bridge::Result;
    using P=Bridge::Packet;
    assert(gateway.begin(link,files,net,1)==R::ok);
    assert(link.begin(1,s)==R::ok && gateway.step()==R::waiting);
    uint32_t drops{};
    assert(link.connect(s,drops)==R::ok && gateway.step()==R::ok);
    P p{};
    p.op=P::Op::transmit;
    p.length=64;
    assert(link.send(s,p)==R::ok && gateway.step()==R::waiting);
    assert(link.begin(1,s)==R::ok && gateway.step()==R::waiting);
    assert(!net.step(0) && !mac.sent);
    assert(link.connect(s,drops)==R::ok && gateway.step()==R::ok);
    assert(link.send(s,p)==R::ok && gateway.step()==R::waiting);
    assert(net.step(0) && gateway.step()==R::ok && link.receive(s,p)==R::ok);
    assert(p.status==Status::ok && mac.sent==1);
    p.length=999;
    assert(link.send(s,p)==R::ok && gateway.step()==R::ok && link.receive(s,p)==R::ok);
    assert(p.status==Status::invalid);
}

int main() {
    slots();
    media();
    network();
    descriptors();
    inbound();
    peer();
}
