//
// Copyright (c) 2026 Nevermore-. All rights reserved.
//
#pragma once

#include <chrono>
#include <optional>
#include <string>

#include "DebugInfo.h"
#include "Error.h"
#include "EngineTypes.h"
#include "Time.hpp"

namespace slark::engine {

class MediaClock;

// Timing policy shared by the audio and video pipelines: a blocked worker retries on this tick,
// and refused input without any decoder progress for longer than the limit fails the pipeline.
inline constexpr std::chrono::milliseconds kPipelineRetryTick{20};
inline constexpr std::chrono::milliseconds kPipelineCodecStallLimit{2000};

class Pipeline {
 public:
    virtual ~Pipeline() = default;

    virtual void flush(SeekEpoch epoch, Time::TimePoint target, SeekMode mode) = 0;

    // Same epoch, new target: keep the data, only change what counts as "before the target".
    virtual void retarget(SeekEpoch epoch, Time::TimePoint target, SeekMode mode) = 0;
    virtual void setClock(MediaClock& clock) = 0;

    // Data keeps flowing while paused so that starting is instant.
    virtual void setPlaying(bool playing) {
        (void)playing;
    }

    virtual void setVolume(float volume) {
        (void)volume;
    }

    // True once a video frame has reached the screen in this session.
    [[nodiscard]] virtual bool presentedFrame() const {
        return false;
    }

    // vsync tick from the render side; only the video pipeline uses it for A/V sync.
    virtual void onVsync(Time::TimePoint clockNow) {
        (void)clockNow;
    }

    // Starvation is separate from ready(): seek readiness ignores a paused pipeline.
    [[nodiscard]] virtual bool starved() const {
        return false;
    }

    [[nodiscard]] virtual bool ready(SeekEpoch epoch, Time::TimePoint target) const = 0;
    [[nodiscard]] virtual bool ended() const = 0;
    [[nodiscard]] virtual std::optional<Error> failure() const = 0;
    [[nodiscard]] virtual ErrorDetail failureDetail() const {
        return {};
    }

    virtual void abort() {}

    [[nodiscard]] virtual bool blocksReady() const {
        return true;
    }

    // One line of gating state for diagnostics (why this pipeline is or is not ready yet).
    [[nodiscard]] virtual std::string debugState() const {
        return {};
    }

    // Diagnostics only: implementations copy values under their own locks.
    [[nodiscard]] virtual DebugInfo debugInfo() const {
        return {};
    }

    // Wall deadline on the scheduler timeline.
    [[nodiscard]] virtual std::optional<Time::TimePoint> nextWakeup() const {
        return std::nullopt;
    }
};

}  // namespace slark::engine
