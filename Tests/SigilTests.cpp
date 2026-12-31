// Headless tests. Each test is its own CTest entry (`SigilTests <name>`), so a
// crash in one of them cannot hide the result of the others.
#include <JuceHeader.h>
#include <iostream>
#include <numeric>
#include <thread>
#include "EdgeMask.h"
#include "OfflineRenderer.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "WatermarkDetector.h"

namespace
{
constexpr double sampleRate = 48000.0;
constexpr int maskSize = 320;

using Buffer = juce::AudioBuffer<float>;
using steganography::RenderParameters;
using steganography::renderFile;

Buffer makeNoise(int channels, int samples, float gain = 0.25f)
{
    juce::Random random(42);
    Buffer buffer(channels, samples);
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < samples; ++i)
            buffer.setSample(ch, i, gain * (2.0f * random.nextFloat() - 1.0f));
    return buffer;
}

// Diagonal stripes covering the whole 0..1 range.
std::vector<float> makeMask()
{
    std::vector<float> mask((size_t)(maskSize * maskSize));
    for (int y = 0; y < maskSize; ++y)
        for (int x = 0; x < maskSize; ++x)
            mask[(size_t)(y * maskSize + x)] = (float)((x * 3 + y * 7) % 101) / 100.0f;
    return mask;
}

// Only the lowest row is lit: the watermark is a pure tone at exactly targetFreq.
std::vector<float> makeToneMask()
{
    std::vector<float> mask((size_t)(maskSize * maskSize), 0.0f);
    std::fill(mask.end() - maskSize, mask.end(), 1.0f);
    return mask;
}

void setParameter(SteganographyProcessor& processor, const char* id, float value)
{
    auto* parameter = processor.treeState.getParameter(id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

float getParameter(SteganographyProcessor& processor, const char* id)
{
    return processor.treeState.getRawParameterValue(id)->load();
}

void prepare(SteganographyProcessor& processor, int channels, int blockSize, double fs = sampleRate)
{
    juce::Random::getSystemRandom().setSeed(1);
    processor.setPlayConfigDetails(channels, channels, fs, blockSize);
    processor.prepareToPlay(fs, blockSize);
}

void processInBlocks(SteganographyProcessor& processor, Buffer& audio, int blockSize)
{
    juce::MidiBuffer midi;
    for (int start = 0; start < audio.getNumSamples(); start += blockSize)
    {
        // Heap copy of the exact block size, like a host would hand over.
        const int n = juce::jmin(blockSize, audio.getNumSamples() - start);
        Buffer block(audio.getNumChannels(), n);
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            block.copyFrom(ch, 0, audio, ch, start, n);
        processor.processBlock(block, midi);
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            audio.copyFrom(ch, start, block, ch, 0, n);
    }
}

int countNonFinite(const Buffer& audio)
{
    int count = 0;
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        for (int i = 0; i < audio.getNumSamples(); ++i)
            count += std::isfinite(audio.getSample(ch, i)) ? 0 : 1;
    return count;
}

int countDifferences(const Buffer& a, const Buffer& b)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        return std::numeric_limits<int>::max();

    int count = 0;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            count += (a.getSample(ch, i) == b.getSample(ch, i)) ? 0 : 1;
    return count;
}

void writeWav(const juce::File& file, const Buffer& audio)
{
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream(new juce::FileOutputStream(file));
    juce::WavAudioFormat format;
    auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions()
        .withSampleRate(sampleRate)
        .withNumChannels(audio.getNumChannels())
        .withBitsPerSample(32)
        .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
}

Buffer readWav(const juce::File& file)
{
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(new juce::FileInputStream(file), true));
    if (reader == nullptr)
        return {};
    Buffer audio((int)reader->numChannels, (int)reader->lengthInSamples);
    reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);
    return audio;
}

juce::MemoryBlock readBytes(const juce::File& file)
{
    juce::MemoryBlock bytes;
    file.loadFileAsData(bytes);
    return bytes;
}

int countRiffHeaders(const juce::File& file)
{
    const auto bytes = readBytes(file);
    const auto* data = static_cast<const char*>(bytes.getData());
    int count = 0;
    for (size_t i = 0; i + 4 <= bytes.getSize(); ++i)
        count += std::memcmp(data + i, "RIFF", 4) == 0 ? 1 : 0;
    return count;
}

// Frequency (Hz) with the most energy between 10 and 23 kHz.
double findPeakFrequency(const float* samples, int numSamples)
{
    double bestFrequency = 0.0, bestPower = -1.0;
    for (double f = 10000.0; f < 23000.0; f += 10.0)
    {
        double re = 0.0, im = 0.0;
        for (int i = 0; i < numSamples; ++i)
        {
            const double angle = juce::MathConstants<double>::twoPi * f * i / sampleRate;
            const double window = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / (numSamples - 1));
            re += window * samples[i] * std::cos(angle);
            im += window * samples[i] * std::sin(angle);
        }
        const double power = re * re + im * im;
        if (power > bestPower) { bestPower = power; bestFrequency = f; }
    }
    return bestFrequency;
}

double bandEnergyBelow(const Buffer& audio, double maxFrequency)
{
    constexpr int order = 15, size = 1 << order;
    jassert(audio.getNumSamples() >= size);
    std::vector<float> data((size_t)size * 2, 0.0f);
    std::copy_n(audio.getReadPointer(0), size, data.begin());
    juce::dsp::WindowingFunction<float>((size_t)size, juce::dsp::WindowingFunction<float>::hann).multiplyWithWindowingTable(data.data(), (size_t)size);
    juce::dsp::FFT(order).performFrequencyOnlyForwardTransform(data.data());

    double energy = 0.0;
    for (int bin = 0; bin < (int)(maxFrequency * size / sampleRate); ++bin)
        energy += (double)data[(size_t)bin] * data[(size_t)bin];
    return energy;
}

//==============================================================================
// Watermark measurements
struct Preset { const char* name; float targetFreq, intensity, duration, blanking; };
constexpr Preset stealth  { "Stealth",  19000.0f, 0.15f, 8.0f, 6.0f };
constexpr Preset balanced { "Balanced", 17000.0f, 0.4f,  4.0f, 3.0f };
constexpr Preset hd       { "HD",       16000.0f, 0.75f, 6.0f, 4.0f };
constexpr Preset dense    { "Dense",    15000.0f, 1.0f,  1.5f, 1.0f };

void setPreset(SteganographyProcessor& processor, const Preset& preset)
{
    setParameter(processor, "targetFreq", preset.targetFreq);
    setParameter(processor, "intensity", preset.intensity);
    setParameter(processor, "duration", preset.duration);
    setParameter(processor, "blanking", preset.blanking);
}

// Ring, frame, diagonal and bars of different widths, on black with silent edges.
std::vector<float> makePicture()
{
    std::vector<float> mask((size_t)(maskSize * maskSize), 0.0f);
    const auto stroke = [](float distance, float halfWidth) { return juce::jlimit(0.0f, 1.0f, halfWidth + 0.5f - std::abs(distance)); };
    for (int y = 0; y < maskSize; ++y)
        for (int x = 2; x < maskSize - 2; ++x)
        {
            const auto fx = (float)x, fy = (float)y;
            float value = stroke(std::hypot(fx - 85.0f, fy - 95.0f) - 55.0f, 6.0f);
            value = juce::jmax(value, stroke(juce::jmax(std::abs(fx - 230.0f), std::abs(fy - 95.0f)) - 55.0f, 5.0f));
            if (y > 180 && y < 300)
            {
                value = juce::jmax(value, stroke((fx - 40.0f) - (fy - 180.0f), 7.0f));
                value = juce::jmax(value, 0.7f * stroke(fx - 200.0f, 4.0f), stroke(fx - 230.0f, 8.0f), 0.5f * stroke(fx - 275.0f, 14.0f));
            }
            mask[(size_t)(y * maskSize + x)] = value;
        }
    return mask;
}

std::vector<float> blurred(const std::vector<float>& mask, float sigma)
{
    constexpr int radius = 5;
    auto source = mask;
    for (int stepX : { 1, 0 })
    {
        std::vector<float> result(source.size());
        for (int y = 0; y < maskSize; ++y)
            for (int x = 0; x < maskSize; ++x)
            {
                float sum = 0.0f, weights = 0.0f;
                for (int k = -radius; k <= radius; ++k)
                {
                    const float weight = std::exp(-0.5f * (float)(k * k) / (sigma * sigma));
                    const int px = juce::jlimit(0, maskSize - 1, x + k * stepX), py = juce::jlimit(0, maskSize - 1, y + k * (1 - stepX));
                    sum += weight * source[(size_t)(py * maskSize + px)];
                    weights += weight;
                }
                result[(size_t)(y * maskSize + x)] = sum / weights;
            }
        source = std::move(result);
    }
    return source;
}

// The band agreed for M1, written independently from the code under test.
double expectedTop(double base, double fs) { return juce::jmin(base + 5000.0, 0.49 * fs); }
double expectedLow(double base, double fs) { return juce::jmin(base, expectedTop(base, fs) - 2000.0); }

// Pearson correlation between the square root of the STFT magnitude (Hann 2048, hop 256),
// sampled where every pixel should be, and the mask blurred with sigma 1.2.
double measureLegibility(const Buffer& mark, const std::vector<float>& mask, const Preset& preset, double fs)
{
    constexpr int order = 11, size = 1 << order, hop = 256;
    juce::dsp::FFT fft(order);
    juce::dsp::WindowingFunction<float> window((size_t)size, juce::dsp::WindowingFunction<float>::hann, false);
    const auto reference = blurred(mask, 1.2f);
    const double low = expectedLow(preset.targetFreq, fs), top = expectedTop(preset.targetFreq, fs);
    const int samplesPerColumn = (int)(fs * preset.duration / maskSize);

    double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
    std::vector<float> data((size_t)size * 2);
    for (int x = 0; x < maskSize; ++x)
    {
        const int start = juce::roundToInt((double)x * samplesPerColumn / hop) * hop - size / 2;
        std::fill(data.begin(), data.end(), 0.0f);
        for (int i = 0; i < size; ++i)
            if (start + i >= 0 && start + i < mark.getNumSamples())
                data[(size_t)i] = mark.getSample(0, start + i);
        window.multiplyWithWindowingTable(data.data(), (size_t)size);
        fft.performFrequencyOnlyForwardTransform(data.data());
        for (int y = 0; y < maskSize; ++y)
        {
            const double frequency = top - (top - low) * y / (maskSize - 1);
            const double a = std::sqrt(data[(size_t)juce::jlimit(0, size / 2, juce::roundToInt(frequency * size / fs))]);
            const double b = reference[(size_t)(y * maskSize + x)];
            sa += a; sb += b; saa += a * a; sbb += b * b; sab += a * b;
        }
    }
    constexpr double n = maskSize * maskSize;
    return (n * sab - sa * sb) / std::sqrt((n * saa - sa * sa) * (n * sbb - sb * sb));
}

double legibilityInSilence(const Preset& preset, double fs)
{
    const auto mask = makePicture();
    SteganographyProcessor processor;
    setPreset(processor, preset);
    prepare(processor, 1, 512, fs);
    processor.setMaskDirectly(mask);
    Buffer audio(1, (int)(fs * preset.duration) + 2048);
    audio.clear();
    processInBlocks(processor, audio, 512);
    return measureLegibility(audio, mask, preset, fs);
}

// Averaged power spectrum (Hann, 50 % overlap) of the first channel.
std::vector<double> powerSpectrum(const Buffer& audio, int order)
{
    const int size = 1 << order;
    juce::dsp::FFT fft(order);
    juce::dsp::WindowingFunction<float> window((size_t)size, juce::dsp::WindowingFunction<float>::hann, false);
    std::vector<double> power((size_t)(size / 2 + 1), 0.0);
    std::vector<float> data((size_t)size * 2);
    for (int start = 0; start + size <= audio.getNumSamples(); start += size / 2)
    {
        std::fill(data.begin(), data.end(), 0.0f);
        std::copy_n(audio.getReadPointer(0, start), size, data.begin());
        window.multiplyWithWindowingTable(data.data(), (size_t)size);
        fft.performFrequencyOnlyForwardTransform(data.data());
        for (size_t bin = 0; bin < power.size(); ++bin)
            power[bin] += (double)data[bin] * data[bin];
    }
    return power;
}

double peakFrequency(const Buffer& audio, double fs)
{
    const auto power = powerSpectrum(audio, 14);
    return (double)(std::max_element(power.begin(), power.end()) - power.begin()) * fs / (1 << 14);
}

// Energy of `audio` below `frequency`, relative to its total energy.
double residueBelow(const Buffer& audio, double frequency, double fs)
{
    const auto power = powerSpectrum(audio, 14);
    const auto split = power.begin() + (int)(frequency * (1 << 14) / fs);
    const double below = std::accumulate(power.begin(), split, 0.0);
    return 10.0 * std::log10(below / (below + std::accumulate(split, power.end(), 0.0)));
}

// Noise that jumps between loud and quiet every 3001 samples.
Buffer makeSteppedNoise(int channels, int samples)
{
    constexpr float gains[] = { 1.0f, 0.1f, 0.5f, 0.02f, 0.8f };
    auto audio = makeNoise(channels, samples, 0.5f);
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < samples; ++i)
            audio.setSample(ch, i, audio.getSample(ch, i) * gains[(i / 3001) % 5]);
    return audio;
}

Buffer subtract(const Buffer& a, const Buffer& b)
{
    Buffer result(a);
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        result.addFrom(ch, 0, b, ch, 0, a.getNumSamples(), -1.0f);
    return result;
}

double energyOf(const Buffer& audio)
{
    double energy = 0.0;
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        for (int i = 0; i < audio.getNumSamples(); ++i)
            energy += (double)audio.getSample(ch, i) * audio.getSample(ch, i);
    return energy;
}

//==============================================================================
// The category is the name used on the command line.
struct Test : juce::UnitTest
{
    Test(const char* name, std::function<void(Test&)> b) : juce::UnitTest(name, name), body(std::move(b)) {}

    void runTest() override
    {
        folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("SigilTests_" + getName(), "");
        folder.createDirectory();
        beginTest(getName());
        body(*this);
        folder.deleteRecursively();
    }

    juce::File folder;
    std::function<void(Test&)> body;
};

//==============================================================================
Test blockSizes("block_sizes", [](Test& t)
{
    for (int blockSize : { 1, 2, 3, 63, 511, 512, 4096 })
    {
        SteganographyProcessor processor;
        prepare(processor, 2, blockSize);
        processor.setMaskDirectly(makeMask());
        auto audio = makeNoise(2, 8192);
        processInBlocks(processor, audio, blockSize);
        t.expectEquals(countNonFinite(audio), 0, "non-finite samples, block size " + juce::String(blockSize));
    }
});

Test oversizedBlock("oversized_block", [](Test& t)
{
    // A host may exceed the announced maximum: same output as regular blocks.
    Buffer results[2];
    for (int i = 0; i < 2; ++i)
    {
        SteganographyProcessor processor;
        prepare(processor, 2, 512);
        processor.setMaskDirectly(makeMask());
        results[i] = makeNoise(2, 8192);
        processInBlocks(processor, results[i], i == 0 ? 512 : 4096);
    }
    t.expectEquals(countDifferences(results[0], results[1]), 0);
});

Test sixChannelBlock("six_channel_block", [](Test& t)
{
    SteganographyProcessor processor;
    prepare(processor, 2, 512);
    processor.setMaskDirectly(makeMask());
    auto audio = makeNoise(6, 8192);
    processInBlocks(processor, audio, 512);
    t.expectEquals(countNonFinite(audio), 0);
});

Test sixChannelFile("six_channel_file", [](Test& t)
{
    const auto in = t.folder.getChildFile("in.wav"), out = t.folder.getChildFile("out.wav");
    writeWav(in, makeNoise(6, 4096));
    const auto result = renderFile(in, out, {}, makeMask());
    t.expect(result.failed(), "must be rejected");
    t.expect(result.getErrorMessage().contains("6"), "message must state the channel count: " + result.getErrorMessage());
    t.expect(!out.exists(), "must not create the output");
});

Test exportTwice("export_twice", [](Test& t)
{
    for (int channels : { 1, 2 })
    {
        const auto in = t.folder.getChildFile("in.wav"), out = t.folder.getChildFile("out.wav");
        const auto audio = makeNoise(channels, 20001); // odd length on purpose
        writeWav(in, audio);
        out.deleteFile();

        for (int i = 0; i < 2; ++i)
        {
            const auto result = renderFile(in, out, {}, makeMask());
            t.expect(result.wasOk(), result.getErrorMessage());
        }

        t.expectEquals(countRiffHeaders(out), 1, "RIFF headers");
        const auto rendered = readWav(out);
        t.expectEquals(rendered.getNumSamples(), audio.getNumSamples(), "length");
        t.expectEquals(rendered.getNumChannels(), channels, "channels");
        t.expect(countDifferences(rendered, audio) > 0, "the watermark must be present");
        t.expectEquals(t.folder.getNumberOfChildFiles(juce::File::findFiles), 2, "no temporary files left behind");
    }
});

Test cancelKeepsFile("cancel_keeps_file", [](Test& t)
{
    const auto in = t.folder.getChildFile("in.wav"), out = t.folder.getChildFile("out.wav");
    writeWav(in, makeNoise(2, 20000));
    out.replaceWithText("previous export");
    const auto before = readBytes(out);

    bool started = false;
    const auto result = renderFile(in, out, {}, makeMask(), [&](double) { started = true; }, [&] { return started; });

    t.expect(started, "must be cancelled half way");
    t.expect(result.failed(), "a cancelled render is not a success");
    t.expect(out.existsAsFile() && readBytes(out) == before, "previous file must be intact");
    t.expectEquals(t.folder.getNumberOfChildFiles(juce::File::findFiles), 2, "no temporary files left behind");
});

Test errorsKeepFiles("errors_keep_files", [](Test& t)
{
    const auto in = t.folder.getChildFile("in.wav"), out = t.folder.getChildFile("out.wav");
    writeWav(in, makeNoise(2, 4096));
    const auto original = readBytes(in);
    t.expect(renderFile(in, in, {}, makeMask()).failed(), "input == output must be rejected");
    t.expect(readBytes(in) == original, "input must be intact");

    const auto garbage = t.folder.getChildFile("garbage.wav");
    garbage.replaceWithText("not audio");
    out.replaceWithText("previous export");
    t.expect(renderFile(garbage, out, {}, makeMask()).failed(), "unreadable input");
    t.expectEquals(out.loadFileAsString(), juce::String("previous export"));

    t.expect(renderFile(in, t.folder.getChildFile("missing/out.wav"), {}, makeMask()).failed(), "unwritable output");
});

Test noInitialSweep("no_initial_sweep", [](Test& t)
{
    const auto in = t.folder.getChildFile("in.wav"), out = t.folder.getChildFile("out.wav");
    Buffer silence(2, 4096);
    silence.clear();
    writeWav(in, silence);

    juce::Random::getSystemRandom().setSeed(1);
    const auto result = renderFile(in, out, { 15000.0f, 1.0f, 1.5f, 1.0f }, makeToneMask());
    t.expect(result.wasOk(), result.getErrorMessage());

    const auto rendered = readWav(out);
    const double peak = rendered.getNumSamples() >= 512 ? findPeakFrequency(rendered.getReadPointer(0), 512) : 0.0;
    t.expectWithinAbsoluteError(peak, 15000.0, 50.0, "peak frequency of the first block");
    const double lastPeak = rendered.getNumSamples() >= 512
        ? findPeakFrequency(rendered.getReadPointer(0, rendered.getNumSamples() - 512), 512) : 0.0;
    t.expectWithinAbsoluteError(lastPeak, 15000.0, 50.0, "peak frequency of the last block");
});

Test stateRoundTrip("state_round_trip", [](Test& t)
{
    const auto mask = makeMask();
    juce::MemoryBlock withMask, withoutMask;
    {
        SteganographyProcessor source;
        source.getStateInformation(withoutMask);
        setParameter(source, "targetFreq", 16000.0f);
        setParameter(source, "intensity", 0.75f);
        setParameter(source, "duration", 6.0f);
        setParameter(source, "blanking", 4.0f);
        source.setMaskDirectly(mask);
        source.getStateInformation(withMask);
    }
    t.logMessage("state size: " + juce::String((juce::int64)withMask.getSize()) + " bytes");

    SteganographyProcessor restored;
    const int revision = restored.maskRevision.load();
    restored.setStateInformation(withMask.getData(), (int)withMask.getSize());
    t.expect(restored.maskRevision.load() != revision, "the UI must notice the new mask");
    t.expectWithinAbsoluteError(getParameter(restored, "targetFreq"), 16000.0f, 0.01f);
    t.expectWithinAbsoluteError(getParameter(restored, "intensity"), 0.75f, 1.0e-5f);
    t.expectWithinAbsoluteError(getParameter(restored, "duration"), 6.0f, 1.0e-5f);
    t.expectWithinAbsoluteError(getParameter(restored, "blanking"), 4.0f, 1.0e-5f);
    t.expect(restored.hasValidMask.load(), "mask must be restored");

    float maxError = 0.0f;
    const auto& restoredMask = restored.getMaskCopy();
    for (size_t i = 0; i < mask.size(); ++i)
        maxError = juce::jmax(maxError, std::abs(mask[i] - restoredMask[i]));
    t.expectLessOrEqual(maxError, 1.0f / 255.0f, "mask error");

    // A project saved without an image must come back without one.
    restored.setStateInformation(withoutMask.getData(), (int)withoutMask.getSize());
    t.expect(!restored.hasValidMask.load(), "mask must be cleared");
    t.expectWithinAbsoluteError(getParameter(restored, "targetFreq"), 19000.0f, 0.01f);
});

Test stateCorrupt("state_corrupt", [](Test& t)
{
    juce::MemoryBlock valid;
    {
        SteganographyProcessor source;
        setParameter(source, "targetFreq", 16000.0f);
        source.setMaskDirectly(makeMask());
        source.getStateInformation(valid);
    }

    juce::Random random(7);
    juce::MemoryBlock noise(5000), truncated(valid.getData(), valid.getSize() / 2);
    for (size_t i = 0; i < noise.getSize(); ++i)
        noise[i] = (char)random.nextInt(256);

    juce::MemoryBlock foreign;
    juce::AudioProcessor::copyXmlToBinary(juce::XmlElement("SomethingElse"), foreign);

    for (const auto& data : { juce::MemoryBlock(), noise, truncated, foreign })
    {
        SteganographyProcessor processor;
        processor.setStateInformation(data.getData(), (int)data.getSize());
        t.expectWithinAbsoluteError(getParameter(processor, "targetFreq"), 19000.0f, 0.01f);
        t.expectWithinAbsoluteError(getParameter(processor, "intensity"), 0.15f, 1.0e-5f);
        t.expect(!processor.hasValidMask.load());
    }
});

Test transparency("transparency", [](Test& t)
{
    const auto input = makeNoise(2, 48128);
    for (float intensity : { 0.0f, 0.4f })
    {
        SteganographyProcessor processor;
        setParameter(processor, "targetFreq", 17000.0f);
        setParameter(processor, "intensity", intensity);
        setParameter(processor, "duration", 4.0f);
        prepare(processor, 2, 512);
        processor.setMaskDirectly(makeMask());
        auto output = input;
        processInBlocks(processor, output, 512);

        if (intensity == 0.0f)
        {
            t.expectEquals(countDifferences(input, output), 0, "intensity 0 must be bit exact");
        }
        else
        {
            const double change = 10.0 * std::log10(bandEnergyBelow(output, 14000.0) / bandEnergyBelow(input, 14000.0));
            t.logMessage("level change below 14 kHz: " + juce::String(change, 6) + " dB");
            t.expect(countDifferences(input, output) > 0, "the watermark must be present");
            t.expectWithinAbsoluteError(change, 0.0, 0.01);
        }
    }
});

//==============================================================================
Test bandBelowNyquist("band_below_nyquist", [](Test& t)
{
    // One lit row at a time: the watermark is a pure tone at the frequency of that row.
    for (double fs : { 44100.0, 48000.0, 96000.0 })
        for (float base : { 10000.0f, 16000.0f, 19000.0f, 20500.0f, 22000.0f })
            for (int row : { 0, 100, 319 })
            {
                std::vector<float> mask((size_t)(maskSize * maskSize), 0.0f);
                std::fill_n(mask.begin() + row * maskSize, maskSize, 1.0f);
                SteganographyProcessor processor;
                setPreset(processor, { "", base, 1.0f, 1.0f, 0.0f });
                prepare(processor, 1, 512, fs);
                processor.setMaskDirectly(mask);
                Buffer audio(1, 16384);
                audio.clear();
                processInBlocks(processor, audio, 512);

                const double top = expectedTop(base, fs), low = expectedLow(base, fs);
                const auto label = juce::String(fs) + " Hz, base " + juce::String(base) + ", row " + juce::String(row);
                t.expectWithinAbsoluteError(peakFrequency(audio, fs), top - (top - low) * row / 319.0, 5.0, label);
                t.expectLessThan(peakFrequency(audio, fs), 0.49 * fs + 5.0, label);
            }
});

Test legibility("legibility", [](Test& t)
{
    // Measured with the engine of commit 7e7f90b.
    constexpr std::pair<Preset, double> baseline[] = { { stealth, 0.9120 }, { balanced, 0.9099 }, { hd, 0.9111 }, { dense, 0.8820 } };
    double stealth48 = 0.0;
    for (const auto& [preset, before] : baseline)
    {
        const double now = legibilityInSilence(preset, 48000.0);
        t.logMessage(juce::String(preset.name) + " 48k: " + juce::String(now, 4) + " (before " + juce::String(before, 4) + ")");
        t.expectGreaterOrEqual(now, 0.98 * before, preset.name);
        if (preset.targetFreq == stealth.targetFreq)
            stealth48 = now;
    }
    const double stealth44 = legibilityInSilence(stealth, 44100.0);
    t.logMessage("Stealth 44.1k: " + juce::String(stealth44, 4));
    t.expectGreaterOrEqual(stealth44, 0.95 * stealth48, "Stealth at 44.1 kHz");
});

Test blockInvariance("block_invariance", [](Test& t)
{
    // Crosses columns, blanking, level jumps and changes of every parameter. The changes land on
    // multiples of 2048, a block boundary in all the partitions.
    constexpr int segment = 16384, segments = 7;
    const auto input = makeSteppedNoise(2, segment * segments);
    const auto render = [&](std::vector<int> blockSizes)
    {
        SteganographyProcessor processor;
        setPreset(processor, { "", 17000.0f, 0.4f, 1.0f, 0.3f });
        prepare(processor, 2, *std::max_element(blockSizes.begin(), blockSizes.end()));
        processor.setMaskDirectly(makePicture());
        auto audio = input;
        juce::MidiBuffer midi;
        for (int position = 0, i = 0; position < audio.getNumSamples(); ++i)
        {
            if (position == 1 * segment) setParameter(processor, "targetFreq", 20000.0f);
            if (position == 2 * segment) setParameter(processor, "intensity", 0.0f);
            if (position == 3 * segment) setParameter(processor, "intensity", 1.0f);
            if (position == 5 * segment) setParameter(processor, "duration", 1.7f);
            const int n = blockSizes[(size_t)i % blockSizes.size()];
            Buffer block(audio.getArrayOfWritePointers(), 2, position, n);
            processor.processBlock(block, midi);
            position += n;
        }
        return audio;
    };

    const auto reference = render({ 512 });
    const double mark = energyOf(subtract(reference, input));
    for (const auto& blockSizes : std::vector<std::vector<int>> { { 64 }, { 2048 }, { 1, 511 }, { 1 } })
    {
        const double difference = 10.0 * std::log10(energyOf(subtract(render(blockSizes), reference)) / mark + 1.0e-20);
        const auto label = "blocks of " + juce::String(blockSizes.front()) + (blockSizes.size() > 1 ? "/" + juce::String(blockSizes.back()) : juce::String());
        t.logMessage(label + " against 512: " + juce::String(difference, 1) + " dB relative to the watermark");
        t.expectLessThan(difference, -90.0, label);
    }
});

Test envelopeResidue("envelope_residue", [](Test& t)
{
    const auto input = makeSteppedNoise(1, (int)(sampleRate * balanced.duration));
    for (int blockSize : { 64, 512, 2048 })
    {
        SteganographyProcessor processor;
        setPreset(processor, balanced);
        prepare(processor, 1, blockSize);
        processor.setMaskDirectly(makePicture());
        auto audio = input;
        processInBlocks(processor, audio, blockSize);
        const double residue = residueBelow(subtract(audio, input), 16000.0, sampleRate);
        t.logMessage("block " + juce::String(blockSize) + ": " + juce::String(residue, 1) + " dBc below 16 kHz");
        t.expectLessOrEqual(residue, -75.0, "block size " + juce::String(blockSize));
    }
});

//==============================================================================
// Mean envelope while `input` plays, read back from a watermark that is a single steady tone:
// watermark = 0.5 * intensity * envelope * sine.
double measureEnvelope(const Buffer& input, float targetFreq, double fs)
{
    SteganographyProcessor processor;
    setPreset(processor, { "", targetFreq, 1.0f, 10.0f, 0.0f });
    prepare(processor, input.getNumChannels(), 512, fs);
    processor.setMaskDirectly(makeToneMask());
    auto audio = input;
    processInBlocks(processor, audio, 512);
    const auto mark = subtract(audio, input);

    double sum = 0.0;
    const int first = input.getNumSamples() / 4; // Past the start of the filter and the envelope
    for (int i = first; i < mark.getNumSamples(); ++i)
        sum += std::abs(mark.getSample(0, i));
    return sum / (mark.getNumSamples() - first) * juce::MathConstants<double>::halfPi / 0.5;
}

// Agreed for M3: 0.02 in silence, plus 4 * sqrt(2) times the mean absolute value of the band.
constexpr double envelopeFloor = 0.02, envelopeGain = 4.0 * juce::MathConstants<double>::sqrt2;

Test envelopeBand("envelope_band", [](Test& t)
{
    // Noise that fills the band of the watermark exactly, always with the same RMS level.
    constexpr double rms = 0.1;
    constexpr int partials = 400;
    for (float base : { 19000.0f, 15000.0f })
        for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
        {
            const double low = expectedLow(base, fs), top = expectedTop(base, fs);
            juce::Random random(7);
            Buffer noise(1, (int)(fs * 0.5));
            noise.clear();
            for (int k = 0; k < partials; ++k)
            {
                const double step = juce::MathConstants<double>::twoPi * (low + (top - low) * (k + random.nextDouble()) / partials) / fs;
                const std::complex<double> rotation = std::polar(1.0, step);
                auto phasor = std::polar(rms * std::sqrt(2.0 / partials), juce::MathConstants<double>::twoPi * random.nextDouble());
                for (int i = 0; i < noise.getNumSamples(); ++i, phasor *= rotation)
                    noise.addSample(0, i, (float)phasor.real());
            }
            double mean = 0.0;
            const int first = noise.getNumSamples() / 4;
            for (int i = first; i < noise.getNumSamples(); ++i)
                mean += std::abs(noise.getSample(0, i));
            mean /= noise.getNumSamples() - first;

            const double expected = envelopeFloor + envelopeGain * mean;
            const double error = 20.0 * std::log10(measureEnvelope(noise, base, fs) / expected);
            const auto label = juce::String(fs) + " Hz, base " + juce::String(base);
            t.logMessage(label + ": " + juce::String(error, 2) + " dB");
            t.expectWithinAbsoluteError(error, 0.0, 1.0, label);
        }
});

Test envelopeRejection("envelope_rejection", [](Test& t)
{
    for (float base : { 19000.0f, 15000.0f })
        for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
        {
            Buffer tone(1, (int)(fs * 0.5));
            for (int i = 0; i < tone.getNumSamples(); ++i)
                tone.setSample(0, i, (float)std::sin(juce::MathConstants<double>::twoPi * std::fmod(5000.0 * i / fs, 1.0)));
            const double error = 20.0 * std::log10(measureEnvelope(tone, base, fs) / envelopeFloor);
            const auto label = "5 kHz at 0 dBFS, " + juce::String(fs) + " Hz, base " + juce::String(base);
            t.logMessage(label + ": " + juce::String(error, 2) + " dB over the floor");
            t.expectWithinAbsoluteError(error, 0.0, 1.0, label);
        }
});

Test silenceLevel("silence_level", [](Test& t)
{
    // 8 dB below the old floor of 0.05, which gave -52.4 dBFS for Stealth and -43.8 for Balanced.
    constexpr std::pair<Preset, double> limits[] = { { stealth, -59.5 }, { balanced, -51.0 } };
    for (const auto& [preset, limit] : limits)
    {
        SteganographyProcessor processor;
        setPreset(processor, preset);
        prepare(processor, 1, 512);
        processor.setMaskDirectly(makePicture());
        Buffer audio(1, (int)(sampleRate * preset.duration));
        audio.clear();
        processInBlocks(processor, audio, 512);
        const double level = 10.0 * std::log10(energyOf(audio) / audio.getNumSamples());
        t.logMessage(juce::String(preset.name) + ": " + juce::String(level, 1) + " dBFS in silence");
        t.expectLessOrEqual(level, limit, preset.name);
        t.expectGreaterOrEqual(level, limit - 3.0, preset.name);
    }
});

Test badSamples("bad_samples", [](Test& t)
{
    // A NaN from another plugin must not silence or corrupt the watermark for ever.
    SteganographyProcessor processor;
    setPreset(processor, { "", 17000.0f, 1.0f, 10.0f, 0.0f });
    prepare(processor, 1, 512);
    processor.setMaskDirectly(makeToneMask());
    auto broken = makeNoise(1, 512);
    broken.setSample(0, 100, std::numeric_limits<float>::quiet_NaN());
    broken.setSample(0, 200, std::numeric_limits<float>::infinity());
    processInBlocks(processor, broken, 512);
    Buffer audio(1, 8192);
    audio.clear();
    processInBlocks(processor, audio, 512);
    t.expectEquals(countNonFinite(audio), 0);
    t.expectGreaterThan(energyOf(audio), 0.0);
});

//==============================================================================
std::unique_ptr<SteganographyEditor> makeEditor(SteganographyProcessor& processor)
{
    return std::unique_ptr<SteganographyEditor>(static_cast<SteganographyEditor*>(processor.createEditor()));
}

// The type is only read when a processor is created.
std::unique_ptr<SteganographyProcessor> makeProcessor(juce::AudioProcessor::WrapperType type)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(type);
    auto processor = std::make_unique<SteganographyProcessor>();
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
    return processor;
}

// There is no message loop in the tests: do what the timers would, until the file is finished.
void waitForTask(SteganographyEditor& editor)
{
    editor.update();
    for (int i = 0; i < 3000 && editor.getActionButton().getButtonText() == "Cancel"; ++i)
    {
        juce::Thread::sleep(10);
        editor.update();
    }
}

Test spectrogramView("spectrogram_view", [](Test& t)
{
    SteganographyProcessor processor;
    setPreset(processor, balanced);
    prepare(processor, 1, 512);
    processor.setMaskDirectly(makeMask());

    SpectrogramComponent view(processor);
    view.setPreviewOpacity(0.0f);
    view.setSize(580, 400);
    auto& plot = view.getPlot();
    const auto takeSnapshot = [&] { return plot.createComponentSnapshot(plot.getLocalBounds()); };
    const auto measureBrightness = [&]
    {
        // Only the band of the watermark, 17 to 22 kHz, and its latest columns
        const auto picture = takeSnapshot();
        double sum = 0.0;
        for (int y = plot.getHeight() * 3 / 24; y < plot.getHeight() * 6 / 24; ++y)
            for (int x = plot.getWidth() - 30; x < plot.getWidth(); ++x)
                sum += picture.getPixelAt(x, y).getBrightness();
        return sum;
    };

    const double background = measureBrightness();
    Buffer audio(1, 30000);
    audio.clear();
    processInBlocks(processor, audio, 512);
    const double expectedLevel = 10.0 * std::log10(energyOf(audio) / audio.getNumSamples());
    const double expectedHeadroom = -20.0 * std::log10(audio.getMagnitude(0, audio.getNumSamples()));
    view.timerCallback();
    t.expectWithinAbsoluteError((double)view.getWatermarkLevel(), expectedLevel, 0.5, "the level shown must be the real one");
    t.expect(view.getHeadroom().has_value());
    t.expectWithinAbsoluteError((double)view.getHeadroom().value_or(0.0f), expectedHeadroom, 1.0, "headroom");

    // The scale also applies to what was already drawn
    double brightness[2] {};
    for (bool boosted : { true, false })
    {
        view.setBoosted(boosted);
        t.expectEquals(view.getWatermarkGain(), boosted ? 30.0f : 1.0f);
        t.expect(view.getScaleDescription().contains(boosted ? "30 (+29.5 dB)" : "real level"), "must state the scale: " + view.getScaleDescription());
        brightness[boosted ? 1 : 0] = measureBrightness() - background;
        t.expectWithinAbsoluteError((double)view.getWatermarkLevel(), expectedLevel, 0.5, "the level does not depend on the view");
    }
    t.logMessage("brightness, real / boosted: " + juce::String(brightness[0], 1) + " / " + juce::String(brightness[1], 1)
                 + "; level " + juce::String(expectedLevel, 1) + " dBFS");
    t.expectGreaterThan(brightness[1], 0.0);
    t.expectGreaterThan(brightness[1], 1.2 * brightness[0]);

    // Adding the columns little by little gives the same picture as drawing all of them again
    view.setBoosted(true);
    for (int i = 0; i < 5; ++i)
    {
        processInBlocks(processor, audio, 512);
        view.timerCallback();
        takeSnapshot();
    }
    const auto gradual = takeSnapshot();
    view.setColourMap(ColourMap::viridis);
    const auto otherColours = takeSnapshot();
    view.setColourMap(ColourMap::inferno);
    const auto redrawn = takeSnapshot();
    int differences = 0, changes = 0;
    for (int y = 0; y < gradual.getHeight(); ++y)
        for (int x = 0; x < gradual.getWidth(); ++x)
        {
            differences += gradual.getPixelAt(x, y) == redrawn.getPixelAt(x, y) ? 0 : 1;
            changes += gradual.getPixelAt(x, y) == otherColours.getPixelAt(x, y) ? 0 : 1;
        }
    t.expectEquals(differences, 0);
    t.expectGreaterThan(changes, 100, "another colour map must repaint the past");
});

Test colourMaps("colour_maps", [](Test& t)
{
    // Lightness (L*) must rise evenly, or the picture would show edges that are not there.
    for (auto map : { ColourMap::inferno, ColourMap::viridis, ColourMap::phosphor })
    {
        const auto getLightness = [colours = getColourMap(map)](int index)
        {
            const auto linear = [](juce::uint32 channel)
            {
                const double value = (channel & 255) / 255.0;
                return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
            };
            const double y = 0.2126 * linear(colours[index] >> 16) + 0.7152 * linear(colours[index] >> 8) + 0.0722 * linear(colours[index]);
            return y > 0.008856 ? 116.0 * std::cbrt(y) - 16.0 : 903.3 * y;
        };
        t.expectGreaterThan(getLightness(255) - getLightness(0), 70.0);
        const double step = (getLightness(255) - getLightness(0)) / 255.0;
        for (int i = 8; i < 256; i += 8)
            t.expectWithinAbsoluteError(getLightness(i) - getLightness(i - 8), 8.0 * step, 6.0 * step, "step " + juce::String(i));
    }
});

Test dropFiles("drop_files", [](Test& t)
{
    using Level = StatusBar::Level;
    const auto broken = t.folder.getChildFile("broken.png"), text = t.folder.getChildFile("notes.txt"), good = t.folder.getChildFile("good.png");
    const auto audio = t.folder.getChildFile("music.wav");
    broken.replaceWithText("not an image");
    text.replaceWithText("not an image");
    writeWav(audio, makeNoise(2, 48000 * 30)); // Two turns of Stealth
    juce::Image image(juce::Image::RGB, 64, 64, true);
    image.clear({ 16, 16, 32, 32 }, juce::Colours::white);
    {
        juce::FileOutputStream stream(good);
        juce::PNGImageFormat().writeImageToStream(image, stream);
    }

    for (auto type : { juce::AudioProcessor::wrapperType_Standalone, juce::AudioProcessor::wrapperType_VST3 })
    {
        const bool isStandalone = type == juce::AudioProcessor::wrapperType_Standalone;
        const auto processor = makeProcessor(type);
        const auto editor = makeEditor(*processor);
        const auto& status = editor->getStatusBar();
        const auto drop = [&](const juce::File& file)
        {
            editor->fileDragEnter({ file.getFullPathName() }, 0, 0);
            t.expect(editor->getDropOverlay().isVisible(), "must say what will happen");
            t.expect(!editor->getDropOverlay().getBounds().intersects(status.getBounds()), "must not cross the text of the status bar");
            editor->filesDropped({ file.getFullPathName() }, 0, 0);
            t.expect(!editor->getDropOverlay().isVisible());
        };

        for (const auto& file : { broken, text })
        {
            drop(file);
            t.expect(status.getMessage().contains(file.getFileName()), "must name the file: " + status.getMessage());
            t.expect(status.getLevel() == Level::error);
            t.expect(!processor->hasValidMask.load());
        }

        if (isStandalone)
        {
            drop(audio);
            t.expect(status.getMessage().contains("Load an image first"), status.getMessage());
        }

        drop(good);
        t.expect(status.getLevel() != Level::error, "a good image clears the error");
        for (int i = 0; i < 500 && !processor->hasValidMask.load(); ++i)
            juce::Thread::sleep(10);
        t.expect(processor->hasValidMask.load());

        if (isStandalone)
        {
            editor->setTab(SteganographyEditor::Tab::verify);
            drop(audio);
            waitForTask(*editor);
            t.expectEquals(editor->getVerifyPanel().getVerdict(), juce::String("Inconclusive"), "noise has no watermark");
        }
        else
        {
            drop(audio);
            t.expect(status.getLevel() == Level::error, "a DAW only takes images: " + status.getMessage());
        }
    }
});

Test fileTasks("file_tasks", [](Test& t)
{
    // Render and verify through the editor, without any dialog.
    const auto processor = makeProcessor(juce::AudioProcessor::wrapperType_Standalone);
    processor->setMaskDirectly(makePicture());
    setPreset(*processor, balanced);
    const auto editor = makeEditor(*processor);
    const auto in = t.folder.getChildFile("in.wav"), out = t.folder.getChildFile("out.wav"), surround = t.folder.getChildFile("surround.wav");
    writeWav(in, makeNoise(1, 48000 * 20, 0.02f));
    writeWav(surround, makeNoise(6, 4096));

    editor->startOfflineRender(in, out);
    waitForTask(*editor);
    t.expect(editor->getStatusBar().getMessage().contains(out.getFileName()), editor->getStatusBar().getMessage());
    t.expect(out.existsAsFile());

    editor->setTab(SteganographyEditor::Tab::verify);
    editor->startDetection(out);
    waitForTask(*editor);
    t.expectEquals(editor->getVerifyPanel().getVerdict(), juce::String("Watermark found"));

    editor->setTab(SteganographyEditor::Tab::embed);
    editor->startOfflineRender(surround, t.folder.getChildFile("never.wav"));
    waitForTask(*editor);
    t.expect(editor->getStatusBar().getLevel() == StatusBar::Level::error);
    t.expect(editor->getStatusBar().getMessage().contains("6 channels"), editor->getStatusBar().getMessage());

    // Closing the window in the middle of a render must neither crash nor leave a file behind
    const auto unfinished = t.folder.getChildFile("unfinished.wav");
    writeWav(in, makeNoise(2, 48000 * 60, 0.02f));
    auto other = makeEditor(*processor);
    other->startOfflineRender(in, unfinished);
    other.reset();
    t.expect(!unfinished.existsAsFile());
});

Test presetSelector("preset_selector", [](Test& t)
{
    SteganographyProcessor processor;
    const auto editor = makeEditor(processor);
    auto& selector = editor->getPresetSelector();
    editor->update();
    t.expectEquals(selector.getSelected(), 0, "the default values are Stealth");
    const Preset* all[] = { &stealth, &balanced, &hd, &dense };
    for (int i = 0; i < 4; ++i)
    {
        selector.onChange(i);
        t.expectEquals(selector.getSelected(), i);
        t.expectWithinAbsoluteError(getParameter(processor, "targetFreq"), all[i]->targetFreq, 0.01f);
        t.expectWithinAbsoluteError(getParameter(processor, "intensity"), all[i]->intensity, 1.0e-4f);
        t.expectWithinAbsoluteError(getParameter(processor, "duration"), all[i]->duration, 1.0e-4f);
        t.expectWithinAbsoluteError(getParameter(processor, "blanking"), all[i]->blanking, 1.0e-4f);
    }
    setParameter(processor, "blanking", 9.0f);
    editor->update();
    t.expectEquals(selector.getSelected(), -1, "no longer a preset");
});

Test knobText("knob_text", [](Test& t)
{
    Knob frequency(Knob::Unit::hertz), seconds(Knob::Unit::seconds);
    t.expectEquals(frequency.getTextFromValue(17280.0), juce::String("17.3 kHz"));
    for (const char* text : { "17.25", "17,25k", "17.25 kHz", "17250", " 17250 Hz" })
        t.expectWithinAbsoluteError(frequency.getValueFromText(text), 17250.0, 0.001, text);
    t.expectEquals(seconds.getTextFromValue(1.5), juce::String("1.5 s"));
    t.expectWithinAbsoluteError(seconds.getValueFromText("2,75 s"), 2.75, 1.0e-6);
});

Test editorSize("editor_size", [](Test& t)
{
    SteganographyProcessor source;
    juce::MemoryBlock older, state;
    source.getStateInformation(older); // The window was never open: like the states before this property
    {
        const auto editor = makeEditor(source);
        t.expectEquals(editor->getWidth(), theme::metrics::defaultWidth);
        t.expectEquals(editor->getHeight(), theme::metrics::defaultHeight);
        editor->setSize(900, 620);
    }
    source.getStateInformation(state);

    SteganographyProcessor restored;
    restored.setStateInformation(older.getData(), (int)older.getSize());
    t.expectEquals(makeEditor(restored)->getWidth(), theme::metrics::defaultWidth, "older state");
    restored.setStateInformation(state.getData(), (int)state.getSize());
    auto editor = makeEditor(restored);
    t.expectEquals(editor->getWidth(), 900);
    t.expectEquals(editor->getHeight(), 620);

    restored.editorWidth.store(100000);
    restored.editorHeight.store(1);
    editor.reset();
    // The old one is gone by now: it would have written its own size
    editor = makeEditor(restored);
    t.expectEquals(editor->getWidth(), theme::metrics::maxWidth, "out of range");
    t.expectEquals(editor->getHeight(), theme::metrics::minHeight, "out of range");
});

Test standaloneTools("standalone_tools", [](Test& t)
{
    // File tools belong to the standalone: a DAW already has its own export.
    for (auto type : { juce::AudioProcessor::wrapperType_Standalone, juce::AudioProcessor::wrapperType_VST3 })
    {
        const auto processor = makeProcessor(type);
        const auto editor = makeEditor(*processor);
        int visible = 0;
        for (auto* child : editor->getChildren())
            if (child == &editor->getActionButton() || child == &editor->getTabSelector())
                visible += child->isVisible() && !child->getBounds().isEmpty() ? 1 : 0;
        t.expectEquals(visible, type == juce::AudioProcessor::wrapperType_Standalone ? 2 : 0);
    }
});

//==============================================================================
using steganography::detectWatermark;

RenderParameters toParameters(const Preset& preset)
{
    return { preset.targetFreq, preset.intensity, preset.duration, preset.blanking };
}

double getPeriod(const Preset& preset, double fs)
{
    return (maskSize * (int)(fs * preset.duration / maskSize) + (int)(fs * preset.blanking)) / fs;
}

// Something like music: noise that loses 12 dB per octave, with a beat, and a few harmonics.
Buffer makeMusic(int samples, int seed, double fs = sampleRate)
{
    juce::Random random(seed);
    Buffer audio(1, samples);
    const double beat = 0.25 + 0.5 * random.nextDouble(), pitch = 80.0 + 400.0 * random.nextDouble();
    const auto pole = (float)std::exp(-juce::MathConstants<double>::twoPi * (500.0 + 6000.0 * random.nextDouble()) / fs);
    float a = 0.0f, b = 0.0f;
    for (int i = 0; i < samples; ++i)
    {
        const double time = i / fs, phase = std::fmod(time, beat) / beat;
        a = pole * a + (1.0f - pole) * (2.0f * random.nextFloat() - 1.0f);
        b = pole * b + (1.0f - pole) * a;
        double tone = 0.0;
        for (int k = 1; k <= 40; k += 3)
            tone += std::sin(juce::MathConstants<double>::twoPi * std::fmod(pitch * k * (1 + (int)(time / beat) % 4) * time, 1.0)) / (k * k);
        audio.setSample(0, i, (float)(2.0 * b * std::exp(-5.0 * phase) + 0.2 * tone));
    }
    return audio;
}

std::vector<float> toVector(const Buffer& audio)
{
    return { audio.getReadPointer(0), audio.getReadPointer(0) + audio.getNumSamples() };
}

std::vector<float> renderMarked(const Preset& preset, double seconds, int seed, double fs = sampleRate)
{
    SteganographyProcessor processor;
    setPreset(processor, preset);
    prepare(processor, 1, 512, fs);
    processor.setMaskDirectly(makePicture());
    auto audio = seed < 0 ? Buffer(1, (int)(seconds * fs)) : makeMusic((int)(seconds * fs), seed, fs);
    if (seed < 0)
        audio.clear();
    processInBlocks(processor, audio, 512);
    return toVector(audio);
}

Test detectorFinds("detector_finds", [](Test& t)
{
    for (const auto& preset : { hd, balanced })
        for (int seed : { -1, 1, 2 }) // -1: silence
        {
            const auto audio = renderMarked(preset, 2.2 * getPeriod(preset, sampleRate), seed);
            const auto result = detectWatermark(audio, sampleRate, makePicture(), toParameters(preset));
            t.logMessage(juce::String(preset.name) + ", signal " + juce::String(seed) + ": " + juce::String(result.score, 3) + " at " + juce::String(result.offset, 3) + " s");
            t.expect(result.isDetected(), preset.name);
        }
});

Test detectorOffset("detector_offset", [](Test& t)
{
    for (const auto& [preset, fs] : { std::pair { hd, 48000.0 }, std::pair { balanced, 48000.0 }, std::pair { balanced, 96000.0 } })
        {
            const double period = getPeriod(preset, fs), column = (int)(fs * preset.duration / maskSize) / fs;
            const auto whole = renderMarked(preset, 3.0 * period, 1, fs);
            for (double cut : { 0.0, 1.2345, 5.4321 })
            {
                const std::vector<float> audio(whole.begin() + (int)(cut * fs), whole.end());
                const auto result = detectWatermark(audio, fs, makePicture(), toParameters(preset));
                double error = result.offset - (cut > 0.0 ? period - cut : 0.0);
                error -= period * std::round(error / period);
                t.logMessage(juce::String(preset.name) + " " + juce::String(fs) + " Hz, cut " + juce::String(cut, 4) + " s: score "
                             + juce::String(result.score, 3) + ", error " + juce::String(error / column, 2) + " columns");
                t.expect(result.isDetected());
                t.expectWithinAbsoluteError(error / column, 0.0, 1.0);
            }
        }
});

Test detectorResampled("detector_resampled", [](Test& t)
{
    // Rendered at 48 kHz and converted to 44.1: the band and the timing are still those of 48.
    const auto audio = renderMarked(balanced, 4.0 * getPeriod(balanced, 48000.0), 1);
    std::vector<float> converted((size_t)((double)audio.size() * 44100.0 / 48000.0) - 256);
    juce::WindowedSincInterpolator().process(48000.0 / 44100.0, audio.data(), converted.data(), (int)converted.size());
    const auto result = detectWatermark(converted, 44100.0, makePicture(), toParameters(balanced));
    t.logMessage("score " + juce::String(result.score, 3));
    t.expect(result.isDetected());
});

Test detectorSilentOnOthers("detector_no_false_positives", [](Test& t)
{
    // Unmarked signals, each against a different preset, and one marked with another picture.
    const Preset presets[] = { stealth, balanced, hd, dense };
    std::vector<double> scores(24, 1.0);
    std::vector<std::thread> threads;
    std::atomic<int> next { 0 };
    for (int i = 0; i < 4; ++i)
        threads.emplace_back([&]
        {
            for (int seed; (seed = next++) < (int)scores.size();)
            {
                const auto& preset = presets[seed % 4];
                const double seconds = (1.1 + 0.4 * (seed % 5)) * getPeriod(preset, sampleRate);
                const auto audio = seed % 6 == 5 ? makeNoise(1, (int)(seconds * sampleRate)) : makeMusic((int)(seconds * sampleRate), 100 + seed);
                scores[(size_t)seed] = detectWatermark(toVector(audio), sampleRate, makePicture(), toParameters(preset)).score;
            }
        });
    for (auto& thread : threads)
        thread.join();
    const double worst = *std::max_element(scores.begin(), scores.end());
    t.logMessage("highest score of " + juce::String((int)scores.size()) + " unmarked signals: " + juce::String(worst, 3));
    t.expectLessThan(worst, steganography::DetectionResult::threshold);

    const auto marked = renderMarked(balanced, 2.2 * getPeriod(balanced, sampleRate), 1);
    const auto other = detectWatermark(marked, sampleRate, makeMask(), toParameters(balanced));
    t.logMessage("another picture: " + juce::String(other.score, 3));
    t.expect(!other.isDetected(), "another picture");
});

Test detectorFile("detector_file", [](Test& t)
{
    const auto file = t.folder.getChildFile("in.wav");
    steganography::DetectionResult result;
    const auto detect = [&](const std::function<bool()>& cancel = {})
    {
        return steganography::detectWatermarkInFile(file, makePicture(), toParameters(balanced), result, {}, cancel);
    };

    t.expect(detect().failed(), "missing file");
    writeWav(file, makeNoise(2, 48000));
    t.expect(detect().failed(), "shorter than one image");

    const auto marked = renderMarked(balanced, 8.0, 1);
    Buffer stereo(2, (int)marked.size());
    for (int ch = 0; ch < 2; ++ch)
        stereo.copyFrom(ch, 0, marked.data(), (int)marked.size());
    writeWav(file, stereo);
    t.expect(detect([] { return true; }).failed(), "cancelled");
    t.expect(detect().wasOk());
    t.expect(result.isDetected(), "score " + juce::String(result.score, 3));
});

// Naive bank in double precision that goes through the same calls as the real one. Its
// phases are exact, so only the samples that get compared have to be computed.
struct ReferenceBank
{
    using Levels = std::array<float, maskSize>;

    ReferenceBank(double fs, double low, double top, int seed) : rate(fs)
    {
        juce::Random random(seed);
        for (auto& phase : phases)
            phase = random.nextDouble() * juce::MathConstants<double>::twoPi;
        setBand(low, top);
    }

    void setBand(double low, double top)
    {
        for (int row = 0; row < maskSize; ++row)
            increments[(size_t)row] = juce::MathConstants<double>::twoPi * (top - (top - low) * row / (maskSize - 1)) / rate;
    }

    void advance(int samples)
    {
        for (size_t row = 0; row < phases.size(); ++row)
            phases[row] = std::fmod(phases[row] + increments[row] * samples, juce::MathConstants<double>::twoPi);
    }

    double sample(int offset, const Levels& from, const Levels& to, double x) const
    {
        double sum = 0.0, power = 0.0;
        for (size_t row = 0; row < phases.size(); ++row)
        {
            const double level = from[row] + x * ((double)to[row] - from[row]);
            sum += level * std::sin(phases[row] + increments[row] * offset);
            power += level * level;
        }
        return sum / std::sqrt(juce::jmax(1.0, power));
    }

    double rate;
    std::array<double, maskSize> phases {}, increments {};
};

Test oscillatorAccuracy("oscillator_accuracy", [](Test& t)
{
    constexpr double fs = 44100.0;
    constexpr int columnLength = 1102, columns = (int)(60.0 * fs / columnLength);
    const steganography::SynthesisBand band { 19000.0, 21609.0 };
    juce::Random phaseSeed(3), random(4);
    steganography::OscillatorBank bank;
    bank.prepare(fs, band, phaseSeed);
    ReferenceBank reference(fs, band.low, band.top, 3);
    ReferenceBank::Levels from {}, to {};
    std::vector<float> output((size_t)columnLength);

    double signal = 0.0, error = 0.0;
    for (int column = 0; column < columns; ++column)
    {
        from = to;
        for (auto& level : to)
            level = random.nextBool() ? random.nextFloat() : 0.0f;
        bank.startColumn(from, to);
        bank.render(output.data(), 0, columnLength, columnLength);
        for (int i = column % 23; i < columnLength; i += 23)
        {
            const double expected = reference.sample(i, from, to, (double)i / columnLength);
            signal += expected * expected;
            error += juce::square(output[(size_t)i] - expected);
        }
        reference.advance(columnLength);
    }
    const double snr = 10.0 * std::log10(signal / error);
    t.logMessage("60 s against std::sin in double precision: SNR " + juce::String(snr, 1) + " dB");
    t.expectGreaterOrEqual(snr, 60.0);

    // Amplitude of single rows after 60 s in one endless column: only the maxRun resync acts.
    for (int row : { 0, 80, 160, 240, 319 })
    {
        ReferenceBank::Levels single {};
        single[(size_t)row] = 1.0f;
        bank.prepare(fs, band, phaseSeed);
        bank.startColumn(single, single);
        constexpr int length = 1024, repeats = (int)(60.0 * fs / length);
        std::vector<float> tone((size_t)length);
        for (int i = 0; i < repeats; ++i)
            bank.render(tone.data(), i * length, repeats * length, length);
        // x[n-1] and x[n] give the exact amplitude of a sine of known frequency.
        const double w = juce::MathConstants<double>::twoPi * (band.top - band.width() * row / 319.0) / fs;
        double sum = 0.0;
        for (size_t i = 1; i < tone.size(); ++i)
            sum += (juce::square((double)tone[i]) + juce::square((double)tone[i - 1]) - 2.0 * std::cos(w) * tone[i] * tone[i - 1]) / juce::square(std::sin(w));
        t.expectWithinAbsoluteError(10.0 * std::log10(sum / (length - 1)), 0.0, 0.01, "amplitude in dB, row " + juce::String(row));
    }
});

Test oscillatorGlide("oscillator_glide", [](Test& t)
{
    // Frequency changes and silences at arbitrary points must not make the phases jump.
    constexpr double fs = 48000.0;
    juce::Random phaseSeed(5), random(6);
    steganography::OscillatorBank bank;
    bank.prepare(fs, { 17000.0, 22000.0 }, phaseSeed);
    ReferenceBank reference(fs, 17000.0, 22000.0, 5);
    ReferenceBank::Levels levels {};
    for (auto& level : levels)
        level = random.nextFloat();
    bank.startColumn(levels, levels);

    std::vector<float> output(3000);
    double signal = 0.0, error = 0.0;
    for (int change = 0; change < 300; ++change)
    {
        const int n = 1 + random.nextInt((int)output.size() - 1);
        if (change % 5 == 4)
        {
            bank.skip(n);
        }
        else
        {
            bank.render(output.data(), 0, n, n);
            for (int i = 0; i < n; i += 11)
            {
                const double expected = reference.sample(i, levels, levels, 0.0);
                signal += expected * expected;
                error += juce::square(output[(size_t)i] - expected);
            }
        }
        reference.advance(n);
        const auto band = steganography::SynthesisBand::forTarget(10000.0 + 12000.0 * random.nextDouble(), fs);
        bank.setBand(band);
        reference.setBand(band.low, band.top);
    }
    const double snr = 10.0 * std::log10(signal / error);
    t.logMessage("SNR " + juce::String(snr, 1) + " dB");
    t.expectGreaterOrEqual(snr, 60.0);
});

Test withoutImage("without_image", [](Test& t)
{
    // Nothing is added without an image, and one loaded later starts from its first column.
    constexpr int late = 40960, length = 48000;
    const auto render = [&](int loadAt)
    {
        SteganographyProcessor processor;
        setPreset(processor, dense);
        prepare(processor, 1, 512);
        Buffer before(1, loadAt), after(1, length);
        before.clear();
        after.clear();
        processInBlocks(processor, before, 512);
        t.expectEquals(energyOf(before), 0.0, "no image, no watermark");
        processor.setMaskDirectly(makePicture());
        processInBlocks(processor, after, 512);
        return after;
    };
    const auto immediate = render(0), delayed = render(late);
    t.expect(energyOf(immediate) > 0.0, "the watermark must be present");
    t.expectEquals(countDifferences(immediate, delayed), 0);
});

//==============================================================================
// None of these needs rescaling to 320x320, and the translucent colours survive premultiplied
// alpha exactly: every OS must give the same mask, whatever its image backend.
juce::Image makeOpaqueImage()
{
    juce::Image image(juce::Image::ARGB, maskSize, maskSize, true);
    for (int y = 0; y < maskSize; ++y)
        for (int x = 0; x < maskSize; ++x)
        {
            const bool disc = juce::square(x - 110) + juce::square(y - 120) < juce::square(70);
            const bool stripe = x > 200 && (x + y) % 40 < 12;
            image.setPixelAt(x, y, disc ? juce::Colour(230, 80, 30) : stripe ? juce::Colour(40, 160, 220)
                                                                             : juce::Colour((juce::uint8)(y / 4), (juce::uint8)(y / 4), 60));
        }
    return image;
}

juce::Image makeTranslucentImage()
{
    juce::Image image(juce::Image::ARGB, maskSize, maskSize, true);
    for (int y = 60; y < 260; ++y)
        for (int x = 40; x < 280; ++x)
        {
            const auto colour = y < 160 ? juce::Colours::black : juce::Colours::white;
            const int alpha = x < 120 ? 255 : (x / 20) * 15; // Solid, then steps
            if ((x / 40 + y / 25) % 3 != 0)
                image.setPixelAt(x, y, colour.withAlpha((juce::uint8)alpha));
        }
    return image;
}

juce::Image makeWideImage()
{
    juce::Image image(juce::Image::ARGB, maskSize, maskSize / 2, true);
    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
            image.setPixelAt(x, y, std::abs(x - 2 * y) < 30 ? juce::Colours::yellow : juce::Colour(20, 40, 90));
    return image;
}

std::vector<juce::Image> makeReferenceImages()
{
    return { makeOpaqueImage(), makeTranslucentImage(), makeWideImage(), juce::Image(juce::Image::ARGB, maskSize, maskSize, true) };
}

Test edgeMask("edge_mask", [](Test& t)
{
    // Tests/edge_masks.gz: the masks of the reference images, in 8 bits, as they were before
    // the extraction was moved to computeEdgeMask.
    const juce::File file(juce::String(SIGIL_TEST_DATA) + "/edge_masks.gz");
    juce::FileInputStream packed(file);
    t.expect(packed.openedOk(), file.getFullPathName());
    juce::GZIPDecompressorInputStream gzip(packed);

    int index = 0;
    for (const auto& image : makeReferenceImages())
    {
        const auto label = "image " + juce::String(index++);
        const auto mask = steganography::computeEdgeMask(image);
        std::vector<juce::uint8> expected((size_t)(maskSize * maskSize));
        t.expectEquals(gzip.read(expected.data(), (int)expected.size()), (int)expected.size(), label);
        t.expect(mask.size() == expected.size(), label);
        int different = 0, largest = 0;
        for (size_t i = 0; i < juce::jmin(mask.size(), expected.size()); ++i)
        {
            const int error = std::abs(juce::roundToInt(mask[i] * 255.0f) - (int)expected[i]);
            different += error > 0 ? 1 : 0;
            largest = juce::jmax(largest, error);
        }
        t.logMessage(label + ": " + juce::String(different) + " values differ, by " + juce::String(largest) + "/255 at most");
        t.expectLessOrEqual(largest, 1, label);
    }
});

Test edgeMaskTime("edge_mask_time", [](Test& t)
{
    const auto image = makeOpaqueImage().rescaled(1920, 1080);
    double best = 1.0e9;
    for (int run = 0; run < 5; ++run)
    {
        const double start = juce::Time::getMillisecondCounterHiRes();
        const auto mask = steganography::computeEdgeMask(image);
        best = juce::jmin(best, juce::Time::getMillisecondCounterHiRes() - start);
        t.expect(!mask.empty());
    }
    t.logMessage("1920x1080 image to mask: " + juce::String(best, 1) + " ms");
    t.expectLessThan(best, 50.0);
});

Test bridgeOrder("bridge_order", [](Test& t)
{
    // One writer publishes an increasing counter; the reader must never go back in time.
    constexpr int swaps = 5000000;
    steganography::LockFreeBridge bridge;
    bridge.allocate(4);
    std::atomic<bool> finished { false };
    std::thread writer([&]
    {
        for (int i = 1; i <= swaps; ++i) // Exact in a float up to 2^24
        {
            auto& buffer = bridge.getWriteBuffer();
            std::fill(buffer.begin(), buffer.end(), (float)i);
            bridge.swapWriteBuffer();
        }
        finished.store(true);
    });

    juce::int64 reads = 0, backwards = 0, torn = 0;
    float last = 0.0f;
    for (bool done = false; !done; ++reads)
    {
        done = finished.load(); // One more read after the last swap
        const auto& buffer = bridge.getReadBuffer();
        const float value = buffer.front();
        torn += value == buffer.back() ? 0 : 1;
        backwards += value < last ? 1 : 0;
        last = value;
    }
    writer.join();
    t.logMessage(juce::String(swaps) + " swaps, " + juce::String(reads) + " reads: " + juce::String(backwards) + " backwards, " + juce::String(torn) + " torn");
    t.expect(backwards == 0, "stale buffer");
    t.expect(torn == 0, "buffer shared with the writer");
    t.expectEquals(last, (float)swaps, "the last mask must arrive");
});

// Prints and never fails: CI runners are too noisy to compare times. Not part of CTest.
Test benchmark("benchmark", [](Test& t)
{
    for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (bool withImage : { true, false })
        {
            const auto input = makeNoise(2, (int)(fs * 8.0) / 512 * 512);
            double best = 1.0e9;
            for (int run = 0; run < 3; ++run)
            {
                SteganographyProcessor processor;
                prepare(processor, 2, 512, fs);
                if (withImage)
                    processor.setMaskDirectly(makeMask()); // Every row is lit
                auto audio = input;
                juce::MidiBuffer midi;
                const double start = juce::Time::getMillisecondCounterHiRes();
                for (int position = 0; position < audio.getNumSamples(); position += 512)
                {
                    Buffer block(audio.getArrayOfWritePointers(), 2, position, 512);
                    processor.processBlock(block, midi);
                }
                best = juce::jmin(best, juce::Time::getMillisecondCounterHiRes() - start);
            }
            t.logMessage(juce::String(fs) + (withImage ? " Hz, image:    " : " Hz, no image: ")
                         + juce::String(best / (10.0 * input.getNumSamples() / fs), 2) + " % of one core");
        }
    t.expect(true);
});

struct ConsoleRunner : juce::UnitTestRunner
{
    void logMessage(const juce::String& message) override { std::cout << message << std::endl; }
};
} // namespace

// An editor of the standalone with everything that the timers and the audio device would do.
struct Snapshot
{
    Snapshot(const Preset& preset, double fs, int channels, const std::vector<float>& mask, juce::AudioProcessor::WrapperType type = juce::AudioProcessor::wrapperType_Standalone)
        : processor(makeProcessor(type))
    {
        setPreset(*processor, preset);
        prepare(*processor, channels, 512, fs);
        processor->setMaskDirectly(mask);
        editor = makeEditor(*processor);
        refresh();
    }

    void refresh()
    {
        editor->getCanvas().timerCallback();
        editor->getSpectrogram().timerCallback();
        editor->update();
    }

    // Before playing: the width of the columns follows the scale of the screen, known when painting
    void useScale(float scale) { editor->createComponentSnapshot(editor->getLocalBounds(), true, scale); }

    void play(const Buffer& mono)
    {
        for (int start = 0; start + 4096 <= mono.getNumSamples(); start += 4096)
        {
            Buffer block(processor->getTotalNumInputChannels(), 4096);
            for (int ch = 0; ch < block.getNumChannels(); ++ch)
                block.copyFrom(ch, 0, mono, 0, start, 4096);
            processInBlocks(*processor, block, 512);
            editor->getSpectrogram().timerCallback();
        }
        refresh();
    }

    bool save(const juce::File& file, float scale = 1.0f)
    {
        refresh();
        file.deleteFile(); // The stream would append
        file.getParentDirectory().createDirectory();
        juce::FileOutputStream stream(file);
        const bool ok = stream.openedOk() && juce::PNGImageFormat().writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds(), true, scale), stream);
        std::cout << (ok ? "" : "FAILED ") << file.getFullPathName() << std::endl;
        return ok;
    }

    std::unique_ptr<SteganographyProcessor> processor;
    std::unique_ptr<SteganographyEditor> editor;
};

Buffer readExcerpt(const juce::File& file, double seconds)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr)
        return {};
    Buffer audio((int)reader->numChannels, (int)juce::jmin((double)reader->lengthInSamples, seconds * reader->sampleRate));
    reader->read(&audio, 0, audio.getNumSamples(), juce::jmin((juce::int64)(60.0 * reader->sampleRate), reader->lengthInSamples - audio.getNumSamples()), true, true);
    return audio;
}

// How long the CPU needs to paint, in the worst case: without the GPU that draws the real window on Windows.
void measurePainting()
{
    Snapshot shot(balanced, 48000.0, 2, makePicture());
    shot.editor->setSize(1920, 1080);
    shot.play(makeMusic(48000 * 40, 1));
    auto& plot = shot.editor->getSpectrogram().getPlot();
    const auto measure = [&](juce::Component& component, bool isSoftware)
    {
        juce::Image target = isSoftware ? juce::Image(juce::Image::RGB, component.getWidth(), component.getHeight(), true, juce::SoftwareImageType())
                                        : juce::Image(juce::Image::RGB, component.getWidth(), component.getHeight(), true);
        const auto audio = makeMusic(4096, 2);
        double total = 0.0, worst = 0.0;
        constexpr int frames = 200;
        for (int i = 0; i < frames; ++i)
        {
            shot.play(audio); // At least one new column every few frames
            const double start = juce::Time::getMillisecondCounterHiRes();
            {
                juce::Graphics g(target);
                component.paintEntireComponent(g, true);
            }
            const double time = juce::Time::getMillisecondCounterHiRes() - start;
            total += time;
            worst = juce::jmax(worst, time);
        }
        return juce::String(total / frames, 2) + " ms (worst " + juce::String(worst, 2) + ")";
    };
    struct Blank : juce::Component { void paint(juce::Graphics& g) override { g.fillAll(juce::Colours::black); } } blank;
    blank.setSize(plot.getWidth(), plot.getHeight());
    std::cout << "paint() at 1920x1080, plot of " << plot.getWidth() << "x" << plot.getHeight() << std::endl;
    std::cout << "  plot, every frame:   software " << measure(plot, true) << ", native " << measure(plot, false) << std::endl;
    std::cout << "  as large but blank:  software " << measure(blank, true) << ", native " << measure(blank, false) << std::endl;
    std::cout << "  whole window, once:  software " << measure(*shot.editor, true) << ", native " << measure(*shot.editor, false) << std::endl;
}

// Every state of the window that has to be looked at after changing the UI.
int takeSnapshots(const juce::File& folder)
{
    using Tab = SteganographyEditor::Tab;
    const auto makeQuietMusic = [](double fs) { auto audio = makeMusic((int)fs * 45, 1, fs); audio.applyGain(0.35f); return audio; };
    const auto music = makeQuietMusic(48000.0);
    const auto picture = makePicture();
    const auto scratch = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("SigilSnapshots", "");
    scratch.createDirectory();
    bool ok = true;
    const auto save = [&](Snapshot& shot, const char* name, float scale = 1.0f) { ok = shot.save(folder.getChildFile(name), scale) && ok; };

    {
        Snapshot shot(stealth, 48000.0, 2, {});
        save(shot, "1-empty.png");
        shot.editor->fileDragEnter({ "lantern.png" }, 0, 0);
        save(shot, "1b-drag-image.png");
        shot.editor->fileDragExit({});
        shot.editor->showManual();
        save(shot, "1c-manual.png");
    }
    {
        Snapshot shot(stealth, 44100.0, 2, picture);
        shot.play(makeQuietMusic(44100.0));
        save(shot, "2-stealth-44k.png");
    }
    {
        Snapshot shot(balanced, 48000.0, 2, picture);
        shot.play(music);
        save(shot, "3-boosted.png");
        shot.editor->getSpectrogram().setBoosted(false);
        save(shot, "3b-real-level.png");
        shot.editor->getSpectrogram().setBoosted(true);
        shot.editor->getSpectrogram().setColourMap(ColourMap::viridis);
        save(shot, "3c-viridis.png");
        shot.editor->getSpectrogram().setColourMap(ColourMap::phosphor);
        save(shot, "3d-phosphor.png");
    }
    {
        Snapshot shot(balanced, 48000.0, 2, picture);
        shot.useScale(2.0f);
        shot.play(music);
        save(shot, "5c-hidpi-2x.png", 2.0f);
    }
    {
        Snapshot shot(balanced, 48000.0, 2, picture);
        const auto parameters = toParameters(balanced);
        shot.editor->setTab(Tab::verify);
        save(shot, "4-verify-idle.png");
        shot.editor->getVerifyPanel().showResult("comi1_stego.wav", { 0.83, 2.41 }, parameters);
        save(shot, "4b-verify-found.png");
        shot.editor->getVerifyPanel().showResult("comi1.wav", { -0.04, 0.0 }, parameters);
        shot.editor->setSize(theme::metrics::minWidth, theme::metrics::minHeight);
        save(shot, "4c-verify-inconclusive-min.png");
    }
    {
        Snapshot shot(stealth, 44100.0, 2, picture);
        shot.editor->setSize(theme::metrics::minWidth, theme::metrics::minHeight);
        shot.play(makeQuietMusic(44100.0));
        save(shot, "5-minimum.png");
    }
    {
        Snapshot shot(hd, 96000.0, 2, picture);
        shot.editor->setSize(1920, 1080);
        shot.play(makeMusic(96000 * 45, 1, 96000.0));
        save(shot, "5b-large.png");
    }
    {
        Snapshot shot(balanced, 48000.0, 2, {});
        const auto broken = scratch.getChildFile("damaged.png");
        broken.replaceWithText("not an image");
        shot.editor->filesDropped({ broken.getFullPathName() }, 0, 0);
        save(shot, "6-invalid-image.png");
    }
    {
        Snapshot shot(balanced, 48000.0, 2, picture);
        const auto surround = scratch.getChildFile("surround.wav");
        writeWav(surround, makeNoise(6, 4096));
        shot.editor->startOfflineRender(surround, scratch.getChildFile("out.wav"));
        waitForTask(*shot.editor);
        save(shot, "6b-multichannel-file.png");
        const auto in = scratch.getChildFile("in.wav");
        writeWav(in, makeNoise(2, 48000 * 60));
        shot.editor->startOfflineRender(in, scratch.getChildFile("song_stego.wav"));
        juce::Thread::sleep(100);
        save(shot, "7-rendering.png");
    }
    {
        Snapshot shot(balanced, 48000.0, 2, picture, juce::AudioProcessor::wrapperType_VST3);
        shot.play(music);
        save(shot, "8-plugin.png");
    }
    {
        // The dialog of JUCE for the audio device, which takes its looks from ours
        Snapshot shot(balanced, 48000.0, 2, picture);
        struct Dialog : juce::Component { void paint(juce::Graphics& g) override { g.fillAll(findColour(juce::ResizableWindow::backgroundColourId)); } } dialog;
        juce::AudioDeviceManager devices;
        juce::AudioDeviceSelectorComponent selector(devices, 0, 2, 0, 2, true, false, true, false);
        dialog.addAndMakeVisible(selector);
        dialog.setSize(560, 480);
        selector.setBounds(dialog.getLocalBounds());
        const auto file = folder.getChildFile("9-audio-settings.png");
        file.deleteFile();
        juce::FileOutputStream stream(file);
        ok = juce::PNGImageFormat().writeImageToStream(dialog.createComponentSnapshot(dialog.getLocalBounds()), stream) && ok;
    }
    scratch.deleteRecursively();
    measurePainting();
    return ok ? 0 : 1;
}

// For trying real tracks and codecs by hand, always with the test picture:
//   SigilTests render <preset> <in> <out.wav>
//   SigilTests detect <preset> <file>...
//   SigilTests snapshot <preset> <out.png> [image] [audio at 48 kHz]
//   SigilTests snapshot <folder>             Every state of the window, and the time to paint it
int runTool(const juce::StringArray& arguments)
{
    for (const auto& preset : { stealth, balanced, hd, dense })
    {
        if (arguments[1] != preset.name)
            continue;
        if (arguments[0] == "render" && arguments.size() == 4)
        {
            const auto result = renderFile(juce::File(arguments[2]), juce::File(arguments[3]), toParameters(preset), makePicture());
            std::cout << (result.wasOk() ? "ok" : result.getErrorMessage()) << std::endl;
            return result.wasOk() ? 0 : 1;
        }
        if (arguments[0] == "snapshot")
        {
            Snapshot shot(preset, 48000.0, 2, arguments[3].isEmpty() ? makePicture() : steganography::computeEdgeMask(juce::ImageFileFormat::loadFrom(juce::File(arguments[3]))));
            shot.useScale(2.0f);
            shot.play(arguments[4].isEmpty() ? makeMusic(48000 * 45, 1) : readExcerpt(juce::File(arguments[4]), 45.0));
            return shot.save(juce::File(arguments[2]), 2.0f) ? 0 : 1;
        }
        for (int i = 2; arguments[0] == "detect" && i < arguments.size(); ++i)
        {
            steganography::DetectionResult found;
            const auto result = steganography::detectWatermarkInFile(juce::File(arguments[i]), makePicture(), toParameters(preset), found);
            std::cout << preset.name << " | " << juce::File(arguments[i]).getFileName() << " | "
                      << (result.wasOk() ? juce::String(found.score, 3) + " at " + juce::String(found.offset, 3) + " s" : result.getErrorMessage()) << std::endl;
        }
        return 0;
    }
    std::cout << "Unknown preset" << std::endl;
    return 1;
}

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juce;
    if (argc == 3 && juce::String(argv[1]) == "snapshot")
        return takeSnapshots(juce::File::getCurrentWorkingDirectory().getChildFile(argv[2]));
    if (argc > 3)
        return runTool(juce::StringArray(argv + 1, argc - 1));

    ConsoleRunner runner;
    runner.setAssertOnFailure(false);

    if (argc > 1)
        runner.runTestsInCategory(argv[1], 1);
    else
        runner.runAllTests(1);

    int passes = 0, failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
    {
        passes += runner.getResult(i)->passes;
        failures += runner.getResult(i)->failures;
    }
    // A misspelt name runs nothing and must not look like a success.
    return passes > 0 && failures == 0 ? 0 : 1;
}
