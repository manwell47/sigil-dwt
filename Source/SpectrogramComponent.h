#pragma once

#include <JuceHeader.h>
#include <optional>
#include "EdgeMask.h"
#include "PluginProcessor.h"
#include "Widgets.h"

/**
 * Panel with the spectrum of the output over time, up to 24 kHz: the music in grey and the
 * watermark in colour. The levels of the past are kept, so changing the colours, the boost or the
 * size redraws all of it.
 */
class SpectrogramComponent : public juce::Component, public juce::Timer
{
public:
    SpectrogramComponent(SteganographyProcessor& p);
    ~SpectrogramComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void timerCallback() override;

    // The watermark is far too quiet to be seen at its real level, so by default it is drawn louder
    void setBoosted(bool shouldBeBoosted);
    bool isBoosted() const { return boosted; }
    float getWatermarkGain() const { return boosted ? 30.0f : 1.0f; }
    juce::String getScaleDescription() const;

    void setColourMap(ColourMap map);
    ColourMap getColourMapInUse() const { return colourMap; }
    std::function<void()> onColourMapChange;

    // Opacity of the image drawn over its band, to know what to expect
    void setPreviewOpacity(float opacity);

    // Real levels over the last half second, whatever the view shows. Headroom is what is left
    // up to 0 dBFS in the first channel, the only one that reaches the UI.
    float getWatermarkLevel() const { return watermarkLevel; }
    std::optional<float> getHeadroom() const { return headroom; }

    juce::Component& getPlot() { return plot; }

private:
    static constexpr float maxFrequency = 24000.0f; // So that the image is as large at 96 kHz
    static constexpr float silentLevel = -120.0f;

    // Redrawn at every new column, so it does as little as possible
    struct Plot : juce::Component
    {
        explicit Plot(SpectrogramComponent& o) : owner(o) { setOpaque(true); setInterceptsMouseClicks(false, false); }
        void paint(juce::Graphics& g) override { owner.paintPlot(g); }
        SpectrogramComponent& owner;
    };

    // Redrawn only when their figures change
    struct Scale : juce::Component
    {
        explicit Scale(std::function<void(juce::Graphics&)> p) : painter(std::move(p)) { setInterceptsMouseClicks(false, false); }
        void paint(juce::Graphics& g) override { painter(g); }
        std::function<void(juce::Graphics&)> painter;
    };

    void paintPlot(juce::Graphics& g);
    void paintFrequencyScale(juce::Graphics& g);
    void paintBandScale(juce::Graphics& g);
    void paintTimeScale(juce::Graphics& g);
    float getY(double frequency) const;

    double getRate() const;
    void measureLevels(float dry, float wet);
    void addColumn();
    void updateTimeTicks();
    void updateScales();

    void updateColours();
    void updateImage(float scale);
    void drawColumns(juce::int64 first, juce::int64 last);

    SteganographyProcessor& processor;

    Plot plot { *this };
    Scale frequencyScale { [this](juce::Graphics& g) { paintFrequencyScale(g); } };
    Scale bandScale { [this](juce::Graphics& g) { paintBandScale(g); } };
    Scale timeScale { [this](juce::Graphics& g) { paintTimeScale(g); } };
    ColourMapSelector colourMapSelector;
    SegmentedControl scaleSelector;
    juce::TextButton previewButton;
    juce::Rectangle<int> titleArea, readoutArea;

    bool boosted = true;
    ColourMap colourMap = ColourMap::inferno;
    float previewOpacity = 0.0f;
    juce::Image preview;
    int previewRevision = -1;

    steganography::SynthesisBand band;
    double shownRate = 0.0;

    float watermarkLevel = silentLevel;
    std::optional<float> headroom;
    double levelSum = 0.0;
    float peak = 0.0f;
    int levelCount = 0;
    int ticksWithoutAudio = 0;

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

    // Levels of the last columns, from -120 dB (0) to 0 dB (255), by columns
    static constexpr int maxColumns = 4096;
    static constexpr int numRows = 768;
    struct Level { juce::uint8 dry, wet; };
    std::vector<Level> levels = std::vector<Level>((size_t)maxColumns * numRows);
    std::vector<float> columnSeconds = std::vector<float>((size_t)maxColumns, 0.0f);
    juce::int64 numColumns = maxColumns; // As if there had been silence before

    struct Rgb { juce::uint8 r, g, b; };
    struct WetColour { Rgb colour; int alpha; };
    std::array<Rgb, 256> dryColours {};
    std::array<WetColour, 256> wetColours {};

    // Circular, one pixel of the screen per pixel: column n is at n % width
    juce::Image image;
    float imageScale = 1.0f;
    juce::int64 numDrawnColumns = 0;
    bool needsRedraw = true;

    struct TimeTick
    {
        int x, seconds;
        bool operator== (const TimeTick&) const = default;
    };
    std::vector<TimeTick> timeTicks;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SpectrogramComponent)
};
