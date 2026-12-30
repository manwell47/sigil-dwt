#include "OfflineRenderer.h"
#include "PluginProcessor.h"

namespace steganography
{

juce::Result renderFile(const juce::File& input,
                        const juce::File& output,
                        const RenderParameters& parameters,
                        const std::vector<float>& mask,
                        const std::function<void(double)>& progress,
                        const std::function<bool()>& shouldCancel)
{
    constexpr int blockSize = 512;

    if (input == output)
        return juce::Result::fail("The output file must be different from the input file.");

    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();

    std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(input));
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return juce::Result::fail("Could not open input audio file.");

    const int numChannels = (int)reader->numChannels;
    if (numChannels < 1 || numChannels > 2)
        return juce::Result::fail("Only mono and stereo files are supported (this file has "
                                  + juce::String(numChannels) + " channels).");

    // Lives next to `output`; deletes itself unless it ends up replacing it.
    juce::TemporaryFile temporary(output);

    auto fileStream = std::make_unique<juce::FileOutputStream>(temporary.getFile());
    if (!fileStream->openedOk())
        return juce::Result::fail("Could not create output audio file.");

    std::unique_ptr<juce::OutputStream> stream(std::move(fileStream));
    auto writer = juce::WavAudioFormat().createWriterFor(
        stream,
        juce::AudioFormatWriterOptions()
            .withSampleRate(reader->sampleRate)
            .withNumChannels(numChannels)
            .withBitsPerSample(32)
            .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (writer == nullptr)
        return juce::Result::fail("Could not create output audio file.");

    SteganographyProcessor processor;
    processor.setPlayConfigDetails(numChannels, numChannels, reader->sampleRate, blockSize);

    // Parameters go BEFORE prepareToPlay, which snaps the smoothers to them. They need
    // the notifying setter: plain setValue() never reaches getRawParameterValue().
    const auto setParameter = [&processor](const char* id, float value)
    {
        auto* parameter = processor.treeState.getParameter(id);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    setParameter("targetFreq", parameters.targetFreq);
    setParameter("intensity", parameters.intensity);
    setParameter("duration", parameters.duration);
    setParameter("blanking", parameters.blanking);

    processor.prepareToPlay(reader->sampleRate, blockSize);
    processor.setMaskDirectly(mask);

    juce::AudioBuffer<float> buffer(numChannels, blockSize);
    juce::MidiBuffer midi;
    const auto totalSamples = reader->lengthInSamples;

    for (juce::int64 position = 0; position < totalSamples;)
    {
        if (shouldCancel && shouldCancel())
            return juce::Result::fail("Render cancelled.");

        const int numSamples = (int)juce::jmin((juce::int64)blockSize, totalSamples - position);
        juce::AudioBuffer<float> block(buffer.getArrayOfWritePointers(), numChannels, numSamples);

        if (!reader->read(&block, 0, numSamples, position, true, true))
            return juce::Result::fail("Could not read the input audio file.");

        processor.processBlock(block, midi);

        if (!writer->writeFromAudioSampleBuffer(block, 0, numSamples))
            return juce::Result::fail("Could not write the output audio file. Is the disk full?");

        position += numSamples;
        if (progress)
            progress((double)position / (double)totalSamples);
    }

    // Closing the writer finishes the header; errors there are not reported, so check the size.
    writer.reset();
    if (temporary.getFile().getSize() < totalSamples * numChannels * (juce::int64)sizeof(float))
        return juce::Result::fail("Could not write the output audio file. Is the disk full?");

    if (!temporary.overwriteTargetFileWithTemporary())
        return juce::Result::fail("Could not replace the output file. Is it open in another application?");

    return juce::Result::ok();
}

} // namespace steganography
