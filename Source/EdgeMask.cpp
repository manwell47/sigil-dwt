#include "EdgeMask.h"
#include <algorithm>
#include <cmath>

namespace steganography
{

std::vector<float> computeEdgeMask(const juce::Image& image)
{
    juce::Image resized(juce::Image::ARGB, edgeMaskSize, edgeMaskSize, true);
    {
        juce::Graphics g(resized);
        g.drawImageWithin(image, 0, 0, edgeMaskSize, edgeMaskSize, juce::RectanglePlacement::centred, false);
    }

    constexpr size_t numElements = edgeMaskSize * edgeMaskSize;
    std::vector<float> rawAlpha(numElements, 0.0f);
    std::vector<float> rawLum(numElements, 0.0f);
    for (int y = 0; y < edgeMaskSize; ++y) {
        for (int x = 0; x < edgeMaskSize; ++x) {
            auto color = resized.getPixelAt(x, y);
            rawAlpha[y * edgeMaskSize + x] = color.getFloatAlpha();
            rawLum[y * edgeMaskSize + x] = 0.299f * color.getFloatRed() + 0.587f * color.getFloatGreen() + 0.114f * color.getFloatBlue();
        }
    }

    std::vector<float> edges(numElements, 0.0f);
    int width = edgeMaskSize;
    int height = edgeMaskSize;

    for (int y = 1; y < height - 1; ++y) {
        for (int x = 1; x < width - 1; ++x) {
            // Sobel on Alpha
            float gax = -rawAlpha[(y-1)*width + (x-1)] + rawAlpha[(y-1)*width + (x+1)]
                        -2.0f * rawAlpha[y*width + (x-1)] + 2.0f * rawAlpha[y*width + (x+1)]
                        -rawAlpha[(y+1)*width + (x-1)] + rawAlpha[(y+1)*width + (x+1)];
            float gay = -rawAlpha[(y-1)*width + (x-1)] - 2.0f * rawAlpha[(y-1)*width + x] - rawAlpha[(y-1)*width + (x+1)]
                        +rawAlpha[(y+1)*width + (x-1)] + 2.0f * rawAlpha[(y+1)*width + x] + rawAlpha[(y+1)*width + (x+1)];
            float magA = std::sqrt(gax*gax + gay*gay);

            // Sobel on Luminance
            float glx = -rawLum[(y-1)*width + (x-1)] + rawLum[(y-1)*width + (x+1)]
                        -2.0f * rawLum[y*width + (x-1)] + 2.0f * rawLum[y*width + (x+1)]
                        -rawLum[(y+1)*width + (x-1)] + rawLum[(y+1)*width + (x+1)];
            float gly = -rawLum[(y-1)*width + (x-1)] - 2.0f * rawLum[(y-1)*width + x] - rawLum[(y-1)*width + (x+1)]
                        +rawLum[(y+1)*width + (x-1)] + 2.0f * rawLum[(y+1)*width + x] + rawLum[(y+1)*width + (x+1)];
            float magL = std::sqrt(glx*glx + gly*gly);

            // Combine both edges
            float mag = std::max(magA, magL);

            // Soft clipping for beautiful anti-aliased lines
            edges[y*width + x] = std::min(1.0f, mag * 2.5f);
        }
    }

    return edges;
}

} // namespace steganography
