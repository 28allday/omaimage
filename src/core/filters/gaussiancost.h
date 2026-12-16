#pragma once

#include <algorithm>
#include <array>
#include <compare>
#include <cstdint>
#include <map>

namespace oma::core::filters {

// A full native update. Equal tile dimensions alone do not imply equal transfer,
// kernel or mixing costs. Only dimensions and modes are retained, never pixels.
struct GaussianWorkload {
    int sourceWidth, sourceHeight, workWidth, workHeight, outputWidth, outputHeight;
    int tileWidth, tileHeight, radiusX, radiusY, blend;
    bool clip, linear, direct, selection, alphaLocked;
    auto operator<=>(const GaussianWorkload &) const = default;
};

class GaussianCosts {
    // Warm each route once, then balance three observations per route. Only
    // real successful renders advance this sequence.
    static constexpr std::array<bool, 8> trials{false, true, true, false, false, true, true, false};
    struct Measurements {
        std::array<double, 3> cpu{}, gpu{};
        double firstCpuMs = 0;
        unsigned completed = 0, cpuCount = 0, gpuCount = 0;
        unsigned retryAfter = 0, untilReview = 128;
        bool preferDevice = false;
        std::uint64_t lastUse = 0;
    };
    static double median(std::array<double, 3> samples) {
        std::sort(samples.begin(), samples.end());
        return samples[1];
    }
    std::map<GaussianWorkload, Measurements> entries;
    std::uint64_t serial = 0;
public:
    double deviceWarmupBudget(const GaussianWorkload &job) const {
        const auto it = entries.find(job);
        if (it == entries.end() || it->second.completed != 1 || it->second.retryAfter) return 0;
        return it->second.firstCpuMs;
    }

    bool useDevice(const GaussianWorkload &job) {
        auto [it, inserted] = entries.try_emplace(job);
        auto &m = it->second;
        m.lastUse = ++serial;
        if (inserted && entries.size() > 128) {
            const auto oldest = std::min_element(entries.begin(), entries.end(),
                [](const auto &a, const auto &b) { return a.second.lastUse < b.second.lastUse; });
            entries.erase(oldest);
        }
        if (m.retryAfter) { --m.retryAfter; return false; }
        return m.completed < trials.size() ? trials[m.completed] : m.preferDevice;
    }

    void record(const GaussianWorkload &job, bool requestedDevice, bool usedDevice, double ms, bool deviceWarmed = false) {
        auto it = entries.find(job);
        if (it == entries.end()) return;
        auto &m = it->second;
        if (deviceWarmed && requestedDevice && !usedDevice && m.completed == 1 && !m.retryAfter) {
            // Both device tiles succeeded and the CPU finished the preview.
            // The mixed time does not belong in either route's steady samples.
            ++m.completed;
            return;
        }
        if (requestedDevice != usedDevice) {
            // The CPU finished an update after a partial device failure. Neither
            // route owns that time. Allow a later retry if pressure subsides.
            m.retryAfter = 32;
            return;
        }
        if (m.retryAfter || (m.completed < trials.size() && requestedDevice != trials[m.completed])) return;
        if (m.completed < trials.size()) {
            if (m.completed == 0) m.firstCpuMs = ms;
            if (m.completed >= 2) {
                if (usedDevice) m.gpu[m.gpuCount++] = ms;
                else m.cpu[m.cpuCount++] = ms;
            }
            ++m.completed;
            if (m.cpuCount == 2 && m.gpuCount == 2) {
                // A median of three must fall between the first two samples.
                // Skip the last pair when neither possible third timing can
                // change the winner, keeping the usual review interval.
                const auto [cpuLow, cpuHigh] = std::minmax(m.cpu[0], m.cpu[1]);
                const auto [gpuLow, gpuHigh] = std::minmax(m.gpu[0], m.gpu[1]);
                if (gpuHigh < .85 * cpuLow || gpuLow >= .85 * cpuHigh) {
                    m.preferDevice = gpuHigh < .85 * cpuLow;
                    m.untilReview += unsigned(trials.size()) - m.completed;
                    m.completed = trials.size();
                }
            }
            if (m.cpuCount == 3 && m.gpuCount == 3)
                m.preferDevice = median(m.gpu) < .85 * median(m.cpu);
        } else if (--m.untilReview == 0) {
            // Revisit the choice periodically as the machine's load can change.
            const auto lastUse = m.lastUse;
            m = {};
            m.lastUse = lastUse;
        }
    }
};

}  // namespace oma::core::filters
