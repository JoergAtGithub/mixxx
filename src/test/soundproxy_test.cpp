#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QtDebug>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

#include "analyzer/analyzersilence.h"
#include "analyzer/analyzertrack.h"
#include "sources/audiosourcestereoproxy.h"
#include "sources/soundsourceproxy.h"
#include "test/mixxxtest.h"
#include "test/soundsourceproviderregistration.h"
#include "track/taglib/trackmetadata_file.h"
#include "track/track.h"
#include "track/trackmetadata.h"
#include "util/samplebuffer.h"

namespace {

const SINT kBufferSizes[] = {
        256,
        512,
        768,
        1024,
        1536,
        2048,
        3072,
        4096,
        6144,
        8192,
        12288,
        16384,
        24576,
        32768,
};

const SINT kMaxReadFrameCount = kBufferSizes[sizeof(kBufferSizes) / sizeof(kBufferSizes[0]) - 1];

const CSAMPLE kMaxDecodingError = 0.01f;

class FirstSoundFilterComparison {
  public:
    explicit FirstSoundFilterComparison(SINT channelCount,
            std::vector<CSAMPLE> weights = {0.5f, 0.5f})
            : m_channelCount(channelCount),
              m_weights(std::move(weights)),
              m_previousSamples(channelCount * (m_weights.size() - 1), 0),
              m_samplesProcessed(0),
              m_originalSample(-1),
              m_filteredSample(-1) {
    }

    void process(std::span<const CSAMPLE> samples) {
        ASSERT_GT(m_channelCount, 0);
        ASSERT_FALSE(m_weights.empty());
        ASSERT_EQ(samples.size() % m_channelCount, 0);

        if (m_originalSample >= 0 && m_filteredSample >= 0) {
            return;
        }

        if (m_originalSample < 0) {
            const SINT sample = AnalyzerSilence::findFirstSoundInChunk(samples);
            if (sample < static_cast<SINT>(samples.size())) {
                m_originalSample = m_samplesProcessed + sample;
            }
        }

        std::vector<CSAMPLE> filteredSamples(samples.size());
        for (size_t sample = 0; sample < samples.size(); ++sample) {
            const size_t channel = sample % m_channelCount;
            CSAMPLE filtered = m_weights[0] * samples[sample];
            for (size_t tap = 1; tap < m_weights.size(); ++tap) {
                filtered += m_weights[tap] * m_previousSamples[(tap - 1) * m_channelCount + channel];
            }
            for (size_t tap = m_weights.size() - 1; tap > 1; --tap) {
                m_previousSamples[(tap - 1) * m_channelCount + channel] =
                        m_previousSamples[(tap - 2) * m_channelCount + channel];
            }
            if (m_weights.size() > 1) {
                m_previousSamples[channel] = samples[sample];
            }
            filteredSamples[sample] = filtered;
        }
        if (m_filteredSample < 0) {
            const SINT sample = AnalyzerSilence::findFirstSoundInChunk(filteredSamples);
            if (sample < static_cast<SINT>(filteredSamples.size())) {
                m_filteredSample = m_samplesProcessed + sample;
            }
        }
        m_samplesProcessed += static_cast<SINT>(samples.size());
    }

    SINT originalSample() const {
        return m_originalSample;
    }

    SINT filteredSample() const {
        return m_filteredSample;
    }

  private:
    size_t m_channelCount;
    std::vector<CSAMPLE> m_weights;
    std::vector<CSAMPLE> m_previousSamples;
    SINT m_samplesProcessed;
    SINT m_originalSample;
    SINT m_filteredSample;
};

struct FirstSoundFilterCandidate {
    const char* name;
    std::vector<CSAMPLE> weights;
    bool decibels = false;
};

const std::vector<FirstSoundFilterCandidate> kFirstSoundFilterCandidates{
        {"1/8,7/8", {1.f / 8, 7.f / 8}},
        {"1/4,3/4", {1.f / 4, 3.f / 4}},
        {"1/3,2/3", {1.f / 3, 2.f / 3}},
        {"1/2,1/2", {1.f / 2, 1.f / 2}},
        {"2/3,1/3", {2.f / 3, 1.f / 3}},
        {"3/4,1/4", {3.f / 4, 1.f / 4}},
        {"7/8,1/8", {7.f / 8, 1.f / 8}},
        {"0.5,0.3,0.2", {0.5f, 0.3f, 0.2f}},
        {"0.2,0.3,0.5", {0.2f, 0.3f, 0.5f}},
        {"0.6,0.3,0.1", {0.6f, 0.3f, 0.1f}},
        {"0.1,0.3,0.6", {0.1f, 0.3f, 0.6f}},
        {"0.7,0.2,0.1", {0.7f, 0.2f, 0.1f}},
        {"0.1,0.2,0.7", {0.1f, 0.2f, 0.7f}},
        {"0.25,0.5,0.25", {0.25f, 0.5f, 0.25f}},
};

const std::vector<FirstSoundFilterCandidate> kMagnitudeFilterCandidates{
        {"raw", {1.0f}},
        {"2:25/75", {0.25f, 0.75f}},
        {"2:50/50", {0.5f, 0.5f}},
        {"2:75/25", {0.75f, 0.25f}},
        {"2:90/10", {0.9f, 0.1f}},
        {"3:equal", {1.f / 3, 1.f / 3, 1.f / 3}},
        {"3:25/50/25", {0.25f, 0.5f, 0.25f}},
        {"3:50/30/20", {0.5f, 0.3f, 0.2f}},
        {"3:60/30/10", {0.6f, 0.3f, 0.1f}},
        {"3:70/20/10", {0.7f, 0.2f, 0.1f}},
        {"4:equal", {0.25f, 0.25f, 0.25f, 0.25f}},
        {"4:40/30/20/10", {0.4f, 0.3f, 0.2f, 0.1f}},
        {"4:10/20/30/40", {0.1f, 0.2f, 0.3f, 0.4f}},
        {"dB:raw floor -120", {1.0f}, true},
        {"dB:25/75 floor -120", {0.25f, 0.75f}, true},
        {"dB:50/50 floor -120", {0.5f, 0.5f}, true},
        {"dB:75/25 floor -120", {0.75f, 0.25f}, true},
        {"dB:90/10 floor -120", {0.9f, 0.1f}, true},
        {"dB:3 equal floor -120", {1.f / 3, 1.f / 3, 1.f / 3}, true},
        {"dB:25/50/25 floor -120", {0.25f, 0.5f, 0.25f}, true},
        {"dB:50/30/20 floor -120", {0.5f, 0.3f, 0.2f}, true},
        {"dB:60/30/10 floor -120", {0.6f, 0.3f, 0.1f}, true},
        {"dB:70/20/10 floor -120", {0.7f, 0.2f, 0.1f}, true},
        {"dB:4 equal floor -120", {0.25f, 0.25f, 0.25f, 0.25f}, true},
        {"dB:40/30/20/10 floor -120", {0.4f, 0.3f, 0.2f, 0.1f}, true},
        {"dB:10/20/30/40 floor -120", {0.1f, 0.2f, 0.3f, 0.4f}, true},
};

struct TwoFrameMagnitudeWeights {
    const char* name;
    CSAMPLE current;
    CSAMPLE previous;
};

constexpr TwoFrameMagnitudeWeights kRegressionFilterWeights[]{
        {"1/8,7/8", 1.f / 8, 7.f / 8},
        {"1/4,3/4", 1.f / 4, 3.f / 4},
        {"1/3,2/3", 1.f / 3, 2.f / 3},
        {"1/2,1/2", 1.f / 2, 1.f / 2},
        {"2/3,1/3", 2.f / 3, 1.f / 3},
        {"3/4,1/4", 3.f / 4, 1.f / 4},
        {"7/8,1/8", 7.f / 8, 1.f / 8},
        {"9/10,1/10", 0.9f, 0.1f},
};

class MagnitudeFilterComparison {
  public:
    MagnitudeFilterComparison(SINT channelCount, const std::vector<CSAMPLE>& weights,
            bool decibels = false)
            : m_channelCount(channelCount),
              m_weights(weights),
              m_decibels(decibels),
              m_history(channelCount * (weights.size() - 1), decibels ? -120.0f : 0.0f),
              m_previousFiltered(channelCount, decibels ? -120.0f : 0.0f) {
    }

    void process(std::span<const CSAMPLE> samples) {
        if (m_crossing >= 0.0) {
            return;
        }
        const CSAMPLE threshold = m_decibels ? -60.0f : 0.001f;
        for (size_t sampleIdx = 0; sampleIdx < samples.size(); sampleIdx += m_channelCount) {
            const SINT frame = m_framesProcessed + static_cast<SINT>(sampleIdx / m_channelCount);
            double earliest = -1.0;
            for (SINT channel = 0; channel < m_channelCount; ++channel) {
                const CSAMPLE magnitude = std::abs(samples[sampleIdx + channel]);
                const CSAMPLE filterInput = m_decibels
                        ? 20.0f * std::log10(std::max(0.000001f, magnitude))
                        : magnitude;
                CSAMPLE filtered = m_weights[0] * filterInput;
                for (size_t tap = 1; tap < m_weights.size(); ++tap) {
                    filtered += m_weights[tap] * m_history[(tap - 1) * m_channelCount + channel];
                }
                if (filtered >= threshold) {
                    const double fraction = (static_cast<double>(threshold) - m_previousFiltered[channel]) /
                            (static_cast<double>(filtered) - m_previousFiltered[channel]);
                    const double crossing = frame == 0 ? 0.0 : frame - 1.0 + fraction;
                    earliest = earliest < 0.0 ? crossing : std::min(earliest, crossing);
                }
                for (size_t tap = m_weights.size() - 1; tap > 1; --tap) {
                    m_history[(tap - 1) * m_channelCount + channel] =
                            m_history[(tap - 2) * m_channelCount + channel];
                }
                if (m_weights.size() > 1) {
                    m_history[channel] = filterInput;
                }
                m_previousFiltered[channel] = filtered;
            }
            if (earliest >= 0.0) {
                m_crossing = earliest;
                return;
            }
        }
        m_framesProcessed += static_cast<SINT>(samples.size() / m_channelCount);
    }

    double crossing() const {
        return m_crossing;
    }

  private:
    SINT m_channelCount;
    std::vector<CSAMPLE> m_weights;
    bool m_decibels;
    std::vector<CSAMPLE> m_history;
    std::vector<CSAMPLE> m_previousFiltered;
    SINT m_framesProcessed = 0;
    double m_crossing = -1.0;
};

class DbRegressionComparison {
  public:
    enum class Status { Pending, Valid, InsufficientHistory, NonpositiveSlope };

    DbRegressionComparison(SINT channelCount, size_t window,
            CSAMPLE currentWeight = 1.0f, CSAMPLE previousWeight = 0.0f)
            : m_channelCount(channelCount),
              m_window(window),
              m_history(channelCount),
              m_currentWeight(currentWeight),
              m_previousWeight(previousWeight),
              m_previousMagnitude(channelCount, 0.0f) {
    }

    void process(std::span<const CSAMPLE> samples) {
        if (m_status != Status::Pending) {
            return;
        }
        for (size_t sampleIdx = 0; sampleIdx < samples.size(); sampleIdx += m_channelCount) {
            const SINT frame = m_framesProcessed + static_cast<SINT>(sampleIdx / m_channelCount);
            bool found = false;
            bool invalid = false;
            double earliest = 0.0;
            for (SINT channel = 0; channel < m_channelCount; ++channel) {
                const CSAMPLE magnitude = std::abs(samples[sampleIdx + channel]);
                if (frame == 0 && m_previousWeight != 0.0f) {
                    m_previousMagnitude[channel] = magnitude;
                }
                const CSAMPLE input = m_currentWeight * magnitude +
                        m_previousWeight * m_previousMagnitude[channel];
                m_previousMagnitude[channel] = magnitude;
                const CSAMPLE value = 20.0f * std::log10(
                        std::max(0.000001f, input));
                auto& history = m_history[channel];
                if (frame == 0 && m_previousWeight != 0.0f) {
                    history.assign(2, value);
                }
                history.push_back(value);
                if (history.size() > m_window) {
                    history.erase(history.begin());
                }
                if (value < -60.0f) {
                    continue;
                }
                found = true;
                if (frame == 0 && m_previousWeight != 0.0f) {
                    earliest = 0.0;
                    m_status = Status::Valid;
                    continue;
                }
                if (history.size() < m_window) {
                    m_status = Status::InsufficientHistory;
                    invalid = true;
                    continue;
                }
                double mean = 0.0;
                for (const double point : history) {
                    mean += point;
                }
                mean /= m_window;
                const double midpoint = (m_window - 1) / 2.0;
                double numerator = 0.0;
                double denominator = 0.0;
                for (size_t i = 0; i < m_window; ++i) {
                    const double x = static_cast<double>(i) - midpoint;
                    numerator += x * (history[i] - mean);
                    denominator += x * x;
                }
                const double slope = numerator / denominator;
                if (slope <= 0.0) {
                    m_status = Status::NonpositiveSlope;
                    invalid = true;
                    continue;
                }
                const double crossing = frame - static_cast<double>(m_window - 1) +
                        midpoint + (-60.0 - mean) / slope;
                if (m_status != Status::Valid || crossing < earliest) {
                    earliest = crossing;
                }
                if (!invalid) {
                    m_status = Status::Valid;
                }
            }
            if (found) {
                m_rawFrame = frame;
                if (!invalid) {
                    m_crossing = earliest;
                }
                return;
            }
        }
        m_framesProcessed += static_cast<SINT>(samples.size() / m_channelCount);
    }

    Status status() const { return m_status; }
    SINT rawFrame() const { return m_rawFrame; }
    double crossing() const { return m_crossing; }

  private:
    SINT m_channelCount;
    size_t m_window;
    std::vector<std::vector<CSAMPLE>> m_history;
    CSAMPLE m_currentWeight;
    CSAMPLE m_previousWeight;
    std::vector<CSAMPLE> m_previousMagnitude;
    SINT m_framesProcessed = 0;
    SINT m_rawFrame = -1;
    double m_crossing = 0.0;
    Status m_status = Status::Pending;
};

std::vector<std::string> supportedFileNameSuffixes() {
    const std::vector<std::string> availableFileNameSuffixes = {
            ".aiff",
            "-alac.caf",
            ".flac",
            // Files encoded with iTunes 12.3.0 caused issues when
            // decoding with FFMpeg 3.x, because their start_time
            // was not correctly handled. The actual FFmpeg version
            // that fixed this bug is unknown.
            "-itunes-12.3.0-aac.m4a",
#ifndef __WINDOWS__
            // These tests always fail on Windows11/Windows Server 2022,
            // due to a bug in the MediaFoundation AAC decoder shipped with Windows.
            // See https://bugs.mixxx.org/issues/11094
            "-itunes-12.7.0-aac.m4a",
            "-ffmpeg-aac.m4a",
#endif
#if defined(__FFMPEG__) || defined(__COREAUDIO__)
            "-itunes-12.7.0-alac.m4a",
#endif
            "-png.mp3",
            "-vbr.mp3",
#ifdef __STEM__
            ".stem.mp4",
            ".stem.m4a",
#endif
            ".ogg",
            ".opus",
            ".wav",
            ".wma",
            ".wv",
    };

    // Parameter generators run in InitGoogleTest(), after static initialization.
    // Register providers here so discovery also excludes unsupported formats.
    struct ProviderRegistration : SoundSourceProviderRegistration {};
    const ProviderRegistration registration;
    std::vector<std::string> supportedFileNameSuffixes;
    for (const auto& suffix : availableFileNameSuffixes) {
        const auto fileNameSuffix = QString::fromStdString(suffix);
        // Check the whole file name, including compound suffixes like .stem.mp4.
        if (SoundSourceProxy::isFileNameSupported(fileNameSuffix)) {
            supportedFileNameSuffixes.push_back(suffix);
        } else {
            qInfo() << "Ignoring unsupported file type" << fileNameSuffix;
        }
    }
    return supportedFileNameSuffixes;
}

} // anonymous namespace

TEST(DbRegressionComparisonTest, FitsStraightLineAcrossChunksAndChannels) {
    DbRegressionComparison whole(2, 3);
    DbRegressionComparison split(2, 3);
    const std::vector<CSAMPLE> samples{
            0.00001f, 0.000001f, 0.0001f, 0.0001f, 0.001f, 0.01f};
    whole.process(samples);
    split.process(std::span<const CSAMPLE>(samples).first(4));
    split.process(std::span<const CSAMPLE>(samples).subspan(4));
    ASSERT_EQ(DbRegressionComparison::Status::Valid, whole.status());
    EXPECT_EQ(whole.status(), split.status());
    EXPECT_EQ(2, whole.rawFrame());
    EXPECT_DOUBLE_EQ(whole.crossing(), split.crossing());
    EXPECT_NEAR(1.5, whole.crossing(), 1e-6);
}

TEST(DbRegressionComparisonTest, ReportsInsufficientHistoryAtStart) {
    DbRegressionComparison comparison(1, 3);
    const std::vector<CSAMPLE> samples{0.01f};
    comparison.process(samples);
    EXPECT_EQ(DbRegressionComparison::Status::InsufficientHistory, comparison.status());
    EXPECT_EQ(0, comparison.rawFrame());
}

TEST(DbRegressionComparisonTest, ReportsNonpositiveSlope) {
    DbRegressionComparison comparison(1, 4);
    const std::vector<CSAMPLE> samples{0.00089125094f, 0.00089125094f, 0.0f, 0.00112201845f};
    comparison.process(samples);
    EXPECT_EQ(DbRegressionComparison::Status::NonpositiveSlope, comparison.status());
    EXPECT_EQ(3, comparison.rawFrame());
}

TEST(DbRegressionComparisonTest, SilenceRemainsPending) {
    DbRegressionComparison comparison(1, 3);
    const std::vector<CSAMPLE> samples{0.0f, 0.0000001f, -0.000001f};
    comparison.process(samples);
    EXPECT_EQ(DbRegressionComparison::Status::Pending, comparison.status());
}

TEST(DbRegressionComparisonTest, ExtrapolationIsNotClamped) {
    DbRegressionComparison comparison(1, 8);
    const std::vector<CSAMPLE> samples{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.01f};
    comparison.process(samples);
    ASSERT_EQ(DbRegressionComparison::Status::Valid, comparison.status());
    EXPECT_GT(comparison.crossing(), comparison.rawFrame());
}

TEST(DbRegressionComparisonTest, FitsFourFilteredDbValuesAcrossChunksAndChannels) {
    DbRegressionComparison whole(2, 4, 0.5f, 0.5f);
    DbRegressionComparison split(2, 4, 0.5f, 0.5f);
    std::vector<CSAMPLE> samples;
    CSAMPLE previous = 0.0f;
    for (const double db : {-72.0, -68.0, -64.0, -58.0}) {
        const CSAMPLE filtered = static_cast<CSAMPLE>(std::pow(10.0, db / 20.0));
        const CSAMPLE magnitude = samples.empty() ? filtered : 2.0f * filtered - previous;
        samples.push_back(magnitude);
        samples.push_back(0.0f);
        previous = magnitude;
    }
    whole.process(samples);
    split.process(std::span<const CSAMPLE>(samples).first(4));
    split.process(std::span<const CSAMPLE>(samples).subspan(4));
    ASSERT_EQ(DbRegressionComparison::Status::Valid, whole.status());
    EXPECT_EQ(3, whole.rawFrame());
    EXPECT_EQ(whole.status(), split.status());
    EXPECT_EQ(whole.rawFrame(), split.rawFrame());
    EXPECT_DOUBLE_EQ(whole.crossing(), split.crossing());
    EXPECT_NEAR(1.5 + 5.5 / 4.6, whole.crossing(), 1e-5);
}

TEST(DbRegressionComparisonTest, FilteredTriggerRejectsRawTransient) {
    DbRegressionComparison comparison(1, 4, 0.5f, 0.5f);
    const std::vector<CSAMPLE> samples{0.00099f, 0.001005f, 0.00099f, 0.0011f};
    comparison.process(samples);
    EXPECT_EQ(DbRegressionComparison::Status::Valid, comparison.status());
    EXPECT_EQ(3, comparison.rawFrame());
}

TEST(DbRegressionComparisonTest, WeightedFilterUsesCurrentAndPreviousMagnitudes) {
    const std::vector<CSAMPLE> samples{0.0001f, 0.0002f, 0.0004f, -0.0012f, 0.0012f};
    DbRegressionComparison currentHeavy(1, 4, 0.75f, 0.25f);
    DbRegressionComparison previousHeavy(1, 4, 0.25f, 0.75f);
    currentHeavy.process(samples);
    previousHeavy.process(samples);
    ASSERT_EQ(DbRegressionComparison::Status::Valid, currentHeavy.status());
    ASSERT_EQ(DbRegressionComparison::Status::Valid, previousHeavy.status());
    EXPECT_EQ(3, currentHeavy.rawFrame());
    EXPECT_EQ(4, previousHeavy.rawFrame());
}

TEST(DbRegressionComparisonTest, AllWeightedFiltersAreChunkInvariant) {
    const std::vector<CSAMPLE> samples{0.0001f, 0.0f, 0.0002f, 0.0f,
            0.0004f, 0.0f, -0.0012f, 0.0f, 0.0012f, 0.0f};
    for (const auto& weights : kRegressionFilterWeights) {
        SCOPED_TRACE(weights.name);
        DbRegressionComparison whole(2, 4, weights.current, weights.previous);
        DbRegressionComparison split(2, 4, weights.current, weights.previous);
        whole.process(samples);
        for (size_t i = 0; i < samples.size(); i += 2) {
            split.process(std::span<const CSAMPLE>(samples).subspan(i, 2));
        }
        ASSERT_EQ(DbRegressionComparison::Status::Valid, whole.status());
        EXPECT_EQ(whole.status(), split.status());
        EXPECT_EQ(whole.rawFrame(), split.rawFrame());
        EXPECT_DOUBLE_EQ(whole.crossing(), split.crossing());
    }
}

TEST(DbRegressionComparisonTest, FilteredFrameZeroCrossingUsesPrimedMagnitude) {
    const std::vector<CSAMPLE> samples{0.0001f, -0.0012f, 0.0f, 0.0f};
    for (const auto& weights : kRegressionFilterWeights) {
        SCOPED_TRACE(weights.name);
        DbRegressionComparison whole(2, 4, weights.current, weights.previous);
        DbRegressionComparison split(2, 4, weights.current, weights.previous);
        whole.process(samples);
        split.process(std::span<const CSAMPLE>());
        split.process(std::span<const CSAMPLE>(samples).first(2));
        split.process(std::span<const CSAMPLE>(samples).subspan(2));
        ASSERT_EQ(DbRegressionComparison::Status::Valid, whole.status());
        EXPECT_EQ(0, whole.rawFrame());
        EXPECT_DOUBLE_EQ(0.0, whole.crossing());
        EXPECT_EQ(whole.status(), split.status());
        EXPECT_EQ(whole.rawFrame(), split.rawFrame());
        EXPECT_DOUBLE_EQ(whole.crossing(), split.crossing());
    }
}

TEST(DbRegressionComparisonTest, FilteredEarlyCrossingsUseFrameZeroHistory) {
    for (const size_t crossingFrame : {1u, 2u}) {
        SCOPED_TRACE(crossingFrame);
        const std::vector<CSAMPLE> samples = crossingFrame == 1
                ? std::vector<CSAMPLE>{0.0001f, 0.003f}
                : std::vector<CSAMPLE>{0.0001f, 0.0002f, 0.003f};
        DbRegressionComparison whole(1, 4, 1.f / 3, 2.f / 3);
        DbRegressionComparison split(1, 4, 1.f / 3, 2.f / 3);
        whole.process(samples);
        split.process(std::span<const CSAMPLE>());
        for (size_t i = 0; i < samples.size(); ++i) {
            split.process(std::span<const CSAMPLE>(samples).subspan(i, 1));
        }
        ASSERT_EQ(DbRegressionComparison::Status::Valid, whole.status());
        EXPECT_EQ(crossingFrame, whole.rawFrame());
        EXPECT_EQ(whole.status(), split.status());
        EXPECT_EQ(whole.rawFrame(), split.rawFrame());
        EXPECT_DOUBLE_EQ(whole.crossing(), split.crossing());
        const double a = 20.0 * std::log10(0.0001);
        const double b = crossingFrame == 1 ? a : 20.0 * std::log10(0.0002 / 3.0 + 0.0002 / 3.0);
        const double c = 20.0 * std::log10((0.003 + 2.0 * (crossingFrame == 1 ? 0.0001 : 0.0002)) / 3.0);
        const double mean = (2.0 * a + b + c) / 4.0;
        const double slope = (-1.5 * a - 0.5 * a + 0.5 * b + 1.5 * c) / 5.0;
        EXPECT_NEAR(static_cast<double>(crossingFrame) - 1.5 + (-60.0 - mean) / slope,
                whole.crossing(), 1e-5);
    }
}

TEST(DbRegressionComparisonTest, FilteredPrimingIsPerChannel) {
    const std::vector<CSAMPLE> stereo{0.00001f, 0.0008f, 0.00001f, 0.0015f};
    const std::vector<CSAMPLE> mono{0.0008f, 0.0015f};
    DbRegressionComparison channels(2, 4, 1.f / 3, 2.f / 3);
    DbRegressionComparison reference(1, 4, 1.f / 3, 2.f / 3);
    channels.process(stereo);
    reference.process(mono);
    ASSERT_EQ(DbRegressionComparison::Status::Valid, channels.status());
    EXPECT_EQ(1, channels.rawFrame());
    EXPECT_EQ(reference.status(), channels.status());
    EXPECT_DOUBLE_EQ(reference.crossing(), channels.crossing());
}

TEST(DbRegressionComparisonTest, FilteredTriggerReportsNonpositiveSlope) {
    DbRegressionComparison comparison(1, 4, 0.5f, 0.5f);
    const std::vector<CSAMPLE> samples{0.0009f, 0.0f, 0.0f, 0.0022f};
    comparison.process(samples);
    EXPECT_EQ(DbRegressionComparison::Status::NonpositiveSlope, comparison.status());
    EXPECT_EQ(3, comparison.rawFrame());
}

TEST(DbRegressionComparisonTest, ProductionFallbackInputsExerciseBothInvalidFits) {
    DbRegressionComparison outside(1, 4, 1.f / 3, 2.f / 3);
    const std::vector<CSAMPLE> outsideSamples{0.00049816f, 0.00104572f,
            0.00044894f, 0.00078194f, 0.00126604f, 0.00014137f,
            0.00008625f, 0.00032042f, 0.00306065f};
    outside.process(outsideSamples);
    ASSERT_EQ(DbRegressionComparison::Status::Valid, outside.status());
    EXPECT_EQ(8, outside.rawFrame());
    EXPECT_GT(outside.crossing(), outside.rawFrame());

    DbRegressionComparison nonpositive(1, 4, 1.f / 3, 2.f / 3);
    const std::vector<CSAMPLE> nonpositiveSamples{0.00018722f, 0.00095139f,
            0.00060596f, 0.00099160f, 0.00076260f, 0.00066024f,
            0.00132676f, 0.00021656f, 0.00058433f, 0.00223010f};
    nonpositive.process(nonpositiveSamples);
    EXPECT_EQ(DbRegressionComparison::Status::NonpositiveSlope, nonpositive.status());
    EXPECT_EQ(9, nonpositive.rawFrame());
}

TEST(DbFilterComparisonTest, SilenceAndFlooredSamplesDoNotCross) {
    MagnitudeFilterComparison comparison(1, {0.5f, 0.5f}, true);
    const std::vector<CSAMPLE> samples{0.0f, 0.0000001f, -0.000001f, 0.0f};
    comparison.process(samples);
    EXPECT_EQ(-1.0, comparison.crossing());
}

TEST(DbFilterComparisonTest, InterpolatesAcrossChunksAndChannels) {
    MagnitudeFilterComparison whole(2, {0.5f, 0.5f}, true);
    MagnitudeFilterComparison split(2, {0.5f, 0.5f}, true);
    const std::vector<CSAMPLE> samples{0.0f, 0.0f, 0.01f, -0.1f, 0.01f, 0.01f};
    whole.process(samples);
    split.process(std::span<const CSAMPLE>(samples).first(2));
    split.process(std::span<const CSAMPLE>(samples).subspan(2));
    EXPECT_DOUBLE_EQ(whole.crossing(), split.crossing());
    EXPECT_NEAR(1.25, whole.crossing(), 1e-6);
}

TEST(DbFilterComparisonTest, InterpolatesFractionalDbCrossing) {
    MagnitudeFilterComparison comparison(1, {0.5f, 0.5f}, true);
    const std::vector<CSAMPLE> samples{0.00001f, 0.01f, 0.01f};
    comparison.process(samples);
    EXPECT_NEAR(4.0 / 3.0, comparison.crossing(), 1e-6);
}

TEST(FirstSoundFilterComparisonTest, Silence) {
    const std::vector<CSAMPLE> samples(8, 0);
    FirstSoundFilterComparison comparison(2);
    comparison.process(samples);
    EXPECT_EQ(-1, comparison.originalSample());
    EXPECT_EQ(-1, comparison.filteredSample());
}

TEST(FirstSoundFilterComparisonTest, FirstFrameUsesZeroHistory) {
    for (const CSAMPLE sample : {0.002f, -0.002f}) {
        FirstSoundFilterComparison comparison(1);
        const std::vector<CSAMPLE> samples{sample};
        comparison.process(samples);
        EXPECT_EQ(0, comparison.originalSample());
        EXPECT_EQ(0, comparison.filteredSample());
    }
}

TEST(FirstSoundFilterComparisonTest, ThresholdBoundary) {
    const std::vector<CSAMPLE> samples{0.000999f, 0, 0.001f, 0, 0.002f};
    FirstSoundFilterComparison comparison(1);
    comparison.process(samples);
    EXPECT_EQ(2, comparison.originalSample());
    EXPECT_EQ(4, comparison.filteredSample());
}

TEST(FirstSoundFilterComparisonTest, PreservesHistoryAcrossChunks) {
    const std::vector<CSAMPLE> samples{0.0018f, 0.0004f, 0};
    FirstSoundFilterComparison whole(1);
    FirstSoundFilterComparison split(1);
    whole.process(samples);
    split.process(std::span<const CSAMPLE>(samples).first(1));
    split.process(std::span<const CSAMPLE>(samples).subspan(1));
    EXPECT_EQ(0, whole.originalSample());
    EXPECT_EQ(1, whole.filteredSample());
    EXPECT_EQ(whole.originalSample(), split.originalSample());
    EXPECT_EQ(whole.filteredSample(), split.filteredSample());
}

TEST(FirstSoundFilterComparisonTest, FiltersChannelsIndependently) {
    const std::vector<CSAMPLE> samples{0.0001f, 0.0018f, 0.0001f, 0.0018f};
    FirstSoundFilterComparison comparison(2);
    comparison.process(samples);
    EXPECT_EQ(1, comparison.originalSample());
    EXPECT_EQ(3, comparison.filteredSample());
}

TEST(FirstSoundFilterComparisonTest, SuppressesShortTransient) {
    const std::vector<CSAMPLE> samples{0, 0.0015f, 0, 0.0022f, 0};
    FirstSoundFilterComparison comparison(1);
    comparison.process(samples);
    EXPECT_EQ(1, comparison.originalSample());
    EXPECT_EQ(3, comparison.filteredSample());
}

TEST(FirstSoundFilterComparisonTest, OppositePolarityCanCancel) {
    const std::vector<CSAMPLE> samples{0.0018f, -0.0018f, 0.0018f, -0.0018f};
    FirstSoundFilterComparison comparison(1);
    comparison.process(samples);
    EXPECT_EQ(0, comparison.originalSample());
    EXPECT_EQ(-1, comparison.filteredSample());
}

TEST(FirstSoundFilterComparisonTest, WeightsStartWithCurrentFrame) {
    const std::vector<CSAMPLE> samples{0.002f, 0, 0};
    FirstSoundFilterComparison currentHeavy(1, {0.7f, 0.2f, 0.1f});
    FirstSoundFilterComparison oldestHeavy(1, {0.1f, 0.2f, 0.7f});
    currentHeavy.process(samples);
    oldestHeavy.process(samples);
    EXPECT_EQ(0, currentHeavy.filteredSample());
    EXPECT_EQ(2, oldestHeavy.filteredSample());
}

TEST(FirstSoundFilterComparisonTest, ThreeTapHistoryAcrossChunksAndChannels) {
    const std::vector<CSAMPLE> samples{0.002f, 0, 0, 0, 0, 0};
    FirstSoundFilterComparison whole(2, {0.1f, 0.2f, 0.7f});
    FirstSoundFilterComparison split(2, {0.1f, 0.2f, 0.7f});
    whole.process(samples);
    for (size_t offset = 0; offset < samples.size(); offset += 2) {
        split.process(std::span<const CSAMPLE>(samples).subspan(offset, 2));
    }
    EXPECT_EQ(0, whole.originalSample());
    EXPECT_EQ(4, whole.filteredSample());
    EXPECT_EQ(whole.originalSample(), split.originalSample());
    EXPECT_EQ(whole.filteredSample(), split.filteredSample());
}

TEST(FirstSoundFilterComparisonTest, LoggedMacOSSampleCrossings) {
    const std::vector<CSAMPLE> intel{
            -0.000974378199f, -0.000998484436f, -0.00096949318f,
            0, 0.000983190257f, 0.00125354575f};
    const std::vector<CSAMPLE> arm{
            -0.0009765625f, -0.00100708008f, -0.0009765625f,
            0, 0.0009765625f, 0.0012512207f};
    FirstSoundFilterComparison intelComparison(1);
    FirstSoundFilterComparison armComparison(1);
    intelComparison.process(intel);
    armComparison.process(arm);
    EXPECT_EQ(5, intelComparison.originalSample());
    EXPECT_EQ(1, armComparison.originalSample());
    EXPECT_EQ(5, intelComparison.filteredSample());
    EXPECT_EQ(5, armComparison.filteredSample());
}

class SoundSourceProxyTest : public MixxxTest, SoundSourceProviderRegistration {
  protected:
    static QStringList getFileNameSuffixes() {
        QStringList fileNameSuffixes;
        for (const auto& suffix : supportedFileNameSuffixes()) {
            fileNameSuffixes << QString::fromStdString(suffix);
        }
        return fileNameSuffixes;
    }

    QStringList getFilePaths() {
        QStringList filePaths;
        const QStringList fileNameSuffixes = getFileNameSuffixes();
        for (const auto& fileNameSuffix : fileNameSuffixes) {
            filePaths.append(getTestFile(fileNameSuffix));
        }
        return filePaths;
    }

    static mixxx::AudioSourcePointer openAudioSource(
            const QString& filePath,
            const mixxx::SoundSourceProviderPointer& pProvider = nullptr) {
        auto pTrack = Track::newTemporary(filePath);
        SoundSourceProxy proxy(pTrack, pProvider);

        // All test files are mono, but we are requesting a stereo signal
        // to test the upscaling of channels
        mixxx::AudioSource::OpenParams openParams;
        const auto channelCount = mixxx::audio::ChannelCount::stereo();
        openParams.setChannelCount(channelCount);
        auto pAudioSource = proxy.openAudioSource(openParams);
        if (pAudioSource) {
            if (pAudioSource->getSignalInfo().getChannelCount() != channelCount) {
                // Wrap into proxy object
                pAudioSource = mixxx::AudioSourceStereoProxy::create(
                        pAudioSource,
                        kMaxReadFrameCount);
            }
            EXPECT_EQ(pAudioSource->getSignalInfo().getChannelCount(), channelCount);
            qInfo()
                    << "Opened file" << filePath
                    << "using provider" << proxy.getProvider()->getDisplayName();
        }
        return pAudioSource;
    }

    static void expectDecodedSamplesEqual(
            SINT size,
            const CSAMPLE* expected,
            const CSAMPLE* actual,
            const char* errorMessage) {
        int error_count = 0;
        SINT first = 0;
        SINT last = 0;
        SINT i = 0;
        for (; i < size; ++i) {
            if (std::abs(expected[i] - actual[i]) > kMaxDecodingError) {
                error_count = 1;
                first = i;
                EXPECT_NEAR(expected[i], actual[i], kMaxDecodingError)
                        << "i=" << i << " " << errorMessage;
                break;
            }
        }
        if (error_count == 1) {
            std::ostringstream csv;
            csv << std::setprecision(std::numeric_limits<CSAMPLE>::max_digits10);

            csv << "sep=,\nexpected left,expected right,actual left, actual "
                   "right, error\n"; // CSV header

            for (SINT i = 0; i < size - 1; i += 2) {
                csv << expected[i] << "," << expected[i + 1] << "," << actual[i]
                    << "," << actual[i + 1];
                if (std::abs(expected[i] - actual[i]) > kMaxDecodingError ||
                        std::abs(expected[i + 1] - actual[i + 1]) > kMaxDecodingError) {
                    csv << ",1\n";
                    error_count++;
                    last = i;
                } else {
                    csv << ",0\n";
                }
            }
            std::cout << "CSV debug output with " << error_count
                      << " errors in the range " << first / 2 << " to " << last / 2
                      << ":\n"
                      << csv.str();
        }
    }

    mixxx::IndexRange skipSampleFrames(
            mixxx::AudioSourcePointer pAudioSource,
            mixxx::IndexRange skipRange) {
        mixxx::IndexRange skippedRange;
        while (skippedRange.length() < skipRange.length()) {
            // Seek in forward direction by decoding and discarding samples
            const auto nextRange =
                    mixxx::IndexRange::forward(
                            skippedRange.empty() ? skipRange.start() : skippedRange.end(),
                            math_min(
                                    skipRange.length() - skippedRange.length(),
                                    pAudioSource->getSignalInfo().samples2frames(m_skipSampleBuffer.size())));
            EXPECT_FALSE(nextRange.empty());
            EXPECT_TRUE(nextRange.isSubrangeOf(skipRange));
            const auto readRange = pAudioSource->readSampleFrames(
                    mixxx::WritableSampleFrames(
                            nextRange,
                            mixxx::SampleBuffer::WritableSlice(
                                    m_skipSampleBuffer.data(),
                                    m_skipSampleBuffer.size()))).frameIndexRange();
            if (readRange.empty()) {
                return skippedRange;
            }
            EXPECT_TRUE(readRange.start() == nextRange.start());
            EXPECT_TRUE(readRange.isSubrangeOf(skipRange));
            if (skippedRange.empty()) {
                skippedRange = readRange;
            } else {
                EXPECT_TRUE(skippedRange.end() == nextRange.start());
                skippedRange.growBack(nextRange.length());
            }
        }
        return skippedRange;
    }

    SoundSourceProxyTest()
        : m_skipSampleBuffer(kMaxReadFrameCount) {
    }

  private:
    mixxx::SampleBuffer m_skipSampleBuffer;
};

// Runs a test for a single test file. This keeps the tests that decode
// whole files short and shows which file failed or timed out.
class SoundSourceProxyFileTest
        : public SoundSourceProxyTest,
          public ::testing::WithParamInterface<std::string> {
  protected:
    QString getFileNameSuffix() const {
        return QString::fromStdString(GetParam());
    }

    QString getFilePath() const {
        return getTestFile(getFileNameSuffix());
    }
};

INSTANTIATE_TEST_SUITE_P(
        SoundSourceProxyTest,
        SoundSourceProxyFileTest,
        ::testing::ValuesIn(supportedFileNameSuffixes()),
        [](const testing::TestParamInfo<SoundSourceProxyFileTest::ParamType>& info) {
            // Test names may only contain alphanumeric characters and underscores
            std::string name;
            for (const char c : info.param) {
                if (std::isalnum(static_cast<unsigned char>(c))) {
                    name += c;
                } else if (!name.empty() && name.back() != '_') {
                    name += '_';
                }
            }
            return name;
        });

TEST_F(SoundSourceProxyTest, open) {
    // This test piggy-backs off of the cover-test files.
    const QStringList filePaths = getFilePaths();
    for (const auto& filePath : filePaths) {
        ASSERT_TRUE(SoundSourceProxy::isFileNameSupported(filePath));
        const auto fileUrl = QUrl::fromLocalFile(filePath);
        const auto providerRegistrations =
                SoundSourceProxy::allProviderRegistrationsForUrl(fileUrl);
        for (const auto& providerRegistration : providerRegistrations) {
            mixxx::AudioSourcePointer pAudioSource = openAudioSource(
                    filePath,
                    providerRegistration.getProvider());
            // Obtaining an AudioSource may fail for unsupported file formats,
            // even if the corresponding file extension is supported, e.g.
            // AAC vs. ALAC in .m4a files
            if (!pAudioSource) {
                // skip test file
                continue;
            }
            EXPECT_LT(0, pAudioSource->getSignalInfo().getChannelCount());
            EXPECT_LT(0u, pAudioSource->getSignalInfo().getSampleRate());
            EXPECT_FALSE(pAudioSource->frameIndexRange().empty());
        }
    }
}

TEST_F(SoundSourceProxyTest, openEmptyFile) {
    const QStringList fileNameSuffixes = getFileNameSuffixes();

    for (const auto& fileNameSuffix : fileNameSuffixes) {
        QTemporaryFile tmpFile("emptyXXXXXX" + fileNameSuffix);
        ASSERT_FALSE(QFile::exists(tmpFile.fileName()));
        ASSERT_TRUE(tmpFile.open());

        // Retrieving the file's name after opening it is required to actually
        // create a named file on Linux.
        const auto tmpFileName = QFileInfo(tmpFile).canonicalFilePath();
        ASSERT_TRUE(!tmpFileName.isEmpty());

        tmpFile.close();
        ASSERT_TRUE(QFile::exists(tmpFileName));

        ASSERT_TRUE(SoundSourceProxy::isFileNameSupported(tmpFileName));
        auto pTrack = Track::newTemporary(tmpFileName);
        SoundSourceProxy proxy(pTrack);

        auto pAudioSource = proxy.openAudioSource();
        EXPECT_TRUE(!pAudioSource);
    }
}

TEST_F(SoundSourceProxyTest, readArtist) {
    auto pTrack = Track::newTemporary(
            getTestDir().filePath(QStringLiteral("id3-test-data/artist.mp3")));
    SoundSourceProxy proxy(pTrack);
    EXPECT_EQ(
            SoundSourceProxy::UpdateTrackFromSourceResult::MetadataImportedAndUpdated,
            proxy.updateTrackFromSource(
                    SoundSourceProxy::UpdateTrackFromSourceMode::Once,
                    SyncTrackMetadataParams{}));
    EXPECT_EQ("Test Artist", pTrack->getArtist());
}

TEST_F(SoundSourceProxyTest, readNoTitle) {
    // We need to verify every track has at least a title to not have empty lines in the library

    // Test a file with no metadata
    auto pTrack1 = Track::newTemporary(
            getTestDir().filePath(QStringLiteral("id3-test-data/empty.mp3")));
    SoundSourceProxy proxy1(pTrack1);
    EXPECT_EQ(
            SoundSourceProxy::UpdateTrackFromSourceResult::MetadataImportedAndUpdated,
            proxy1.updateTrackFromSource(
                    SoundSourceProxy::UpdateTrackFromSourceMode::Once,
                    SyncTrackMetadataParams{}));
    EXPECT_EQ("empty", pTrack1->getTitle());

    // Test a reload also works
    pTrack1->setTitle("");
    EXPECT_EQ(
            SoundSourceProxy::UpdateTrackFromSourceResult::MetadataImportedAndUpdated,
            proxy1.updateTrackFromSource(
                    SoundSourceProxy::UpdateTrackFromSourceMode::Always,
                    SyncTrackMetadataParams{}));
    EXPECT_EQ("empty", pTrack1->getTitle());

    // Test a file with other metadata but no title
    auto pTrack2 = Track::newTemporary(getTestFile(QStringLiteral("-png.mp3")));
    SoundSourceProxy proxy2(pTrack2);
    EXPECT_EQ(
            SoundSourceProxy::UpdateTrackFromSourceResult::MetadataImportedAndUpdated,
            proxy2.updateTrackFromSource(
                    SoundSourceProxy::UpdateTrackFromSourceMode::Once,
                    SyncTrackMetadataParams{}));
    EXPECT_EQ("cover-test-øé~ł€˚-png", pTrack2->getTitle());

    // Test a reload also works
    pTrack2->setTitle("");
    EXPECT_EQ(
            SoundSourceProxy::UpdateTrackFromSourceResult::MetadataImportedAndUpdated,
            proxy2.updateTrackFromSource(
                    SoundSourceProxy::UpdateTrackFromSourceMode::Always,
                    SyncTrackMetadataParams{}));
    EXPECT_EQ("cover-test-øé~ł€˚-png", pTrack2->getTitle());

    // Test a file with a title
    auto pTrack3 = Track::newTemporary(getTestFile(QStringLiteral("-jpg.mp3")));
    SoundSourceProxy proxy3(pTrack3);
    EXPECT_EQ(
            SoundSourceProxy::UpdateTrackFromSourceResult::MetadataImportedAndUpdated,
            proxy3.updateTrackFromSource(
                    SoundSourceProxy::UpdateTrackFromSourceMode::Once,
                    SyncTrackMetadataParams{}));
    EXPECT_EQ("test22kMono", pTrack3->getTitle());
}

TEST_F(SoundSourceProxyTest, TOAL_TPE2) {
    auto pTrack = Track::newTemporary(
            getTestDir().filePath(QStringLiteral("id3-test-data/TOAL_TPE2.mp3")));
    SoundSourceProxy proxy(pTrack);
    mixxx::TrackMetadata trackMetadata;
    // Both resetMissingTagMetadata = false/true have the same effect
    constexpr auto resetMissingTagMetadata = false;
    EXPECT_EQ(mixxx::MetadataSource::ImportResult::Succeeded,
            proxy.importTrackMetadataAndCoverImage(
                         &trackMetadata, nullptr, resetMissingTagMetadata)
                    .first);
    EXPECT_EQ("TITLE2", trackMetadata.getTrackInfo().getArtist());
    EXPECT_EQ("ARTIST", trackMetadata.getAlbumInfo().getTitle());
    EXPECT_EQ("TITLE", trackMetadata.getAlbumInfo().getArtist());
    // The COMM:iTunPGAP comment should not be read
    EXPECT_TRUE(trackMetadata.getTrackInfo().getComment().isNull());
}

TEST_P(SoundSourceProxyFileTest, seekForwardBackward) {
    constexpr SINT kReadFrameCount = 10000;

    const QString filePath = getFilePath();
    ASSERT_TRUE(SoundSourceProxy::isFileNameSupported(filePath));
    qDebug() << "Seek forward/backward test:" << filePath;

    const auto fileUrl = QUrl::fromLocalFile(filePath);
    const auto providerRegistrations =
            SoundSourceProxy::allProviderRegistrationsForUrl(fileUrl);
    for (const auto& providerRegistration : providerRegistrations) {
        mixxx::AudioSourcePointer pContReadSource = openAudioSource(
                filePath,
                providerRegistration.getProvider());

        // Obtaining an AudioSource may fail for unsupported file formats,
        // even if the corresponding file extension is supported, e.g.
        // AAC vs. ALAC in .m4a files
        if (!pContReadSource) {
            // skip test file
            continue;
        }
        mixxx::SampleBuffer contReadData(
                pContReadSource->getSignalInfo().frames2samples(kReadFrameCount));
        mixxx::SampleBuffer seekReadData(
                pContReadSource->getSignalInfo().frames2samples(kReadFrameCount));

        SINT contFrameIndex = pContReadSource->frameIndexMin();
        while (pContReadSource->frameIndexRange().containsIndex(contFrameIndex)) {
            const auto readFrameIndexRange =
                    mixxx::IndexRange::forward(contFrameIndex, kReadFrameCount);
            qDebug() << "Seeking and reading" << readFrameIndexRange;

            // Read next chunk of frames for Cont source without seeking
            const auto contSampleFrames =
                    pContReadSource->readSampleFrames(
                            mixxx::WritableSampleFrames(
                                    readFrameIndexRange,
                                    mixxx::SampleBuffer::WritableSlice(contReadData)));
            ASSERT_FALSE(contSampleFrames.frameIndexRange().empty());
            ASSERT_TRUE(contSampleFrames.frameIndexRange().isSubrangeOf(readFrameIndexRange));
            ASSERT_EQ(contSampleFrames.frameIndexRange().start(), readFrameIndexRange.start());
            contFrameIndex += contSampleFrames.frameLength();

            const SINT sampleCount =
                    pContReadSource->getSignalInfo().frames2samples(contSampleFrames.frameLength());

            mixxx::AudioSourcePointer pSeekReadSource = openAudioSource(
                    filePath,
                    providerRegistration.getProvider());

            ASSERT_FALSE(!pSeekReadSource);
            ASSERT_EQ(
                    pContReadSource->getSignalInfo().getChannelCount(),
                    pSeekReadSource->getSignalInfo().getChannelCount());
            ASSERT_EQ(pContReadSource->frameIndexRange(), pSeekReadSource->frameIndexRange());

            // Seek source to next chunk and read it
            auto seekSampleFrames =
                    pSeekReadSource->readSampleFrames(
                            mixxx::WritableSampleFrames(
                                    readFrameIndexRange,
                                    mixxx::SampleBuffer::WritableSlice(seekReadData)));

            // Both buffers should be equal
            ASSERT_EQ(contSampleFrames.frameIndexRange(), seekSampleFrames.frameIndexRange());
            expectDecodedSamplesEqual(
                    sampleCount,
                    &contReadData[0],
                    &seekReadData[0],
                    "Decoding mismatch after seeking forward");

            // Seek backwards to beginning of chunk and read again
            seekSampleFrames =
                    pSeekReadSource->readSampleFrames(
                            mixxx::WritableSampleFrames(
                                    readFrameIndexRange,
                                    mixxx::SampleBuffer::WritableSlice(seekReadData)));

            // Both buffers should again be equal
            ASSERT_EQ(contSampleFrames.frameIndexRange(), seekSampleFrames.frameIndexRange());
            expectDecodedSamplesEqual(
                    sampleCount,
                    &contReadData[0],
                    &seekReadData[0],
                    "Decoding mismatch after seeking backward");
        }
    }
}

TEST_P(SoundSourceProxyFileTest, skipAndRead) {
    const QString filePath = getFilePath();
    for (auto kReadFrameCount : kBufferSizes) {
        ASSERT_TRUE(SoundSourceProxy::isFileNameSupported(filePath));
        qDebug() << "Skip and read test:" << filePath;

        const auto fileUrl = QUrl::fromLocalFile(filePath);
        const auto providerRegistrations =
                SoundSourceProxy::allProviderRegistrationsForUrl(fileUrl);
        for (const auto& providerRegistration : providerRegistrations) {
            mixxx::AudioSourcePointer pContReadSource = openAudioSource(
                    filePath,
                    providerRegistration.getProvider());
            // Obtaining an AudioSource may fail for unsupported file formats,
            // even if the corresponding file extension is supported, e.g.
            // AAC vs. ALAC in .m4a files
            if (!pContReadSource) {
                // skip test file
                continue;
            }
            SINT contFrameIndex = pContReadSource->frameIndexMin();

            mixxx::AudioSourcePointer pSkipReadSource = openAudioSource(
                    filePath,
                    providerRegistration.getProvider());
            ASSERT_FALSE(!pSkipReadSource);
            ASSERT_EQ(
                    pContReadSource->getSignalInfo().getChannelCount(),
                    pSkipReadSource->getSignalInfo().getChannelCount());
            ASSERT_EQ(pContReadSource->frameIndexRange(), pSkipReadSource->frameIndexRange());
            SINT skipFrameIndex = pSkipReadSource->frameIndexMin();

            mixxx::SampleBuffer contReadData(
                    pContReadSource->getSignalInfo().frames2samples(kReadFrameCount));
            mixxx::SampleBuffer skipReadData(
                    pSkipReadSource->getSignalInfo().frames2samples(kReadFrameCount));

            SINT minFrameIndex = pContReadSource->frameIndexMin();
            SINT skipCount = 1;
            while (pContReadSource->frameIndexRange().containsIndex(
                    minFrameIndex += skipCount)) {
                skipCount = minFrameIndex / 4 + 1; // for next iteration

                qDebug() << "Skipping to:" << minFrameIndex;

                const auto readFrameIndexRange =
                        mixxx::IndexRange::forward(minFrameIndex, kReadFrameCount);

                // Read (and discard samples) until reaching the desired frame index
                // and read next chunk
                ASSERT_LE(contFrameIndex, minFrameIndex);
                while (contFrameIndex < minFrameIndex) {
                    auto skippingFrameIndexRange =
                            mixxx::IndexRange::forward(
                                    contFrameIndex,
                                    std::min(minFrameIndex - contFrameIndex, kReadFrameCount));
                    auto const skippedSampleFrames =
                            pContReadSource->readSampleFrames(
                                    mixxx::WritableSampleFrames(
                                            skippingFrameIndexRange,
                                            mixxx::SampleBuffer::WritableSlice(contReadData)));
                    ASSERT_FALSE(skippedSampleFrames.frameIndexRange().empty());
                    ASSERT_EQ(skippedSampleFrames.frameIndexRange().start(), contFrameIndex);
                    contFrameIndex += skippedSampleFrames.frameLength();
                }
                ASSERT_EQ(minFrameIndex, contFrameIndex);
                const auto contSampleFrames =
                        pContReadSource->readSampleFrames(
                                mixxx::WritableSampleFrames(
                                        readFrameIndexRange,
                                        mixxx::SampleBuffer::WritableSlice(contReadData)));
                ASSERT_FALSE(contSampleFrames.frameIndexRange().empty());
                ASSERT_TRUE(contSampleFrames.frameIndexRange()
                                .isSubrangeOf(readFrameIndexRange));
                ASSERT_EQ(contSampleFrames.frameIndexRange().start(),
                        readFrameIndexRange.start());
                contFrameIndex += contSampleFrames.frameLength();

                const SINT sampleCount =
                        pContReadSource->getSignalInfo().frames2samples(
                                contSampleFrames.frameLength());

                // Skip until reaching the frame index and read next chunk
                ASSERT_LE(skipFrameIndex, minFrameIndex);
                while (skipFrameIndex < minFrameIndex) {
                    auto const skippedFrameIndexRange =
                            skipSampleFrames(pSkipReadSource,
                                    mixxx::IndexRange::between(skipFrameIndex, minFrameIndex));
                    ASSERT_FALSE(skippedFrameIndexRange.empty());
                    ASSERT_EQ(skippedFrameIndexRange.start(), skipFrameIndex);
                    skipFrameIndex += skippedFrameIndexRange.length();
                }
                ASSERT_EQ(minFrameIndex, skipFrameIndex);
                const auto skippedSampleFrames =
                        pSkipReadSource->readSampleFrames(
                                mixxx::WritableSampleFrames(
                                        readFrameIndexRange,
                                        mixxx::SampleBuffer::WritableSlice(skipReadData)));

                skipFrameIndex += skippedSampleFrames.frameLength();

                // Both buffers should be equal
                ASSERT_EQ(contSampleFrames.frameIndexRange(),
                        skippedSampleFrames.frameIndexRange());
                expectDecodedSamplesEqual(
                        sampleCount,
                        &contReadData[0],
                        &skipReadData[0],
                        "Decoding mismatch after skipping");

                minFrameIndex = contFrameIndex;
            }
        }
    }
}

TEST_P(SoundSourceProxyFileTest, seekBoundaries) {
    constexpr SINT kReadFrameCount = 1000;
    const QString filePath = getFilePath();
    ASSERT_TRUE(SoundSourceProxy::isFileNameSupported(filePath));
    qDebug() << "Seek boundaries test:" << filePath;

    const auto fileUrl = QUrl::fromLocalFile(filePath);
    const auto providerRegistrations =
            SoundSourceProxy::allProviderRegistrationsForUrl(fileUrl);
    for (const auto& providerRegistration : providerRegistrations) {
        mixxx::AudioSourcePointer pSeekReadSource = openAudioSource(
                filePath,
                providerRegistration.getProvider());
        // Obtaining an AudioSource may fail for unsupported file formats,
        // even if the corresponding file extension is supported, e.g.
        // AAC vs. ALAC in .m4a files
        if (!pSeekReadSource) {
            // skip test file
            continue;
        }
        mixxx::SampleBuffer seekReadData(
                pSeekReadSource->getSignalInfo().frames2samples(kReadFrameCount));

        std::vector<SINT> seekFrameIndices;
        // Seek to boundaries (alternating)...
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMin());
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMax() - 1);
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMin() + 1);
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMax());
        // ...seek to middle of the stream...
        seekFrameIndices.push_back(
                pSeekReadSource->frameIndexMin() +
                pSeekReadSource->frameLength() / 2);
        // ...and to the boundaries again in opposite order...
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMax());
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMin() + 1);
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMax() - 1);
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMin());
        // ...near the end and back to middle of the stream...
        seekFrameIndices.push_back(
                pSeekReadSource->frameIndexMax() - 4 * kReadFrameCount);
        seekFrameIndices.push_back(
                pSeekReadSource->frameIndexMin() + pSeekReadSource->frameLength() / 2);
        // ...before the middle and then near the end of the stream...
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMin() +
                pSeekReadSource->frameLength() / 2 - 4 * kReadFrameCount);
        seekFrameIndices.push_back(
                pSeekReadSource->frameIndexMax() - 4 * kReadFrameCount);
        // ...to the moddle of the stream and then skipping kReadFrameCount samples.
        seekFrameIndices.push_back(
                pSeekReadSource->frameIndexMin() + pSeekReadSource->frameLength() / 2);
        seekFrameIndices.push_back(pSeekReadSource->frameIndexMin() +
                pSeekReadSource->frameLength() / 2 + 2 * kReadFrameCount);

        // Read and verify results
        for (SINT seekFrameIndex : seekFrameIndices) {
            const auto readFrameIndexRange =
                    mixxx::IndexRange::forward(seekFrameIndex, kReadFrameCount);
            qDebug() << "Reading and verifying" << readFrameIndexRange;

            const auto expectedFrameIndexRange = intersect(
                    readFrameIndexRange,
                    pSeekReadSource->frameIndexRange());

            mixxx::AudioSourcePointer pContReadSource = openAudioSource(
                    filePath,
                    providerRegistration.getProvider());
            ASSERT_FALSE(!pContReadSource);
            ASSERT_EQ(
                    pSeekReadSource->getSignalInfo().getChannelCount(),
                    pContReadSource->getSignalInfo().getChannelCount());
            ASSERT_EQ(pSeekReadSource->frameIndexRange(), pContReadSource->frameIndexRange());
            const auto skipFrameIndexRange =
                    skipSampleFrames(pContReadSource,
                            mixxx::IndexRange::between(
                                    pContReadSource->frameIndexMin(),
                                    seekFrameIndex));
            ASSERT_TRUE(skipFrameIndexRange.empty() ||
                    (skipFrameIndexRange.end() == seekFrameIndex));
            mixxx::SampleBuffer contReadData(
                    pContReadSource->getSignalInfo().frames2samples(kReadFrameCount));
            const auto contSampleFrames =
                    pContReadSource->readSampleFrames(
                            mixxx::WritableSampleFrames(
                                    readFrameIndexRange,
                                    mixxx::SampleBuffer::WritableSlice(contReadData)));
            ASSERT_EQ(expectedFrameIndexRange, contSampleFrames.frameIndexRange());

            const auto seekSampleFrames =
                    pSeekReadSource->readSampleFrames(
                            mixxx::WritableSampleFrames(
                                    readFrameIndexRange,
                                    mixxx::SampleBuffer::WritableSlice(seekReadData)));
            ASSERT_EQ(expectedFrameIndexRange, seekSampleFrames.frameIndexRange());

            if (seekSampleFrames.frameIndexRange().empty()) {
                continue; // nothing to do
            }

            const SINT sampleCount =
                    pSeekReadSource->getSignalInfo().frames2samples(
                            seekSampleFrames.frameLength());
            expectDecodedSamplesEqual(sampleCount,
                    &contReadData[0],
                    &seekReadData[0],
                    QString("Decoding mismatch after seeking [%1 -> %2]")
                            .arg(QString::number(
                                         readFrameIndexRange.start()),
                                    QString::number(
                                            readFrameIndexRange.end()))
                            .toLatin1());
        }
    }
}

TEST_F(SoundSourceProxyTest, readBeyondEnd) {
    constexpr SINT kReadFrameCount = 1000;
    const QStringList filePaths = getFilePaths();
    for (const auto& filePath : filePaths) {
        ASSERT_TRUE(SoundSourceProxy::isFileNameSupported(filePath));
        qDebug() << "read beyond end test:" << filePath;

        const auto fileUrl = QUrl::fromLocalFile(filePath);
        const auto providerRegistrations =
                SoundSourceProxy::allProviderRegistrationsForUrl(fileUrl);
        for (const auto& providerRegistration : providerRegistrations) {
            mixxx::AudioSourcePointer pAudioSource = openAudioSource(
                    filePath,
                    providerRegistration.getProvider());
            // Obtaining an AudioSource may fail for unsupported file formats,
            // even if the corresponding file extension is supported, e.g.
            // AAC vs. ALAC in .m4a files
            if (!pAudioSource) {
                // skip test file
                continue;
            }

            // Seek to position near the end
            const SINT seekIndex = pAudioSource->frameIndexMax() - (kReadFrameCount / 2);
            const SINT remainingFrames = pAudioSource->frameIndexMax() - seekIndex;
            ASSERT_GT(remainingFrames, 0);
            ASSERT_LT(remainingFrames, kReadFrameCount);

            mixxx::SampleBuffer readBuffer(
                    pAudioSource->getSignalInfo().frames2samples(kReadFrameCount));

            // Read beyond the end, starting within the valid range
            EXPECT_EQ(mixxx::IndexRange::forward(seekIndex, remainingFrames),
                    pAudioSource
                            ->readSampleFrames(mixxx::WritableSampleFrames(
                                    mixxx::IndexRange::forward(
                                            seekIndex, kReadFrameCount),
                                    mixxx::SampleBuffer::WritableSlice(
                                            readBuffer)))
                            .frameIndexRange());

            // Read beyond the end, starting at the upper boundary of the valid range
            EXPECT_EQ(mixxx::IndexRange::forward(pAudioSource->frameIndexMax(), 0),
                    pAudioSource
                            ->readSampleFrames(mixxx::WritableSampleFrames(
                                    mixxx::IndexRange::forward(
                                            pAudioSource->frameIndexMax(), kReadFrameCount),
                                    mixxx::SampleBuffer::WritableSlice(
                                            readBuffer)))
                            .frameIndexRange());

            // Read beyond the end, starting beyond the upper boundary of the valid range
            EXPECT_EQ(mixxx::IndexRange::forward(pAudioSource->frameIndexMax() + 1, 0),
                    pAudioSource
                            ->readSampleFrames(mixxx::WritableSampleFrames(
                                    mixxx::IndexRange::forward(
                                            pAudioSource->frameIndexMax() + 1, kReadFrameCount),
                                    mixxx::SampleBuffer::WritableSlice(
                                            readBuffer)))
                            .frameIndexRange());
        }
    }
}

TEST_F(SoundSourceProxyTest, regressionTestCachingReaderChunkJumpForward) {
    // NOTE(uklotzde, 2017-12-10): Potential regression test for an infinite
    // seek/read loop in SoundSourceMediaFoundation. Unfortunately this
    // test doesn't fail even prior to fixing the reported bug.
    // https://github.com/mixxxdj/mixxx/pull/1317#issuecomment-349674161
    const QStringList filePaths = getFilePaths();
    for (auto kReadFrameCount : kBufferSizes) {
        for (const auto& filePath : filePaths) {
            ASSERT_TRUE(SoundSourceProxy::isFileNameSupported(filePath));

            const auto fileUrl = QUrl::fromLocalFile(filePath);
            const auto providerRegistrations =
                    SoundSourceProxy::allProviderRegistrationsForUrl(fileUrl);
            for (const auto& providerRegistration : providerRegistrations) {
                mixxx::AudioSourcePointer pAudioSource = openAudioSource(
                        filePath,
                        providerRegistration.getProvider());
                // Obtaining an AudioSource may fail for unsupported file formats,
                // even if the corresponding file extension is supported, e.g.
                // AAC vs. ALAC in .m4a files
                if (!pAudioSource) {
                    // skip test file
                    continue;
                }

                mixxx::SampleBuffer readBuffer(
                        pAudioSource->getSignalInfo().frames2samples(kReadFrameCount));

                // Read chunk from beginning
                auto firstChunkRange = mixxx::IndexRange::forward(
                        pAudioSource->frameIndexMin(), kReadFrameCount);
                EXPECT_EQ(
                        firstChunkRange,
                        pAudioSource->readSampleFrames(
                                            mixxx::WritableSampleFrames(
                                                    firstChunkRange,
                                                    mixxx::SampleBuffer::WritableSlice(readBuffer)))
                                .frameIndexRange());

                // Read chunk from near the end, rounded to chunk boundary
                auto secondChunkRange = mixxx::IndexRange::forward(
                        ((pAudioSource->frameIndexMax() - 2 * kReadFrameCount) /
                                kReadFrameCount) *
                                kReadFrameCount,
                        kReadFrameCount);
                EXPECT_EQ(
                        secondChunkRange,
                        pAudioSource->readSampleFrames(
                                            mixxx::WritableSampleFrames(
                                                    secondChunkRange,
                                                    mixxx::SampleBuffer::WritableSlice(readBuffer)))
                                .frameIndexRange());
            }
        }
    }
}

TEST_F(SoundSourceProxyTest, compareFirstSoundFilterAcrossProviders) {
    constexpr SINT kReadFrameCount = 2000;
    const QDir fixtureDir(getTestDir().filePath(QStringLiteral("id3-test-data")));
    const auto files = fixtureDir.entryInfoList(
            QStringList{QStringLiteral("cover-test*"),
                    QStringLiteral("all.mp3"),
                    QStringLiteral("artist.mp3"),
                    QStringLiteral("empty.mp3"),
                    QStringLiteral("TOAL_TPE2.mp3")},
            QDir::Files,
            QDir::Name);
    ASSERT_FALSE(files.empty());

    int comparisonCount = 0;
    for (const auto& file : files) {
        const QString filePath = file.absoluteFilePath();
        if (!SoundSourceProxy::isFileNameSupported(filePath)) {
            continue;
        }
        const auto registrations = SoundSourceProxy::allProviderRegistrationsForUrl(
                QUrl::fromLocalFile(filePath));
        for (const auto& registration : registrations) {
            const auto provider = registration.getProvider();
            SCOPED_TRACE(filePath.toStdString() + " " + provider->getDisplayName().toStdString());
            const auto source = openAudioSource(filePath, provider);
            if (!source) {
                qInfo() << "First sound filter comparison: unable to open"
                        << file.fileName() << "provider" << provider->getDisplayName();
                continue;
            }

            ++comparisonCount;
            const auto& signalInfo = source->getSignalInfo();
            const SINT channelCount = signalInfo.frames2samples(1);
            ASSERT_GT(channelCount, 0);
            mixxx::SampleBuffer buffer(signalInfo.frames2samples(kReadFrameCount));
            struct Comparison {
                FirstSoundFilterComparison whole;
                FirstSoundFilterComparison oneFrame;
                FirstSoundFilterComparison seventeenFrames;
            };
            std::vector<Comparison> comparisons;
            for (const auto& candidate : kFirstSoundFilterCandidates) {
                comparisons.push_back({FirstSoundFilterComparison(channelCount, candidate.weights),
                        FirstSoundFilterComparison(channelCount, candidate.weights),
                        FirstSoundFilterComparison(channelCount, candidate.weights)});
            }
            SINT frameIndex = source->frameIndexMin();
            while (source->frameIndexRange().containsIndex(frameIndex)) {
                const auto requestedRange = mixxx::IndexRange::forward(frameIndex, kReadFrameCount);
                const auto readFrames = source->readSampleFrames(
                        mixxx::WritableSampleFrames(
                                requestedRange,
                                mixxx::SampleBuffer::WritableSlice(buffer)));
                ASSERT_FALSE(readFrames.frameIndexRange().empty());
                ASSERT_TRUE(readFrames.frameIndexRange().isSubrangeOf(requestedRange));
                ASSERT_EQ(frameIndex, readFrames.frameIndexRange().start());
                const SINT sampleCount = signalInfo.frames2samples(readFrames.frameLength());
                const std::span<const CSAMPLE> samples(buffer.data(), sampleCount);
                for (auto& comparison : comparisons) {
                    comparison.whole.process(samples);
                    for (SINT offset = 0; offset < sampleCount; offset += channelCount) {
                        comparison.oneFrame.process(samples.subspan(offset, channelCount));
                    }
                    const SINT chunkSamples = signalInfo.frames2samples(17);
                    for (SINT offset = 0; offset < sampleCount; offset += chunkSamples) {
                        comparison.seventeenFrames.process(samples.subspan(
                                offset, std::min(chunkSamples, sampleCount - offset)));
                    }
                    ASSERT_EQ(comparison.whole.originalSample(), comparison.oneFrame.originalSample());
                    ASSERT_EQ(comparison.whole.filteredSample(), comparison.oneFrame.filteredSample());
                    ASSERT_EQ(comparison.whole.originalSample(), comparison.seventeenFrames.originalSample());
                    ASSERT_EQ(comparison.whole.filteredSample(), comparison.seventeenFrames.filteredSample());
                }
                frameIndex += readFrames.frameLength();
                if (std::all_of(comparisons.begin(), comparisons.end(), [](const auto& comparison) {
                        return comparison.whole.originalSample() >= 0 && comparison.whole.filteredSample() >= 0;
                    })) {
                    break;
                }
            }

            for (size_t i = 0; i < comparisons.size(); ++i) {
                const auto& comparison = comparisons[i].whole;
                const SINT originalFrame = comparison.originalSample() < 0
                        ? -1
                        : source->frameIndexMin() + comparison.originalSample() / channelCount;
                const SINT filteredFrame = comparison.filteredSample() < 0
                        ? -1
                        : source->frameIndexMin() + comparison.filteredSample() / channelCount;
                const QString delta = originalFrame < 0 || filteredFrame < 0
                        ? QStringLiteral("unavailable")
                        : QString::number(filteredFrame - originalFrame);
                qInfo() << "First sound filter comparison:" << file.fileName()
                        << "provider" << provider->getDisplayName()
                        << "weights current-to-oldest" << kFirstSoundFilterCandidates[i].name
                        << "original frame" << originalFrame
                        << "filtered frame" << filteredFrame
                        << "delta frames" << delta;
            }
        }
    }
    qInfo() << "First sound filter comparison: opened provider/file combinations" << comparisonCount;
    EXPECT_GT(comparisonCount, 0);
}

TEST_F(SoundSourceProxyTest, firstSoundTest) {
    constexpr SINT kReadFrameCount = 2000;

    struct RefFirstSound {
        QString path;
        SINT firstSoundSample;
    };

    RefFirstSound refs[] = {{QStringLiteral("cover-test-øé~ł€˚.aiff"), 1166},
            {QStringLiteral("cover-test-øé~ł€˚-alac.caf"), 1166},
            {QStringLiteral("cover-test-øé~ł€˚.flac"), 1166},
            {QStringLiteral("cover-test-øé~ł€˚-itunes-12.3.0-aac.m4a"),
#if defined(__WINDOWS__) || defined(__FAAD__)
                    1390}, // Media Foundation 10.0.17763.2989
                           // Media Foundation 10.0.20348.1
                           // Nero FAAD2 2.64
#else
                    1166}, // FFmpeg 4.2.7-0ubuntu0.1
                           // FFmpeg 4.4.2-0ubuntu0.22.04.1
                           // FFmpeg 5.1.2 windows
                           // CoreAudio Version 11.7.8 (Build 20G1351)
                           // CoreAusio Version 12.6.7 (Build 21G651)
#endif
            // 1168 FFmpeg 4.2.7-0ubuntu0.1

            {QStringLiteral("cover-test-øé~ł€˚-ffmpeg-aac.m4a"),
#if defined(__WINDOWS__)
                    3160}, // Media Foundation 10.0.17763.2989
                           // Media Foundation 10.0.20348.1
#else
                    1112}, // FFmpeg 4.2.7-0ubuntu0.1
                           // FFmpeg 4.4.2-0ubuntu0.22.04.1
                           // FFmpeg 5.1.2 windows
                           // CoreAudio Version 11.7.8 (Build 20G1351)
                           // CoreAusio Version 12.6.7 (Build 21G651)
                           // Nero FAAD2 2.64
#endif

            {QStringLiteral("cover-test-øé~ł€˚-itunes-12.7.0-alac.m4a"), 1166},
            {QStringLiteral("cover-test-øé~ł€˚-png.mp3"),
#if defined(__LINUX__)
                    1752}, // MAD: MPEG Audio Decoder 0.15.1 (beta) NDEBUG FPM_64BIT
#elif defined(__WINDOWS__)
                    1752}, // MAD: MPEG Audio Decoder 0.15.1 (beta) NDEBUG FPM_DEFAULT
#else
                                    0}, // CoreAudio Version 11.7.8 (Build 20G1351)
#endif

            {QStringLiteral("cover-test-øé~ł€˚-vbr.mp3"),
#if defined(__LINUX__) || defined(__WINDOWS__)
                    3376}, // MAD: MPEG Audio Decoder 0.15.1 (beta) NDEBUG FPM_64BIT
#else
                    2318}, // CoreAudio Version 11.7.8 (Build 20G1351)
#endif
            // 3326 MAD: MPEG Audio Decoder 0.15.1 (beta) NDEBUG FPM_DEFAULT
            // No offset compared to FPM_64BIT builds but rounding differences
            // https://github.com/mixxxdj/mixxx/issues/11888
            // 1166 FFmpeg

            {QStringLiteral("cover-test-øé~ł€˚.ogg"), 1166},
#ifdef __STEM__
            {QStringLiteral("cover-test.stem.mp4"), 1166},
            {QStringLiteral("cover-test.stem.m4a"), 1166},
#endif
            {QStringLiteral("cover-test-øé~ł€˚.opus"), 1268},
            {QStringLiteral("cover-test-øé~ł€˚.wav"), 1166},
            {QStringLiteral("cover-test-øé~ł€˚.wav"), 1166},
            {QStringLiteral("cover-test-øé~ł€˚.wv"), 1166}};

    int exactMatches = 0;
    int tooLow = 0;
    int tooHigh = 0;
    int skipped = 0;
    const bool compareMagnitudeFilters = qEnvironmentVariableIsSet("MIXXX_COMPARE_MAGNITUDE_FILTERS");
    const bool compareDbRegression = qEnvironmentVariableIsSet("MIXXX_COMPARE_DB_REGRESSION");
    const bool compareFilteredDbRegression = qEnvironmentVariableIsSet("MIXXX_COMPARE_FILTERED_DB_REGRESSION");
    constexpr size_t regressionWindows[] = {3, 4, 5, 6, 7, 8, 16};
    static constexpr double compensations[] = {-0.5, 0.0, 0.1, 0.25, 0.5, 0.75, 1.0, 1.5};
    struct ComparisonTotals {
        int exact = 0;
        int low = 0;
        int high = 0;
        int missing = 0;
        int outsideOneFrame = 0;
        double maxAbsDelta = 0.0;
    };
    std::vector<ComparisonTotals> totals(kMagnitudeFilterCandidates.size() * std::size(compensations));
    struct RegressionTotals {
        int insufficient = 0;
        int nonpositive = 0;
        int outsideInterval = 0;
        int missing = 0;
        ComparisonTotals positions[std::size(compensations)];
    };
    RegressionTotals regressionTotals[std::size(regressionWindows)];
    RegressionTotals filteredRegressionTotals[std::size(kRegressionFilterWeights)];
    ComparisonTotals filteredDiscreteTotals[std::size(kRegressionFilterWeights)];
    QStringList values;
    for (const auto& ref : refs) {
        QString filePath = getTestDir().filePath(
                QStringLiteral("id3-test-data/") +
                ref.path);
        ASSERT_TRUE(SoundSourceProxy::isFileNameSupported(filePath));
        const auto fileUrl = QUrl::fromLocalFile(filePath);
        const auto providerRegistrations =
                SoundSourceProxy::allProviderRegistrationsForUrl(fileUrl);
        bool compared = false;
        for (const auto& providerRegistration : providerRegistrations) {
            mixxx::AudioSourcePointer pContReadSource = openAudioSource(
                    filePath,
                    providerRegistration.getProvider());

            // Obtaining an AudioSource may fail for unsupported file formats,
            // even if the corresponding file extension is supported, e.g.
            // AAC vs. ALAC in .m4a files
            if (!pContReadSource) {
                // skip test file
                continue;
            }
            mixxx::SampleBuffer contReadData(
                    pContReadSource->getSignalInfo().frames2samples(kReadFrameCount));

            const auto& signalInfo = pContReadSource->getSignalInfo();
            const SINT channelCount = signalInfo.frames2samples(1);
            std::vector<MagnitudeFilterComparison> magnitudeComparisons;
            std::vector<MagnitudeFilterComparison> singleFrameComparisons;
            std::vector<DbRegressionComparison> regressions;
            std::vector<DbRegressionComparison> singleFrameRegressions;
            std::vector<DbRegressionComparison> filteredRegressions;
            std::vector<DbRegressionComparison> singleFrameFilteredRegressions;
            if (compareFilteredDbRegression) {
                for (const auto& weights : kRegressionFilterWeights) {
                    filteredRegressions.emplace_back(channelCount, 4, weights.current, weights.previous);
                    singleFrameFilteredRegressions.emplace_back(channelCount, 4, weights.current, weights.previous);
                }
            }
            if (compareDbRegression) {
                for (const auto window : regressionWindows) {
                    regressions.emplace_back(channelCount, window);
                    singleFrameRegressions.emplace_back(channelCount, window);
                }
            }
            if (compareMagnitudeFilters) {
                for (const auto& candidate : kMagnitudeFilterCandidates) {
                    magnitudeComparisons.emplace_back(channelCount, candidate.weights, candidate.decibels);
                    singleFrameComparisons.emplace_back(channelCount, candidate.weights, candidate.decibels);
                }
            }
            const auto pAnalysisTrack = Track::newTemporary();
            AnalyzerSilence analyzer(config());
            ASSERT_TRUE(analyzer.initialize(AnalyzerTrack(pAnalysisTrack),
                    signalInfo.getSampleRate(),
                    signalInfo.getChannelCount(),
                    pContReadSource->frameLength()));
            bool rawSoundFound = false;
            SINT rawSoundChunkStart = 0;
            SINT contFrameIndex = pContReadSource->frameIndexMin();
            while (pContReadSource->frameIndexRange().containsIndex(contFrameIndex)) {
                const auto readFrameIndexRange =
                        mixxx::IndexRange::forward(contFrameIndex, kReadFrameCount);
                // Read next chunk of frames for Cont source without seeking
                const auto contSampleFrames =
                        pContReadSource->readSampleFrames(
                                mixxx::WritableSampleFrames(
                                        readFrameIndexRange,
                                        mixxx::SampleBuffer::WritableSlice(contReadData)));
                ASSERT_FALSE(contSampleFrames.frameIndexRange().empty());
                ASSERT_TRUE(contSampleFrames.frameIndexRange().isSubrangeOf(readFrameIndexRange));
                ASSERT_EQ(contSampleFrames.frameIndexRange().start(), readFrameIndexRange.start());
                contFrameIndex += contSampleFrames.frameLength();

                const SINT sampleCount =
                        pContReadSource->getSignalInfo().frames2samples(
                                contSampleFrames.frameLength());

                auto samples = std::span<const CSAMPLE>(&contReadData[0], sampleCount);

                ASSERT_TRUE(analyzer.processSamples(samples.data(), sampleCount));
                if (compareFilteredDbRegression) {
                    for (size_t i = 0; i < filteredRegressions.size(); ++i) {
                        auto& regression = filteredRegressions[i];
                        auto& singleFrame = singleFrameFilteredRegressions[i];
                        regression.process(samples);
                        for (SINT offset = 0; offset < sampleCount &&
                                        singleFrame.status() == DbRegressionComparison::Status::Pending;
                                offset += channelCount) {
                            singleFrame.process(samples.subspan(offset, channelCount));
                        }
                        ASSERT_EQ(regression.status(), singleFrame.status());
                        ASSERT_EQ(regression.rawFrame(), singleFrame.rawFrame());
                        ASSERT_EQ(regression.crossing(), singleFrame.crossing());
                    }
                }
                if (compareDbRegression) {
                    for (size_t i = 0; i < regressions.size(); ++i) {
                        regressions[i].process(samples);
                        for (SINT offset = 0; offset < sampleCount &&
                                        singleFrameRegressions[i].status() == DbRegressionComparison::Status::Pending;
                                offset += channelCount) {
                            singleFrameRegressions[i].process(samples.subspan(offset, channelCount));
                        }
                        ASSERT_EQ(regressions[i].status(), singleFrameRegressions[i].status());
                        ASSERT_EQ(regressions[i].rawFrame(), singleFrameRegressions[i].rawFrame());
                        ASSERT_EQ(regressions[i].crossing(), singleFrameRegressions[i].crossing());
                    }
                }
                if (compareMagnitudeFilters) {
                    for (size_t i = 0; i < magnitudeComparisons.size(); ++i) {
                        magnitudeComparisons[i].process(samples);
                        for (SINT offset = 0; offset < sampleCount &&
                                        singleFrameComparisons[i].crossing() < 0.0;
                                offset += channelCount) {
                            singleFrameComparisons[i].process(samples.subspan(offset, channelCount));
                        }
                        ASSERT_EQ(magnitudeComparisons[i].crossing(), singleFrameComparisons[i].crossing());
                    }
                }
                const SINT firstSoundSample = AnalyzerSilence::findFirstSoundInChunk(samples);
                if (!rawSoundFound && firstSoundSample < static_cast<SINT>(samples.size())) {
                    rawSoundFound = true;
                    rawSoundChunkStart = contSampleFrames.frameIndexRange().start() -
                            pContReadSource->frameIndexMin();
                    const QByteArray diagnosticsSuffix = qgetenv("MIXXX_COREAUDIO_DIAGNOSTICS");
                    if (!diagnosticsSuffix.isEmpty() &&
                            filePath.endsWith(QString::fromUtf8(diagnosticsSuffix))) {
                        const auto& signalInfo = pContReadSource->getSignalInfo();
                        qInfo() << "First sound PCM diagnostics:" << filePath
                                << "provider" << providerRegistration.getProvider()->getDisplayName()
                                << "chunk start frame" << contSampleFrames.frameIndexRange().start()
                                << "first sound sample" << firstSoundSample
                                << "channels" << signalInfo.frames2samples(1);
                        constexpr SINT kWindowStarts[] = {1088, 1408};
                        constexpr SINT kWindowFrameCount = 160;
                        constexpr SINT kFramesPerLine = 16;
                        for (const SINT windowStart : kWindowStarts) {
                            const SINT windowEnd = std::min(
                                    windowStart + kWindowFrameCount,
                                    contSampleFrames.frameLength());
                            for (SINT lineStart = windowStart; lineStart < windowEnd;
                                    lineStart += kFramesPerLine) {
                                values.clear();
                                const SINT lineEnd = std::min(lineStart + kFramesPerLine, windowEnd);
                                for (SINT frame = lineStart; frame < lineEnd; ++frame) {
                                    values.append(QString::number(
                                            samples[signalInfo.frames2samples(frame)], 'g', 9));
                                }
                                qInfo().noquote() << "First sound PCM channel 0, chunk-relative frame"
                                                  << lineStart << ":" << values.join(QStringLiteral(","));
                            }
                        }
                    }
                }
            }
            analyzer.storeResults(pAnalysisTrack);
            analyzer.cleanup();
            const auto firstSoundCue = pAnalysisTrack->findCueByType(mixxx::CueType::N60dBSound);
            ASSERT_TRUE(firstSoundCue);
            ASSERT_TRUE(rawSoundFound) << filePath.toStdString();
            const double chunkRelativeFrame = firstSoundCue->getPosition().value() - rawSoundChunkStart;
            const double legacyFrame = static_cast<double>(ref.firstSoundSample) /
                    signalInfo.frames2samples(1);
            const double deltaFrames = chunkRelativeFrame - legacyFrame;
            if (compareFilteredDbRegression) {
                for (size_t i = 0; i < filteredRegressions.size(); ++i) {
                    const auto& filteredRegression = filteredRegressions[i];
                    auto& regressionTotal = filteredRegressionTotals[i];
                    auto& discreteTotal = filteredDiscreteTotals[i];
                    const auto* weightName = kRegressionFilterWeights[i].name;
                    const auto status = filteredRegression.status();
                    if (status == DbRegressionComparison::Status::Pending) {
                        ++regressionTotal.missing;
                        ++discreteTotal.missing;
                    } else {
                        const double discreteDelta = filteredRegression.rawFrame() - rawSoundChunkStart - legacyFrame;
                        discreteTotal.maxAbsDelta = std::max(discreteTotal.maxAbsDelta, std::abs(discreteDelta));
                        discreteTotal.outsideOneFrame += std::abs(discreteDelta) > 1.0;
                        if (discreteDelta == 0.0) {
                            ++discreteTotal.exact;
                        } else if (discreteDelta < 0.0) {
                            ++discreteTotal.low;
                        } else {
                            ++discreteTotal.high;
                        }
                        if (status == DbRegressionComparison::Status::InsufficientHistory) {
                            ++regressionTotal.insufficient;
                            qInfo() << "Filtered dB regression invalid fixture:" << ref.path
                                    << "weights" << weightName << "insufficient history"
                                    << "filtered frame" << filteredRegression.rawFrame();
                        } else if (status == DbRegressionComparison::Status::NonpositiveSlope) {
                            ++regressionTotal.nonpositive;
                            qInfo() << "Filtered dB regression invalid fixture:" << ref.path
                                    << "weights" << weightName << "nonpositive slope"
                                    << "filtered frame" << filteredRegression.rawFrame();
                        } else {
                            const double crossing = filteredRegression.crossing();
                            const bool outside = crossing < filteredRegression.rawFrame() - 1.0 ||
                                    crossing > filteredRegression.rawFrame();
                            if (kRegressionFilterWeights[i].current == 1.f / 3 && !outside) {
                                const double expected = filteredRegression.rawFrame() == 0 ? 0.0 :
                                        std::max(0.0, std::round(crossing - 0.25));
                                EXPECT_DOUBLE_EQ(expected, firstSoundCue->getPosition().value())
                                        << ref.path.toStdString();
                            }
                            regressionTotal.outsideInterval += outside;
                            qInfo() << "Filtered dB regression fixture:" << ref.path
                                    << "provider" << providerRegistration.getProvider()->getDisplayName()
                                    << "weights" << weightName
                                    << "filtered frame" << filteredRegression.rawFrame()
                                    << "crossing" << crossing << "outside filtered interval" << outside
                                    << "reference" << legacyFrame << "discrete delta" << discreteDelta;
                            for (size_t j = 0; j < std::size(compensations); ++j) {
                                auto& result = regressionTotal.positions[j];
                                const double position = filteredRegression.rawFrame() == 0
                                        ? 0.0
                                        : std::max(0.0, std::round(crossing - compensations[j]));
                                const double delta = position - rawSoundChunkStart - legacyFrame;
                                result.maxAbsDelta = std::max(result.maxAbsDelta, std::abs(delta));
                                result.outsideOneFrame += std::abs(delta) > 1.0;
                                if (delta == 0.0) {
                                    ++result.exact;
                                } else if (delta < 0.0) {
                                    ++result.low;
                                } else {
                                    ++result.high;
                                }
                                qInfo() << "Filtered dB regression position:" << ref.path
                                        << "weights" << weightName
                                        << "compensation" << compensations[j]
                                        << "cue" << position - rawSoundChunkStart << "delta" << delta;
                            }
                        }
                    }
                }
            }
            if (compareDbRegression) {
                for (size_t i = 0; i < regressions.size(); ++i) {
                    const auto& regression = regressions[i];
                    auto& total = regressionTotals[i];
                    if (regression.status() == DbRegressionComparison::Status::Pending) {
                        ++total.missing;
                    } else if (regression.status() == DbRegressionComparison::Status::InsufficientHistory) {
                        ++total.insufficient;
                        qInfo() << "dB regression invalid fixture:" << ref.path
                                << "window" << regressionWindows[i] << "insufficient history"
                                << "raw frame" << regression.rawFrame();
                    } else if (regression.status() == DbRegressionComparison::Status::NonpositiveSlope) {
                        ++total.nonpositive;
                        qInfo() << "dB regression invalid fixture:" << ref.path
                                << "window" << regressionWindows[i] << "nonpositive slope"
                                << "raw frame" << regression.rawFrame();
                    } else {
                        const double crossing = regression.crossing();
                        const bool outside = crossing < regression.rawFrame() - 1.0 ||
                                crossing > regression.rawFrame();
                        total.outsideInterval += outside;
                        qInfo() << "dB regression fixture:" << ref.path
                                << "provider" << providerRegistration.getProvider()->getDisplayName()
                                << "window" << regressionWindows[i]
                                << "raw frame" << regression.rawFrame()
                                << "crossing" << crossing
                                << "outside raw interval" << outside
                                << "reference" << legacyFrame;
                        for (size_t j = 0; j < std::size(compensations); ++j) {
                            auto& result = total.positions[j];
                            const double position = std::max(0.0, std::round(crossing - compensations[j]));
                            const double delta = position - rawSoundChunkStart - legacyFrame;
                            result.maxAbsDelta = std::max(result.maxAbsDelta, std::abs(delta));
                            if (delta == 0.0) {
                                ++result.exact;
                            } else if (delta < 0.0) {
                                ++result.low;
                            } else {
                                ++result.high;
                            }
                            qInfo() << "dB regression position:" << ref.path
                                    << "window" << regressionWindows[i]
                                    << "compensation" << compensations[j]
                                    << "cue" << position - rawSoundChunkStart
                                    << "delta" << delta;
                        }
                    }
                }
            }
            if (compareMagnitudeFilters) {
                constexpr size_t kRawDbCandidateIndex = 13;
                ASSERT_GE(magnitudeComparisons[kRawDbCandidateIndex].crossing(), 0.0);
                EXPECT_EQ(firstSoundCue->getPosition().value(),
                        std::max(0.0, std::round(magnitudeComparisons[kRawDbCandidateIndex].crossing() + 0.5)))
                        << "raw dB comparison baseline mismatch: " << filePath.toStdString();
                for (size_t i = 0; i < magnitudeComparisons.size(); ++i) {
                    const double crossing = magnitudeComparisons[i].crossing();
                    for (size_t j = 0; j < std::size(compensations); ++j) {
                        auto& total = totals[i * std::size(compensations) + j];
                        if (crossing < 0.0) {
                            ++total.missing;
                            continue;
                        }
                        const double position = std::max(0.0, std::round(crossing - compensations[j]));
                        const double delta = position - rawSoundChunkStart - legacyFrame;
                        total.maxAbsDelta = std::max(total.maxAbsDelta, std::abs(delta));
                        if (delta == 0.0) {
                            ++total.exact;
                        } else if (delta < 0.0) {
                            ++total.low;
                        } else {
                            ++total.high;
                        }
                        qInfo() << "Magnitude filter fixture:" << ref.path
                                << "provider" << providerRegistration.getProvider()->getDisplayName()
                                << "weights current-to-oldest" << kMagnitudeFilterCandidates[i].name
                                << "compensation" << compensations[j]
                                << "fractional crossing" << crossing
                                << "reference" << legacyFrame
                                << "cue" << position - rawSoundChunkStart
                                << "delta" << delta;
                    }
                }
            }
            compared = true;
            const char* result;
            if (deltaFrames == 0.0) {
                ++exactMatches;
                result = "exact";
            } else if (deltaFrames < 0.0) {
                ++tooLow;
                result = "too low";
            } else {
                ++tooHigh;
                result = "too high";
            }
            qInfo() << "First sound cue comparison:" << ref.path
                    << "provider" << providerRegistration.getProvider()->getDisplayName()
                    << "chunk start frame" << rawSoundChunkStart
                    << "reference frame" << legacyFrame
                    << "saved cue frame" << chunkRelativeFrame
                    << "delta frames" << deltaFrames
                    << "result" << result;
            EXPECT_EQ(chunkRelativeFrame, legacyFrame)
                    << filePath.toStdString() << " "
                    << providerRegistration.getProvider()->getDisplayName().toStdString();
            break;
        }
        if (!compared) {
            ++skipped;
            qInfo() << "First sound cue comparison: skipped" << ref.path
                    << "no provider could open the fixture";
        }
    }
    qInfo() << "First sound cue comparison summary:"
            << "exact" << exactMatches
            << "too low" << tooLow
            << "too high" << tooHigh
            << "skipped" << skipped;
    if (compareFilteredDbRegression) {
        for (size_t i = 0; i < std::size(kRegressionFilterWeights); ++i) {
            const auto& discrete = filteredDiscreteTotals[i];
            const auto& total = filteredRegressionTotals[i];
            qInfo() << "Filtered discrete summary:" << "weights current-to-previous" << kRegressionFilterWeights[i].name
                    << "exact" << discrete.exact << "low" << discrete.low
                    << "high" << discrete.high << "missing" << discrete.missing
                    << "outside one frame" << discrete.outsideOneFrame
                    << "skipped" << skipped << "max absolute delta" << discrete.maxAbsDelta;
            for (size_t j = 0; j < std::size(compensations); ++j) {
                const auto& result = total.positions[j];
                qInfo() << "Filtered dB regression summary:" << "weights current-to-previous" << kRegressionFilterWeights[i].name
                        << "window" << 4 << "compensation" << compensations[j]
                        << "exact" << result.exact << "low" << result.low << "high" << result.high
                        << "outside interval" << total.outsideInterval
                        << "insufficient history" << total.insufficient
                        << "nonpositive slope" << total.nonpositive
                        << "missing" << total.missing << "skipped" << skipped
                        << "outside one frame" << result.outsideOneFrame
                        << "max absolute delta" << result.maxAbsDelta;
            }
        }
    }
    if (compareDbRegression) {
        for (size_t i = 0; i < std::size(regressionWindows); ++i) {
            const auto& total = regressionTotals[i];
            for (size_t j = 0; j < std::size(compensations); ++j) {
                const auto& result = total.positions[j];
                qInfo() << "dB regression summary:" << "window" << regressionWindows[i]
                        << "compensation" << compensations[j]
                        << "exact" << result.exact << "low" << result.low << "high" << result.high
                        << "outside interval" << total.outsideInterval
                        << "insufficient history" << total.insufficient
                        << "nonpositive slope" << total.nonpositive
                        << "missing" << total.missing << "skipped" << skipped
                        << "max absolute delta" << result.maxAbsDelta;
            }
        }
    }
    if (compareMagnitudeFilters) {
        for (size_t i = 0; i < kMagnitudeFilterCandidates.size(); ++i) {
            for (size_t j = 0; j < std::size(compensations); ++j) {
                const auto& total = totals[i * std::size(compensations) + j];
                qInfo() << "Magnitude filter summary:"
                        << "weights current-to-oldest" << kMagnitudeFilterCandidates[i].name
                        << "compensation" << compensations[j]
                        << "exact" << total.exact
                        << "low" << total.low
                        << "high" << total.high
                        << "missing crossing" << total.missing
                        << "skipped fixtures" << skipped
                        << "max absolute delta frames" << total.maxAbsDelta;
            }
        }
    }
}

TEST_F(SoundSourceProxyTest, getTypeFromFile) {
    QTemporaryDir tempDir;
    ASSERT_TRUE(tempDir.isValid());

    // Generate file names for the temporary file
    const QString filePathWithoutSuffix =
            tempDir.filePath("file_with_no_file_suffix");
    const QString filePathWithEmptySuffix =
            tempDir.filePath("file_with_empty_suffix.");
    const QString filePathWithUnknownSuffix =
            tempDir.filePath("file_with.unknown_suffix");
    const QString filePathWithWrongSuffix =
            tempDir.filePath("file_with_wrong_suffix.wav");
    const QString filePathWithUppercaseAndLeadingTrailingWhitespaceSuffix =
            tempDir.filePath("file_with_uppercase_suffix. MP3 ");

    // Create the temporary files by copying an existing file
    const QString validFilePath = getTestDir().filePath(QStringLiteral("id3-test-data/empty.mp3"));
    mixxxtest::copyFile(validFilePath, filePathWithoutSuffix);
    mixxxtest::copyFile(validFilePath, filePathWithEmptySuffix);
    mixxxtest::copyFile(validFilePath, filePathWithUnknownSuffix);
    mixxxtest::copyFile(validFilePath, filePathWithWrongSuffix);
    mixxxtest::copyFile(validFilePath, filePathWithUppercaseAndLeadingTrailingWhitespaceSuffix);

    ASSERT_STREQ(qPrintable("mp3"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(validFilePath))));

    EXPECT_STREQ(qPrintable("mp3"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(filePathWithoutSuffix))));
    EXPECT_STREQ(qPrintable("mp3"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(filePathWithEmptySuffix))));
    EXPECT_STREQ(qPrintable("mp3"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(filePathWithUnknownSuffix))));
    EXPECT_STREQ(qPrintable("mp3"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(filePathWithWrongSuffix))));
    EXPECT_STREQ(qPrintable("mp3"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(filePathWithUppercaseAndLeadingTrailingWhitespaceSuffix))));
}

TEST_F(SoundSourceProxyTest, getTypeFromMissingFile) {
    // Also verify that the shortened suffix ".aif" (case-insensitive) is
    // mapped to file type "aiff", independent of whether the file exists or not!
    const QFileInfo missingFileWithUppercaseSuffix(
            getTestDir().filePath(QStringLiteral("id3-test-data/missing_file.AIF")));

    ASSERT_FALSE(missingFileWithUppercaseSuffix.exists());

    EXPECT_STREQ(qPrintable("aiff"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(missingFileWithUppercaseSuffix))));
}

#ifdef __STEM__
TEST_F(SoundSourceProxyTest, getTypeFromMissingNIStemFile) {
    const QFileInfo missingFileWithUppercaseSuffix(
            getTestDir().filePath(QStringLiteral("id3-test-data/missing_file.stem.MP4")));

    ASSERT_FALSE(missingFileWithUppercaseSuffix.exists());

    // The missing file doesn't contain a STEM atom, so use the file extension
    EXPECT_STREQ(qPrintable("stem.mp4"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(missingFileWithUppercaseSuffix))));
}
#endif

TEST_F(SoundSourceProxyTest, getTypeFromAiffFile) {
    QTemporaryDir tempDir;
    ASSERT_TRUE(tempDir.isValid());

    // Verify that both suffixes are supported
    ASSERT_TRUE(SoundSourceProxy::isFileSuffixSupported(QStringLiteral("aif")));
    ASSERT_TRUE(SoundSourceProxy::isFileSuffixSupported(QStringLiteral("aiff")));

    const QString aiffFilePath = getTestFile(QStringLiteral(".aiff"));

    ASSERT_TRUE(QFileInfo::exists(aiffFilePath));
    ASSERT_STREQ(qPrintable("aiff"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(aiffFilePath))));

    const QString aiffFilePathWithShortenedSuffix =
            tempDir.filePath(QStringLiteral("cover-test.aif"));
    mixxxtest::copyFile(aiffFilePath, aiffFilePathWithShortenedSuffix);
    ASSERT_TRUE(QFileInfo::exists(aiffFilePathWithShortenedSuffix));

    EXPECT_STREQ(qPrintable("aiff"),
            qPrintable(mixxx::SoundSource::getTypeFromFile(
                    QFileInfo(aiffFilePathWithShortenedSuffix))));
}

TEST_F(SoundSourceProxyTest, updateTrackFromSourceFileMissing) {
    QTemporaryDir tempDir;
    ASSERT_TRUE(tempDir.isValid());

    ASSERT_TRUE(SoundSourceProxy::isFileTypeSupported(QStringLiteral("mp3")));

    const QString missingFilePath =
            tempDir.filePath(QStringLiteral("missing.mp3"));

    auto pTrack = Track::newTemporary(missingFilePath);
    ASSERT_EQ(SoundSourceProxy(pTrack).updateTrackFromSource(
                      SoundSourceProxy::UpdateTrackFromSourceMode::Once,
                      SyncTrackMetadataParams{}),
            SoundSourceProxy::UpdateTrackFromSourceResult::MetadataImportFailed);
}

TEST_F(SoundSourceProxyTest, handleWrongFileSuffix) {
    QTemporaryDir tempDir;
    ASSERT_TRUE(tempDir.isValid());

    ASSERT_TRUE(SoundSourceProxy::isFileTypeSupported(QStringLiteral("aiff")));
    ASSERT_TRUE(SoundSourceProxy::isFileTypeSupported(QStringLiteral("mp3")));

    const QString contentFileType = QStringLiteral("mp3");
    const QString wrongFileType = QStringLiteral("aiff");

    const QString contentFileTypePath = getTestFile(QStringLiteral("-png.mp3"));
    const QString wrongFileTypePath = tempDir.filePath(QStringLiteral("cover-test.aiff"));
    mixxxtest::copyFile(contentFileTypePath, wrongFileTypePath);

    auto pTrack = Track::newTemporary(wrongFileTypePath);
    ASSERT_TRUE(pTrack->getType().isEmpty());

    ASSERT_EQ(SoundSourceProxy(pTrack).updateTrackFromSource(
                      SoundSourceProxy::UpdateTrackFromSourceMode::Once,
                      SyncTrackMetadataParams{}),
            SoundSourceProxy::UpdateTrackFromSourceResult::MetadataImportedAndUpdated);
    EXPECT_STREQ(qPrintable(contentFileType), qPrintable(pTrack->getType()));

    // Change the file type back to the wrong file type after the initial import
    // and update from source once again to verify that the wrong type gets updated
    // to the correct type.
    pTrack->setType(wrongFileType);
    // The re-import of metadata should be skipped with UpdateTrackFromSourceMode::Once
    // and updateTrackFromSource() is supposed to return false.
    ASSERT_EQ(SoundSourceProxy(pTrack).updateTrackFromSource(
                      SoundSourceProxy::UpdateTrackFromSourceMode::Once,
                      SyncTrackMetadataParams{}),
            SoundSourceProxy::UpdateTrackFromSourceResult::NotUpdated);
    // But even though updateTrackFromSource() returned false the wrong file type
    // should have been fixed.
    EXPECT_STREQ(qPrintable(contentFileType), qPrintable(pTrack->getType()));
}

TEST_F(SoundSourceProxyTest, fileTypeWithCorrespondingSuffix) {
    const QString fileTypesWithCorrespondingSuffixes[] = {
        QStringLiteral("3gp"),
        QStringLiteral("3g2"),
        QStringLiteral("aac"),
        QStringLiteral("ac3"),
        QStringLiteral("aiff"),
        // Test fails for file type "caf" supported by SoundSourceSndfile
        // QStringLiteral("caf"),
        QStringLiteral("flac"),
        QStringLiteral("it"),
        QStringLiteral("m4a"),
        QStringLiteral("m4v"),
        QStringLiteral("med"),
#if !defined(__APPLE__)
        // Test fails on macOS for file type "mj2" supported by SoundSourceFFmpeg
        QStringLiteral("mj2"),
#endif
        QStringLiteral("med"),
        QStringLiteral("mod"),
        QStringLiteral("mov"),
        QStringLiteral("mp2"),
        QStringLiteral("mp3"),
        QStringLiteral("mp4"),
        QStringLiteral("ogg"),
        // Test fails for file type "okt" supported by SoundSourceModPlug
        // QStringLiteral("okt"),
        QStringLiteral("opus"),
        QStringLiteral("s3m"),
        QStringLiteral("stm"),
#ifdef __STEM__
        QStringLiteral("stem.mp4"),
        QStringLiteral("stem.m4a"),
#endif
        QStringLiteral("wav"),
        QStringLiteral("wma"),
        QStringLiteral("wv"),
        QStringLiteral("xm"),
    };
    for (const auto& fileType : fileTypesWithCorrespondingSuffixes) {
        // We only need to check the actually supported file types.
        // The result for unsupported file types is undefined.
        if (SoundSourceProxy::isFileTypeSupported(fileType)) {
            qInfo() << "Suffixes for file type"
                    << fileType
                    << ':'
                    << SoundSourceProxy::getFileSuffixesForFileType(fileType);
            EXPECT_TRUE(SoundSourceProxy::getFileSuffixesForFileType(fileType).contains(fileType));
        }
    }
}

TEST_F(SoundSourceProxyTest, fileSuffixWithDifferingType) {
    const std::tuple<QString, QString> fileSuffixesWithDifferingTypes[] = {
            {QStringLiteral("aif"), QStringLiteral("aiff")},
    };
    for (const auto& [fileSuffix, fileType] : fileSuffixesWithDifferingTypes) {
        EXPECT_EQ(SoundSourceProxy::isFileTypeSupported(fileType),
                SoundSourceProxy::isFileSuffixSupported(fileSuffix));
    }
}

TEST_F(SoundSourceProxyTest, freeModeGarbage) {
    // Try to load a file with an insane bitrate in the garbage before the real frame.
    QString filePath = getTestDir().filePath(
            QStringLiteral("id3-test-data/free_mode_garbage.mp3"));
    ASSERT_TRUE(SoundSourceProxy::isFileNameSupported(filePath));
    const auto fileUrl = QUrl::fromLocalFile(filePath);
    const auto providerRegistrations =
            SoundSourceProxy::allProviderRegistrationsForUrl(fileUrl);
    for (const auto& providerRegistration : providerRegistrations) {
        mixxx::AudioSourcePointer pContReadSource = openAudioSource(
                filePath,
                providerRegistration.getProvider());
        ASSERT_TRUE(pContReadSource != nullptr);
        break;
    }
}

TEST_F(SoundSourceProxyTest, taglibStringToEnumFileType) {
    const QStringList fileTypes = SoundSourceProxy::getSupportedFileTypes();
    for (const auto& fileType : fileTypes) {
        qDebug() << fileType;
        if (fileType != "okt" &&     // Oktalyzer
                fileType != "stm") { // "Scream Tracker";
            ASSERT_NE(mixxx::taglib::stringToEnumFileType(fileType),
                    mixxx::taglib::FileType::Unknown);
        }
    }
}
