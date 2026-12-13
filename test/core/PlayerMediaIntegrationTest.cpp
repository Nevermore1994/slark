//
// Copyright (c) 2026 Nevermore-. All rights reserved.
//

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Player.h"
#include "PlayerTypes.h"
#include "VideoInfo.h"

using namespace slark;
using namespace std::chrono_literals;

namespace {

constexpr const char* kMp4File = "Sample.mp4";
constexpr const char* kWavFile = "sample-3s.wav";
constexpr const char* kInvalidFile = "not_exist.mp4";

std::string mediaPath(const char* file) {
    const char* dir = std::getenv("SLARK_TEST_MEDIA_DIR");
    std::string base = (dir != nullptr) ? std::string(dir) : "../../test_sample";
    return base + "/" + file;
}


struct MockVideoRender : public IVideoRender {
    void start() noexcept override {
        running_.store(true, std::memory_order_relaxed);
        thread_ = std::thread([this] {
            while (running_.load(std::memory_order_relaxed)) {
                if (auto func = requestRenderFunc_.load()) {
                    (*func)();
                }
                std::this_thread::sleep_for(8ms);
            }
        });
    }

    void pause() noexcept override {
        pauseCount.fetch_add(1, std::memory_order_relaxed);
        running_.store(false, std::memory_order_relaxed);
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    void notifyVideoInfo(std::shared_ptr<VideoInfo> /*videoInfo*/) noexcept override {}

    void notifyRenderInfo() noexcept override {}

    void renderEnd() noexcept override {}

    void pushFrame(AVFrameRefPtr /*frame*/) noexcept override {
        pushFrameCount_.fetch_add(1, std::memory_order_relaxed);
    }

    ~MockVideoRender() override {
        pause();
    }

    std::atomic<bool> running_{false};
    std::atomic<int32_t> pushFrameCount_{0};
    std::atomic<int32_t> pauseCount{0};
    std::thread thread_;
};

struct RecordingObserver : public IPlayerObserver {
    void notifyPlayerState(std::string_view /*playerId*/, PlayerState state) override {
        std::lock_guard lock(mutex_);
        states_.push_back(state);
    }

    void notifyPlayerEvent(std::string_view /*playerId*/,
                           PlayerEvent event,
                           std::string /*value*/) override {
        std::lock_guard lock(mutex_);
        events_.push_back(event);
    }

    void notifyPlayedTime(std::string_view /*playerId*/, double time) override {
        playedTimeSeen_.store(true, std::memory_order_relaxed);
        lastPlayedTime_.store(time, std::memory_order_relaxed);
    }

    [[nodiscard]] bool hasEvent(PlayerEvent event) const {
        std::lock_guard lock(mutex_);
        return std::find(events_.begin(), events_.end(), event) != events_.end();
    }

    [[nodiscard]] bool hasState(PlayerState state) const {
        std::lock_guard lock(mutex_);
        return std::find(states_.begin(), states_.end(), state) != states_.end();
    }

    [[nodiscard]] size_t eventCount(PlayerEvent event) const {
        std::lock_guard lock(mutex_);
        return static_cast<size_t>(std::count(events_.begin(), events_.end(), event));
    }

    [[nodiscard]] size_t stateCount(PlayerState state) const {
        std::lock_guard lock(mutex_);
        return static_cast<size_t>(std::count(states_.begin(), states_.end(), state));
    }

    mutable std::mutex mutex_;
    std::vector<PlayerState> states_;
    std::vector<PlayerEvent> events_;
    std::atomic<bool> playedTimeSeen_{false};
    std::atomic<double> lastPlayedTime_{0.0};
};


std::unique_ptr<PlayerParams> makeParams(const std::string& path, bool isLoop = false) {
    auto params = std::make_unique<PlayerParams>();
    params->item.path = path;
    params->item.displayStart = 0.0;
    params->item.displayDuration = 0.0;
    params->setting.isLoop = isLoop;
    params->setting.volume = 100.0f;
    return params;
}

bool waitUntil(const std::function<bool()>& cond, std::chrono::milliseconds timeout = 5s) {
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (cond()) {
            return true;
        }
        std::this_thread::sleep_for(10ms);
    }
    return cond();
}

PlayerState prepareAndWait(Player& player) {
    player.prepare();
    waitUntil([&player] {
        auto s = player.state();
        return s != PlayerState::NotInited && s != PlayerState::Initializing;
    });
    // Opening maps to Buffering too, so the state alone cannot tell that the tracks are parsed.
    waitUntil(
        [&player] {
            const auto s = player.state();
            if (s == PlayerState::Error || s == PlayerState::Stop) {
                return true;
            }
            const auto info = player.info();
            return info.hasAudio || info.hasVideo;
        },
        10s);
    return player.state();
}

bool waitForPlayEnd(Player& player,
                    const RecordingObserver& observer,
                    std::chrono::milliseconds timeout = 15s) {
    return waitUntil(
        [&player, &observer] {
            return observer.hasEvent(PlayerEvent::PlayEnd) ||
                   player.state() == PlayerState::Completed;
        },
        timeout);
}

void safeDestroy(Player& player) {
    if (player.state() != PlayerState::NotInited && player.state() != PlayerState::Stop) {
        player.stop();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
}

}  // namespace

class PlayerMediaIntegrationTest : public ::testing::Test {
 protected:
    static void SetUpTestSuite() {
        auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
        auto observer = std::make_shared<RecordingObserver>();
        player->addObserver(observer);
        auto state = prepareAndWait(*player);
        if (state == PlayerState::Error) {
            s_playable_ = false;
            return;
        }
        player->play();
        s_playable_ = waitUntil(
            [observer] {
                return observer->lastPlayedTime_.load() > 0.5;
            },
            10s);
        safeDestroy(*player);
    }

    static bool isPlayable() {
        return s_playable_;
    }

    // A simulator without a video decoder never renders a frame: probe once.
    static bool canDecodeVideo() {
        if (s_videoDecodable_ < 0) {
            auto player = std::make_unique<Player>(makeParams(mediaPath(kMp4File)));
            auto state = prepareAndWait(*player);
            if (state == PlayerState::Error) {
                s_videoDecodable_ = 0;
                return false;
            }
            player->play();
            s_videoDecodable_ = waitUntil(
                                     [&player] {
                                         return player->state() == PlayerState::Playing ||
                                                player->state() == PlayerState::Ready;
                                     },
                                     5s)
                                     ? 1
                                     : 0;
            safeDestroy(*player);
        }
        return s_videoDecodable_ == 1;
    }

    static bool s_playable_;
    static int s_videoDecodable_;
};

bool PlayerMediaIntegrationTest::s_playable_ = true;
int PlayerMediaIntegrationTest::s_videoDecodable_ = -1;


TEST_F(PlayerMediaIntegrationTest, WavTimeRangeUsesRelativeDuration) {
    auto params = makeParams(mediaPath(kWavFile));
    params->item.displayStart = 1.0;
    params->item.displayDuration = 1.0;
    auto player = std::make_unique<Player>(std::move(params));
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }
    EXPECT_NEAR(player->info().duration, 1.0, 0.1);
    EXPECT_NEAR(player->currentPlayedTime(), 0.0, 0.1);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, WavTimeRangeClampsToMediaEnd) {
    auto params = makeParams(mediaPath(kWavFile));
    params->item.displayStart = 2.9;
    params->item.displayDuration = 10.0;
    auto player = std::make_unique<Player>(std::move(params));
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }
    EXPECT_NEAR(player->info().duration, 0.3, 0.1);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, InvalidWavTimeRangeReportsError) {
    auto params = makeParams(mediaPath(kWavFile));
    params->item.displayStart = 3.3;
    params->item.displayDuration = 1.0;
    auto player = std::make_unique<Player>(std::move(params));
    EXPECT_EQ(prepareAndWait(*player), PlayerState::Error);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, WavPrepareSucceeds) {
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }
    auto info = player->info();
    EXPECT_TRUE(info.isValid);
    EXPECT_TRUE(info.hasAudio);
    EXPECT_NEAR(info.duration, 3.0, 0.5);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, Mp4PrepareSucceeds) {
    if (!canDecodeVideo()) {
        GTEST_SKIP() << "current environment cannot decode video, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kMp4File)));
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }
    auto info = player->info();
    EXPECT_TRUE(info.isValid);
    EXPECT_TRUE(info.hasVideo);
    EXPECT_GT(info.duration, 0.0);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, MissingFileReportsError) {
    auto player = std::make_unique<Player>(makeParams(mediaPath(kInvalidFile)));
    auto observer = std::make_shared<RecordingObserver>();
    player->addObserver(observer);
    auto state = prepareAndWait(*player);
    EXPECT_EQ(state, PlayerState::Error);
    EXPECT_TRUE(observer->hasEvent(PlayerEvent::OnError));
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(observer->eventCount(PlayerEvent::OnError), 1u);
    EXPECT_EQ(observer->stateCount(PlayerState::Error), 1u);
    safeDestroy(*player);
}


TEST_F(PlayerMediaIntegrationTest, PipelineReadyKeepsInitialBufferingUntilPlaybackStarts) {
    GTEST_SKIP() << "needs a platform audio sink, which PC builds do not provide";
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto observer = std::make_shared<RecordingObserver>();
    player->addObserver(observer);
    player->prepare();

    ASSERT_TRUE(waitUntil([&observer] { return observer->hasState(PlayerState::Buffering); }))
        << "player should enter buffering while waiting for playback to start";
    std::this_thread::sleep_for(1500ms);

    EXPECT_FALSE(observer->hasState(PlayerState::Ready));
    EXPECT_TRUE(player->state() == PlayerState::Buffering || player->state() == PlayerState::Pause);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, WavPlaysToCompletion) {
    if (!PlayerMediaIntegrationTest::isPlayable()) {
        GTEST_SKIP() << "current environment cannot drive playback clock, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto observer = std::make_shared<RecordingObserver>();
    player->addObserver(observer);
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->play();
    EXPECT_TRUE(waitForPlayEnd(*player, *observer)) << "3s wav should reach PlayEnd";
    EXPECT_TRUE(observer->hasEvent(PlayerEvent::PlayEnd));
    EXPECT_TRUE(player->state() == PlayerState::Completed ||
                observer->hasState(PlayerState::Completed));
    EXPECT_GE(player->currentPlayedTime(), 2.5);
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(observer->eventCount(PlayerEvent::PlayEnd), 1u);
    EXPECT_EQ(observer->stateCount(PlayerState::Completed), 1u);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, Mp4PlaysToCompletion) {
    if (!PlayerMediaIntegrationTest::isPlayable()) {
        GTEST_SKIP() << "current environment cannot drive playback clock, skipping";
    }
    if (!canDecodeVideo()) {
        GTEST_SKIP() << "current environment cannot decode video, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kMp4File)));
    auto observer = std::make_shared<RecordingObserver>();
    auto render = std::make_shared<MockVideoRender>();
    player->addObserver(observer);
    player->setRenderImpl(render);
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->play();
    ASSERT_TRUE(waitUntil([&observer] {
        return observer->hasEvent(PlayerEvent::FirstFrameRendered);
    })) << "mp4 video first frame should render";
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(render->pushFrameCount_.load(std::memory_order_relaxed), 1)
        << "normal playback must pull frames after the initial pushed frame";
    EXPECT_TRUE(waitUntil(
        [&player] {
            return player->currentPlayedTime() > 3.0;
        },
        15s))
        << "mp4 playback should advance";
    EXPECT_TRUE(observer->hasEvent(PlayerEvent::FirstFrameRendered))
        << "mp4 video first frame should render";
    EXPECT_TRUE(waitForPlayEnd(*player, *observer)) << "mp4 should reach PlayEnd";
    EXPECT_EQ(observer->eventCount(PlayerEvent::PlayEnd), 1u);
    EXPECT_EQ(observer->stateCount(PlayerState::Completed), 1u);
    EXPECT_EQ(render->pauseCount.load(std::memory_order_relaxed), 1);
    safeDestroy(*player);
}


TEST_F(PlayerMediaIntegrationTest, WavSeekDuringPlayback) {
    if (!PlayerMediaIntegrationTest::isPlayable()) {
        GTEST_SKIP() << "current environment cannot drive playback clock, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto observer = std::make_shared<RecordingObserver>();
    player->addObserver(observer);
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->play();
    EXPECT_TRUE(waitUntil([&player] {
        return player->state() == PlayerState::Playing;
    }));

    player->seek(1.5, false);
    EXPECT_TRUE(waitUntil([&observer] {
        return observer->hasEvent(PlayerEvent::SeekDone);
    })) << "seek should complete";
    EXPECT_GE(player->currentPlayedTime(), 1.0);
    EXPECT_TRUE(waitForPlayEnd(*player, *observer)) << "playback should finish after seek";
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, NearSeekStillEmitsSeekDone) {
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto observer = std::make_shared<RecordingObserver>();
    player->addObserver(observer);
    if (prepareAndWait(*player) == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->seek(player->currentPlayedTime() + 0.01, false);

    ASSERT_TRUE(waitUntil([&observer] {
        return observer->eventCount(PlayerEvent::SeekDone) == 1;
    })) << "a near-position seek must still complete and emit SeekDone";
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(observer->eventCount(PlayerEvent::SeekDone), 1u);
    EXPECT_NE(player->state(), PlayerState::Buffering);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, AccurateSeekThenDragUsesLatestTarget) {
    if (!PlayerMediaIntegrationTest::isPlayable()) {
        GTEST_SKIP() << "current environment cannot drive playback clock, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto observer = std::make_shared<RecordingObserver>();
    player->addObserver(observer);
    if (prepareAndWait(*player) == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->play();
    ASSERT_TRUE(waitUntil([&player] { return player->state() == PlayerState::Playing; }));
    player->seek(0.8, true);
    player->seek(2.0, false);

    ASSERT_TRUE(waitUntil([&observer] {
        return observer->hasEvent(PlayerEvent::SeekDone);
    })) << "accurate seek followed by drag seek should complete";
    EXPECT_GE(player->currentPlayedTime(), 1.5);
    EXPECT_NE(player->state(), PlayerState::Error);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, WavPauseHaltsProgress) {
    if (!PlayerMediaIntegrationTest::isPlayable()) {
        GTEST_SKIP() << "current environment cannot drive playback clock, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->play();
    EXPECT_TRUE(waitUntil([&player] {
        return player->state() == PlayerState::Playing;
    }));
    std::this_thread::sleep_for(100ms);

    player->pause();
    ASSERT_TRUE(waitUntil([&player] { return player->state() == PlayerState::Pause; }, 5s));
    // The sink drains what was already buffered before the position settles.
    std::this_thread::sleep_for(300ms);
    const auto paused = player->currentPlayedTime();
    std::this_thread::sleep_for(300ms);
    EXPECT_NEAR(player->currentPlayedTime(), paused, 0.02) << "paused playback should not advance";

    player->play();
    EXPECT_TRUE(waitUntil([&player, paused] {
        return player->currentPlayedTime() > paused + 0.2;
    })) << "resume should advance progress";
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, WavLoopRestartsAfterEnd) {
    if (!PlayerMediaIntegrationTest::isPlayable()) {
        GTEST_SKIP() << "current environment cannot drive playback clock, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile), /*isLoop=*/true));
    auto observer = std::make_shared<RecordingObserver>();
    player->addObserver(observer);
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->play();
    EXPECT_TRUE(waitUntil(
        [&observer] {
            return observer->hasEvent(PlayerEvent::PlayEnd);
        },
        15s))
        << "loop playback should emit PlayEnd";
    EXPECT_TRUE(waitUntil([&player] {
        return player->state() == PlayerState::Playing;
    })) << "loop should restart playback";
    safeDestroy(*player);
}


TEST_F(PlayerMediaIntegrationTest, RapidSeekDoesNotCrash) {
    if (!PlayerMediaIntegrationTest::isPlayable()) {
        GTEST_SKIP() << "current environment cannot drive playback clock, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto observer = std::make_shared<RecordingObserver>();
    player->addObserver(observer);
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->play();
    for (int32_t i = 0; i < 8; ++i) {
        player->seek(static_cast<double>(i) * 0.3, false);
    }
    EXPECT_TRUE(waitUntil([&observer] {
        return observer->hasEvent(PlayerEvent::SeekDone);
    })) << "rapid seeks should eventually complete";
    EXPECT_TRUE(waitUntil([&player] {
        return player->currentPlayedTime() >= 1.5;
    })) << "rapid seeks should settle on the latest target";
    EXPECT_NE(player->state(), PlayerState::Error);
    safeDestroy(*player);
}

TEST_F(PlayerMediaIntegrationTest, VolumeAndMuteDuringPlayback) {
    if (!PlayerMediaIntegrationTest::isPlayable()) {
        GTEST_SKIP() << "current environment cannot drive playback clock, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->play();
    player->setVolume(0.0f);
    player->setVolume(50.0f);
    player->setVolume(100.0f);
    player->setMute(true);
    player->setMute(false);
    EXPECT_NE(player->state(), PlayerState::Error);
    safeDestroy(*player);
}


TEST_F(PlayerMediaIntegrationTest, ReceivesProgressEvents) {
    if (!PlayerMediaIntegrationTest::isPlayable()) {
        GTEST_SKIP() << "current environment cannot drive playback clock, skipping";
    }
    auto player = std::make_unique<Player>(makeParams(mediaPath(kWavFile)));
    auto observer = std::make_shared<RecordingObserver>();
    player->addObserver(observer);
    auto state = prepareAndWait(*player);
    if (state == PlayerState::Error) {
        GTEST_SKIP() << "current environment cannot decode media, skipping";
    }

    player->play();
    EXPECT_TRUE(waitForPlayEnd(*player, *observer));
    EXPECT_TRUE(observer->playedTimeSeen_.load()) << "should receive played time updates";
    EXPECT_TRUE(observer->hasEvent(PlayerEvent::UpdateCacheTime) ||
                observer->hasEvent(PlayerEvent::PlayEnd));
    safeDestroy(*player);
}
