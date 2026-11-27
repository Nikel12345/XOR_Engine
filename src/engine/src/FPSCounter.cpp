#include "PCH.h"
#include "FPSCounter.h"

using hr_clock = std::chrono::high_resolution_clock;
using float_seconds = std::chrono::duration<float>;

AvgRateCounter::AvgRateCounter(const std::string& name, int sampleCount)
    : name(name)
    , sampleCount(sampleCount)
    , remaining(sampleCount)
    , firstCallTime{}
    , initialized(false)
{
}

void AvgRateCounter::start()
{
}

void AvgRateCounter::end()
{
    auto now = hr_clock::now();

    if (!initialized)
    {
        firstCallTime = hr_clock::now();;
        initialized = true;
        remaining = sampleCount;
        return;
    }

    remaining--;

    if (remaining <= 0)
    {
        float totalTime = float_seconds(now - firstCallTime).count();

        if (totalTime > 1e-6f)
        {
            float avgFPS = static_cast<float>(sampleCount) / totalTime;

            Log::Info("{}: {:.1f} (over {} intervals, {:.3f} s frame time)",
                name, avgFPS, sampleCount, totalTime / sampleCount);
        }
        else
        {
            Log::Info("{}: too fast / zero time ({} intervals)", name, sampleCount);
        }

        firstCallTime = now;
        remaining = sampleCount;
    }
}
