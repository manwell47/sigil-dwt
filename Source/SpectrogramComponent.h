#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"

class SpectrogramComponent : public juce::Component, public juce::Timer
{
public:
    SpectrogramComponent(SteganographyProcessor& p);
    ~SpectrogramComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void timerCallback() override;

    // The watermark is far too quiet to be seen at its real level, so by default it is drawn louder
    juce::TextButton boostButton;
    float getWatermarkGain() const { return boostButton.getToggleState() ? 30.0f : 1.0f; }
    
    // Real RMS level in dBFS over the last half second, whatever the view shows
    float getWatermarkLevel() const { return watermarkLevel; }

private:
    void updateBoostLabel();
    void measureLevel(float wet);
    static constexpr float silentLevel = -120.0f;
    float watermarkLevel = silentLevel;
    double levelSum = 0.0;
    int levelCount = 0;
    
    void drawNextLineOfSpectrogram();
    juce::Colour getDryColor(float amplitude) const;
    juce::Colour getWetColor(float amplitude) const;

    SteganographyProcessor& processor;
    
    // FFT Constants
    static constexpr auto fftOrder = 12; // 4096 size for very high frequency resolution
    static constexpr auto fftSize = 1 << fftOrder;
    
    juce::dsp::FFT forwardFFT { fftOrder };
    juce::dsp::WindowingFunction<float> window { fftSize, juce::dsp::WindowingFunction<float>::hann };
    
    std::vector<float> audioHistory = std::vector<float>(65536, 0.0f);
    std::vector<float> fftDataDry = std::vector<float>((size_t)fftSize * 2, 0.0f);
    std::vector<float> fftDataWet = std::vector<float>((size_t)fftSize * 2, 0.0f);
    int historyIndex = 0;
    
    int samplesSinceLastColumn = 0;
    int samplesPerColumn = 128; // ~344 columns per second at 44.1kHz (fast scrolling)
    
    juce::Image spectrogramImage;
    int nextDrawX = 0;
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SpectrogramComponent)
};
