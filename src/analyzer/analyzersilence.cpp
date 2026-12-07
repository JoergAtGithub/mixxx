#include "analyzer/analyzersilence.h"

#include <algorithm>
#include <cmath>

#include "analyzer/analyzertrack.h"
#include "analyzer/constants.h"
#include "track/track.h"

namespace {

// This threshold must not be changed, because this value is also used to
// verify that the track samples have not changed since the last analysis
constexpr CSAMPLE kSilenceThreshold = 0.001f; // -60 dB
constexpr CSAMPLE kFirstSoundThresholdDb = -60.0f;
constexpr double kFirstSoundCompensationFrames = -0.5;
constexpr double kFilteredCompensationFrames = 0.25;
// TODO: Change the above line to:
//constexpr CSAMPLE kSilenceThreshold = db2ratio(-60.0f);

CSAMPLE sampleDecibels(CSAMPLE sample) {
    return 20.0f * std::log10(std::max(0.000001f, std::abs(sample)));
}

SINT compensatedCrossingFrame(SINT frame, CSAMPLE previous, CSAMPLE current) {
    const double crossing = frame == 0 ? 0.0 :
            static_cast<double>(frame) - 1.0 +
                    (static_cast<double>(kFirstSoundThresholdDb) - previous) /
                            (static_cast<double>(current) - previous);
    return static_cast<SINT>(std::max(0.0, std::round(crossing - kFirstSoundCompensationFrames)));
}

bool shouldAnalyze(TrackPointer pTrack) {
    CuePointer pIntroCue = pTrack->findCueByType(mixxx::CueType::Intro);
    CuePointer pOutroCue = pTrack->findCueByType(mixxx::CueType::Outro);
    CuePointer pN60dBSound = pTrack->findCueByType(mixxx::CueType::N60dBSound);

    if (!pIntroCue || !pOutroCue || !pN60dBSound || pN60dBSound->getLengthFrames() <= 0) {
        return true;
    }
    return false;
}

template<typename Iterator>
Iterator first_sound(Iterator begin, Iterator end) {
    return std::find_if(begin, end, [](const auto elem) {
        return fabs(elem) >= kSilenceThreshold;
    });
}

} // anonymous namespace

AnalyzerSilence::FirstSoundDetector::FirstSoundDetector(
        mixxx::audio::ChannelCount channelCount)
        : m_channelCount(channelCount),
          m_channels(channelCount) {
}

void AnalyzerSilence::FirstSoundDetector::process(std::span<const CSAMPLE> samples) {
    for (size_t sampleIdx = 0; sampleIdx < samples.size() && !resolved();
            sampleIdx += m_channelCount, ++m_framesProcessed) {
        bool filteredFound = false;
        bool invalidFit = false;
        double earliestCrossing = 0.0;
        bool validCrossing = false;
        SINT rawCue = -1;
        for (SINT channel = 0; channel < m_channelCount; ++channel) {
            auto& state = m_channels[channel];
            const CSAMPLE magnitude = std::abs(samples[sampleIdx + channel]);
            const CSAMPLE rawDb = sampleDecibels(magnitude);
            if (m_rawCue < 0 && rawDb >= kFirstSoundThresholdDb) {
                const SINT cue = compensatedCrossingFrame(
                        m_framesProcessed, state.previousDecibels, rawDb);
                rawCue = rawCue < 0 ? cue : std::min(rawCue, cue);
            }
            state.previousDecibels = rawDb;
            if (m_framesProcessed == 0) {
                state.previousMagnitude = magnitude;
            }
            const CSAMPLE filtered = (1.0f / 3.0f) * magnitude +
                    (2.0f / 3.0f) * state.previousMagnitude;
            state.previousMagnitude = magnitude;
            const CSAMPLE db = sampleDecibels(filtered);
            if (m_framesProcessed == 0) {
                state.history.fill(db);
            } else {
                std::move(state.history.begin() + 1, state.history.end(), state.history.begin());
                state.history.back() = db;
            }
            if (db < kFirstSoundThresholdDb) {
                continue;
            }
            filteredFound = true;
            if (m_framesProcessed == 0) {
                earliestCrossing = 0.0;
                validCrossing = true;
                continue;
            }
            double mean = 0.0;
            for (const double point : state.history) {
                mean += point;
            }
            mean /= 4.0;
            double numerator = 0.0;
            for (size_t i = 0; i < state.history.size(); ++i) {
                numerator += (static_cast<double>(i) - 1.5) * (state.history[i] - mean);
            }
            const double slope = numerator / 5.0;
            if (slope <= 0.0) {
                invalidFit = true;
                continue;
            }
            const double crossing = m_framesProcessed - 1.5 +
                    (kFirstSoundThresholdDb - mean) / slope;
            if (crossing < m_framesProcessed - 1.0 || crossing > m_framesProcessed) {
                invalidFit = true;
                continue;
            }
            if (!validCrossing || crossing < earliestCrossing) {
                earliestCrossing = crossing;
            }
            validCrossing = true;
        }
        if (m_rawCue < 0 && rawCue >= 0) {
            m_rawCue = rawCue;
        }
        if (filteredFound) {
            m_filteredCue = invalidFit ? m_rawCue :
                    m_framesProcessed == 0 ? 0 :
                    static_cast<SINT>(std::max(0.0,
                            std::round(earliestCrossing - kFilteredCompensationFrames)));
        }
    }
}

SINT AnalyzerSilence::FirstSoundDetector::result() const {
    return resolved() ? m_filteredCue : m_rawCue;
}

AnalyzerSilence::AnalyzerSilence(UserSettingsPointer pConfig)
        : m_pConfig(pConfig),
          m_framesProcessed(0),
          m_signalStart(-1),
          m_signalEnd(-1) {
}

bool AnalyzerSilence::initialize(const AnalyzerTrack& track,
        mixxx::audio::SampleRate sampleRate,
        mixxx::audio::ChannelCount channelCount,
        SINT frameLength) {
    Q_UNUSED(sampleRate);
    Q_UNUSED(frameLength);

    if (!shouldAnalyze(track.getTrack())) {
        return false;
    }

    m_framesProcessed = 0;
    m_signalStart = -1;
    m_signalEnd = -1;
    m_channelCount = channelCount;
    m_firstSoundDetector.emplace(channelCount);

    return true;
}

// static
SINT AnalyzerSilence::findFirstSoundInChunk(std::span<const CSAMPLE> samples) {
    return std::distance(samples.begin(), first_sound(samples.begin(), samples.end()));
}

// static
SINT AnalyzerSilence::findLastSoundInChunk(std::span<const CSAMPLE> samples) {
    // -1 is required, because the distance from the fist sample index (0) to crend() is 1,
    SINT ret = std::distance(first_sound(samples.rbegin(), samples.rend()), samples.rend()) - 1;
    return ret;
}

// static
bool AnalyzerSilence::verifyFirstSound(
        std::span<const CSAMPLE> samples,
        mixxx::audio::FramePos firstSoundFrame,
        mixxx::audio::ChannelCount channelCount) {
    return verifyFirstSoundFromTrackStart(samples, firstSoundFrame, channelCount).value_or(false);
}

// static
std::optional<bool> AnalyzerSilence::verifyFirstSoundFromTrackStart(
        std::span<const CSAMPLE> samples,
        mixxx::audio::FramePos firstSoundFrame,
        mixxx::audio::ChannelCount channelCount) {
    if (channelCount <= 0 || samples.size() % channelCount != 0 ||
            !firstSoundFrame.isValid()) {
        return false;
    }
    const auto frameCount = samples.size() / channelCount;
    const double targetFrame = firstSoundFrame.toLowerFrameBoundary().value();
    if (targetFrame < 0 || targetFrame > static_cast<double>(frameCount) || frameCount == 0) {
        return false;
    }
    FirstSoundDetector detector(channelCount);
    detector.process(samples);
    if (!detector.resolved()) {
        return std::nullopt;
    }
    return detector.result() == static_cast<SINT>(targetFrame);
}

bool AnalyzerSilence::processSamples(const CSAMPLE* pIn, SINT count) {
    if (m_channelCount <= 0 || count < 0 || count % m_channelCount != 0) {
        return false;
    }
    SINT numFrames = count / m_channelCount;

    std::span<const CSAMPLE> samples = mixxx::spanutil::spanFromPtrLen(pIn, count);
    m_firstSoundDetector->process(samples);
    const SINT lastSoundSample = findLastSoundInChunk(samples);
    if (lastSoundSample >= 0) {
        m_signalEnd = m_framesProcessed + lastSoundSample / m_channelCount + 1;
    }

    m_framesProcessed += numFrames;
    return true;
}

void AnalyzerSilence::cleanup() {
}

void AnalyzerSilence::storeResults(TrackPointer pTrack) {
    m_signalStart = m_firstSoundDetector->result();
    if (m_signalStart < 0) {
        m_signalStart = 0;
    }
    if (m_signalEnd < 0) {
        m_signalEnd = m_framesProcessed;
    }
    if (m_signalStart < m_framesProcessed) {
        m_signalEnd = std::max(m_signalEnd, m_signalStart + 1);
    }

    const auto firstSoundPosition = mixxx::audio::FramePos(m_signalStart);
    const auto lastSoundPosition = mixxx::audio::FramePos(m_signalEnd);

    CuePointer pN60dBSound = pTrack->findCueByType(mixxx::CueType::N60dBSound);
    if (pN60dBSound == nullptr) {
        pN60dBSound = pTrack->createAndAddCue(
                mixxx::CueType::N60dBSound,
                Cue::kNoHotCue,
                firstSoundPosition,
                lastSoundPosition);
    } else {
        // The user has no way to directly edit the N60dBSound cue. If the user
        // has deleted the Intro or Outro Cue, this analysis will be rerun when
        // the track is loaded again. In this case, adjust the N60dBSound Cue's
        // positions. This could be helpful, for example, when the track length
        // is changed in a different program.
        pN60dBSound->setStartAndEndPosition(firstSoundPosition, lastSoundPosition);
    }

    setupMainAndIntroCue(pTrack.get(), firstSoundPosition, m_pConfig.data());
    setupOutroCue(pTrack.get(), lastSoundPosition);
}

// static
void AnalyzerSilence::setupMainAndIntroCue(
        Track* pTrack, mixxx::audio::FramePos firstSoundPosition, UserSettings* pConfig) {
    CuePointer pIntroCue = pTrack->findCueByType(mixxx::CueType::Intro);

    mixxx::audio::FramePos mainCuePosition = pTrack->getMainCuePosition();
    mixxx::audio::FramePos introStartPosition = firstSoundPosition;
    // Before Mixxx 2.3, the default position for the main cue was 0.0. In this
    // case, move the main cue point to the first sound. This case can be
    // distinguished from a user intentionally setting the main cue position
    // to 0.0 at a later time after analysis because in that case the intro cue
    // would have already been created by this analyzer.
    bool upgradingWithMainCueAtDefault =
            (mainCuePosition == mixxx::audio::kStartFramePos &&
                    pIntroCue == nullptr);
    if (!mainCuePosition.isValid() || upgradingWithMainCueAtDefault) {
        pTrack->setMainCuePosition(firstSoundPosition);
        // NOTE: the actual default for this ConfigValue is set in DlgPrefDeck.
    } else if (pConfig->getValue(ConfigKey("[Controls]", "SetIntroStartAtMainCue"), false) &&
            pIntroCue == nullptr) {
        introStartPosition = mainCuePosition;
    }

    if (pIntroCue == nullptr) {
        pIntroCue = pTrack->createAndAddCue(
                mixxx::CueType::Intro,
                Cue::kNoHotCue,
                introStartPosition,
                mixxx::audio::kInvalidFramePos);
    }
}

// static
void AnalyzerSilence::setupOutroCue(Track* pTrack, mixxx::audio::FramePos lastSoundPosition) {
    CuePointer pOutroCue = pTrack->findCueByType(mixxx::CueType::Outro);
    if (pOutroCue == nullptr) {
        pOutroCue = pTrack->createAndAddCue(
                mixxx::CueType::Outro,
                Cue::kNoHotCue,
                mixxx::audio::kInvalidFramePos,
                lastSoundPosition);
    }
}
