#pragma once
#include "rtos_ethernet.hpp"

namespace rtos::io {
/// A single MAC owner controls a bounded set of outbound staging buffers.
/// The BSP maps each buffer to its own bus address and performs actual cache
/// clean and device barriers. Interrupts must forward completions to the owner.
template<unsigned Count, unsigned Bytes, unsigned Line>
class TxDescriptors {
    static_assert(Count && Bytes>=14 && Bytes<=net::frame_capacity);
    static_assert(Line && (Line&(Line-1))==0);
    struct alignas(Line) Buffer { uint8_t data[Bytes]; };
    Buffer buffers_[Count]{};
    struct State { uint32_t generation{}; bool active{}; } state_[Count]{};
public:
    struct Ticket { unsigned index; uint32_t generation; };
    struct Backend {
        void* context;
        bool (*clean)(void*,uint8_t*,size_t);
        // On false no ownership was transferred to the device.
        bool (*publish)(void*,Ticket,const uint8_t*,size_t);
    };

    /// Copy before publication. Never reuse active or generation-exhausted slots.
    net::Io send(Backend ops,const uint8_t* frame,size_t n) {
        if (!frame || n<14 || n>Bytes || !ops.clean || !ops.publish) return net::Io::error;
        bool pending=false;
        for (unsigned i=0;i<Count;++i) {
            auto& s=state_[i];
            if (s.active) { pending=true; continue; }
            if (s.generation==UINT32_MAX) continue;
            auto* dst=buffers_[i].data;
            for (size_t j=0;j<n;++j) dst[j]=frame[j];
            if (!ops.clean(ops.context,dst,sizeof(Buffer))) return net::Io::error;
            const Ticket t{i,++s.generation};
            if (!ops.publish(ops.context,t,dst,n)) return net::Io::error;
            s.active=true;
            return net::Io::ok;
        }
        return pending ? net::Io::busy : net::Io::error;
    }
    /// Completion is valid only after the device has relinquished the buffer.
    bool complete(Ticket t) {
        if (t.index>=Count) return false;
        auto& s=state_[t.index];
        if (!s.active || s.generation!=t.generation) return false;
        s.active=false;
        return true;
    }
    /// Call only after the BSP has confirmed all DMA has halted.
    void quiesced() {
        for (auto& s:state_) s.active=false;
    }
};

/// One cache-line-isolated inbound buffer per descriptor. The owner posts
/// via arm(), then consumes a matching hardware completion after a barrier.
/// Invalidations cover only the owned lines. Never hand a client a DMA pointer.
template<unsigned Bytes, unsigned Line>
class RxDescriptor {
    static_assert(Bytes>=14 && Bytes<=net::frame_capacity && Line && !(Line&(Line-1)));
    struct alignas(Line) Buffer { uint8_t data[Bytes]; } buffer_{};
    uint32_t generation_{};
    bool active_{};
public:
    struct Backend {
        void* context;
        bool (*prepare)(void*,uint8_t*,size_t);
        bool (*publish)(void*,uint32_t,uint8_t*,size_t);
        bool (*invalidate)(void*,uint8_t*,size_t);
    };
private:
    Backend ops_{};
public:
    /// A failed publish must leave the buffer entirely CPU-owned.
    net::Io arm(Backend ops) {
        if (active_) return net::Io::busy;
        if (generation_==UINT32_MAX || !ops.prepare || !ops.publish || !ops.invalidate ||
            !ops.prepare(ops.context,buffer_.data,sizeof(Buffer))) return net::Io::error;
        if (!ops.publish(ops.context,++generation_,buffer_.data,Bytes)) return net::Io::error;
        ops_=ops;
        active_=true;
        return net::Io::ok;
    }
    /// Completion must indicate the device has stopped writing. Return
    /// empty on stale events and never overwrite the output on error.
    net::Io complete(uint32_t generation,size_t n,uint8_t* out,size_t capacity) {
        if (!active_ || generation!=generation_) return net::Io::empty;
        active_=false;
        if (!ops_.invalidate(ops_.context,buffer_.data,sizeof(Buffer)) ||
            n>Bytes || !out || n>capacity) return net::Io::error;
        for (size_t i=0;i<n;++i) out[i]=buffer_.data[i];
        return net::Io::ok;
    }
    /// Only after the device acknowledges a full stop.
    void quiesced() { active_=false; }
};
} // namespace rtos::io
