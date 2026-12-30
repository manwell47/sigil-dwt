#pragma once

#include <JuceHeader.h>
#include <functional>
#include <vector>
#include "OfflineRenderer.h"

namespace steganography
{

struct DetectionResult
{
    /** Anything below is inconclusive: it does NOT mean that there is no watermark. */
    static constexpr double threshold = 0.2;

    double score = 0.0;  // Pearson correlation between the picture and the spectrogram, -1..1
    double offset = 0.0; // Seconds from the start of the audio to the first full image

    bool isDetected() const { return score >= threshold; }
};

/**
 * @brief Looks for a known image in the spectrogram of some audio. No UI, callable from any thread.
 *
 * Needs the same mask, targetFreq, duration and blanking as when it was rendered; the intensity
 * is ignored. Every repetition is averaged into one, each row is levelled, and the image is then
 * tried at every position of the cycle. The sample rate it was rendered at may be another one.
 *
 * @param progress     Optional, receives 0..1.
 * @param shouldCancel Optional, polled often. A cancelled search returns an empty result.
 */
DetectionResult detectWatermark(const std::vector<float>& audio,
                                double sampleRate,
                                const std::vector<float>& mask,
                                const RenderParameters& parameters,
                                const std::function<void(double)>& progress = {},
                                const std::function<bool()>& shouldCancel = {});

/** The same for the mix of all the channels of a file, of which only the first 10 minutes count. */
juce::Result detectWatermarkInFile(const juce::File& file,
                                   const std::vector<float>& mask,
                                   const RenderParameters& parameters,
                                   DetectionResult& result,
                                   const std::function<void(double)>& progress = {},
                                   const std::function<bool()>& shouldCancel = {});

} // namespace steganography
