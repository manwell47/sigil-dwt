#pragma once

#include <JuceHeader.h>
#include <vector>

namespace steganography
{

static constexpr int edgeMaskSize = 320; // Rows and columns

/**
 * Contours of an image, fitted and centred in a square of edgeMaskSize x edgeMaskSize: the
 * strongest of the Sobel gradients of its alpha and luminance channels, from 0 to 1, by rows.
 */
std::vector<float> computeEdgeMask(const juce::Image& image);

} // namespace steganography
