// The synchronous model supplies an ISR precisely at the enrollment boundary.
#include "sync_model.hpp"
#include "rtos_poll.hpp"
#include "rtos_pool_queue.hpp"
#include "rtos_mutex.hpp"
#include "rtos_irq.hpp"
#include "rtos_clic.hpp"
#include <random>
#include <deque>
using namespace rtos;
static Semaphore sem(0,1);
static EventFlags flags;
static Queue<unsigned,2> messages;
static Thread task;
static unsigned acked;

int main() {
    model::use(task,2);
    PollSet<3> poll;
    size_t index = 88;
    assert(poll.wait(index) == Result::invalid);
    assert(poll.add(flags,0) == Result::invalid && poll.add(flags,2) == Result::ok);
    assert(poll.add(sem) == Result::ok && poll.add(messages) == Result::ok);
    assert(poll.add(sem) == Result::full && poll.wait(index) == Result::empty);
    model::on_park = [] {
        model::isr = true;
        assert(flags.set_from_isr(1) == Result::ok && task.state == State::blocked);
        assert(messages.try_send_from_isr(42) == Result::ok);
        model::isr = false;
    };
    assert(poll.wait(index,5) == Result::ok && index == 2);
    assert(poll.wait(index) == Result::ok && index == 2);
    unsigned word{};
    assert(messages.receive(word) == Result::ok && word == 42);
    model::on_park = [] { assert(sem.release() == Result::ok); };
    assert(poll.wait(index,3) == Result::ok && index == 1 && sem.acquire() == Result::ok);
    model::on_park = [] { assert(flags.set(2) == Result::ok); };
    assert(poll.wait(index,3) == Result::ok && index == 0 && flags.clear(2) == Result::ok);
    model::on_park = [] { detail::expire_wait(task,task.wake); };
    assert(poll.wait(index,3) == Result::timeout && !detail::poll_waiters.size());
    model::on_park = [] { task.wait.queue->complete(task,Result::cancelled); };
    assert(poll.wait(index,3) == Result::cancelled && !detail::poll_waiters.size());
    Mutex ceiling(MutexPolicy::ceiling,6), invalid(MutexPolicy::ceiling,0);
    assert(invalid.lock() == Result::invalid && ceiling.lock() == Result::ok);
    assert(task.effective_priority == 6 && ceiling.unlock() == Result::ok && task.effective_priority == 2);

    // Reference FIFO independently checks ordered payloads and pointer identity.
    struct Frame { unsigned id; uint8_t bytes[1024]; };
    PoolQueue<Frame,5> queue, other;
    decltype(queue)::Lease lease{};
    // Reduced counterexample for SLAB_OWNER. Both pools have a live slot
    // with the same numeric ID and generation, but different identities.
    decltype(queue)::Lease foreign{};
    assert(queue.acquire(lease)==Result::ok && other.acquire(foreign)==Result::ok);
    assert(lease.slot==foreign.slot && lease.epoch==foreign.epoch);
    assert(!other.data(lease) && queue.release(foreign)==Result::invalid);
    assert(queue.release(lease)==Result::ok && other.release(foreign)==Result::ok);
    std::deque<Frame*> expected;
    std::mt19937 rng(19123);
    for (unsigned i=1; i<=10000; ++i) {
        model::isr = rng()%2;
        if (rng()%2) {
            if (expected.size()==5) { assert(queue.acquire(lease)==Result::full); continue; }
            assert(queue.acquire(lease)==Result::ok);
            auto* ptr = queue.data(lease);
            ptr->id = i;
            expected.push_back(ptr);
            assert(!other.data(lease) && queue.send(lease)==Result::ok);
            assert(!queue.data(lease) && queue.send(lease)==Result::invalid);
        } else {
            if (expected.empty()) { assert(queue.receive(lease)==Result::empty); continue; }
            const auto old = lease;
            assert(queue.receive(lease)==Result::ok && queue.data(lease)==expected.front());
            assert(!queue.data(old) && queue.send(lease)==Result::invalid);
            expected.pop_front();
            assert(queue.release(lease)==Result::ok && queue.release(lease)==Result::invalid);
        }
    }
    model::isr = false;
    assert(queue.acquire(lease)==Result::ok || expected.size()==5);
    lease.slot = UINT16_MAX;
    assert(!queue.data(lease));
    uint32_t prio[64]{}, enables[2]{}, context[2]{};
    Plic p{prio,enables,context,7};
    auto irq = p.controller();
    assert(!irq.enable(irq.device,0,1) && !irq.enable(irq.device,32,8));
    assert(irq.enable(irq.device,35,4) && enables[1]==8 && prio[35]==4);
    context[1]=35;
    assert(irq.claim(irq.device)==35);
    irq.complete(irq.device,4);
    assert(context[1]==4);
    uint8_t records[256]{};
    Clic c{records,[]{return 9u;},[](unsigned n){acked=n;}};
    irq=c.controller();
    assert(irq.enable(irq.device,9,32) && records[37]==1 && records[39]==32);
    irq.complete(irq.device,irq.claim(irq.device));
    assert(acked==9);
    assert(!detail::enable_vector(records,64,11,1));
    assert(!detail::enable_vector(records,64,64,1));
    assert(!detail::enable_vector(records,64,32,0));
    records[130] = 4;
    assert(detail::enable_vector(records,64,32,128));
    assert(records[129]==1 && records[130]==0xc5 && records[131]==128);
    assert(detail::enable_vector(records,64,7,255));
    for (unsigned id=0; id<4096; ++id) {
        assert(detail::clic_cause(0xb8000000u+id)==0x80000000u+id);
        assert(detail::clic_cause(0x38000000u+id)==id);
    }
    assert(detail::clic_cause(0x40000000u)==0x7fffffffu);
    assert(detail::clic_cause(0x80010010u)==0x7fffffffu);
}
