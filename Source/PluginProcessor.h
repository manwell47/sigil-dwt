#pragma once

#include <JuceHeader.h>
#include "LockFreeBridge.h"
#include "OscillatorBank.h"

/**
 * Butterworth band pass around the watermark, 48 dB per octave on each side. Only measures: the
 * audio never goes through it. State variable sections, so that moving the band does not click.
 */
class BandFilter
{
public:
    void prepare(double newSampleRate, int numChannels)
    {
        sampleRate = newSampleRate;
        states.assign((size_t)numChannels, {});
        band = {};
    }

    void setBand(const steganography::SynthesisBand& newBand);

    void reset() { std::fill(states.begin(), states.end(), ChannelStates {}); }

    /** Sum of the absolute values of the filtered samples. */
    float sumOfMagnitudes(int channel, const float* input, int numSamples);

private:
    static constexpr int sectionsPerSide = 4;
    struct Section { float g, feedback, scale; };
    struct State { float s1 = 0.0f, s2 = 0.0f; };

    std::array<Section, sectionsPerSide * 2> sections {}; // High pass first, then low pass
    using ChannelStates = std::array<State, sectionsPerSide * 2>;
    std::vector<ChannelStates> states;
    steganography::SynthesisBand band;
    double sampleRate = 44100.0;
};

class SteganographyProcessor  : public juce::AudioProcessor
{
public:
    SteganographyProcessor();
    ~SteganographyProcessor() override;

    // APVTS (Parameters)
    juce::AudioProcessorValueTreeState treeState;
    juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

#ifndef JucePlugin_PreferredChannelConfigurations
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
#endif

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }

    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int index) override { juce::ignoreUnused(index); }
    const juce::String getProgramName (int index) override { juce::ignoreUnused(index); return {}; }
    void changeProgramName (int index, const juce::String& newName) override { juce::ignoreUnused(index, newName); }

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;
    
    // Image mask
    std::atomic<bool> hasValidMask { false };
    std::atomic<int> maskRevision { 0 }; // Changes with the mask, so that the UI knows when to repaint
    
    // Extracts the contours of the image and uses them as the mask. For a background thread.
    void processImage(const juce::Image& image);
    
    // Call this to inject a mask directly (e.g., for offline rendering)
    void setMaskDirectly(const std::vector<float>& newMask);
    
    // Copy of the current mask, empty if there is none. For any thread but the audio one.
    std::vector<float> getMaskCopy() const;
    
    // Last size of the window, 0 if it was never open. Saved with the state.
    std::atomic<int> editorWidth { 0 }, editorHeight { 0 };

    // Spectrogram FIFO for the UI (Interleaved: Dry, Wet, Dry, Wet)
    juce::AbstractFifo spectrogramFifo { 65536 };
    std::vector<float> spectrogramData = std::vector<float>(65536, 0.0f);
    std::vector<float> spectrogramPushBuffer;

private:
    // Processes at most maxBlockSize samples
    void processChunk (juce::AudioBuffer<float>& buffer);
    int maxBlockSize = 0;

    // Level of the music in the band of the watermark. Measured in fixed windows of about 11 ms,
    // whatever the block size, and interpolated: the value of one window is reached at the end of
    // the next one.
    static constexpr float envelopeFloor = 0.02f; // Level of the watermark in silence
    static constexpr float envelopeGain = 4.0f * juce::MathConstants<float>::sqrt2; // Applied to the mean absolute value
    void applyEnvelope (const juce::AudioBuffer<float>& input, float* wet);
    BandFilter envelopeFilter;
    int envelopeWindowSize = 512;
    int envelopePosition = 0;
    float envelopeSum = 0.0f;
    float envelopeStart = envelopeFloor, envelopeEnd = envelopeFloor;
    
    // Limiter removed for 100% audio transparency
    
    // Spectrogram Synthesis State
    static constexpr int numColumns = 320;
    // Fills `output` with the watermark before the envelope. False if it is all silence.
    bool synthesise (float* output, int numSamples);
    void startImage();
    void startColumn();
    void updateBand (float targetFreq);
    
    steganography::OscillatorBank oscillators;
    std::array<float, steganography::OscillatorBank::numRows> columnStart {}, columnEnd {};
    std::vector<float> wetBuffer;
    juce::LinearSmoothedValue<float> smoothedTargetFreq { 17000.0f };
    juce::LinearSmoothedValue<float> smoothedIntensity { 0.1f };

    // Injection State (Pacing & Blanking)
    enum class InjectionState { WaitingForImage, Injecting, Blanking };
    InjectionState injectionState = InjectionState::WaitingForImage;
    int currentColumn = 0;
    int columnPosition = 0;
    int columnLength = 1; // Fixed when the column starts
    int blankingPosition = 0;
    int samplesUntilBandUpdate = 0;
    int getSamplesPerColumn() const;
    int getBlankingSamples() const;
    
    // Concurrency / Async Image Processing
    steganography::LockFreeBridge maskBridge; // Read ONLY by the audio thread
    // Guards currentMask and serialises the writers of maskBridge. NEVER taken by the audio thread.
    juce::CriticalSection maskLock;
    std::vector<float> currentMask;
    void clearMask();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SteganographyProcessor)
};
