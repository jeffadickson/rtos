#pragma once
#include "rtos_queue.hpp"
#if RTOS_POLL
namespace rtos {
/// Non-consuming readiness. A competing consumer may drain the selected
/// source before the waiter resumes. Use a NoWait operation and recheck.
/// Configure once before use. Sources and this set must outlive all waiters.
template<size_t N>
class PollSet {
    static_assert(N && N <= 255);
    detail::PollSource sources_[N]{};
    size_t count_{};
    Result append(detail::PollSource source) {
        if (!source.mask) return Result::invalid;
        if (count_ == N) return Result::full;
        sources_[count_++] = source;
        return Result::ok;
    }
public:
    Result add(const Semaphore& sem) {
        return append({&sem,1,[](const void* p) -> uint32_t {
            return static_cast<const Semaphore*>(p)->snapshot().count != 0;
        }});
    }
    Result add(const EventFlags& flags, uint32_t any) {
        return append({&flags,any,[](const void* p) {
            return static_cast<const EventFlags*>(p)->snapshot().bits;
        }});
    }
    template<class T, size_t C>
    Result add(const Queue<T,C>& queue) {
        return append({&queue,1,[](const void* p) -> uint32_t {
            return static_cast<const Queue<T,C>*>(p)->snapshot().depth != 0;
        }});
    }
    /// Select the first ready index, or wait for a matching publication.
    Result wait(size_t& index, Tick timeout=NoWait) const {
        detail::Critical lock;
        if (!detail::calling_thread()) return Result::context;
        if (!count_ || timeout > MaxWait) return Result::invalid;
        for (size_t i=0; i<count_; ++i) {
            const auto& s = sources_[i];
            if (s.mask & s.read(s.object)) { index = i; return Result::ok; }
        }
        if (!timeout) return Result::empty;
        detail::PollRequest request{sources_,count_,index};
        return detail::poll_waiters.wait(timeout,&request);
    }
};
}
#endif
