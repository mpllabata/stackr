#pragma once

#include <atomic>
#include <memory>

namespace drums
{
//==============================================================================
/**
    RtHandoff<T> -- publish an immutable object to the audio thread without locks or audio-thread frees.

      message thread : publish(unique_ptr)   replaces any not-yet-adopted object (frees that one itself)
                       collect()             frees the object the audio thread retired
      audio thread   : poll()                adopts the pending object; the previous one goes to the
                                             `retired` slot (never deleted on the audio thread). While the
                                             slot is still occupied the adoption waits (next block).
                       get()                 the active object (may be null)

    `active` is touched by the audio thread only (and by the destructor).
*/
template <typename T>
class RtHandoff
{
public:
    ~RtHandoff()
    {
        delete pending.exchange (nullptr);
        delete retired.exchange (nullptr);
        delete active;
    }

    void publish (std::unique_ptr<T> p)
    {
        delete pending.exchange (p.release(), std::memory_order_acq_rel);
    }

    void collect() { delete retired.exchange (nullptr, std::memory_order_acq_rel); }

    /** Audio thread. Returns true when a new object was adopted this call. */
    bool poll() noexcept
    {
        if (pending.load (std::memory_order_relaxed) == nullptr)
            return false;
        if (active != nullptr && retired.load (std::memory_order_acquire) != nullptr)
            return false;
        T* p = pending.exchange (nullptr, std::memory_order_acq_rel);
        if (p == nullptr)
            return false;
        if (active != nullptr)
            retired.store (active, std::memory_order_release);
        active = p;
        return true;
    }

    T* get() const noexcept { return active; }

    /** Audio thread: a published object is waiting to be adopted (commands that depend on it should wait). */
    bool hasPending() const noexcept { return pending.load (std::memory_order_acquire) != nullptr; }

    /** Audio thread: drop the active object (it is retired, not freed here). */
    void clearActive() noexcept
    {
        if (active != nullptr && retired.load (std::memory_order_acquire) == nullptr)
        {
            retired.store (active, std::memory_order_release);
            active = nullptr;
        }
    }

private:
    std::atomic<T*> pending { nullptr };
    std::atomic<T*> retired { nullptr };
    T* active = nullptr;
};
} // namespace drums
