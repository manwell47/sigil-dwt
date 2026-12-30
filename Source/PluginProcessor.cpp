#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <BinaryData.h>

SteganographyProcessor::SteganographyProcessor()
#ifndef JucePlugin_PreferredChannelConfigurations
     : AudioProcessor (BusesProperties()
                     #if ! JucePlugin_IsMidiEffect
                      #if ! JucePlugin_IsSynth
                       .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                      #endif
                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                     #endif
                       ), treeState(*this, nullptr, "PARAMETERS", createParameterLayout())
#endif
{
    // The mask size depends on the neural network output (U2-Net is 320x320 = 102400)
    maskBridge.allocate(320 * 320);
    
    // Load ONNX model from BinaryData
    onnxWrapper.loadModel(BinaryData::model_onnx, BinaryData::model_onnxSize);
}

juce::AudioProcessorValueTreeState::ParameterLayout SteganographyProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    // Default values set to "Stealth" preset
    params.push_back(std::make_unique<juce::AudioParameterFloat>("targetFreq", "Target Frequency", 10000.0f, 22000.0f, 19000.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>("intensity", "Intensity", 0.0f, 1.0f, 0.15f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>("duration", "Duration (s)", 1.0f, 10.0f, 8.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>("blanking", "Blanking (s)", 0.0f, 10.0f, 6.0f));

    return { params.begin(), params.end() };
}

int SteganographyProcessor::getSamplesPerColumn() const
{
    float duration = treeState.getRawParameterValue("duration")->load();
    int samplesPerColumn = (int)((getSampleRate() * duration) / 320.0f);
    return std::max(1, samplesPerColumn);
}

int SteganographyProcessor::getBlankingSamples() const
{
    float blanking = treeState.getRawParameterValue("blanking")->load();
    return (int)(getSampleRate() * blanking);
}

SteganographyProcessor::~SteganographyProcessor()
{
}

void SteganographyProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    // Initialize DSP Modules
    maxBlockSize = samplesPerBlock;
    waveletProcessor.prepareToPlay(sampleRate, envelopeWindowSize, getTotalNumOutputChannels());
    
    // Allocate here so that the audio thread never has to
    approxBuffer.setSize(getTotalNumOutputChannels(), envelopeWindowSize / 2);
    detailBuffer.setSize(getTotalNumOutputChannels(), envelopeWindowSize / 2);
    envelopeWindow.setSize(getTotalNumOutputChannels(), envelopeWindowSize);
    envelopeWindow.clear();
    envelopePosition = 0;
    envelopeStart = envelopeEnd = measureEnvelope(); // That of silence
    
    juce::dsp::ProcessSpec spec;
    spec.sampleRate = sampleRate;
    spec.maximumBlockSize = samplesPerBlock;
    spec.numChannels = getTotalNumOutputChannels();
    
    spectrogramPushBuffer.resize(samplesPerBlock * 2, 0.0f);
    
    // Setup Oscillator Bank for Spectrogram Synthesis
    float targetFreq = treeState.getRawParameterValue("targetFreq")->load();
    smoothedTargetFreq.reset(sampleRate, 0.05); // 50ms smooth
    smoothedTargetFreq.setCurrentAndTargetValue(targetFreq);
    
    smoothedIntensity.reset(sampleRate, 0.05);
    smoothedIntensity.setCurrentAndTargetValue(treeState.getRawParameterValue("intensity")->load());
    
    oscillators.prepare(sampleRate, steganography::SynthesisBand::forTarget(targetFreq, sampleRate), juce::Random::getSystemRandom());
    wetBuffer.assign((size_t)samplesPerBlock, 0.0f);
    injectionState = InjectionState::WaitingForImage;
}

void SteganographyProcessor::releaseResources()
{
}

#ifndef JucePlugin_PreferredChannelConfigurations
bool SteganographyProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
  #if JucePlugin_IsMidiEffect
    juce::ignoreUnused (layouts);
    return true;
  #else
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    #if ! JucePlugin_IsSynth
    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;
    #endif

    return true;
  #endif
}
#endif

void SteganographyProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;
    
    if (maxBlockSize <= 0)
        return; // Not prepared
    
    // Some hosts exceed the block size announced in prepareToPlay
    for (int start = 0; start < buffer.getNumSamples(); start += maxBlockSize)
    {
        juce::AudioBuffer<float> chunk(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start,
                                       juce::jmin(maxBlockSize, buffer.getNumSamples() - start));
        processChunk(chunk);
    }
}

void SteganographyProcessor::processChunk (juce::AudioBuffer<float>& buffer)
{
    auto totalNumInputChannels  = getTotalNumInputChannels();
    auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear (i, 0, buffer.getNumSamples());

    // The DWT only analyses (envelope tracking): we DO NOT run processIDWT here.
    // By keeping the original `buffer` untouched, we guarantee 100% bit-perfect audio transparency 
    // for the dry signal.
    
    // Image Injection (Full Sample Rate)
    // Synthesize the image at the native sample rate and add directly to the final buffer.
    // This entirely bypasses the Db4 aliasing issue.
    const int numSamples = buffer.getNumSamples();
    const bool audible = synthesise(wetBuffer.data(), numSamples);
    
    applyEnvelope(buffer, wetBuffer.data());
    
    for (int i = 0; i < numSamples; ++i)
    {
        spectrogramPushBuffer[(size_t)(i * 2)] = buffer.getSample(0, i);
        spectrogramPushBuffer[(size_t)(i * 2 + 1)] = wetBuffer[(size_t)i];
    }
    
    // Additive energy injection
    if (audible)
        for (int ch = 0; ch < totalNumOutputChannels; ++ch)
            buffer.addFrom(ch, 0, wetBuffer.data(), numSamples);
    
    // DSP processing done.
    // The signal is 100% transparent except for the injected watermark. No limiting is applied.

    // 5. Push Interleaved Dry/Wet to Spectrogram FIFO
    if (numSamples > 0)
    {
        int freeSpace = spectrogramFifo.getFreeSpace();
        freeSpace &= ~1; // Ensure we only write complete pairs (even number of floats)
        
        int itemsToWrite = juce::jmin(numSamples * 2, freeSpace);
        if (itemsToWrite > 0)
        {
            int start1, block1, start2, block2;
            spectrogramFifo.prepareToWrite(itemsToWrite, start1, block1, start2, block2);
            
            if (block1 > 0)
                std::copy_n(spectrogramPushBuffer.data(), block1, spectrogramData.begin() + start1);
            if (block2 > 0)
                std::copy_n(spectrogramPushBuffer.data() + block1, block2, spectrogramData.begin() + start2);
                
            spectrogramFifo.finishedWrite(block1 + block2);
        }
    }
}

float SteganographyProcessor::measureEnvelope()
{
    waveletProcessor.processDWT(envelopeWindow, approxBuffer, detailBuffer);
    
    float detailEnergy = 0.0f;
    const int numChannels = detailBuffer.getNumChannels(), numSamples = detailBuffer.getNumSamples();
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const auto* detail = detailBuffer.getReadPointer(ch);
        for (int i = 0; i < numSamples; ++i)
            detailEnergy += std::abs(detail[i]);
    }
    return detailEnergy / (float)juce::jmax(1, numChannels * numSamples) + 0.05f; // floor
}

void SteganographyProcessor::applyEnvelope (const juce::AudioBuffer<float>& input, float* wet)
{
    const int numSamples = input.getNumSamples();
    for (int done = 0; done < numSamples;)
    {
        const int run = juce::jmin(numSamples - done, envelopeWindowSize - envelopePosition);
        for (int ch = 0; ch < envelopeWindow.getNumChannels(); ++ch)
            envelopeWindow.copyFrom(ch, envelopePosition, input, ch, done, run);
        
        const float slope = (envelopeEnd - envelopeStart) / (float)envelopeWindowSize;
        for (int i = 0; i < run; ++i)
            wet[done + i] *= 0.5f * (envelopeStart + slope * (float)(envelopePosition + i)); // 0.5: headroom
        
        done += run;
        envelopePosition += run;
        if (envelopePosition == envelopeWindowSize)
        {
            envelopePosition = 0;
            envelopeStart = envelopeEnd;
            envelopeEnd = measureEnvelope();
        }
    }
}

void SteganographyProcessor::updateBand (float targetFreq)
{
    oscillators.setBand(steganography::SynthesisBand::forTarget(targetFreq, getSampleRate()));
}

void SteganographyProcessor::startImage()
{
    injectionState = InjectionState::Injecting;
    currentColumn = 0;
    columnPosition = 0;
    
    // Nothing is sounding: there is nothing to smooth
    smoothedTargetFreq.setCurrentAndTargetValue(smoothedTargetFreq.getTargetValue());
    smoothedIntensity.setCurrentAndTargetValue(smoothedIntensity.getTargetValue());
    samplesUntilBandUpdate = 0;
    updateBand(smoothedTargetFreq.getTargetValue());
}

void SteganographyProcessor::startColumn()
{
    const auto& mask = maskBridge.getReadBuffer();
    const auto load = [&mask](auto& levels, int column)
    {
        for (size_t row = 0; row < levels.size(); ++row)
        {
            const float level = mask[row * numColumns + (size_t)column];
            levels[row] = level > 0.01f ? level : 0.0f;
        }
    };
    
    // Within an image, start from wherever the previous column ended: if the mask has just
    // been replaced, the new one fades in instead of clicking.
    if (currentColumn == 0)
        load(columnStart, 0);
    else
        columnStart = columnEnd;
    load(columnEnd, (currentColumn + 1) % numColumns);
    
    columnLength = getSamplesPerColumn();
    oscillators.startColumn(columnStart, columnEnd);
}

bool SteganographyProcessor::synthesise (float* output, int numSamples)
{
    // Between frequency updates, while the control moves
    constexpr int bandUpdateInterval = 32;
    
    std::fill_n(output, numSamples, 0.0f);
    smoothedTargetFreq.setTargetValue(treeState.getRawParameterValue("targetFreq")->load());
    smoothedIntensity.setTargetValue(treeState.getRawParameterValue("intensity")->load());
    const bool hasImage = hasValidMask.load();
    bool audible = false;
    
    for (int done = 0; done < numSamples;)
    {
        int run = numSamples - done;
        
        if (injectionState == InjectionState::WaitingForImage)
        {
            if (!hasImage)
                break;
            startImage();
        }
        else if (injectionState == InjectionState::Blanking)
        {
            run = juce::jmin(run, getBlankingSamples() - blankingPosition);
            if (run <= 0)
            {
                startImage();
                continue;
            }
            oscillators.skip(run);
            blankingPosition += run;
            done += run;
            continue;
        }
        
        if (columnPosition == 0)
        {
            startColumn();
            if (!hasImage && oscillators.isSilent())
            {
                injectionState = InjectionState::WaitingForImage;
                break;
            }
        }
        
        if (samplesUntilBandUpdate == 0 && smoothedTargetFreq.isSmoothing())
        {
            updateBand(smoothedTargetFreq.skip(bandUpdateInterval));
            samplesUntilBandUpdate = bandUpdateInterval;
        }
        
        run = juce::jmin(run, columnLength - columnPosition);
        if (samplesUntilBandUpdate > 0)
        {
            run = juce::jmin(run, samplesUntilBandUpdate);
            samplesUntilBandUpdate -= run;
        }
        
        const bool fading = smoothedIntensity.isSmoothing();
        if (oscillators.isSilent() || (!fading && smoothedIntensity.getTargetValue() == 0.0f))
        {
            oscillators.skip(run);
            smoothedIntensity.skip(run);
        }
        else
        {
            oscillators.render(output + done, columnPosition, columnLength, run);
            smoothedIntensity.applyGain(output + done, run);
            audible = true;
        }
        
        done += run;
        columnPosition += run;
        if (columnPosition >= columnLength)
        {
            columnPosition = 0;
            if (++currentColumn >= numColumns)
            {
                injectionState = InjectionState::Blanking;
                blankingPosition = 0;
            }
        }
    }
    return audible;
}

void SteganographyProcessor::processImageInference(const juce::Image& image)
{
    // Called by the Worker Thread
    const auto mask = onnxWrapper.processImage(image);
    if (mask.empty())
        return;
    
    setMaskDirectly(mask);
    // The image is part of the saved state: let the host know there is something to save
    updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
}

void SteganographyProcessor::setMaskDirectly(const std::vector<float>& newMask)
{
    const juce::ScopedLock lock(maskLock);
    auto& writeBuffer = maskBridge.getWriteBuffer();
    if (newMask.empty() || newMask.size() > writeBuffer.size())
        return;

    currentMask = newMask;
    std::copy(newMask.begin(), newMask.end(), writeBuffer.begin());
    maskBridge.swapWriteBuffer();
    hasValidMask.store(true);
}

void SteganographyProcessor::clearMask()
{
    const juce::ScopedLock lock(maskLock);
    currentMask.clear();
    auto& writeBuffer = maskBridge.getWriteBuffer();
    std::fill(writeBuffer.begin(), writeBuffer.end(), 0.0f);
    maskBridge.swapWriteBuffer();
    hasValidMask.store(false);
}

std::vector<float> SteganographyProcessor::getMaskCopy() const
{
    const juce::ScopedLock lock(maskLock);
    return currentMask;
}

juce::AudioProcessorEditor* SteganographyProcessor::createEditor()
{
    return new SteganographyEditor (*this);
}

// State: the parameter tree plus "version" and, if there is an image, "mask"
// (320x320 values quantised to 8 bits, compressed).
void SteganographyProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = treeState.copyState();
    state.setProperty("version", 1, nullptr);
    
    const auto mask = getMaskCopy();
    if (!mask.empty())
    {
        std::vector<juce::uint8> levels(mask.size());
        std::transform(mask.begin(), mask.end(), levels.begin(), [](float value) {
            return (juce::uint8)juce::roundToInt(juce::jlimit(0.0f, 1.0f, value) * 255.0f);
        });
        
        juce::MemoryOutputStream compressed;
        {
            juce::GZIPCompressorOutputStream gzip(compressed);
            gzip.write(levels.data(), levels.size());
        }
        state.setProperty("mask", compressed.getMemoryBlock(), nullptr);
    }
    
    if (const auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void SteganographyProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName(treeState.state.getType()))
        return; // Empty or corrupt: keep the current values
    
    auto state = juce::ValueTree::fromXml(*xml);
    const juce::var maskData = state["mask"];
    state.removeProperty("mask", nullptr);
    state.removeProperty("version", nullptr);
    treeState.replaceState(state);
    
    if (const auto* compressed = maskData.getBinaryData())
    {
        juce::MemoryInputStream stream(*compressed, false);
        juce::GZIPDecompressorInputStream gzip(stream);
        std::vector<juce::uint8> levels(320 * 320);
        if (gzip.read(levels.data(), (int)levels.size()) == (int)levels.size())
        {
            std::vector<float> mask(levels.size());
            std::transform(levels.begin(), levels.end(), mask.begin(), [](juce::uint8 level) { return level / 255.0f; });
            setMaskDirectly(mask);
        }
    }
    else
    {
        clearMask();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SteganographyProcessor();
}
