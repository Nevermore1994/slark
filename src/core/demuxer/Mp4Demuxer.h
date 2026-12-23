//
// Copyright (c) 2026 Nevermore-. All rights reserved.
//

#pragma once

#include <algorithm>
#include <optional>
#include <ranges>
#include <stack>
#include <vector>

#include "IDemuxer.h"
#include "MediaDefs.h"
#include "Mp4Box.h"

namespace slark {

class TrackContext {
 public:
    bool isCompleted = false;
    TrackType type = TrackType::Unknown;
    CodecId codecId = CodecId::Unknown;
    std::string mediaBoxName;
    std::shared_ptr<BoxMdhd> mdhd;
    std::shared_ptr<Box> stbl;
    std::shared_ptr<BoxStco> stco;
    std::shared_ptr<BoxStsz> stsz;
    std::shared_ptr<BoxStsc> stsc;
    std::shared_ptr<BoxStsd> stsd;
    std::shared_ptr<BoxStts> stts;
    std::shared_ptr<BoxCtts> ctts;
    std::shared_ptr<BoxStss> stss;

    std::shared_ptr<BoxElst> elst;
    int64_t elstMediaTimeOffset = 0;

    uint32_t stszSampleSizeIndex = 0;
    uint32_t stscEntryIndex = 0;
    uint32_t entrySampleIndex = 0;
    uint32_t chunkLogicIndex = 0;
    uint32_t sampleOffset = 0;

    uint32_t sttsEntryIndex = 0;
    uint32_t sttsEntrySampleIndex = 0;

    uint32_t cttsEntryIndex = 0;
    uint32_t cttsEntrySampleIndex = 0;

    int64_t dts = 0;
    int64_t pts = 0;
    uint64_t index = 0;
    uint64_t keyIndex = 0;
    uint16_t naluByteSize = 0;

    bool isFragmented = false;
    std::shared_ptr<BoxTrex> trex;
    uint32_t trackId = 0;

    struct FragSample {
        uint64_t offset{};
        uint32_t size{};
        uint32_t duration{};
        uint32_t flags{};
        int32_t compositionTimeOffset{};
        int64_t dts{};
        int64_t pts{};
        bool isKeyFrame{};
    };

    std::vector<FragSample> fragSamples;
    uint32_t fragSampleIndex = 0;

    struct SidxSegment {
        uint64_t offset{};
        uint64_t duration{};
        uint64_t startTime{};
    };

    std::vector<SidxSegment> sidxSegments;
    // fMP4: total duration accumulated from all fragment samples (in timeScale ticks)
    uint64_t fragmentDurationTicks = 0;
    int32_t rotationDegrees = 0;

 public:
    bool isInRange(Buffer& buffer, uint64_t* outOffset = nullptr) const noexcept;

    void reset() noexcept;

    void seek(uint64_t pos) noexcept;

    void seekToFragment(uint64_t pos) noexcept;

    uint64_t getSeekPos(double time) const noexcept;

    void parseData(Buffer& buffer, std::shared_ptr<FrameInfo> frameInfo, AVFramePtrArray& packets);

    AVFramePtrArray parseH264FrameData(AVFramePtr frame,
                                       DataPtr data,
                                       std::shared_ptr<VideoFrameInfo> frameInfo);

    AVFramePtrArray parseH265FrameData(AVFramePtr frame,
                                       DataPtr data,
                                       std::shared_ptr<VideoFrameInfo> frameInfo);

    void calcIndex() noexcept;

    void init() noexcept;

    void appendFragmentSamples(const BoxRefPtr& moofBox, uint64_t moofOffset) noexcept;

    // Drops known samples that start before the buffered range; returns true if any was dropped
    bool skipStaleSamples(uint64_t bufferStart) noexcept;

 private:
    using NaluClassifier = std::function<std::pair<bool, VideoFrameType>(uint8_t naluType)>;

    AVFramePtrArray parseNaluFrames(AVFramePtr frame,
                                    DataPtr data,
                                    std::shared_ptr<VideoFrameInfo> frameInfo,
                                    const NaluClassifier& classifier);

    void parseVideoFramePayload(AVFramePtr& frame,
                                DataPtr data,
                                std::shared_ptr<VideoFrameInfo> videoInfo,
                                AVFramePtrArray& packets);

    uint32_t findSampleIndexByTime(double targetTime) const noexcept;

    std::optional<std::pair<uint32_t, uint32_t>> findChunkBySampleIndex(
        uint32_t seekSampleIndex) const noexcept;

    void seekToSample(uint32_t targetSampleIndex) noexcept;

    void parseFragmentedData(Buffer& buffer,
                             std::shared_ptr<FrameInfo> frameInfo,
                             AVFramePtrArray& packets);

    void parseNormalData(Buffer& buffer,
                         uint64_t start,
                         std::shared_ptr<FrameInfo> frameInfo,
                         AVFramePtrArray& packets);

    void appendTrafSamples(const BoxRefPtr& trafChild, uint64_t moofOffset) noexcept;

    // Returns the baseDecodeTime for the next trun after processing
    int64_t appendTrunSamples(const std::shared_ptr<BoxTrun>& trunBox,
                              const std::shared_ptr<BoxTfhd>& tfhdBox,
                              uint64_t baseOffset,
                              int64_t baseDecodeTime) noexcept;

    /// Advance the three independent state machines of calcIndex
    void advanceStscState() noexcept;
    void advanceSttsState() noexcept;
    void advanceCttsState() noexcept;
};

class Mp4Demuxer : public IDemuxer {
 public:
    Mp4Demuxer() {
        type_ = DemuxerType::MP4;
    }

    ~Mp4Demuxer() override;

    bool open(std::unique_ptr<Buffer>& buffer) noexcept override;

    void close() noexcept override;

    void flush() noexcept override;

    void seekPos(uint64_t pos) noexcept override;

    DemuxerResult parseData(DataPacket& packet) noexcept override;

    [[nodiscard]] uint64_t getSeekToPos(double time) noexcept override;

    [[nodiscard]] CTime computeTotalDuration() const noexcept override;

    inline static const DemuxerInfo& info() noexcept {
        static DemuxerInfo info = {DemuxerType::MP4, "ftyp",
                                   Reflection::enroll<Mp4Demuxer>("Mp4Demuxer"), 4};
        return info;
    }

    bool probeMoovBox(Buffer& buffer, int64_t& start, uint32_t& size) noexcept;

    /// debug info
    [[nodiscard]] std::string description() const noexcept;

 private:
    bool parseMoovBox(Buffer& buffer, const BoxRefPtr& moovBox) noexcept;

    bool parseMoofBox(Buffer& buffer, const BoxRefPtr& moofBox) noexcept;

    void parseMoofChildren(Buffer& buffer, const BoxRefPtr& moofBox) noexcept;

    // Parses the top-level boxes after the last known one (moof/sidx/mfra) from the buffer;
    // returns true if a moof was appended
    bool parseFragments() noexcept;

    [[nodiscard]] bool hasAllFragments() const noexcept;

    bool initData() noexcept;

    void initAudioTrack(const std::shared_ptr<TrackContext>& track) noexcept;

    void initVideoTrack(const std::shared_ptr<TrackContext>& track) noexcept;
    void initVideoFps(const std::shared_ptr<TrackContext>& track) noexcept;

    bool computeAllTracksCompleted() const noexcept;

    std::shared_ptr<AudioFrameInfo> makeAudioFrameInfo() const noexcept;

    std::shared_ptr<VideoFrameInfo> makeVideoFrameInfo() const noexcept;

    void handleBoxInMoov(const BoxRefPtr& box,
                         std::shared_ptr<BoxMdhd>& mdhdBox,
                         std::stack<BoxRefPtr>& parentBox) noexcept;

    void parseTkhd(const BoxRefPtr& box, Buffer& buffer, uint32_t& trackId) noexcept;

    void attachStsdToTracks(
        uint32_t trackId,
        const std::unordered_map<uint32_t, std::shared_ptr<BoxElst>>& pendingElst) noexcept;

    bool advancePastBox(const BoxRefPtr& box,
                        std::stack<BoxRefPtr>& parentBox,
                        Buffer& buffer,
                        bool& res) noexcept;

    bool recoverFromSkipFailure(std::stack<BoxRefPtr>& parentBox,
                                Buffer& buffer,
                                bool& res) noexcept;

    // When false is returned the caller must abort the open parsing
    bool handleMdatBox(const BoxRefPtr& box, Buffer& buffer, bool res, bool& eof) noexcept;

    void handleSidxBox(const BoxRefPtr& box, Buffer& buffer) noexcept;

    // open()'s box dispatch + skip logic; returns false to terminate the loop
    bool processOpenBox(const BoxRefPtr& box, Buffer& buffer, bool& res, bool& eof) noexcept;

    [[nodiscard]] std::shared_ptr<TrackContext> findEarliestTrack() const noexcept;

    bool advanceStaleTracks() noexcept;

    [[nodiscard]] uint64_t seekPosFragmented(double time, uint64_t fallbackOffset) const noexcept;

    [[nodiscard]] uint64_t seekPosNormal(double time, uint64_t fallbackOffset) const noexcept;

 private:
    BoxRefPtr rootBox_;
    std::unordered_map<CodecId, std::shared_ptr<TrackContext>> tracks_;
    bool isFragmented_ = false;
    std::unordered_map<uint32_t, int32_t> trackRotations_;

    uint64_t nextBoxPos_ = 0;
    uint64_t fragStart_ = 0;
    std::optional<uint64_t> sidxEnd_;
    uint32_t sidxCount_ = 0;
    bool isFragEnd_ = false;
};

namespace detail {

[[nodiscard]] inline uint64_t sidxOffsetFor(
    const std::vector<TrackContext::SidxSegment>& segments,
    uint64_t targetTicks) noexcept {
    const auto it = std::ranges::find_if(segments, [targetTicks](const auto& seg) {
        return seg.startTime + seg.duration > targetTicks;
    });
    if (it == segments.end()) {
        return segments.back().offset;
    }
    // A matched zero offset fell back to the last segment; keep that behavior.
    return it->offset == 0 ? segments.back().offset : it->offset;
}

[[nodiscard]] inline uint64_t fragmentOffsetFor(
    const std::vector<TrackContext::FragSample>& samples,
    int64_t targetTicks,
    TrackType type,
    uint64_t fallback) noexcept {
    const auto it = std::ranges::find_if(samples, [targetTicks, type](const auto& sample) {
        return sample.dts >= targetTicks && (type != TrackType::Video || sample.isKeyFrame);
    });
    return it == samples.end() ? fallback : it->offset;
}

}  // namespace detail

}  // namespace slark
