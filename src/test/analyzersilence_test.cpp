#include "analyzer/analyzersilence.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "analyzer/analyzertrack.h"
#include "engine/engine.h"
#include "test/mixxxtest.h"
#include "track/track.h"

namespace {

constexpr mixxx::audio::ChannelCount kChannelCount = mixxx::kEngineChannelOutputCount;
constexpr int kTrackLengthFrames = 100000;
constexpr double kTonePitchHz = 1000.0; // 1kHz

class AnalyzerSilenceTest : public MixxxTest {
  protected:
    AnalyzerSilenceTest()
            : analyzerSilence(config()),
              nTrackSampleDataLength(0) {
    }

    void SetUp() override {
        pTrack = Track::newTemporary();
        pTrack->setAudioProperties(
                mixxx::audio::ChannelCount(kChannelCount),
                mixxx::audio::SampleRate(44100),
                mixxx::audio::Bitrate(),
                mixxx::Duration::fromSeconds(kTrackLengthFrames / 44100.0));

        nTrackSampleDataLength = kChannelCount * kTrackLengthFrames;
        pTrackSampleData.resize(nTrackSampleDataLength);
    }

    void TearDown() override {
    }

    void analyzeTrack() {
        analyzerSilence.initialize(AnalyzerTrack(pTrack),
                pTrack->getSampleRate(),
                mixxx::audio::ChannelCount(kChannelCount),
                kTrackLengthFrames);
        analyzerSilence.processSamples(pTrackSampleData.data(), nTrackSampleDataLength);
        analyzerSilence.storeResults(pTrack);
        analyzerSilence.cleanup();
    }

  protected:
    AnalyzerSilence analyzerSilence;
    TrackPointer pTrack;
    std::vector<CSAMPLE> pTrackSampleData;
    SINT nTrackSampleDataLength; // in samples
};

TEST_F(AnalyzerSilenceTest, SilenceTrack) {
    // Fill the entire buffer with silence
    for (SINT i = 0; i < nTrackSampleDataLength; i++) {
        pTrackSampleData[i] = 0.0;
    }

    analyzeTrack();

    const mixxx::audio::FramePos cuePosition = pTrack->getMainCuePosition();
    EXPECT_EQ(mixxx::audio::kStartFramePos, cuePosition);

    CuePointer pIntroCue = pTrack->findCueByType(mixxx::CueType::Intro);
    EXPECT_EQ(mixxx::audio::kStartFramePos, pIntroCue->getPosition());
    EXPECT_DOUBLE_EQ(0.0, pIntroCue->getLengthFrames() * kChannelCount);

    CuePointer pOutroCue = pTrack->findCueByType(mixxx::CueType::Outro);
    EXPECT_EQ(mixxx::audio::kInvalidFramePos, pOutroCue->getPosition());
    EXPECT_DOUBLE_EQ(nTrackSampleDataLength, pOutroCue->getLengthFrames() * kChannelCount);
}

TEST_F(AnalyzerSilenceTest, EndToEndToneTrack) {
    // Fill the entire buffer with 1 kHz tone
    double omega = 2.0 * M_PI * kTonePitchHz / pTrack->getSampleRate();
    for (int i = 0; i < nTrackSampleDataLength; i++) {
        pTrackSampleData[i] = static_cast<CSAMPLE>(cos(i / kChannelCount * omega));
    }

    analyzeTrack();

    const mixxx::audio::FramePos cuePosition = pTrack->getMainCuePosition();
    EXPECT_EQ(mixxx::audio::FramePos(0), cuePosition);

    CuePointer pIntroCue = pTrack->findCueByType(mixxx::CueType::Intro);
    EXPECT_EQ(mixxx::audio::FramePos(0), pIntroCue->getPosition());
    EXPECT_DOUBLE_EQ(0.0 / kChannelCount, pIntroCue->getLengthFrames());

    CuePointer pOutroCue = pTrack->findCueByType(mixxx::CueType::Outro);
    EXPECT_EQ(mixxx::audio::kInvalidFramePos, pOutroCue->getPosition());
    EXPECT_DOUBLE_EQ(nTrackSampleDataLength / kChannelCount, pOutroCue->getLengthFrames());
}

TEST_F(AnalyzerSilenceTest, ToneTrackWithSilence) {
    // Fill the first quarter with silence
    for (int i = 0; i < nTrackSampleDataLength / 4; i++) {
        pTrackSampleData[i] = 0.0;
    }

    // Fill the middle with 1 kHz tone
    double omega = 2.0 * M_PI * kTonePitchHz / pTrack->getSampleRate();
    for (int i = nTrackSampleDataLength / 4; i < 3 * nTrackSampleDataLength / 4; i++) {
        pTrackSampleData[i] = static_cast<CSAMPLE>(cos(i / kChannelCount * omega));
    }

    // Fill the last quarter with silence
    for (int i = 3 * nTrackSampleDataLength / 4; i < nTrackSampleDataLength; i++) {
        pTrackSampleData[i] = 0.0;
    }

    analyzeTrack();

    const mixxx::audio::FramePos cuePosition = pTrack->getMainCuePosition();
    EXPECT_DOUBLE_EQ(nTrackSampleDataLength / 4 - kChannelCount, cuePosition.toEngineSamplePos());

    CuePointer pIntroCue = pTrack->findCueByType(mixxx::CueType::Intro);
    EXPECT_DOUBLE_EQ(nTrackSampleDataLength / 4 - kChannelCount, pIntroCue->getPosition().toEngineSamplePos());
    EXPECT_DOUBLE_EQ(0.0, pIntroCue->getLengthFrames());

    CuePointer pOutroCue = pTrack->findCueByType(mixxx::CueType::Outro);
    EXPECT_EQ(mixxx::audio::kInvalidFramePos, pOutroCue->getPosition());
    EXPECT_DOUBLE_EQ(3 * nTrackSampleDataLength / 4 / kChannelCount, pOutroCue->getLengthFrames());
}

TEST_F(AnalyzerSilenceTest, ToneTrackWithSilenceInTheMiddle) {
    double omega = 2.0 * M_PI * kTonePitchHz / pTrack->getSampleRate();
    int oneFifthOfTrackLength = nTrackSampleDataLength / 5;

    // Fill the first fifth with silence
    for (int i = 0; i < oneFifthOfTrackLength; i++) {
        pTrackSampleData[i] = 0.0;
    }

    // Fill the second fifth with 1 kHz tone
    for (int i = oneFifthOfTrackLength; i < 2 * oneFifthOfTrackLength; i++) {
        pTrackSampleData[i] = static_cast<CSAMPLE>(cos(i / kChannelCount * omega));
    }

    // Fill the third fifth with silence
    for (int i = 2 * oneFifthOfTrackLength; i < 3 * oneFifthOfTrackLength; i++) {
        pTrackSampleData[i] = 0.0;
    }

    // Fill the fourth fifth with 1 kHz tone
    for (int i = 3 * oneFifthOfTrackLength; i < 4 * oneFifthOfTrackLength; i++) {
        pTrackSampleData[i] = static_cast<CSAMPLE>(cos(i / kChannelCount * omega));
    }

    // Fill the fifth fifth with silence
    for (int i = 4 * oneFifthOfTrackLength; i < nTrackSampleDataLength; i++) {
        pTrackSampleData[i] = 0.0;
    }

    analyzeTrack();

    const mixxx::audio::FramePos cuePosition = pTrack->getMainCuePosition();
    EXPECT_DOUBLE_EQ(oneFifthOfTrackLength / kChannelCount - 1, cuePosition.value());

    CuePointer pIntroCue = pTrack->findCueByType(mixxx::CueType::Intro);
    EXPECT_DOUBLE_EQ(oneFifthOfTrackLength - kChannelCount, pIntroCue->getPosition().toEngineSamplePos());
    EXPECT_DOUBLE_EQ(0.0, pIntroCue->getLengthFrames());

    CuePointer pOutroCue = pTrack->findCueByType(mixxx::CueType::Outro);
    EXPECT_EQ(mixxx::audio::kInvalidFramePos, pOutroCue->getPosition());
    EXPECT_DOUBLE_EQ(4 * oneFifthOfTrackLength, pOutroCue->getLengthFrames() * kChannelCount);
}

TEST_F(AnalyzerSilenceTest, RespectUserEdits) {
    // Arbitrary values
    const auto kManualCuePosition = mixxx::audio::FramePos::fromEngineSamplePos(
            0.2 * nTrackSampleDataLength);
    const auto kManualIntroPosition =
            mixxx::audio::FramePos::fromEngineSamplePos(
                    0.1 * nTrackSampleDataLength);
    const auto kManualOutroPosition =
            mixxx::audio::FramePos::fromEngineSamplePos(
                    0.9 * nTrackSampleDataLength);

    pTrack->setMainCuePosition(kManualCuePosition);

    CuePointer pIntroCue = pTrack->createAndAddCue(
            mixxx::CueType::Intro,
            Cue::kNoHotCue,
            kManualIntroPosition,
            mixxx::audio::kInvalidFramePos);

    CuePointer pOutroCue = pTrack->createAndAddCue(
            mixxx::CueType::Outro,
            Cue::kNoHotCue,
            mixxx::audio::kInvalidFramePos,
            kManualOutroPosition);

    // Fill the first half with silence
    for (int i = 0; i < nTrackSampleDataLength / 2; i++) {
        pTrackSampleData[i] = 0.0;
    }

    // Fill the second half with 1 kHz tone
    double omega = 2.0 * M_PI * kTonePitchHz / pTrack->getSampleRate();
    for (int i = nTrackSampleDataLength / 2; i < nTrackSampleDataLength; i++) {
        pTrackSampleData[i] = static_cast<CSAMPLE>(sin(i / kChannelCount * omega));
    }

    analyzeTrack();

    mixxx::audio::FramePos cuePosition = pTrack->getMainCuePosition();
    EXPECT_EQ(kManualCuePosition, cuePosition);

    EXPECT_EQ(kManualIntroPosition, pIntroCue->getPosition());
    EXPECT_DOUBLE_EQ(0.0, pIntroCue->getLengthFrames());

    EXPECT_EQ(mixxx::audio::kInvalidFramePos, pOutroCue->getPosition());
    EXPECT_DOUBLE_EQ(kManualOutroPosition.value(), pOutroCue->getLengthFrames());
}

TEST_F(AnalyzerSilenceTest, FilteredFirstSoundPreservesHistoryAcrossChunks) {
    pTrackSampleData[2] = 0.0015f;
    pTrackSampleData[4] = 0.0015f;
    ASSERT_TRUE(analyzerSilence.initialize(AnalyzerTrack(pTrack),
            pTrack->getSampleRate(),
            kChannelCount,
            kTrackLengthFrames));
    ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data(), 4));
    ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data() + 4,
            nTrackSampleDataLength - 4));
    analyzerSilence.storeResults(pTrack);
    EXPECT_EQ(mixxx::audio::FramePos(2), pTrack->getMainCuePosition());
    EXPECT_EQ(mixxx::audio::FramePos(2),
            pTrack->findCueByType(mixxx::CueType::N60dBSound)->getPosition());
}

TEST_F(AnalyzerSilenceTest, RawDbDetectsOppositePolarityAcrossChunks) {
    pTrackSampleData[2] = 0.0016f;
    pTrackSampleData[4] = -0.0006f;
    ASSERT_TRUE(analyzerSilence.initialize(AnalyzerTrack(pTrack),
            pTrack->getSampleRate(),
            kChannelCount,
            kTrackLengthFrames));
    ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data(), 4));
    ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data() + 4,
            nTrackSampleDataLength - 4));
    analyzerSilence.storeResults(pTrack);
    const auto cue = pTrack->findCueByType(mixxx::CueType::N60dBSound);
    ASSERT_TRUE(cue);
    EXPECT_EQ(mixxx::audio::FramePos(2), cue->getPosition());
    EXPECT_EQ(cue->getPosition(), pTrack->getMainCuePosition());
    EXPECT_TRUE(AnalyzerSilence::verifyFirstSound(
            std::span<const CSAMPLE>(pTrackSampleData).first(6),
            cue->getPosition(),
            kChannelCount));
}

TEST_F(AnalyzerSilenceTest, FilteredSoundAfterLastRawSoundAcrossChunks) {
    pTrackSampleData[2] = 0.0018f;
    pTrackSampleData[4] = 0.0004f;
    ASSERT_TRUE(analyzerSilence.initialize(AnalyzerTrack(pTrack),
            pTrack->getSampleRate(),
            kChannelCount,
            kTrackLengthFrames));
    ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data(), 4));
    ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data() + 4,
            nTrackSampleDataLength - 4));
    analyzerSilence.storeResults(pTrack);
    const auto cue = pTrack->findCueByType(mixxx::CueType::N60dBSound);
    ASSERT_TRUE(cue);
    EXPECT_EQ(mixxx::audio::FramePos(2), cue->getPosition());
    EXPECT_DOUBLE_EQ(1.0, cue->getLengthFrames());
}

TEST_F(AnalyzerSilenceTest, RawDbFirstSoundKeepsChannelsIndependent) {
    pTrackSampleData[2] = 0.0015f;
    pTrackSampleData[5] = 0.0015f;
    pTrackSampleData[6] = 0.0022f;
    analyzeTrack();
    EXPECT_EQ(mixxx::audio::FramePos(2), pTrack->getMainCuePosition());
}

TEST_F(AnalyzerSilenceTest, FilteredFirstSoundAtTrackStartIsZero) {
    pTrackSampleData[0] = 0.002f;
    analyzeTrack();
    EXPECT_EQ(mixxx::audio::FramePos(0), pTrack->getMainCuePosition());
}

TEST_F(AnalyzerSilenceTest, RawDbExactThresholdAtLastFrame) {
    pTrackSampleData[2] = 0.001f;
    ASSERT_TRUE(analyzerSilence.initialize(AnalyzerTrack(pTrack),
            pTrack->getSampleRate(), kChannelCount, 2));
    ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data(), 4));
    analyzerSilence.storeResults(pTrack);
    const auto cue = pTrack->findCueByType(mixxx::CueType::N60dBSound);
    ASSERT_TRUE(cue);
    EXPECT_EQ(mixxx::audio::FramePos(2), cue->getPosition());
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSoundFromTrackStart(
            std::span<const CSAMPLE>(pTrackSampleData).first(4),
            cue->getPosition(), kChannelCount).has_value());
}

TEST_F(AnalyzerSilenceTest, InterpolatedCrossingAcrossChunksAndChannels) {
    struct CrossingCase {
        CSAMPLE firstChannel;
        CSAMPLE secondChannel;
        SINT expectedFrame;
    };
    for (const auto& test : {CrossingCase{0.002f, 0.0f, 2},
                 CrossingCase{0.004f, 0.0f, 2},
                 CrossingCase{0.002f, 0.004f, 2}}) {
        SCOPED_TRACE(test.expectedFrame);
        pTrack = Track::newTemporary();
        std::fill(pTrackSampleData.begin(), pTrackSampleData.end(), 0.0f);
        pTrackSampleData[4] = test.firstChannel;
        pTrackSampleData[5] = test.secondChannel;
        ASSERT_TRUE(analyzerSilence.initialize(AnalyzerTrack(pTrack),
                mixxx::audio::SampleRate(44100),
                kChannelCount,
                kTrackLengthFrames));
        ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data(), 4));
        ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data() + 4, 2));
        analyzerSilence.storeResults(pTrack);
        const auto cue = pTrack->findCueByType(mixxx::CueType::N60dBSound);
        ASSERT_TRUE(cue);
        EXPECT_EQ(mixxx::audio::FramePos(test.expectedFrame), cue->getPosition());
    }
}

TEST_F(AnalyzerSilenceTest, RawDbLoggedMacOSCrossings) {
    for (bool arm : {false, true}) {
        SCOPED_TRACE(arm ? "ARM" : "Intel");
        pTrack = Track::newTemporary();
        pTrack->setAudioProperties(kChannelCount,
                mixxx::audio::SampleRate(44100),
                mixxx::audio::Bitrate(),
                mixxx::Duration::fromSeconds(kTrackLengthFrames / 44100.0));
        std::fill(pTrackSampleData.begin(), pTrackSampleData.end(), 0.0f);
        const std::vector<CSAMPLE> first = arm
                ? std::vector<CSAMPLE>{-0.0009765625f, -0.00100708008f, -0.0009765625f}
                : std::vector<CSAMPLE>{-0.000974378199f, -0.000998484436f, -0.00096949318f};
        pTrackSampleData[1134 * kChannelCount] = first[0];
        pTrackSampleData[1135 * kChannelCount] = first[1];
        pTrackSampleData[1136 * kChannelCount] = first[2];
        pTrackSampleData[1158 * kChannelCount] = arm ? 0.0009765625f : 0.000983190257f;
        pTrackSampleData[1159 * kChannelCount] = arm ? 0.0012512207f : 0.00125354575f;
        analyzeTrack();
        EXPECT_EQ(mixxx::audio::FramePos(1159), pTrack->getMainCuePosition());
    }
}

TEST_F(AnalyzerSilenceTest, VerifyFirstSound) {
    const std::vector<CSAMPLE> filteredTransition{
            0.0f, 0.0f, 0.0015f, 0.0f, 0.0015f, 0.0f};
    EXPECT_TRUE(AnalyzerSilence::verifyFirstSound(
            filteredTransition, mixxx::audio::FramePos(2), kChannelCount));
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
            filteredTransition, mixxx::audio::FramePos(1), kChannelCount));
    const std::vector<CSAMPLE> earlierFilteredSound{
            0.002f, 0.0f, 0.002f, 0.0f, 0.002f, 0.0f};
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
            earlierFilteredSound, mixxx::audio::FramePos(2), kChannelCount));
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
            std::span<const CSAMPLE>(filteredTransition).first(4),
            mixxx::audio::FramePos(2), kChannelCount));
    const std::vector<CSAMPLE> rawOnlyTransition{
            0.0f, 0.0f, 0.0f, 0.0f, 0.0015f, 0.0f};
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSoundFromTrackStart(
            rawOnlyTransition, mixxx::audio::FramePos(2), kChannelCount).has_value());
    const std::vector<CSAMPLE> trackStart{
            0.0f, 0.0f, 0.0f, 0.0f, 0.002f, 0.0f};
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSoundFromTrackStart(
            trackStart, mixxx::audio::FramePos(2), kChannelCount).has_value());
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
            trackStart, mixxx::audio::FramePos(2), mixxx::audio::ChannelCount(0)));
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
            trackStart, mixxx::audio::FramePos(0), kChannelCount));
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
            std::span<const CSAMPLE>(trackStart).first(5),
            mixxx::audio::FramePos(2), kChannelCount));
    const std::vector<CSAMPLE> firstFrame{0.002f, 0.0f};
    const std::vector<CSAMPLE> secondFrame{0.0f, 0.0f, 0.002f, 0.0f};
    EXPECT_TRUE(AnalyzerSilence::verifyFirstSound(
            firstFrame, mixxx::audio::FramePos(0), kChannelCount));
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
            firstFrame, mixxx::audio::FramePos(1), kChannelCount));
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
            secondFrame, mixxx::audio::FramePos(0), kChannelCount));
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSoundFromTrackStart(
            secondFrame, mixxx::audio::FramePos(1), kChannelCount).has_value());
}

TEST_F(AnalyzerSilenceTest, VerifyRawDbOppositePolarity) {
    const std::vector<CSAMPLE> positiveThenNegative{
            0.0f, 0.0f, 0.0016f, 0.0f, -0.0006f, 0.0f};
    const std::vector<CSAMPLE> negativeThenPositive{
            0.0f, 0.0f, -0.0016f, 0.0f, 0.0006f, 0.0f};
    const std::vector<CSAMPLE> belowThreshold{
            0.0f, 0.0f, 0.0014f, 0.0f, -0.0004f, 0.0f};
    for (const auto& samples : {positiveThenNegative, negativeThenPositive}) {
        EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
                samples, mixxx::audio::FramePos(1), kChannelCount));
        EXPECT_TRUE(AnalyzerSilence::verifyFirstSound(
                samples, mixxx::audio::FramePos(2), kChannelCount));
    }
    EXPECT_TRUE(AnalyzerSilence::verifyFirstSound(
            belowThreshold, mixxx::audio::FramePos(2), kChannelCount));
}

TEST_F(AnalyzerSilenceTest, VerifyOriginalSamplesWithFilter) {
    const CSAMPLE s[] = {
            0.0000f, 0.0000f,
            -0.0002f, -0.0002f,
            0.0004f, 0.0004f,
            -0.0008f, -0.0008f,
            0.0010f, 0.0010f,
            0.0011f, 0.0010f,
            -0.0020f, -0.0020f};
    const std::span<const CSAMPLE> samples = s;
    EXPECT_TRUE(AnalyzerSilence::verifyFirstSound(
            samples, mixxx::audio::FramePos(4), kChannelCount));
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSound(
            samples, mixxx::audio::FramePos(5), kChannelCount));
}

TEST_F(AnalyzerSilenceTest, NoFilteredCrossingFallsBackToRaw) {
    pTrackSampleData[2] = 0.0011f;
    analyzeTrack();
    EXPECT_EQ(mixxx::audio::FramePos(1), pTrack->getMainCuePosition());
    EXPECT_FALSE(AnalyzerSilence::verifyFirstSoundFromTrackStart(
            std::span<const CSAMPLE>(pTrackSampleData).first(8),
            mixxx::audio::FramePos(1), kChannelCount).has_value());
}

TEST_F(AnalyzerSilenceTest, RejectsIncompleteFramesWithoutAdvancing) {
    ASSERT_TRUE(analyzerSilence.initialize(AnalyzerTrack(pTrack),
            pTrack->getSampleRate(), kChannelCount, kTrackLengthFrames));
    pTrackSampleData[0] = 0.002f;
    EXPECT_FALSE(analyzerSilence.processSamples(pTrackSampleData.data(), 1));
    ASSERT_TRUE(analyzerSilence.processSamples(pTrackSampleData.data(), kChannelCount));
    analyzerSilence.storeResults(pTrack);
    EXPECT_EQ(mixxx::audio::FramePos(0), pTrack->getMainCuePosition());
}

TEST_F(AnalyzerSilenceTest, InvalidFilteredFitsUseEarlierRawCrossing) {
    struct TestCase {
        std::vector<CSAMPLE> mono;
        SINT expected;
    };
    const std::vector<TestCase> cases{
            {{0.00049816f, 0.00104572f, 0.00044894f, 0.00078194f,
                     0.00126604f, 0.00014137f, 0.00008625f, 0.00032042f,
                     0.00306065f}, 1},
            {{0.00018722f, 0.00095139f, 0.00060596f, 0.00099160f,
                     0.00076260f, 0.00066024f, 0.00132676f, 0.00021656f,
                     0.00058433f, 0.00223010f}, 6}};
    for (const auto& test : cases) {
        for (bool split : {false, true}) {
            SCOPED_TRACE(test.expected);
            SCOPED_TRACE(split);
            pTrack = Track::newTemporary();
            std::vector<CSAMPLE> samples(test.mono.size() * kChannelCount, 0.0f);
            for (size_t i = 0; i < test.mono.size(); ++i) {
                samples[i * kChannelCount] = test.mono[i];
            }
            ASSERT_TRUE(analyzerSilence.initialize(AnalyzerTrack(pTrack),
                    mixxx::audio::SampleRate(44100), kChannelCount,
                    static_cast<SINT>(test.mono.size())));
            if (split) {
                for (size_t i = 0; i < samples.size(); i += kChannelCount) {
                    ASSERT_TRUE(analyzerSilence.processSamples(samples.data() + i, kChannelCount));
                }
            } else {
                ASSERT_TRUE(analyzerSilence.processSamples(samples.data(), samples.size()));
            }
            analyzerSilence.storeResults(pTrack);
            EXPECT_EQ(mixxx::audio::FramePos(test.expected), pTrack->getMainCuePosition());
            EXPECT_TRUE(AnalyzerSilence::verifyFirstSound(
                    samples, mixxx::audio::FramePos(test.expected), kChannelCount));
        }
    }
}

} // namespace
