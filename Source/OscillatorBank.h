#pragma once

#include <JuceHeader.h>
#include <array>
#include <complex>

namespace steganography
{

/** Frequencies of the bottom and top rows of the image. */
struct SynthesisBand
{
    static constexpr double fullWidth = 5000.0;
    static constexpr double minWidth = 2000.0;
    static constexpr double maxFrequencyRatio = 0.49; // Of the sample rate: just below Nyquist

    double low = 0.0, top = 0.0;

    /** 5 kHz upwards from the target frequency. Whatever does not fit below Nyquist is
        squeezed, down to 2 kHz; from there on, the bottom moves down instead. */
    static SynthesisBand forTarget(double targetFrequency, double sampleRate)
    {
        const double top = juce::jmin(targetFrequency + fullWidth, maxFrequencyRatio * sampleRate);
        return { juce::jmin(targetFrequency, top - minWidth), top };
    }

    double width() const { return top - low; }
    bool isSqueezed() const { return width() < fullWidth - 0.5; }
    bool operator== (const SynthesisBand& other) const { return low == other.low && top == other.top; }
};

/**
 * One sine per image row, evenly spaced over a SynthesisBand.
 *
 * Each sine is a rotating float vector, four or more at a time (SSE2, NEON or whatever
 * juce::dsp::SIMDRegister maps to). Rounding errors cannot build up: the phases also live in
 * double precision, and the vectors are rebuilt from them at every column and at least every
 * maxRun samples. Never allocates.
 */
class OscillatorBank
{
public:
    static constexpr int numRows = 320;
    static constexpr int maxRun = 1024;

    void prepare(double newSampleRate, const SynthesisBand& newBand, juce::Random& random)
    {
        sampleRate = newSampleRate;
        for (auto& phase : phases)
            phase = random.nextDouble() * juce::MathConstants<double>::twoPi;
        pendingSamples = 0;
        band = {};
        setBand(newBand);
        resync();
    }

    /** Only the speed changes: the phases carry on from where they are. */
    void setBand(const SynthesisBand& newBand)
    {
        if (newBand == band)
            return;

        accumulatePhases();
        band = newBand;

        const double radiansPerHz = juce::MathConstants<double>::twoPi / sampleRate;
        const double first = band.top * radiansPerHz;
        const double spacing = band.width() * radiansPerHz / (numRows - 1);
        // The increments are evenly spaced, so their sines and cosines are a rotation too.
        const std::complex<double> step = std::polar(1.0, -spacing);
        std::complex<double> rotation = std::polar(1.0, first);
        for (size_t row = 0; row < numRows; ++row)
        {
            increments[row] = first - spacing * (double)row;
            stepCos[row] = (float)rotation.real();
            stepSin[row] = (float)rotation.imag();
            rotation *= step;
        }
    }

    /** Sets the brightness of every row at both ends of the next column. */
    void startColumn(const std::array<float, numRows>& from, const std::array<float, numRows>& to)
    {
        stale = true;
        double constant = 0.0, linear = 0.0, quadratic = 0.0;
        for (size_t row = 0; row < numRows; ++row)
        {
            const float start = from[row], change = to[row] - from[row];
            levels[row] = start;
            slopes[row] = change;
            constant += start * start;
            linear += 2.0f * start * change;
            quadratic += change * change;
        }
        power = { (float)constant, (float)linear, (float)quadratic };
        silent = constant == 0.0 && quadratic == 0.0;
    }

    bool isSilent() const { return silent; }

    /** Time goes by without computing anything. */
    void skip(int numSamples)
    {
        pendingSamples += numSamples;
        stale = true;
    }

    /** Overwrites `output` with samples [position, position + numSamples) of a column that
        lasts `columnLength`, scaled down wherever the total power would exceed 1. */
    void render(float* output, int position, int columnLength, int numSamples)
    {
        while (numSamples > 0)
        {
            if (stale || samplesSinceSync >= maxRun)
                resync();

            const int run = juce::jmin(numSamples, maxRun - samplesSinceSync);
            renderRun(output, (float)position / (float)columnLength, 1.0f / (float)columnLength, run);
            samplesSinceSync += run;
            pendingSamples += run;
            output += run;
            position += run;
            numSamples -= run;
        }
    }

private:
    using Vector = juce::dsp::SIMDRegister<float>;
    static constexpr size_t lanes = Vector::SIMDNumElements;
    static constexpr size_t unroll = 4;
    static_assert(numRows % (lanes * unroll) == 0);

    void accumulatePhases()
    {
        for (size_t row = 0; row < numRows; ++row)
            phases[row] += increments[row] * (double)pendingSamples;
        pendingSamples = 0;
    }

    void resync()
    {
        accumulatePhases();
        for (size_t row = 0; row < numRows; ++row)
        {
            phases[row] = std::fmod(phases[row], juce::MathConstants<double>::twoPi);
            cosines[row] = (float)std::cos(phases[row]);
            sines[row] = (float)std::sin(phases[row]);
        }
        samplesSinceSync = 0;
        stale = false;
    }

    void renderRun(float* output, float start, float step, int numSamples)
    {
        std::fill_n(output, numSamples, 0.0f);

        for (size_t row = 0; row < numRows; row += lanes * unroll)
        {
            Vector c[unroll], s[unroll], stepC[unroll], stepS[unroll], level[unroll], slope[unroll];
            for (size_t k = 0; k < unroll; ++k)
            {
                const size_t first = row + k * lanes;
                c[k] = Vector::fromRawArray(&cosines[first]);
                s[k] = Vector::fromRawArray(&sines[first]);
                stepC[k] = Vector::fromRawArray(&stepCos[first]);
                stepS[k] = Vector::fromRawArray(&stepSin[first]);
                slope[k] = Vector::fromRawArray(&slopes[first]);
                level[k] = Vector::fromRawArray(&levels[first]) + slope[k] * start;
                slope[k] = slope[k] * step;
            }

            for (int i = 0; i < numSamples; ++i)
            {
                auto sum = Vector::expand(0.0f);
                for (size_t k = 0; k < unroll; ++k)
                {
                    sum += level[k] * s[k];
                    level[k] += slope[k];
                    const auto nextC = c[k] * stepC[k] - s[k] * stepS[k];
                    s[k] = s[k] * stepC[k] + c[k] * stepS[k];
                    c[k] = nextC;
                }
                output[i] += sum.sum();
            }

            for (size_t k = 0; k < unroll; ++k)
            {
                c[k].copyToRawArray(&cosines[row + k * lanes]);
                s[k].copyToRawArray(&sines[row + k * lanes]);
            }
        }

        for (int i = 0; i < numSamples; ++i)
        {
            const float x = start + step * (float)i;
            const float total = power[0] + x * (power[1] + x * power[2]);
            if (total > 1.0f)
                output[i] /= std::sqrt(total);
        }
    }

    using Floats = std::array<float, numRows>;
    alignas(Vector::SIMDRegisterSize) Floats cosines {};
    alignas(Vector::SIMDRegisterSize) Floats sines {};
    alignas(Vector::SIMDRegisterSize) Floats stepCos {};
    alignas(Vector::SIMDRegisterSize) Floats stepSin {};
    alignas(Vector::SIMDRegisterSize) Floats levels {};
    alignas(Vector::SIMDRegisterSize) Floats slopes {};

    std::array<double, numRows> phases {}, increments {};
    std::array<float, 3> power {}; // Total power along the column: [0] + [1] x + [2] x^2
    SynthesisBand band;
    double sampleRate = 44100.0;
    juce::int64 pendingSamples = 0; // Not yet added to `phases`
    int samplesSinceSync = 0;
    bool stale = true, silent = true;
};

} // namespace steganography
