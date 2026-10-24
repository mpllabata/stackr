#pragma once
// Tiny opt-in frame-cost probe (STACKR_PERF=1). Message thread only; costs two clock reads per scope when
// enabled and one branch when not.
#include <chrono>

namespace miggy::deck
{

struct Perf
{
    inline static bool enabled = false;
    inline static double frameUs = 0.0, frameMaxUs = 0.0, paintUs = 0.0, paintMaxUs = 0.0;
    inline static long frames = 0, paints = 0, lateFrames = 0;

    static double nowUs() noexcept
    {
        return std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    struct Scope
    {
        explicit Scope (double& total, double& maxv, long& count) noexcept
            : t (total), m (maxv), c (count), start (enabled ? nowUs() : 0.0) {}
        ~Scope()
        {
            if (! enabled)
                return;
            const double d = nowUs() - start;
            t += d; ++c; if (d > m) m = d;
        }
        double &t, &m; long& c; double start;
    };

    static void reset() noexcept { frameUs = frameMaxUs = paintUs = paintMaxUs = 0.0; frames = paints = lateFrames = 0; }
};

} // namespace miggy::deck
