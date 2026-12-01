#pragma once
#include <atomic>
#include <cstdint>
#include <vector>

//==============================================================================
/**
    DeclickGhost -- cross-fades OUT the audio a track was playing when a message-thread action changes or
    removes it under the playhead (undo / redo / cancel overdub, stop, clear). Without it the output steps by the
    loop's instantaneous level (a click).

    Message thread: capture() copies the next (fade + margin) samples of the OUTGOING loop, starting at the
    published playhead, BEFORE the action; publish() is called once the action is in place (undo/redo/cancel: after
    the swap; stop/clear: before the state change). Audio thread: activate() at the top of each block picks up a
    new publication, apply() adds  w * (ghost - new)  to the output for `fade` samples (w: 1 -> 0), i.e.
    out = w*old + (1-w)*new -- `new` is the loop now playing, or nothing (stop / clear). If the outgoing audio was an
    overdub in progress, the live input that was mixed into it fades out too.
    The ghost window is longer than the fade, so the audio thread can start it up to `margin` samples after the
    playhead the message thread saw. Everything is preallocated; no locks. A second capture while a fade is
    running is skipped (that action just gets the old hard behaviour).
*/
class DeclickGhost
{
public:
    void prepare (int fadeSamples, int marginSamples)
    {
        fade = fadeSamples > 1 ? fadeSamples : 2;
        buf.assign ((size_t) (fade + marginSamples), 0.0f);
        left = 0;
        idx = 0;
        seen = serial.load (std::memory_order_relaxed);
        activated.store (seen, std::memory_order_relaxed);
        busy.store (false, std::memory_order_relaxed);
    }

    //------------------------------------------------------------------ message thread
    bool capture (const float* loop, int64_t loopLen, int64_t playPos, bool overdubbing) noexcept
    {
        // A ghost that is published but not yet picked up (or still fading) already describes the outgoing audio
        // (e.g. cancel-overdub immediately followed by stop): keep it, the fade then continues into the new state.
        // Order matters (AUD-L4): read serial/activated FIRST, busy second. activate() stores busy before activated,
        // so seeing activated == serial guarantees the matching busy store is visible too.
        if (loop == nullptr || loopLen <= 0 || buf.empty()
            || serial.load (std::memory_order_acquire) != activated.load (std::memory_order_acquire)
            || busy.load (std::memory_order_acquire))
            return false;
        int64_t p = playPos % loopLen;
        for (auto& s : buf)
        {
            s = loop[p];
            if (++p >= loopLen) p = 0;
        }
        start.store (playPos % loopLen, std::memory_order_relaxed);
        length.store (loopLen, std::memory_order_relaxed);
        withLive.store (overdubbing, std::memory_order_relaxed);   // an overdub also put the live input into the output
        return true;
    }
    void publish() noexcept { serial.fetch_add (1, std::memory_order_release); }

    //------------------------------------------------------------------ audio thread
    /** curPos = the playhead this block would start from (before any pending-position adoption). */
    void activate (int64_t curPos) noexcept
    {
        const int s = serial.load (std::memory_order_acquire);
        if (s == seen)
            return;
        seen = s;
        const int64_t L = length.load (std::memory_order_relaxed);
        const int64_t off = L > 0 ? (((curPos - start.load (std::memory_order_relaxed)) % L) + L) % L : 0;
        if (L > 0 && off + fade <= (int64_t) buf.size())
        {
            idx = (size_t) off;
            left = fade;
            live = withLive.load (std::memory_order_relaxed);
            // busy BEFORE activated: capture() reads busy first, then compares serial with activated; the other
            // order left a window where it saw "serial == activated && !busy" and rewrote buf under our feet (AUD-L4).
            busy.store (true, std::memory_order_release);
        }
        activated.store (s, std::memory_order_release);
    }
    bool active() const noexcept { return left > 0; }
    int remaining() const noexcept { return left; }

    /** Adds the fading-out ghost over `count` samples starting at out[ch][offset]; newData (may be null) is what
        is now playing at those samples (already in the output), so only the difference is added. */
    void apply (float* const* out, int numChannels, int offset, int count, const float* newData, float gain,
                const float* liveInput, float liveGain) noexcept
    {
        const int n = count < left ? count : left;
        if (n <= 0)
            return;
        const float inv = 1.0f / (float) fade;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            if (out[ch] == nullptr) continue;
            float* o = out[ch] + offset;
            for (int i = 0; i < n; ++i)
            {
                const float w = (float) (left - i) * inv;
                o[i] += gain * w * (buf[idx + (size_t) i] - (newData != nullptr ? newData[i] : 0.0f)
                                    + (live && liveInput != nullptr ? liveGain * liveInput[i] : 0.0f));
            }
        }
        idx += (size_t) n;
        left -= n;
        if (left == 0)
            busy.store (false, std::memory_order_release);
    }

private:
    std::vector<float> buf;
    int fade = 2;
    std::atomic<int64_t> start { 0 }, length { 0 };
    std::atomic<int> serial { 0 }, activated { 0 };
    std::atomic<bool> busy { false }, withLive { false };
    int seen = 0, left = 0;     // audio thread
    bool live = false;          // audio thread: the outgoing audio included the live overdub input
    size_t idx = 0;             // audio thread
};
