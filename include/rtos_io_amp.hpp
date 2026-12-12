#pragma once
#include "rtos_amp_link.hpp"
#include "rtos_io_services.hpp"

namespace rtos::io {
/// One request at a time per peer. Both images agree on layout and endianness.
/// The owner assigns the client ID locally. No pointers or rights cross the link.
template<unsigned Bytes>
struct Message {
    enum class Op : uint32_t { read, write, remove, transmit };
    Op op{};
    uint32_t file{}, length{};
    uint8_t bytes[Bytes]{};
    Status status{};
    storage::FsResult media{};
};

/// Nonblocking AMP gateway. Retry only a full reply ring. Reconnection
/// abandons the previous transaction and retires its service slots.
template<class Files, class Network, unsigned Bytes>
class Gateway {
public:
    using Packet=Message<Bytes>;
    using Link=amp::AmpLink<Packet,2>;
    using Result=typename Link::Result;
private:
    typename Link::Session session_{};
    Packet packet_{};
    enum class Phase { join, receive, file, network, reply } phase_{};
    unsigned client_{};
    uint32_t replies_{};
    Link* link_{};
    Files* files_{};
    Network* net_{};
    using Op=typename Packet::Op;

    void dispatch() {
        phase_=Phase::reply;
        packet_.status=Status::invalid;
        packet_.media=storage::FsResult::invalid;
        if (packet_.length>Bytes || packet_.op>Op::transmit) return;
        if (packet_.op==Op::transmit) {
            typename Network::Request q{};
            static_assert(sizeof(q.bytes)>=Bytes);
            q.length=packet_.length;
            for (unsigned i=0;i<q.length;++i) q.bytes[i]=packet_.bytes[i];
            packet_.status=net_->submit(client_,q);
            if (packet_.status==Status::ok) phase_=Phase::network;
        } else {
            typename Files::Request q{};
            static_assert(sizeof(q.bytes)==Bytes);
            q.op=packet_.op==Op::read ? FileOp::read :
                 packet_.op==Op::write ? FileOp::write : FileOp::remove;
            q.file=packet_.file;
            q.length=packet_.length;
            for (unsigned i=0;i<q.length;++i) q.bytes[i]=packet_.bytes[i];
            packet_.status=files_->submit(client_,q);
            if (packet_.status==Status::ok) phase_=Phase::file;
        }
        packet_.length=0;
    }
public:
    /// Bind endpoint zero once on boot to a dedicated pair of slots.
    Result begin(Link& link, Files& files, Network& net, unsigned client) {
        if (link_) return Result::invalid;
        link_=&link;
        files_=&files;
        net_=&net;
        client_=client;
        return link.begin(0,session_);
    }
    /// Published replies, including uncollected responses. Owner only.
    uint32_t replies() const { return replies_; }
    Result step() {
        if (!link_) return Result::invalid;
        if (phase_!=Phase::join) {
            const auto state=link_->status(session_);
            if (state==Result::changed) {
                if (!files_->restart(client_) || !net_->restart(client_)) return Result::exhausted;
                phase_=Phase::join;
            } else if (state!=Result::ok) return state;
        }
        if (phase_==Phase::join) {
            uint32_t discarded{};
            const auto rc=link_->connect(session_,discarded);
            if (rc==Result::ok) phase_=Phase::receive;
            return rc;
        }
        if (phase_==Phase::receive) {
            const auto rc=link_->receive(session_,packet_);
            if (rc!=Result::ok) return rc;
            dispatch();
        }
        if (phase_==Phase::file) {
            typename Files::Reply r{};
            if (files_->collect(client_,r)!=Status::ok) return Result::waiting;
            packet_.media=r.result;
            packet_.length=r.length;
            for (unsigned i=0;i<r.length;++i) packet_.bytes[i]=r.bytes[i];
        } else if (phase_==Phase::network) {
            if (net_->collect(client_,packet_.status)!=Status::ok) return Result::waiting;
        }
        phase_=Phase::reply;
        const auto rc=link_->send(session_,packet_);
        if (rc==Result::ok) { ++replies_; phase_=Phase::receive; }
        return rc;
    }
};
} // namespace rtos::io
