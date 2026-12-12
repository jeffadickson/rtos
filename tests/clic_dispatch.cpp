// Exercise the firmware cause decoder and scheduler against a register
// model. The physical vector fetch and CSR writes require a CLIC platform.
#include "kernel.cpp"
#include <cassert>

int main() {
    using namespace rtos;
    static Thread t;
    static Stack<1024> stack;
    static unsigned counts[2];
    auto handler = +[](void* arg) { ++*static_cast<unsigned*>(arg); };
    assert(create(t,[](void*){},nullptr,2,stack));
    assert(!register_external_irq(7,handler,counts,42));
    assert(!register_external_irq(64,handler,counts,42));
    assert(!register_external_irq(16,handler,counts,0));
    assert(register_external_irq(16,handler,counts,32));
    assert(register_external_irq(63,handler,counts+1,64));
    try { start(1000,100); } catch (port::Switch&) {}
    assert(port::records[7*4+1] && port::records[16*4+3]==32 && port::records[63*4+3]==64);
    assert(rtos_trap(nullptr,0x3800000b)==t.context);
    for (unsigned i=0; i<256; ++i) {
        assert(rtos_trap(t.context,0xb8000010)==t.context);
        if (i%2) assert(rtos_trap(t.context,0xb800003f)==t.context);
    }
    assert(counts[0]==256 && counts[1]==128);
    port::clock=10;
    assert(rtos_trap(t.context,0xb8000007)==t.context && ticks()==1);
    bool stopped=false;
    try { rtos_trap(t.context,0xb8000022); } catch (port::Halt&) { stopped=true; }
    assert(stopped && counts[0]==256 && counts[1]==128);
}
