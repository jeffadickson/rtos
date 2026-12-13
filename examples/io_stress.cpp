/** NXR-SERVICE-006/007: real scheduling and storage, simulated SPI and MAC. */
#include "rtos_io_amp.hpp"
#include "rtos_flash_mocks.hpp"
#include "rtos_user.hpp"
#include "rtos_io_dma.hpp"
#include "rtos_thread_pool.hpp"

namespace {
using namespace rtos;
using io::Status;
using Code=storage::FsResult;
using Journal=storage::JournalFs<12,8,128>;
using Files=io::FileService<Journal,5,64>;
using Network=io::NetworkService<5,64>;
using Bridge=io::Gateway<Files,Network,64>;
using Packet=Bridge::Packet;
using Op=Packet::Op;
using ResultCode=Bridge::Result;
constexpr unsigned rounds=160;
constinit Thread threads[6];
constinit Stack<8192> stacks[6];
// Each counter has one writer. Diagnostics sample without taking another
// scheduler lock. Multiple CPUs may hit the same deadline simultaneously.
struct Progress {
    unsigned file_sweeps{}, net_sweeps{}, rounds_done[2]{}, remote_done{};
};
#if RTOS_SMP
constinit Progress progress;
constinit unsigned reporting;
#else
// Both images use this cold-cleared, coherent mailbox. Local BSS is
// private and would let both CPUs write the UART on the same deadline.
// The peer's warm restart precedes its first completed client round.
struct Shared {
    Bridge::Link link;
    uint32_t done{}, pending{};
    Progress counters;
    unsigned reporter{};
};
[[gnu::section(".mailbox")]] constinit Shared shared;
constexpr auto& progress=shared.counters;
constexpr auto& reporting=shared.reporter;
#endif

[[noreturn]] void finish(bool pass, unsigned line=__builtin_LINE(),
                         const char* cause="check", Tick observed=0) {
    // Elect one UART writer so two failures cannot interleave the marker.
    if (__atomic_exchange_n(&reporting,1u,__ATOMIC_ACQ_REL)) for (;;) {}
#if defined(__riscv)
    auto* uart = reinterpret_cast<volatile uint8_t*>(0x10000000);
#else
    auto* uart = reinterpret_cast<volatile uint32_t*>(0x09000000);
#endif
    auto field=[&](const char* label, unsigned value) {
        while (*label) *uart=*label++;
        char buf[10];
        unsigned n=0;
        do {
            buf[n++]=static_cast<char>('0'+value%10);
            value/=10;
        } while (value);
        while (n) *uart=buf[--n];
    };
    if (!pass) {
        while (*cause) *uart=*cause++;
        field(" cpu=",cpu_id());
        field(" line=",line);
        field(" tick=",observed);
        field(" fs=",__atomic_load_n(&progress.file_sweeps,__ATOMIC_RELAXED));
        field(" net=",__atomic_load_n(&progress.net_sweeps,__ATOMIC_RELAXED));
        field(" p0=",__atomic_load_n(&progress.rounds_done[0],__ATOMIC_RELAXED));
        field(" p1=",__atomic_load_n(&progress.rounds_done[1],__ATOMIC_RELAXED));
        field(" remote=",__atomic_load_n(&progress.remote_done,__ATOMIC_RELAXED));
        *uart='\n';
    }
    for (auto* p = pass ? "NexRT PASS\n" : "NexRT FAIL\n"; *p; ++p) *uart = *p;
#if defined(__riscv)
    *reinterpret_cast<volatile uint32_t*>(0x100000) = pass ? 0x5555 : 0x13333;
#else
    // QEMU semihosting SYS_EXIT_EXTENDED.
    uint64_t reason[] = {0x20026, pass ? 0u : 1u};
    register uintptr_t op asm("x0") = 0x20;
    register uintptr_t args asm("x1") = reinterpret_cast<uintptr_t>(reason);
    asm volatile("hlt #0xf000" :: "r"(op), "r"(args) : "memory");
#endif
    for (;;) {}
}

#define CHECK(x) do { if (!(x)) finish(false); } while (false)
void pause_tick(unsigned caller=__builtin_LINE()) {
    const Tick now=ticks();
    if (now>=7000) finish(false,caller,"deadline",now);
    if (!sleep_for(1)) finish(false,caller,"sleep-rejected",now);
}

#if SECONDARY
#if RTOS_AMP_WARM_BOOT
extern "C" [[noreturn]] void amp_warm_restart();
#endif
/// Remote client restarts with an outstanding request, then uses only new replies.
void remote(void*) {
    Bridge::Link::Session session;
    CHECK(shared.link.begin(1,session)==ResultCode::ok);
    uint32_t discarded{};
    while (shared.link.connect(session,discarded)!=ResultCode::ok) pause_tick();
    auto exchange=[&](Packet q) {
        ResultCode sent;
        while ((sent=shared.link.send(session,q))==ResultCode::full) pause_tick();
        CHECK(sent==ResultCode::ok);
        Packet r{};
        ResultCode status;
        while ((status=shared.link.receive(session,r))==ResultCode::empty) pause_tick();
        CHECK(status==ResultCode::ok && r.op==q.op);
        return r;
    };
    Packet q{};
    q.op=Op::read;
#if RTOS_AMP_WARM_BOOT
    if (session.generation()==1) {
        CHECK(shared.link.send(session,q)==ResultCode::ok);
        // Leave the reply in the retained mailbox.
        while (!__atomic_load_n(&shared.pending,__ATOMIC_ACQUIRE)) pause_tick();
        amp_warm_restart();
    }
    CHECK(session.generation()==2 && discarded==1);
#endif
    CHECK(exchange(q).status==Status::denied);
    for (unsigned i=0;i<rounds;++i) {
        q.file=2;
        q.op=Op::write;
        q.length=1;
        q.bytes[0]=static_cast<uint8_t>(i);
        auto r=exchange(q);
        CHECK(r.status==Status::ok && r.media==Code::ok);
        q.op=Op::read;
        q.length=0;
        r=exchange(q);
        CHECK(r.status==Status::ok && r.media==Code::ok && r.length==1 && r.bytes[0]==i);
        q.op=Op::transmit;
        q.length=64;
        for (;;) {
            r=exchange(q);
            if (r.status==Status::ok) break;
            CHECK(r.status==Status::busy || r.status==Status::offline);
        }
        __atomic_store_n(&progress.remote_done,i+1,__ATOMIC_RELAXED);
    }
    __atomic_store_n(&shared.done,1u,__ATOMIC_RELEASE);
}
#else
constinit Files files;
constinit Network network;
constinit storage::mocks::SerialNorMock<12,8,128> chip;
constinit storage::SerialNorAdapter nor;
constinit uint32_t completed;
#if !RTOS_SMP
constinit Bridge bridge;
#endif
// The network worker alone touches the simulated MAC. It produces an
// unending flood with invalid lengths, stalls three TXs and loses the link.
using Descriptors=io::TxDescriptors<2,64,64>;
constinit Descriptors dma;
using Rx=io::RxDescriptor<64,64>;
constinit Rx rx_dma;
struct Device {
    Descriptors::Ticket ticket{};
    const uint8_t* pending{};
    unsigned cleans{}, completions{}, invalidations{}, rx_ticket{};
    uint8_t* incoming{};
    uint8_t expected{};
    unsigned rx{}, delivered{}, attempts{}, accepted{}, stops{}, starts{};
    bool down{}, stopped{};
};
constinit Device dev;
net::Io receive(void*,uint8_t* frame,size_t capacity,size_t* n) {
    CHECK(!dev.stopped && capacity>=64);
    if (dev.pending) {
        CHECK(dev.pending[0]==dev.expected && dma.complete(dev.ticket));
        CHECK(!dma.complete(dev.ticket));
        ++dev.completions;
        dev.pending=nullptr;
    }
    ++dev.rx;
    const Rx::Backend rx_ops{nullptr,
        [](void*,uint8_t* p,size_t len) { return uintptr_t(p)%64==0 && len==64; },
        [](void*,uint32_t generation,uint8_t* p,size_t len) {
            dev.rx_ticket=generation;
            dev.incoming=p;
            return len==64;
        },
        [](void*,uint8_t* p,size_t len) {
            ++dev.invalidations;
            return p==dev.incoming && len==64;
        }};
    CHECK(rx_dma.arm(rx_ops)==net::Io::ok);
    dev.incoming[0]=0xa5;
    *n=dev.rx%11 ? 64 : 7;
    return rx_dma.complete(dev.rx_ticket,*n,frame,capacity);
}
bool input(void*,const uint8_t* frame,size_t n) {
    CHECK(n==64 && frame[0]==0xa5);
    ++dev.delivered;
    return true;
}
bool clean(void*,uint8_t* p,size_t n) {
    CHECK(reinterpret_cast<uintptr_t>(p)%64==0 && n==64);
    ++dev.cleans;
    return true;
}
bool publish(void*,Descriptors::Ticket t,const uint8_t* p,size_t n) {
    CHECK(!dev.pending && n==64 && dev.cleans==dev.accepted+1);
    dev.ticket=t;
    dev.pending=p;
    dev.expected=p[0];
    return true;
}
net::Io transmit(void*,const uint8_t* frame,size_t n) {
    CHECK(!dev.stopped && !dev.down && n==64 && frame[0]<rounds);
    ++dev.attempts;
    if (dev.attempts<=3) return net::Io::busy;
    CHECK(dma.send({nullptr,clean,publish},frame,n)==net::Io::ok);
    if (++dev.accepted==32) dev.down=true;
    return net::Io::ok;
}
bool link(void*) { return !dev.down; }
bool stop_mac(void*) {
    ++dev.stops;
    dev.stopped=true;
    dma.quiesced();
    rx_dma.quiesced();
    if (dev.pending) {
        CHECK(!dma.complete(dev.ticket));
        dev.pending=nullptr;
    }
    return true;
}
bool start_mac(void*) {
    CHECK(dev.stopped);
    dev.down=false;
    dev.stopped=false;
    ++dev.starts;
    return true;
}

#if RTOS_USER_MODE
constinit Thread user_task;
constinit UserStack<8192> user_stack;
RTOS_USER_TEXT void isolated(uint32_t) {
    // A bad outcome deliberately leaves the supervisor waiting for completion.
    if (user::file(UserIo::read,0)!=UINT32_MAX ||
        user::file(UserIo::write,3|(97u<<8))!=0) for (;;) user::sleep_for(1);
    uint32_t r;
    while ((r=user::file(UserIo::collect))==1) user::sleep_for(1);
    if (r!=256 || user::file(UserIo::read,3)!=0) for (;;) user::sleep_for(1);
    while ((r=user::file(UserIo::collect))==1) user::sleep_for(1);
    if (r!=353) for (;;) user::sleep_for(1);
}
#endif

/// Distinct owners can progress concurrently. Limit each wake to one fair
/// sweep and schedule media maintenance only between sweeps.
void storage_worker(void*) {
    unsigned turn=0;
    for (;;) {
        for (unsigned i=0;i<5 && files.step();++i) {}
        __atomic_store_n(&progress.file_sweeps,turn+1,__ATOMIC_RELAXED);
        if (++turn%4==0) {
            const auto r=files.maintain();
            CHECK(r==Code::ok || r==Code::no_space);
        }
        pause_tick();
    }
}

void network_worker(void*) {
    unsigned turn=0;
    for (;;) {
        for (unsigned i=0;i<4;++i) network.step(4);
        __atomic_store_n(&progress.net_sweeps,++turn,__ATOMIC_RELAXED);
        if (!dev.pending && __atomic_load_n(&completed,__ATOMIC_ACQUIRE)==2
#if !RTOS_SMP
            && __atomic_load_n(&shared.done,__ATOMIC_ACQUIRE)
#endif
        ) {
#if RTOS_USER_MODE
            ThreadInfo row{};
            snapshot(&row,1);
            CHECK(row.id==&user_task && row.state==State::finished);
#endif
            const auto stats=network.statistics();
            CHECK(dev.accepted==rounds*(RTOS_SMP ? 2u : 3u));
            CHECK(dev.invalidations==dev.rx && dev.rx>=rounds*4);
            CHECK(dev.cleans==dev.accepted && dev.completions+1==dev.accepted);
            CHECK(stats.transmitted==dev.accepted && stats.busy==3 && stats.dropped>0);
            CHECK(stats.received==dev.delivered && dev.delivered+stats.dropped==dev.rx);
            CHECK(dev.stops==2 && dev.starts==2 && network.recoveries()==2);
            finish(true);
        }
        pause_tick();
    }
}
#if !RTOS_SMP
void gateway(void*) {
    for (;;) {
        const auto r=bridge.step();
        if (bridge.replies()==1) __atomic_store_n(&shared.pending,1u,__ATOMIC_RELEASE);
        CHECK(r==ResultCode::ok || r==ResultCode::empty || r==ResultCode::waiting ||
              r==ResultCode::full || r==ResultCode::changed);
        pause_tick();
    }
}
#endif

#if RTOS_THREAD_POOL
constinit ThreadPool<1,4096> jobs;
constinit uint32_t recycled;
void abandoned(void*) {
    Files::Request q{};
    q.file=4;
    CHECK(files.submit(4,q)==Status::ok);
    // Exit without collecting. The next incarnation must see a fresh slot.
}
void replacement(void*) {
    Files::Reply r{};
    CHECK(files.collect(4,r)==Status::pending);
    Files::Request q{};
    q.file=4;
    CHECK(files.submit(4,q)==Status::ok);
    while (files.collect(4,r)==Status::pending) pause_tick();
    CHECK(r.result==Code::ok && r.bytes[0]==71);
    __atomic_store_n(&recycled,1u,__ATOMIC_RELEASE);
}
void recycle() {
    decltype(jobs)::Handle h{};
    CHECK(jobs.spawn(h,abandoned,nullptr,5)==Result::ok);
    // Reclaim establishes that the prior producer can no longer submit.
    Result rc;
    while ((rc=jobs.reclaim(h))==Result::busy) pause_tick();
    CHECK(rc==Result::ok && files.restart(4));
    const auto old=h;
    CHECK(jobs.spawn(h,replacement,nullptr,5)==Result::ok);
    CHECK(jobs.notify(old,1)==Result::invalid);
    while (!__atomic_load_n(&recycled,__ATOMIC_ACQUIRE)) pause_tick();
}
#endif

/// Two producers issue file and frame requests concurrently. Complete
/// each before reusing its slot. Check data against independent sequence IDs.
void producer(void* arg) {
    const auto id=static_cast<unsigned>(reinterpret_cast<uintptr_t>(arg));
    Files::Request q{};
    Files::Reply reply{};
    q.file=id;
    auto wait_file=[&](Code expected) {
        while (files.collect(id,reply)==Status::pending) pause_tick();
        CHECK(reply.result==expected);
    };
    for (unsigned i=0;i<rounds;++i) {
#if RTOS_THREAD_POOL
        if (id==0 && i==rounds/2) recycle();
#endif
        q.op=io::FileOp::write;
        q.length=2;
        q.bytes[0]=static_cast<uint8_t>(i);
        q.bytes[1]=static_cast<uint8_t>(id);
        CHECK(files.submit(id,q)==Status::ok);
        CHECK(files.submit(id,q)==Status::busy);
        Network::Request frame{};
        frame.length=64;
        frame.bytes[0]=q.bytes[0];
        CHECK(network.submit(id,frame)==Status::ok);
        CHECK(network.submit(id,frame)==Status::busy);
        wait_file(Code::ok);
        q.op=io::FileOp::read;
        q.length=0;
        CHECK(files.submit(id,q)==Status::ok);
        for (;;) {
            Status rc{};
            while (network.collect(id,rc)==Status::pending) pause_tick();
            if (rc==Status::ok) break;
            CHECK(rc==Status::busy || rc==Status::offline);
            CHECK(network.submit(id,frame)==Status::ok);
        }
        wait_file(Code::ok);
        CHECK(reply.length==2 && reply.bytes[0]==i && reply.bytes[1]==id);
        if (i%8==7) {
            q.op=io::FileOp::remove;
            CHECK(files.submit(id,q)==Status::ok);
            wait_file(Code::ok);
            q.op=io::FileOp::read;
            CHECK(files.submit(id,q)==Status::ok);
            wait_file(Code::not_found);
        }
        __atomic_store_n(&progress.rounds_done[id],i+1,__ATOMIC_RELAXED);
    }
    __atomic_add_fetch(&completed,1u,__ATOMIC_RELEASE);
}

// Power fails during a real NOR page program. Read the last committed byte
// only after power restoration and journal replay. Never reformat the volume.
void power_cut() {
    Files::Request q{};
    Files::Reply r{};
    q.op=io::FileOp::write;
    q.file=4;
    q.length=1;
    q.bytes[0]=71;
    CHECK(files.submit(4,q)==Status::ok && files.step());
    CHECK(files.collect(4,r)==Status::ok && r.result==Code::ok);
    chip.faults().power_cut_after_ops=0;
    q.bytes[0]=99;
    CHECK(files.submit(4,q)==Status::ok && files.step());
    CHECK(files.collect(4,r)==Status::ok && r.result!=Code::ok && chip.faults().power_lost);
    chip.restore_power();
    CHECK(files.maintain()==Code::ok);
    q.op=io::FileOp::read;
    q.length=0;
    CHECK(files.submit(4,q)==Status::ok && files.step());
    CHECK(files.collect(4,r)==Status::ok && r.result==Code::ok && r.length==1 && r.bytes[0]==71);
}
#endif
} // namespace

#if RTOS_USER_IO
uint32_t rtos::user_io_request(Thread& caller, UserIo op, uint32_t arg) {
#if SECONDARY
    (void)caller; (void)op; (void)arg;
    return UINT32_MAX;
#else
    if (&caller!=&user_task) return UINT32_MAX;
    if (op==UserIo::collect) {
        Files::Reply r{};
        if (arg) return UINT32_MAX;
        const auto rc=files.collect(3,r);
        if (rc==Status::pending) return 1;
        if (rc!=Status::ok || r.result!=Code::ok || r.length>1) return UINT32_MAX;
        return 256u+r.bytes[0];
    }
    if (arg>(op==UserIo::read ? 255u : 65535u)) return UINT32_MAX;
    Files::Request q{};
    q.op=op==UserIo::read ? io::FileOp::read : io::FileOp::write;
    q.file=arg&255u;
    q.length=op==UserIo::write;
    q.bytes[0]=static_cast<uint8_t>(arg>>8);
    return files.submit(3,q)==Status::ok ? 0 : UINT32_MAX;
#endif
}
#endif

extern "C" [[noreturn]] void multicore_main(unsigned cpu) {
#if RTOS_SMP
    if (cpu) start_secondary();
#else
    CHECK(cpu==SECONDARY);
#endif
#if SECONDARY
    CHECK(create(threads[0],remote,nullptr,3,stacks[0]));
#else
    chip.reset_erased();
    CHECK(nor.initialize(chip.spi_bus(),12,8,128));
    CHECK(files.mount(nor.backend())==Code::ok);
    CHECK(network.initialize({nullptr,receive,transmit,link},input,nullptr,
                             {nullptr,stop_mac,start_mac},3));
    for (unsigned i=0;i<5;++i) {
        CHECK(files.grant(i,1u<<i,1u<<i));
        if (i<3) CHECK(network.grant(i));
    }
    power_cut();
#if RTOS_USER_MODE
    CHECK(create_user(user_task,isolated,0,5,user_stack));
#endif
#if RTOS_THREAD_POOL
    CHECK(jobs.reserve());
#endif
    CHECK(create(threads[0],storage_worker,nullptr,4,stacks[0]));
    CHECK(create(threads[1],network_worker,nullptr,4,stacks[1]));
    for (unsigned i=0;i<2;++i)
        CHECK(create(threads[i+2],producer,reinterpret_cast<void*>(uintptr_t(i)),3-i,stacks[i+2]));
#if RTOS_SMP
    CHECK(set_affinity(threads[0],1) && set_affinity(threads[1],2));
    CHECK(set_affinity(threads[2],2) && set_affinity(threads[3],1));
#else
    CHECK(bridge.begin(shared.link,files,network,2)==ResultCode::ok);
    CHECK(create(threads[4],gateway,nullptr,4,stacks[4]));
#endif
#endif
#if defined(__riscv)
    start(10000000);
#else
    uint64_t hz;
    asm volatile("mrs %0,cntfrq_el0" : "=r"(hz));
    start(hz);
#endif
}
