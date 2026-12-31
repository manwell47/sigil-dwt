#pragma once

#include <JuceHeader.h>
#include <functional>
#include <vector>

namespace steganography
{

struct RenderParameters
{
    float targetFreq = 19000.0f;
    float intensity  = 0.15f;
    float duration   = 8.0f;
    float blanking   = 6.0f;
};

/**
 * @brief Watermarks a whole audio file into a 32-bit float WAV. No UI, callable from any thread.
 *
 * The result is written to a temporary file next to `output` and only replaces it
 * once complete: on error or cancellation a previous `output` is left untouched.
 *
 * @param progress     Optional, receives 0..1 after each block.
 * @param shouldCancel Optional, polled before each block.
 */
juce::Result renderFile(const juce::File& input,
                        const juce::File& output,
                        const RenderParameters& parameters,
                        const std::vector<float>& mask,
                        const std::function<void(double)>& progress = {},
                        const std::function<bool()>& shouldCancel = {});

} // namespace steganography
