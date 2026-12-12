// Deterministic scheduler edges and malformed handle fuzzing. The model
// controls dispatch explicitly so the terminal-before-switch interval is visible.
#include "kernel.cpp"
#include "rtos_init.hpp"
#include <cassert>
#include <random>

int main() {
    using namespace rtos;
    static unsigned calls;
    constexpr auto step = +[] { ++calls; return true; };
    const InitStep bad[]{{2,step},{2,step}}, missing[]{{1,step},{2,nullptr}};
    assert(initialize_subsystems(bad).status == InitStatus::invalid);
    assert(initialize_subsystems(missing).status == InitStatus::invalid && calls == 0);
    const InitStep failing[]{{1,step},{2,[]{ return false; }},{3,step}};
    auto result = initialize_subsystems(failing);
    assert(result.index == 1 && result.status == InitStatus::failed && calls == 1);
    const InitStep good[]{{1,step},{2,step}};
    assert(initialize_subsystems(good).status == InitStatus::ok && calls == 3);

    static ThreadPool<1,1024> pool, other;
    static Thread app;
    static Stack<1024> stack;
    constexpr auto entry = +[](void*) {};
    decltype(pool)::Handle h{};
    assert(pool.reserve() && !pool.reserve() && other.reserve());
    assert(pool.spawn(h,entry,nullptr,2) == Result::context);
    assert(create(app,entry,nullptr,1,stack));
    try { start(1000,100); } catch (port::Switch&) {}
    port::defer_switch = true;
    assert(rtos_trap(nullptr,11) == app.context);
    assert(pool.spawn(h,nullptr,nullptr,2) == Result::invalid);
    assert(pool.spawn(h,entry,nullptr,2) == Result::ok);
    const auto first = h;
    assert(pool.spawn(h,entry,nullptr,8) == Result::full && h.generation == first.generation);
    auto& t = *registry().threads[0];
    assert(registry().conflicts(reinterpret_cast<uintptr_t>(&pool)+sizeof(pool)-1,1));
    assert(!set_priority(t,9) && notify(t,2) == Result::invalid);
    assert(pool.set_priority(h,3) == Result::ok && t.effective_priority == 3);
    assert(pool.reclaim(h) == Result::busy && pool.restart(h,entry,nullptr,2) == Result::busy);
    assert(pool.notify(h,7,4) == Result::invalid);
    uint32_t value = 9;
    assert(wait_notification_at(4,value) == Result::invalid && value == 9);
    assert(pool.notify(h,17,3) == Result::ok);
    {
        PreemptLock outer;
        assert(outer.acquired());
        {
            PreemptLock inner;
            assert(inner.acquired() && !sleep_for(1));
            assert(wait_notification(value,1)==Result::context);
            Semaphore empty(0,1);
            assert(empty.acquire(2)==Result::context);
            port::clock = 10;
            assert(rtos_trap(app.context,15) == app.context && ticks()==1);
        }
        assert(rtos_trap(app.context,11) == app.context);
    }
    assert(rtos_trap(app.context,11) == t.context);
    Mutex mutex;
    assert(mutex.lock() == Result::ok && mutex.snapshot().owner_generation == h.generation);
    assert(mutex.unlock() == Result::ok);
    t.state = State::finished;
    assert(pool.reclaim(h) == Result::busy);
    assert(rtos_trap(t.context,11) == app.context);
    t.state = State::quarantined;
    auto* payload = reinterpret_cast<uint32_t*>(t.stack_begin)+32;
    *payload = 123;
    assert(pool.restart(h,entry,nullptr,1) == Result::ok && h.generation == 2);
    assert(!t.extra_pending[2] && !t.extra_values[2] && *payload != 123);
    assert(pool.notify(first,2) == Result::invalid && pool.reclaim(first) == Result::invalid);
    assert(other.notify(h,2) == Result::invalid);
    std::mt19937 gen(726314);
    State state{};
    for (unsigned i=0; i<10000; ++i) {
        auto candidate = h;
        if (i%3 == 0) candidate.owner = &other;
        if (i%3 == 1) candidate.slot = static_cast<uint8_t>(gen());
        if (i%3 == 2) candidate.generation = static_cast<uint32_t>(gen());
        const bool live = candidate.owner == &pool && candidate.slot == 0 && candidate.generation == 2;
        assert(pool.status(candidate,state) == (live ? Result::ok : Result::invalid));
    }
    t.state = State::finished;
    assert(pool.reclaim(h) == Result::ok && pool.reclaim(h) == Result::invalid);
    assert(pool.spawn(h,entry,nullptr,1) == Result::ok && h.generation == 3);
    t.state = State::finished;
    t.generation = h.generation = UINT32_MAX;
    assert(pool.restart(h,entry,nullptr,1) == Result::overflow);
    assert(pool.reclaim(h) == Result::ok && pool.spawn(h,entry,nullptr,1) == Result::full);
}
