// Headless tests. Each test is its own CTest entry (`SigilTests <name>`), so a
// crash in one of them cannot hide the result of the others.
#include <JuceHeader.h>
#include <iostream>
#include "OfflineRenderer.h"
#include "PluginProcessor.h"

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

void prepare(SteganographyProcessor& processor, int channels, int blockSize)
{
    juce::Random::getSystemRandom().setSeed(1);
    processor.setPlayConfigDetails(channels, channels, sampleRate, blockSize);
    processor.prepareToPlay(sampleRate, blockSize);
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
    restored.setStateInformation(withMask.getData(), (int)withMask.getSize());
    t.expectWithinAbsoluteError(getParameter(restored, "targetFreq"), 16000.0f, 0.01f);
    t.expectWithinAbsoluteError(getParameter(restored, "intensity"), 0.75f, 1.0e-5f);
    t.expectWithinAbsoluteError(getParameter(restored, "duration"), 6.0f, 1.0e-5f);
    t.expectWithinAbsoluteError(getParameter(restored, "blanking"), 4.0f, 1.0e-5f);
    t.expect(restored.hasValidMask.load(), "mask must be restored");

    float maxError = 0.0f;
    const auto& restoredMask = restored.maskBridge.getReadBuffer();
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

Test dwtReconstruction("dwt_reconstruction", [](Test& t)
{
    constexpr int blockSize = 512, total = 48128, delay = 7;
    const auto input = makeNoise(1, total);
    Buffer output(1, total), approx, detail, reconstructed;
    steganography::WaveletProcessor wavelet;
    wavelet.prepareToPlay(sampleRate, blockSize, 1);
    for (int start = 0; start < total; start += blockSize)
    {
        Buffer block(1, blockSize);
        block.copyFrom(0, 0, input, 0, start, blockSize);
        wavelet.processDWT(block, approx, detail);
        wavelet.processIDWT(approx, detail, reconstructed);
        output.copyFrom(0, start, reconstructed, 0, 0, blockSize);
    }

    double signal = 0.0, cross = 0.0, error = 0.0;
    for (int i = delay; i < total; ++i)
    {
        const double x = input.getSample(0, i - delay), y = output.getSample(0, i);
        signal += x * x;
        cross += x * y;
        error += (y - x) * (y - x);
    }
    const double snr = 10.0 * std::log10(signal / error), gain = 20.0 * std::log10(cross / signal);
    t.logMessage("SNR " + juce::String(snr, 1) + " dB, gain " + juce::String(gain, 6) + " dB");
    t.expectGreaterThan(snr, 120.0);
    t.expectWithinAbsoluteError(gain, 0.0, 0.001);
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

struct ConsoleRunner : juce::UnitTestRunner
{
    void logMessage(const juce::String& message) override { std::cout << message << std::endl; }
};
} // namespace

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juce;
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
