#pragma once
#include "rtos/detail/service_lock.hpp"
#include "rtos_storage.hpp"
#include "rtos_ethernet.hpp"

namespace rtos::io {

/// One outstanding request per trusted client. A reply occupies its slot
/// until collected. The owner alone takes and completes work, in round-robin
/// order. No flash, MAC or application callback runs under the kernel gate.
enum class Status : uint8_t { ok, busy, pending, invalid, denied, offline, failed };

template<class Request, class Reply, unsigned Clients>
class Slots {
    static_assert(Clients > 0);
    enum class State : uint8_t { empty, queued, running, ready };
    struct Slot {
        State state{};
        uint32_t generation{};
        Request request{};
        Reply reply{};
    } slots_[Clients]{};
    unsigned next_{};
public:
    struct Ticket { unsigned client; uint32_t generation; };

    /// Trusted supervisor calls after quiescing the prior client. A running
    /// side effect may commit, but its completion cannot reach the new client.
    bool restart(unsigned id) {
        [[maybe_unused]] detail::ServiceLock lock;
        if (id>=Clients) return false;
        auto& s=slots_[id];
        s.state=State::empty;
        if (s.generation!=UINT32_MAX) ++s.generation;
        return s.generation!=UINT32_MAX;
    }
    Status submit(unsigned id, const Request& request) {
        [[maybe_unused]] detail::ServiceLock lock;
        if (id>=Clients || slots_[id].generation==UINT32_MAX) return Status::invalid;
        auto& s=slots_[id];
        if (s.state!=State::empty) return Status::busy;
        s.request=request;
        s.state=State::queued;
        return Status::ok;
    }
    Status collect(unsigned id, Reply& out) {
        [[maybe_unused]] detail::ServiceLock lock;
        if (id>=Clients || slots_[id].generation==UINT32_MAX) return Status::invalid;
        auto& s=slots_[id];
        if (s.state!=State::ready) return Status::pending;
        out=s.reply;
        s.state=State::empty;
        return Status::ok;
    }
    bool take(Ticket& ticket, Request& request) {
        [[maybe_unused]] detail::ServiceLock lock;
        for (unsigned i=0;i<Clients;++i) {
            const auto id=next_;
            next_=(next_+1)%Clients;
            auto& s=slots_[id];
            if (s.state!=State::queued) continue;
            s.state=State::running;
            ticket={id,s.generation};
            request=s.request;
            return true;
        }
        return false;
    }
    bool finish(Ticket ticket, const Reply& reply) {
        [[maybe_unused]] detail::ServiceLock lock;
        if (ticket.client>=Clients) return false;
        auto& s=slots_[ticket.client];
        if (s.generation!=ticket.generation || s.state!=State::running) return false;
        s.reply=reply;
        s.state=State::ready;
        return true;
    }
};

enum class FileOp : uint8_t { read, write, remove };
template<unsigned Bytes> struct FileRequest {
    FileOp op{};
    uint32_t file{}, length{};
    uint8_t bytes[Bytes]{};
};
template<unsigned Bytes> struct FileReply {
    storage::FsResult result{};
    uint32_t length{};
    uint8_t bytes[Bytes]{};
};

/// The owner mounts at startup and remounts after uncertain media errors.
/// All policy is bound at boot. Read and modification masks use file IDs.
template<class Journal, unsigned Clients, unsigned Bytes>
class FileService {
    static_assert(Bytes && Bytes<=Journal::max_file_bytes());
    struct Rights { uint32_t read, modify; } rights_[Clients]{};
    Journal fs_{};
    storage::FlashBackend backend_{};
    bool online_{};
    using Code=storage::FsResult;
public:
    using Request=FileRequest<Bytes>;
    using Reply=FileReply<Bytes>;
private:
    Slots<Request,Reply,Clients> queue_{};
public:
    bool grant(unsigned id, uint32_t read, uint32_t modify) {
        if (id>=Clients) return false;
        rights_[id]={read,modify};
        return true;
    }
    Code mount(const storage::FlashBackend& backend) {
        backend_=backend;
        const auto result=fs_.mount(backend_);
        online_=result==Code::ok;
        return result;
    }
    Status submit(unsigned id, const Request& q) {
        if (id>=Clients || q.file>=32 || q.op>FileOp::remove ||
            q.length>Bytes || (q.op!=FileOp::write && q.length)) return Status::invalid;
        const auto mask=q.op==FileOp::read ? rights_[id].read : rights_[id].modify;
        if (!(mask & (uint32_t{1}<<q.file))) return Status::denied;
        return queue_.submit(id,q);
    }
    Status collect(unsigned id, Reply& r) { return queue_.collect(id,r); }
    bool restart(unsigned id) { return queue_.restart(id); }

    /// One request per dispatch. A failed write is never replayed automatically.
    bool step() {
        typename decltype(queue_)::Ticket ticket{};
        Request q{};
        if (!queue_.take(ticket,q)) return false;
        Reply r{};
        size_t n{};
        if (!online_) r.result=Code::not_mounted;
        else if (q.op==FileOp::write) r.result=fs_.write_file(q.file,q.bytes,q.length);
        else if (q.op==FileOp::remove) r.result=fs_.delete_file(q.file);
        else r.result=fs_.read_file(q.file,r.bytes,Bytes,n);
        if (r.result==Code::ok) r.length=static_cast<uint32_t>(n);
        if (r.result==Code::io_error || r.result==Code::corrupt) online_=false;
        queue_.finish(ticket,r);
        return true;
    }
    /// Schedule from the same owner between batches. Never format on failure.
    /// One mount or one victim per call. JournalFs can still reclaim on write.
    Code maintain(unsigned reserve=2) {
        if (!online_) return mount(backend_);
        if (fs_.stats().free_blocks>reserve) return Code::ok;
        const auto rc=fs_.gc_step();
        if (rc==Code::io_error || rc==Code::corrupt) online_=false;
        return rc;
    }
};

/// Recovery must synchronously stop DMA before resetting descriptors.
/// If stop or reinitialization fails the adapter stays offline.
struct Recovery {
    void* context{};
    bool (*stop)(void*){};
    bool (*start)(void*){};
};

template<unsigned Bytes> struct Frame {
    uint32_t length{};
    uint8_t bytes[Bytes]{};
};

/// One protocol/MAC worker. RX is budgeted independently of TX so that
/// incoming bursts cannot prevent transmit completions. No hidden retries.
template<unsigned Clients, unsigned Bytes=net::frame_capacity>
class NetworkService {
    static_assert(Bytes>=14 && Bytes<=net::frame_capacity);
    net::Ethernet adapter_{};
    Recovery recovery_{};
    bool enabled_[Clients]{}, initialized_{}, offline_{};
    unsigned stalls_{}, lost_{}, limit_{};
    uint32_t resets_{};
    Slots<Frame<Bytes>,Status,Clients> queue_{};
public:
    using Request=Frame<Bytes>;
    bool initialize(net::Mac mac, net::Ethernet::Input input, void* ctx,
                    Recovery recovery, unsigned stall_limit=8) {
        if (!recovery.stop || !recovery.start || !stall_limit ||
            !adapter_.initialize(mac,input,ctx)) return false;
        recovery_=recovery;
        limit_=stall_limit;
        initialized_=true;
        return true;
    }
    /// Configure at boot before publication. Default is deny.
    bool grant(unsigned id) {
        if (id>=Clients) return false;
        enabled_[id]=true;
        return true;
    }
    Status submit(unsigned id, const Request& frame) {
        if (id>=Clients || frame.length<14 || frame.length>Bytes) return Status::invalid;
        if (!enabled_[id]) return Status::denied;
        return queue_.submit(id,frame);
    }
    Status collect(unsigned id, Status& result) { return queue_.collect(id,result); }
    bool restart(unsigned id) { return queue_.restart(id); }
    net::Statistics statistics() const { return adapter_.statistics(); }
    uint32_t recoveries() const { return resets_; }

    /// Owner calls once per scheduling interval, including when TX is idle.
    /// A driver error has uncertain delivery. Busy alone permits caller retry.
    bool step(unsigned rx_budget) {
        if (!initialized_) return false;
        if (offline_) {
            if (recovery_.stop(recovery_.context) && recovery_.start(recovery_.context)) {
                ++resets_;
                stalls_=lost_=0;
                offline_=false;
            }
        }
        bool up=!offline_ && adapter_.link_up();
        if (up) {
            const auto errors=adapter_.statistics().errors;
            adapter_.poll(rx_budget);
            if (adapter_.statistics().errors!=errors) { offline_=true; up=false; }
        }
        typename decltype(queue_)::Ticket ticket{};
        Request q{};
        const bool active=queue_.take(ticket,q);
        if (up) lost_=0;
        else if (!offline_ && ++lost_>=limit_) offline_=true;
        if (active) {
            Status result=Status::offline;
            if (up) {
                const auto tx=adapter_.send(q.bytes,q.length);
                if (tx==net::Io::busy) {
                    result=Status::busy;
                    if (++stalls_>=limit_) offline_=true;
                } else if (tx==net::Io::ok) { result=Status::ok; stalls_=0; }
                else { result=Status::failed; offline_=true; }
            }
            queue_.finish(ticket,result);
        }
        return active;
    }
};
} // namespace rtos::io
