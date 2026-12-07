#pragma once

#include <array>
#include <optional>
#include <vector>

#include "analyzer/analyzer.h"
#include "preferences/usersettings.h"
#include "util/span.h"

class AnalyzerTrack;
class Track;

namespace mixxx {
namespace audio {

class FramePos;
class SampleRate;

} // namespace audio
} // namespace mixxx

class AnalyzerSilence : public Analyzer {
  public:
    explicit AnalyzerSilence(UserSettingsPointer pConfig);
    ~AnalyzerSilence() override = default;

    bool initialize(const AnalyzerTrack& track,
            mixxx::audio::SampleRate sampleRate,
            mixxx::audio::ChannelCount channelCount,
            SINT frameLength) override;
    bool processSamples(const CSAMPLE* pIn, SINT count) override;
    void storeResults(TrackPointer pTrack) override;
    void cleanup() override;

    static void setupMainAndIntroCue(Track* pTrack,
            mixxx::audio::FramePos firstSoundPosition,
            UserSettings* pConfig);
    static void setupOutroCue(Track* pTrack, mixxx::audio::FramePos lastSoundPosition);

    /// returns the index of the first sample in the buffer that is above -60 dB
    /// or samples.size() if no sample is found
    static SINT findFirstSoundInChunk(std::span<const CSAMPLE> samples);

    /// returns the index of the last sample in the buffer that is above -60 dB
    /// or samples.size() if no sample is found
    static SINT findLastSoundInChunk(std::span<const CSAMPLE> samples);

    /// Returns true if the first sound is found at the given frame using
    /// samples beginning at the track start. An inconclusive result is false.
    static bool verifyFirstSound(std::span<const CSAMPLE> samples,
            mixxx::audio::FramePos firstSoundFrame,
            mixxx::audio::ChannelCount channelCount);

    /// Returns no value when the filtered crossing is not present in the probe.
    static std::optional<bool> verifyFirstSoundFromTrackStart(
            std::span<const CSAMPLE> samples,
            mixxx::audio::FramePos firstSoundFrame,
            mixxx::audio::ChannelCount channelCount);

  private:
    struct FirstSoundChannel {
        CSAMPLE previousMagnitude = 0;
        CSAMPLE previousDecibels = -120.0f;
        std::array<CSAMPLE, 4> history{};
    };

    class FirstSoundDetector {
      public:
        explicit FirstSoundDetector(mixxx::audio::ChannelCount channelCount);
        void process(std::span<const CSAMPLE> samples);
        SINT result() const;
        bool resolved() const { return m_filteredCue >= 0; }

      private:
        mixxx::audio::ChannelCount m_channelCount;
        std::vector<FirstSoundChannel> m_channels;
        SINT m_framesProcessed = 0;
        SINT m_rawCue = -1;
        SINT m_filteredCue = -1;
    };

    UserSettingsPointer m_pConfig;
    mixxx::audio::ChannelCount m_channelCount;
    std::optional<FirstSoundDetector> m_firstSoundDetector;
    SINT m_framesProcessed;
    SINT m_signalStart;
    SINT m_signalEnd;
};
