#include "SpectrogramComponent.h"

using namespace theme;

namespace
{
constexpr int leftGutter = 48, rightGutter = 48, bottomGutter = 20;
constexpr float previewOpacities[] = { 0.0f, 0.25f, 0.5f };

// Range of levels shown, in dB. The watermark gets its own: even boosted it never gets near 0 dB.
constexpr float bottomLevel = -85.0f, topDryLevel = 0.0f, topWetLevel = -15.0f;

juce::uint8 blend(int from, int to, int alpha) { return (juce::uint8)(from + ((to - from) * alpha + 127) / 255); }
} // namespace

SpectrogramComponent::SpectrogramComponent(SteganographyProcessor& p)
    : processor(p),
      scaleSelector({ "Boosted", "Real level" },
                    { "Draws the watermark 30 times louder than it is, so that it can be seen", "Draws the watermark as loud as it is" })
{
    addAndMakeVisible(plot);
    for (auto* scale : { &frequencyScale, &bandScale, &timeScale })
        addAndMakeVisible(scale); // Not buffered: it would blur the figures when the screen is at 125 % or 150 %

    colourMapSelector.onChange = [this](ColourMap map) { setColourMap(map); };
    addAndMakeVisible(colourMapSelector);

    scaleSelector.onChange = [this](int index) { setBoosted(index == 0); };
    addAndMakeVisible(scaleSelector);

    previewButton.setTooltip("Opacity of the image drawn over its band, at the size it will have");
    previewButton.onClick = [this]
    {
        const auto* next = std::upper_bound(std::begin(previewOpacities), std::end(previewOpacities), previewOpacity);
        setPreviewOpacity(next == std::end(previewOpacities) ? previewOpacities[0] : *next);
    };
    addAndMakeVisible(previewButton);

    setBoosted(true);
    setPreviewOpacity(previewOpacities[1]);
    updateScales();
    startTimerHz(60);
}

SpectrogramComponent::~SpectrogramComponent()
{
    stopTimer();
}

//==============================================================================
void SpectrogramComponent::setBoosted(bool shouldBeBoosted)
{
    boosted = shouldBeBoosted;
    scaleSelector.setSelected(boosted ? 0 : 1);
    updateColours();
    repaint(readoutArea);
}

juce::String SpectrogramComponent::getScaleDescription() const
{
    if (!boosted)
        return "Watermark at its real level";
    return "Watermark boosted " + symbols::times() + juce::String(juce::roundToInt(getWatermarkGain()))
         + " (+" + juce::String(juce::Decibels::gainToDecibels(getWatermarkGain()), 1) + " dB)";
}

void SpectrogramComponent::setColourMap(ColourMap map)
{
    colourMap = map;
    colourMapSelector.setSelected(map);
    updateColours();
    if (onColourMapChange != nullptr)
        onColourMapChange();
}

void SpectrogramComponent::setPreviewOpacity(float opacity)
{
    previewOpacity = opacity;
    previewButton.setButtonText(opacity > 0.0f ? "Preview " + juce::String(juce::roundToInt(opacity * 100.0f)) + "%" : juce::String("Preview off"));
    plot.repaint();
}

void SpectrogramComponent::updateColours()
{
    const auto* map = getColourMap(colourMap);
    const float gain = juce::Decibels::gainToDecibels(getWatermarkGain());
    for (int i = 0; i < 256; ++i)
    {
        const float level = silentLevel * (1.0f - (float)i / 255.0f);
        const auto dry = colours::plot.interpolatedWith(colours::music, juce::jlimit(0.0f, 1.0f, (level - bottomLevel) / (topDryLevel - bottomLevel)));
        dryColours[(size_t)i] = { dry.getRed(), dry.getGreen(), dry.getBlue() };

        // Transparent at first: the darkest colour of some maps is far from black
        const float wet = juce::jlimit(0.0f, 1.0f, (level + gain - bottomLevel) / (topWetLevel - bottomLevel));
        const auto rgb = map[juce::roundToInt(wet * 255.0f)];
        const float t = juce::jlimit(0.0f, 1.0f, (wet - 0.05f) / 0.3f);
        wetColours[(size_t)i] = { { (juce::uint8)(rgb >> 16), (juce::uint8)(rgb >> 8), (juce::uint8)rgb },
                                  juce::roundToInt(255.0f * t * t * (3.0f - 2.0f * t)) };
    }
    needsRedraw = true;
    plot.repaint();
}

//==============================================================================
double SpectrogramComponent::getRate() const
{
    const double rate = processor.getSampleRate();
    return rate > 0.0 ? rate : 44100.0;
}

float SpectrogramComponent::getY(double frequency) const
{
    return (float)plot.getHeight() * (1.0f - (float)frequency / maxFrequency);
}

void SpectrogramComponent::updateScales()
{
    // Where the watermark really is, which near Nyquist is not where the parameter says
    const auto newBand = steganography::SynthesisBand::forTarget(processor.treeState.getRawParameterValue("targetFreq")->load(), getRate());
    if (newBand == band && shownRate == getRate())
        return;
    band = newBand;
    shownRate = getRate();
    bandScale.repaint();
    plot.repaint();
}

void SpectrogramComponent::measureLevels(float dry, float wet)
{
    levelSum += (double)wet * wet;
    peak = juce::jmax(peak, std::abs(dry + wet));
    if (++levelCount >= juce::jmax(1.0, 0.5 * processor.getSampleRate()))
    {
        watermarkLevel = juce::Decibels::gainToDecibels((float)std::sqrt(levelSum / levelCount), silentLevel);
        headroom = peak > 0.0f ? std::optional(-juce::Decibels::gainToDecibels(peak, silentLevel)) : std::nullopt;
        levelSum = 0.0;
        peak = 0.0f;
        levelCount = 0;
        repaint(readoutArea);
    }
}

void SpectrogramComponent::timerCallback()
{
    updateScales();
    if (previewRevision != processor.maskRevision.load() && previewOpacity > 0.0f)
        plot.repaint();

    // One turn of the image is as wide as its band is high, so that it keeps its proportions
    const double duration = processor.treeState.getRawParameterValue("duration")->load();
    const double bandHeight = juce::jmax(1.0, (double)plot.getHeight() * imageScale * band.width() / maxFrequency);
    const int samplesPerColumn = juce::jmax(1, (int)(getRate() * duration / bandHeight));
    const auto secondsPerColumn = (float)(samplesPerColumn / getRate());
    if (numColumns == maxColumns)
        std::fill(columnSeconds.begin(), columnSeconds.end(), secondsPerColumn); // Nothing drawn yet

    const int numReady = processor.spectrogramFifo.getNumReady();
    if (numReady <= 0)
    {
        if (++ticksWithoutAudio == 60 && watermarkLevel > silentLevel)
        {
            // Stopped: the last figures are no longer true
            watermarkLevel = silentLevel;
            headroom.reset();
            repaint(readoutArea);
        }
        updateTimeTicks();
        return;
    }
    ticksWithoutAudio = 0;

    int start1, block1, start2, block2;
    processor.spectrogramFifo.prepareToRead(numReady, start1, block1, start2, block2);
    const auto before = numColumns;
    const auto pushSamples = [&](int start, int block)
    {
        for (int i = 0; i + 1 < block && (size_t)(start + i + 1) < processor.spectrogramData.size(); i += 2)
        {
            const float dry = processor.spectrogramData[(size_t)(start + i)];
            const float wet = processor.spectrogramData[(size_t)(start + i + 1)];

            measureLevels(dry, wet);
            audioHistory[(size_t)historyIndex] = dry;
            audioHistory[(size_t)(historyIndex + 1)] = wet;
            historyIndex = (historyIndex + 2) % 65536;

            if (++samplesSinceLastColumn >= samplesPerColumn)
            {
                samplesSinceLastColumn = 0;
                columnSeconds[(size_t)(numColumns % maxColumns)] = secondsPerColumn;
                addColumn();
            }
        }
    };
    pushSamples(start1, block1);
    pushSamples(start2, block2);
    processor.spectrogramFifo.finishedRead(block1 + block2);

    if (numColumns != before)
        plot.repaint();
    updateTimeTicks();
}

void SpectrogramComponent::addColumn()
{
    // The latest fftSize pairs go into the first half of fftDataDry/Wet
    for (int i = 0; i < fftSize; ++i)
    {
        const int readIndex = (historyIndex - fftSize * 2 + i * 2 + 65536) % 65536;
        fftDataDry[(size_t)i] = audioHistory[(size_t)readIndex];
        fftDataWet[(size_t)i] = audioHistory[(size_t)(readIndex + 1)];
    }

    auto* column = &levels[(size_t)(numColumns % maxColumns) * numRows];
    const double binsPerRow = maxFrequency / numRows / (getRate() / fftSize);
    const auto store = [&](std::vector<float>& data, juce::uint8 Level::* member)
    {
        std::fill(data.begin() + fftSize, data.end(), 0.0f);
        window.multiplyWithWindowingTable(data.data(), fftSize);
        forwardFFT.performRealOnlyForwardTransform(data.data(), true); // Interleaved Re/Im pairs
        for (int row = 0; row < numRows; ++row)
        {
            // The loudest of all the bins of the row: a thin line must not fall between two rows
            const int first = (int)(binsPerRow * (numRows - 1 - row));
            const int last = juce::jmin(fftSize / 2, juce::jmax(first + 1, (int)(binsPerRow * (numRows - row))));
            float power = 0.0f;
            for (int bin = first; bin < last; ++bin)
                power = juce::jmax(power, juce::square(data[(size_t)(bin * 2)]) + juce::square(data[(size_t)(bin * 2 + 1)]));
            const float level = 10.0f * std::log10(power * (4.0f / ((float)fftSize * (float)fftSize)) + 1.0e-12f);
            column[row].*member = (juce::uint8)juce::roundToInt(255.0f * juce::jlimit(0.0f, 1.0f, 1.0f - level / silentLevel));
        }
    };
    store(fftDataDry, &Level::dry);
    store(fftDataWet, &Level::wet);
    ++numColumns;
}

void SpectrogramComponent::updateTimeTicks()
{
    // Every column keeps its own duration: the length may have changed since the oldest ones
    std::vector<TimeTick> ticks;
    const int width = juce::jmin(maxColumns, juce::roundToInt((float)plot.getWidth() * imageScale));
    const double columnsPerSecond = 1.0 / juce::jmax(1.0e-6f, columnSeconds[(size_t)((numColumns - 1) % maxColumns)]);
    int step = 1;
    for (int candidate : { 1, 2, 5, 10, 20, 30, 60 })
    {
        step = candidate;
        if (columnsPerSecond / imageScale * candidate >= 52.0)
            break;
    }

    double seconds = 0.0;
    int next = step;
    for (int i = 0; i < width; ++i)
    {
        seconds += columnSeconds[(size_t)((numColumns - 1 - i) % maxColumns)];
        if (seconds < next)
            continue;
        ticks.push_back({ plot.getWidth() - juce::roundToInt((float)i / imageScale), next });
        next += step;
    }

    if (ticks != timeTicks)
    {
        timeTicks = std::move(ticks);
        timeScale.repaint();
    }
}

//==============================================================================
void SpectrogramComponent::updateImage(float scale)
{
    const int width = juce::jlimit(1, maxColumns, juce::roundToInt((float)plot.getWidth() * scale));
    const int height = juce::jmax(1, juce::roundToInt((float)plot.getHeight() * scale));
    if (needsRedraw || image.getWidth() != width || image.getHeight() != height || numColumns - numDrawnColumns > width)
    {
        if (image.getWidth() != width || image.getHeight() != height)
            image = juce::Image(juce::Image::RGB, width, height, false);
        numDrawnColumns = numColumns - width;
        needsRedraw = false;
    }
    imageScale = scale;

    // The new columns may go around the end of the image
    while (numDrawnColumns < numColumns)
    {
        const auto last = juce::jmin(numColumns, (numDrawnColumns / width + 1) * width);
        drawColumns(numDrawnColumns, last);
        numDrawnColumns = last;
    }
}

void SpectrogramComponent::drawColumns(juce::int64 first, juce::int64 last)
{
    const int count = (int)(last - first), height = image.getHeight();
    juce::Image::BitmapData data(image, (int)(first % image.getWidth()), 0, count, height, juce::Image::BitmapData::writeOnly);
    for (int y = 0; y < height; ++y)
    {
        const int firstRow = y * numRows / height, lastRow = juce::jmax(firstRow + 1, (y + 1) * numRows / height);
        auto* pixel = data.getLinePointer(y);
        for (int x = 0; x < count; ++x, pixel += data.pixelStride)
        {
            const auto* column = &levels[(size_t)((first + x) % maxColumns) * numRows];
            auto level = column[firstRow];
            for (int row = firstRow + 1; row < lastRow; ++row)
                level = { juce::jmax(level.dry, column[row].dry), juce::jmax(level.wet, column[row].wet) };

            const auto& dry = dryColours[level.dry];
            const auto& wet = wetColours[level.wet];
            const auto r = blend(dry.r, wet.colour.r, wet.alpha), g = blend(dry.g, wet.colour.g, wet.alpha), b = blend(dry.b, wet.colour.b, wet.alpha);
            if (data.pixelFormat == juce::Image::ARGB) // Native images may have another format than the one requested
                reinterpret_cast<juce::PixelARGB*>(pixel)->setARGB(255, r, g, b);
            else
                reinterpret_cast<juce::PixelRGB*>(pixel)->setARGB(255, r, g, b);
        }
    }
}

void SpectrogramComponent::paintPlot(juce::Graphics& g)
{
    const int width = plot.getWidth(), height = plot.getHeight();
    if (width <= 0 || height <= 0)
        return;

    updateImage(juce::jmax(0.1f, g.getInternalContext().getPhysicalPixelScaleFactor()));
    if (image.getWidth() < juce::roundToInt((float)width * imageScale))
        g.fillAll(colours::plot); // Wider than all the columns kept

    // The newest column always at the right edge
    const int split = (int)(numColumns % image.getWidth());
    const float left = (float)width * imageScale - (float)image.getWidth();
    const auto drawPart = [&](int x, int partWidth, float destination)
    {
        if (partWidth > 0)
            g.drawImageTransformed(image.getClippedImage({ x, 0, partWidth, image.getHeight() }),
                                   juce::AffineTransform::translation(std::round(left + destination), 0.0f).scaled(1.0f / imageScale));
    };
    drawPart(split, image.getWidth() - split, 0.0f);
    drawPart(0, split, (float)(image.getWidth() - split));

    const auto w = (float)width;
    g.setColour(colours::textPrimary.withAlpha(0.07f));
    for (int frequency = 4000; frequency < (int)maxFrequency; frequency += 4000)
        g.fillRect(0.0f, std::round(getY(frequency)), w, 1.0f);

    const float bandTop = std::round(getY(band.top)), bandBottom = std::round(getY(band.low));
    g.setColour((band.isSqueezed() ? colours::warn : colours::accent).withAlpha(0.45f));
    for (float y : { bandTop, bandBottom })
        g.fillRect(0.0f, y, w, 1.0f);

    if (previewOpacity > 0.0f)
    {
        const int revision = processor.maskRevision.load();
        if (previewRevision != revision)
        {
            previewRevision = revision;
            const auto mask = processor.getMaskCopy();
            const int size = steganography::edgeMaskSize;
            preview = {};
            if (mask.size() == (size_t)(size * size))
            {
                preview = juce::Image(juce::Image::ARGB, size, size, true);
                juce::Image::BitmapData data(preview, juce::Image::BitmapData::writeOnly);
                for (int y = 0; y < size; ++y)
                    for (int x = 0; x < size; ++x)
                        data.setPixelColour(x, y, colours::textPrimary.withAlpha(mask[(size_t)(y * size + x)]));
            }
        }
        if (preview.isValid())
        {
            // On a plate of its own: over the signal it would look like part of it
            const float side = bandBottom - bandTop;
            const juce::Rectangle<float> plate((float)metrics::gap, bandTop, side, side + 1.0f);
            g.setColour(colours::plot);
            g.fillRect(plate);
            g.setColour(colours::borderStrong);
            g.drawRect(plate, 1.0f);
            g.setOpacity(previewOpacity);
            g.drawImage(preview, plate.reduced(1.0f));
        }
    }

    // Nothing can be there at this sample rate
    const float ceiling = std::round(getY(steganography::SynthesisBand::maxFrequencyRatio * getRate()));
    if (ceiling >= 1.0f)
    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(0, 0, width, (int)ceiling);
        g.fillAll(colours::surface);
        g.setColour(colours::borderStrong.withAlpha(0.6f));
        juce::Path hatch;
        for (float x = -ceiling; x < w; x += 7.0f)
            hatch.addLineSegment({ x, ceiling, x + ceiling, 0.0f }, 1.0f);
        g.fillPath(hatch);

        const auto font = fonts::mono();
        if (ceiling >= font.getHeight())
        {
            const juce::String text = "Above the limit of " + juce::String(getRate() / 1000.0, 1) + " kHz audio";
            const auto label = juce::Rectangle<float>(w, ceiling).withSizeKeepingCentre((float)fonts::widthOf(font, text) + 16.0f, juce::jmin(ceiling, 18.0f));
            g.setColour(colours::surface);
            g.fillRect(label);
            g.setColour(colours::textMuted);
            g.setFont(font);
            g.drawText(text, label, juce::Justification::centred, false);
        }
    }
}

void SpectrogramComponent::paintFrequencyScale(juce::Graphics& g)
{
    const auto font = fonts::mono();
    const int lineHeight = juce::roundToInt(font.getHeight());
    const int step = plot.getHeight() > 6 * (lineHeight + 4) ? 4 : 8;
    g.setFont(font);
    g.setColour(colours::textMuted);
    for (int kHz = 0; kHz <= 24; kHz += step)
    {
        const int y = juce::roundToInt(getY(kHz * 1000.0));
        const auto line = juce::Rectangle<int>(0, y - lineHeight / 2, leftGutter - 8, lineHeight)
                              .constrainedWithin({ 0, 0, leftGutter - 8, plot.getHeight() });
        g.drawText(juce::String(kHz) + (kHz > 0 ? "k" : ""), line, juce::Justification::centredRight, false);
        g.fillRect(leftGutter - 5, juce::jmin(y, plot.getHeight() - 1), 5, 1);
    }
}

void SpectrogramComponent::paintBandScale(juce::Graphics& g)
{
    const float top = std::round(getY(band.top)), bottom = std::round(getY(band.low));
    g.setColour(band.isSqueezed() ? colours::warn : colours::accent);
    g.fillRect(7.0f, top, 1.5f, bottom - top + 1.0f);
    for (float y : { top, bottom })
        g.fillRect(2.0f, y, 6.5f, 1.0f);

    const auto font = fonts::mono();
    g.setFont(font);
    const float lineHeight = font.getHeight();
    // Outwards if the figures would touch each other
    const float shift = bottom - top < lineHeight + 2.0f ? 0.5f * (lineHeight + 2.0f - (bottom - top)) : 0.0f;
    const auto drawFigure = [&](double frequency, float y)
    {
        const auto line = juce::Rectangle<float>(12.0f, y - lineHeight * 0.5f, (float)rightGutter - 12.0f, lineHeight)
                              .constrainedWithin(bandScale.getLocalBounds().toFloat());
        g.drawText(juce::String(frequency / 1000.0, 1) + "k", line, juce::Justification::centredLeft, false);
    };
    drawFigure(band.top, top - shift);
    drawFigure(band.low, bottom + shift);
}

void SpectrogramComponent::paintTimeScale(juce::Graphics& g)
{
    // As wide as the plot plus the left gutter, for the labels that stick out
    g.setFont(fonts::mono());
    g.setColour(colours::textMuted);
    for (const auto& tick : timeTicks)
    {
        const int x = leftGutter + tick.x;
        g.fillRect(x, 0, 1, 4);
        if (tick.x > 16)
            g.drawText(symbols::minus() + juce::String(tick.seconds) + " s", x - 30, 4, 60, bottomGutter - 5, juce::Justification::centred, false);
    }
}

void SpectrogramComponent::paint(juce::Graphics& g)
{
    drawPanel(g, getLocalBounds());

    if (!titleArea.isEmpty())
    {
        g.setColour(colours::textPrimary);
        g.setFont(fonts::strong());
        g.drawText("Spectrogram", titleArea, juce::Justification::centredLeft, true);
    }

    // The scale of the view next to the real level, since they may have little to do with each other
    auto area = readoutArea;
    const auto text = getScaleDescription();
    const auto font = fonts::sans(fonts::small);
    const auto badge = area.removeFromLeft(fonts::widthOf(font, text) + 2 * metrics::gap).withSizeKeepingCentre(fonts::widthOf(font, text) + 2 * metrics::gap, 18).toFloat();
    const auto badgeColour = boosted ? colours::warn : colours::accent;
    g.setColour(badgeColour.withAlpha(0.14f));
    g.fillRoundedRectangle(badge, 3.0f);
    g.setColour(badgeColour);
    g.setFont(font);
    g.drawText(text, badge, juce::Justification::centred, false);

    const auto mono = fonts::mono();
    const auto drawReadout = [&](const juce::String& name, const juce::String& figure, juce::Colour colour = colours::textPrimary)
    {
        const int width = juce::jmax(fonts::widthOf(mono, figure), fonts::widthOf(mono, symbols::minus() + "00.0 dBFS"));
        g.setFont(mono);
        g.setColour(colour);
        g.drawText(figure, area.removeFromRight(width), juce::Justification::centredRight, false);
        area.removeFromRight(6);
        g.setFont(font);
        g.setColour(colours::textMuted);
        g.drawText(name, area.removeFromRight(fonts::widthOf(font, name)), juce::Justification::centredRight, false);
        area.removeFromRight(metrics::padding);
    };
    drawReadout(processor.getTotalNumInputChannels() > 1 ? "Headroom L" : "Headroom", headroom ? symbols::decimal(*headroom, 1) + " dB" : juce::String("no signal"),
                headroom.value_or(1.0f) < 0.0f ? colours::danger : colours::textPrimary);
    drawReadout("Mark RMS", watermarkLevel > silentLevel ? symbols::decimal(watermarkLevel, 1) + " dBFS" : juce::String("silent"));
}

void SpectrogramComponent::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop(metrics::panelHeaderHeight).reduced(metrics::padding, 0);
    readoutArea = area.removeFromBottom(metrics::readoutHeight).reduced(metrics::padding, 0);

    const int buttonsWidth = colourMapSelector.getIdealWidth() + scaleSelector.getIdealWidth() + 96 + 2 * metrics::gap;
    titleArea = header.getWidth() - buttonsWidth >= 90 ? header.removeFromLeft(header.getWidth() - buttonsWidth) : juce::Rectangle<int>();

    juce::FlexBox row;
    row.alignItems = juce::FlexBox::AlignItems::center;
    row.justifyContent = juce::FlexBox::JustifyContent::spaceBetween;
    const auto height = (float)metrics::buttonHeight;
    row.items.add(juce::FlexItem(colourMapSelector).withWidth((float)colourMapSelector.getIdealWidth()).withHeight(height));
    row.items.add(juce::FlexItem(previewButton).withWidth(96.0f).withHeight(height));
    row.items.add(juce::FlexItem(scaleSelector).withWidth((float)scaleSelector.getIdealWidth()).withHeight(height));
    row.performLayout(header);

    auto time = area.removeFromBottom(bottomGutter);
    frequencyScale.setBounds(area.removeFromLeft(leftGutter));
    bandScale.setBounds(area.removeFromRight(rightGutter));
    plot.setBounds(area);
    timeScale.setBounds(time.withTrimmedRight(rightGutter - 16));

    updateTimeTicks();
    frequencyScale.repaint();
    bandScale.repaint();
    timeScale.repaint();
}
