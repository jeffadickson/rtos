#pragma once
#include "rtos_amp.hpp"

namespace rtos::amp {

/// Retained, coherent two-image mailbox. Exactly one serialized executor
/// per side. Cold boot zeroes the whole object before either side starts.
/// Warm boot preserves all shared state and replaces only the local session.
/// As with AmpChannel, both images must agree on T's pointer-free wire ABI.
template<class T, size_t Capacity>
class AmpLink {
    struct Packet {
        uint32_t sender, receiver;
        T value;
    };
    struct alignas(32) Side {
        uint32_t generation{}, seen{};
        AmpChannel<Packet,Capacity> outbound;
    };
    Side side_[2]{};

public:
    enum class Result { ok, waiting, changed, empty, full, corrupt, exhausted, invalid };

    /// Private capability. Never place sessions in retained shared memory.
    class Session {
        friend class AmpLink;
        AmpLink* owner_{};
        unsigned id_{};
        uint32_t local_{}, peer_{};
    public:
        uint32_t generation() const { return local_; }
        uint32_t peer_generation() const { return peer_; }
    };

    /// Called once on local boot after the old executor has stopped.
    /// Never reuse a generation. UINT32_MAX permanently closes this side
    /// until a coordinated cold boot. Only the owner writes these words.
    Result begin(unsigned id, Session& session) {
        if (id>1) return Result::invalid;
        auto& mine=side_[id];
        const uint32_t previous=internal::load_relaxed(&mine.generation);
        internal::store_release(&mine.seen,0);
        if (previous>=UINT32_MAX-1) {
            internal::store_release(&mine.generation,UINT32_MAX);
            return Result::exhausted;
        }
        session.owner_=this;
        session.id_=id;
        session.local_=previous+1;
        session.peer_=0;
        internal::store_release(&mine.generation,session.local_);
        return Result::ok;
    }

    /// Nonblocking rendezvous. Call after begin or changed, with a caller
    /// deadline. The consumer alone retires old packets. Do not rewind a
    /// live producer's indices. Report discarded packets even when waiting.
    Result connect(Session& s, uint32_t& discarded) {
        discarded=0;
        if (!owns(s)) return Result::invalid;
        auto& other=side_[s.id_^1u];
        const auto peer=internal::load_acquire(&other.generation);
        if (peer==UINT32_MAX) return Result::exhausted;
        if (!peer) return Result::waiting;
        internal::store_release(&side_[s.id_].seen,peer);
        // After this acquire the peer has finished all publications from
        // its previous session. A fresh packet might already be queued.
        if (internal::load_acquire(&other.seen)!=s.local_) return Result::waiting;
        auto& in=other.outbound;
        const auto tail=internal::load_relaxed(&in.tail);
        const auto used=internal::load_acquire(&in.head)-tail;
        if (used>Capacity) return Result::corrupt;
        for (;discarded<used;++discarded) {
            const auto& p=in.slots[(tail+discarded)&in.mask];
            if (p.sender==peer && p.receiver==s.local_) break;
        }
        if (discarded) internal::store_release(&in.tail,tail+discarded);
        if (internal::load_acquire(&other.generation)!=peer) return Result::changed;
        s.peer_=peer;
        return Result::ok;
    }

    /// A successful publish is not an acknowledgement. A concurrent
    /// restart may invalidate an in-flight packet before delivery.
    Result send(const Session& s, const T& value) {
        const auto state=status(s);
        if (state!=Result::ok) return state;
        auto& q=side_[s.id_].outbound;
        uint32_t used;
        if (!q.occupancy(used)) return Result::corrupt;
        if (used==Capacity) return Result::full;
        return q.send({s.local_,s.peer_,value}) ? Result::ok : Result::full;
    }

    /// No failed call overwrites the output. The generation check after
    /// copying linearizes delivery against the peer's restart publication.
    Result receive(const Session& s, T& out) {
        const auto state=status(s);
        if (state!=Result::ok) return state;
        auto& q=side_[s.id_^1u].outbound;
        uint32_t used;
        if (!q.occupancy(used)) return Result::corrupt;
        Packet p{};
        if (!q.receive(p)) return Result::empty;
        if (p.sender!=s.peer_ || p.receiver!=s.local_ || status(s)!=Result::ok)
            return Result::changed;
        out=p.value;
        return Result::ok;
    }

    /// Distinguish a missing peer from an established session that ended.
    Result status(const Session& s) const {
        if (!owns(s)) return Result::invalid;
        if (!s.peer_) return Result::waiting;
        const auto& other=side_[s.id_^1u];
        const auto peer=internal::load_acquire(&other.generation);
        if (peer==UINT32_MAX) return Result::exhausted;
        return peer==s.peer_ && internal::load_acquire(&other.seen)==s.local_
            ? Result::ok : Result::changed;
    }
private:
    bool owns(const Session& s) const {
        return s.owner_==this && internal::load_relaxed(&side_[s.id_].generation)==s.local_;
    }
};
} // namespace rtos::amp
