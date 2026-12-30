#include "WatermarkDetector.h"
#include <algorithm>
#include <array>
#include <cmath>
#include "EdgeMask.h"
#include "OscillatorBank.h"

namespace steganography
{

namespace
{
constexpr int size = edgeMaskSize; // Rows and columns of the mask

/** What the watermark looks like when rendered at a given sample rate. */
struct Layout
{
    double columnTime = 0.0, period = 0.0; // Seconds
    SynthesisBand band;

    Layout(const RenderParameters& parameters, double renderRate)
        : columnTime(juce::jmax(1, (int)(renderRate * parameters.duration / size)) / renderRate),
          period(columnTime * size + (int)(renderRate * parameters.blanking) / renderRate),
          band(SynthesisBand::forTarget(parameters.targetFreq, renderRate))
    {
    }
};

/** Takes the mean out of every row and every column (of `numRows` values each). What is left has
    neither steady tones nor broadband hits, the two things that music has and could pass for an image. */
void centre(std::vector<float>& values, size_t numRows)
{
    const size_t numColumns = values.size() / numRows;
    std::vector<double> rowMeans(numRows, 0.0);
    for (size_t column = 0; column < numColumns; ++column)
    {
        float* data = &values[column * numRows];
        double mean = 0.0;
        for (size_t row = 0; row < numRows; ++row)
            mean += data[row];
        mean /= (double)numRows;
        for (size_t row = 0; row < numRows; ++row)
        {
            data[row] -= (float)mean;
            rowMeans[row] += data[row] / (double)numColumns;
        }
    }
    for (size_t i = 0; i < values.size(); ++i)
        values[i] -= (float)rowMeans[i % numRows];
}

/** The mask as the spectrogram shows it (slightly blurred), one column after another, with the
    rows beyond Nyquist left out. */
struct Reference
{
    std::vector<float> values;
    double energy = 0.0;

    Reference(const std::vector<float>& mask, int firstRow)
    {
        constexpr int radius = 4;
        constexpr float sigma = 1.2f;
        std::array<float, 2 * radius + 1> kernel;
        for (int k = -radius; k <= radius; ++k)
            kernel[(size_t)(k + radius)] = std::exp(-0.5f * (float)(k * k) / (sigma * sigma));

        auto blurred = mask;
        for (const auto& [dx, dy] : { std::pair { 1, 0 }, std::pair { 0, 1 } })
        {
            const auto source = blurred;
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x)
                {
                    float sum = 0.0f;
                    for (int k = -radius; k <= radius; ++k)
                        sum += kernel[(size_t)(k + radius)] * source[(size_t)(juce::jlimit(0, size - 1, y + k * dy) * size
                                                                              + juce::jlimit(0, size - 1, x + k * dx))];
                    blurred[(size_t)(y * size + x)] = sum;
                }
        }

        for (int x = 0; x < size; ++x)
            for (int y = firstRow; y < size; ++y)
                values.push_back(blurred[(size_t)(y * size + x)]);
        centre(values, (size_t)(size - firstRow));
        for (float value : values)
            energy += (double)value * value;
    }
};

class Search
{
public:
    Search(const std::vector<float>& a, double fs, const std::vector<float>& m, const std::function<bool()>& cancel)
        : audio(a), mask(m), sampleRate(fs), shouldCancel(cancel),
          order(fs <= 50000.0 ? 11 : fs <= 100000.0 ? 12 : 13), fft(order),
          window((size_t)1 << order, juce::dsp::WindowingFunction<float>::hann, false),
          spectrum((size_t)2 << order)
    {
    }

    /** Best position of the image, in seconds after `start`. */
    DetectionResult run(const Layout& layout, double start)
    {
        // Row 0 is the highest frequency
        const int fftSize = 1 << order;
        std::vector<int> bins;
        int firstRow = 0;
        for (int row = 0; row < size; ++row)
        {
            const double frequency = layout.band.top - layout.band.width() * row / (size - 1);
            if (frequency > SynthesisBand::maxFrequencyRatio * sampleRate)
                firstRow = row + 1;
            else
                bins.push_back(juce::roundToInt(frequency * fftSize / sampleRate));
        }
        const size_t numRows = bins.size();
        if (numRows < 32)
            return {};

        // Average of every repetition, one column after another
        const int numSteps = juce::jmax(size, juce::roundToInt(layout.period / layout.columnTime));
        const double stepTime = layout.period / numSteps;
        const double length = (double)audio.size() / sampleRate - start;
        std::vector<float> average((size_t)numSteps * numRows, 0.0f);
        std::vector<int> counts((size_t)numSteps, 0);
        for (int i = 0; i * stepTime < length; ++i)
        {
            if ((i & 63) == 0 && shouldCancel != nullptr && shouldCancel())
                return {};

            transform((juce::int64)std::llround((start + i * stepTime) * sampleRate) - fftSize / 2);
            auto* column = &average[(size_t)(i % numSteps) * numRows];
            for (size_t row = 0; row < numRows; ++row)
                column[row] += std::sqrt(spectrum[(size_t)bins[row]]);
            ++counts[(size_t)(i % numSteps)];
        }
        level(average, counts, numRows);

        // Try every position. The image wraps around the end of the cycle.
        const Reference reference(mask, firstRow);
        std::vector<double> squares((size_t)numSteps);
        for (size_t step = 0; step < (size_t)numSteps; ++step)
            for (size_t row = 0; row < numRows; ++row)
            {
                const double value = average[step * numRows + row];
                squares[step] += value * value;
            }

        std::vector<double> scores((size_t)numSteps, 0.0);
        for (int position = 0; position < numSteps; ++position)
        {
            double square = 0.0, product = 0.0;
            bool complete = true;
            for (int x = 0; x < size && complete; ++x)
            {
                const auto step = (size_t)((position + x) % numSteps);
                complete = counts[step] > 0;
                square += squares[step];
                product += dot(&average[step * numRows], &reference.values[(size_t)x * numRows], (int)numRows);
            }
            const double energy = square * reference.energy;
            if (complete && energy > 0.0)
                scores[(size_t)position] = product / std::sqrt(energy);
        }

        // The top of the parabola through the best position and its neighbours
        const auto best = (int)(std::max_element(scores.begin(), scores.end()) - scores.begin());
        const double score = scores[(size_t)best];
        const double before = scores[(size_t)((best + numSteps - 1) % numSteps)], after = scores[(size_t)((best + 1) % numSteps)];
        const double curvature = before - 2.0 * score + after;
        const double fraction = before > 0.0 && after > 0.0 && curvature < 0.0 ? 0.5 * (before - after) / curvature : 0.0;
        double offset = start + (best + fraction) * stepTime;
        if (offset < 0.0)
            offset += layout.period;
        return { score, offset };
    }

private:
    /** Leaves in `spectrum` the magnitudes of the window that starts at `first`. */
    void transform(juce::int64 first)
    {
        const auto fftSize = (juce::int64)1 << order;
        std::fill(spectrum.begin(), spectrum.end(), 0.0f);
        const auto from = juce::jmax((juce::int64)0, first), to = juce::jmin((juce::int64)audio.size(), first + fftSize);
        if (from < to)
            std::copy(audio.begin() + from, audio.begin() + to, spectrum.begin() + (from - first));
        window.multiplyWithWindowingTable(spectrum.data(), (size_t)fftSize);
        fft.performFrequencyOnlyForwardTransform(spectrum.data(), true);
    }

    /** Averages, and divides every row by its median: music is much louder at the bottom. */
    static void level(std::vector<float>& average, const std::vector<int>& counts, size_t numRows)
    {
        double total = 0.0;
        size_t filled = 0;
        for (size_t step = 0; step < counts.size(); ++step)
            if (counts[step] > 0)
            {
                ++filled;
                for (size_t row = 0; row < numRows; ++row)
                    total += average[step * numRows + row] /= (float)counts[step];
            }
        if (filled == 0)
            return;

        // Over digital silence, or above the cutoff of a lossy codec, the median is next to nothing
        const auto offset = (float)(0.1 * total / (double)(filled * numRows)) + 1.0e-9f;
        std::vector<float> values;
        for (size_t row = 0; row < numRows; ++row)
        {
            values.clear();
            for (size_t step = 0; step < counts.size(); ++step)
                if (counts[step] > 0)
                    values.push_back(average[step * numRows + row]);
            const auto middle = values.begin() + (std::ptrdiff_t)(values.size() / 2);
            std::nth_element(values.begin(), middle, values.end());
            const float scale = 1.0f / (*middle + offset);
            for (size_t step = 0; step < counts.size(); ++step)
                average[step * numRows + row] *= scale;
        }
        centre(average, numRows);
    }

    static double dot(const float* a, const float* b, int count)
    {
        std::array<float, 8> sums {};
        int i = 0;
        for (; i + 8 <= count; i += 8)
            for (int k = 0; k < 8; ++k)
                sums[(size_t)k] += a[i + k] * b[i + k];
        double sum = 0.0;
        for (; i < count; ++i)
            sum += a[i] * b[i];
        for (float partial : sums)
            sum += partial;
        return sum;
    }

    const std::vector<float>& audio;
    const std::vector<float>& mask;
    const double sampleRate;
    const std::function<bool()>& shouldCancel;
    const int order;
    juce::dsp::FFT fft;
    juce::dsp::WindowingFunction<float> window;
    std::vector<float> spectrum;
};
} // namespace

DetectionResult detectWatermark(const std::vector<float>& audio, double sampleRate, const std::vector<float>& mask,
                                const RenderParameters& parameters, const std::function<void(double)>& progress,
                                const std::function<bool()>& shouldCancel)
{
    if (sampleRate <= 0.0 || mask.size() != (size_t)(size * size))
        return {};

    // The file may have been resampled since: the band and the timing are those of the original rate
    std::vector<Layout> layouts;
    const double length = (double)audio.size() / sampleRate;
    for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 })
    {
        const Layout layout(parameters, rate);
        // Many of them only drift apart by a fraction of a column over the whole file
        if (std::none_of(layouts.begin(), layouts.end(), [&](const Layout& other)
            {
                return other.band == layout.band
                    && std::abs(other.period - layout.period) * (length / layout.period) < 0.25 * layout.columnTime
                    && std::abs(other.columnTime - layout.columnTime) * size < 0.25 * layout.columnTime;
            }))
            layouts.push_back(layout);
    }

    Search search(audio, sampleRate, mask, shouldCancel);
    DetectionResult best;
    size_t bestLayout = 0;
    for (size_t i = 0; i < layouts.size(); ++i)
    {
        const auto result = search.run(layouts[i], 0.0);
        if (result.score > best.score)
        {
            best = result;
            bestLayout = i;
        }
        if (progress != nullptr)
            progress((double)(i + 1) / (double)(layouts.size() + 1));
    }

    // Half a column later
    const auto shifted = search.run(layouts[bestLayout], 0.5 * layouts[bestLayout].columnTime);
    if (shifted.score > best.score)
        best = shifted;

    if (shouldCancel != nullptr && shouldCancel())
        return {};
    if (progress != nullptr)
        progress(1.0);
    return best;
}

juce::Result detectWatermarkInFile(const juce::File& file, const std::vector<float>& mask, const RenderParameters& parameters,
                                   DetectionResult& result, const std::function<void(double)>& progress,
                                   const std::function<bool()>& shouldCancel)
{
    constexpr double maxSeconds = 600.0;
    result = {};

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->numChannels == 0)
        return juce::Result::fail("Could not read " + file.getFileName() + ".");
    if ((double)reader->lengthInSamples < reader->sampleRate * parameters.duration)
        return juce::Result::fail("The file is shorter than one image (" + juce::String(parameters.duration, 1) + " s).");

    const auto length = (int)juce::jmin((double)reader->lengthInSamples, reader->sampleRate * maxSeconds);
    constexpr int blockSize = 65536;
    std::vector<float> audio((size_t)length, 0.0f);
    juce::AudioBuffer<float> block((int)reader->numChannels, blockSize);
    for (int start = 0; start < length; start += blockSize)
    {
        if (shouldCancel != nullptr && shouldCancel())
            return juce::Result::fail("Cancelled.");
        const int count = juce::jmin(blockSize, length - start);
        if (!reader->read(&block, 0, count, start, true, true))
            return juce::Result::fail("Could not read all of " + file.getFileName() + ".");
        for (int ch = 0; ch < block.getNumChannels(); ++ch)
            juce::FloatVectorOperations::addWithMultiply(audio.data() + start, block.getReadPointer(ch), 1.0f / (float)block.getNumChannels(), count);
    }

    result = detectWatermark(audio, reader->sampleRate, mask, parameters, progress, shouldCancel);
    if (shouldCancel != nullptr && shouldCancel())
        return juce::Result::fail("Cancelled.");
    return juce::Result::ok();
}

} // namespace steganography
