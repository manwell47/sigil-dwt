#include "Widgets.h"

using namespace theme;

SegmentedControl::SegmentedControl(const juce::StringArray& names, const juce::StringArray& tooltips, int rows)
    : numRows(rows)
{
    for (int i = 0; i < names.size(); ++i)
    {
        auto* button = buttons.add(new juce::TextButton(names[i]));
        setButtonStyle(*button, ButtonStyle::segment);
        button->setTooltip(tooltips[i]);
        button->onClick = [this, i]
        {
            setSelected(i);
            if (onChange != nullptr)
                onChange(i);
        };
        addAndMakeVisible(button);
    }
}

void SegmentedControl::setSelected(int index)
{
    selected = index;
    for (int i = 0; i < buttons.size(); ++i)
        buttons[i]->setToggleState(i == index, juce::dontSendNotification);
}

int SegmentedControl::getIdealWidth() const
{
    int widest = 0;
    for (const auto* button : buttons)
        widest = juce::jmax(widest, fonts::widthOf(fonts::sans(), button->getButtonText()));
    return buttons.size() / numRows * (widest + 2 * metrics::padding);
}

void SegmentedControl::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(colours::bg);
    g.fillRoundedRectangle(area, metrics::controlCorner);
    g.setColour(colours::border);
    g.drawRoundedRectangle(area, metrics::controlCorner, 1.0f);
}

void SegmentedControl::resized()
{
    using Track = juce::Grid::TrackInfo;
    juce::Grid grid;
    for (int i = 0; i < numRows; ++i)
        grid.templateRows.add(Track(juce::Grid::Fr(1)));
    for (int i = 0; i < buttons.size() / numRows; ++i)
        grid.templateColumns.add(Track(juce::Grid::Fr(1)));
    for (auto* button : buttons)
        grid.items.add(juce::GridItem(*button));
    grid.performLayout(getLocalBounds());
}

//==============================================================================
ColourMapSelector::Chip::Chip(ColourMap m, const juce::String& name) : juce::Button(name), map(m)
{
    setTooltip("Colours of the watermark: " + name);
}

void ColourMapSelector::Chip::paintButton(juce::Graphics& g, bool isOver, bool)
{
    const auto area = getLocalBounds().toFloat().reduced(3.0f);
    const auto* colourMap = getColourMap(map);
    juce::ColourGradient gradient(juce::Colour(0xff000000 | colourMap[40]), area.getX(), 0.0f,
                                  juce::Colour(0xff000000 | colourMap[240]), area.getRight(), 0.0f, false);
    for (int i = 1; i < 8; ++i)
        gradient.addColour(i / 8.0, juce::Colour(0xff000000 | colourMap[40 + i * 25]));
    g.setGradientFill(gradient);
    g.fillRoundedRectangle(area, 2.0f);

    if (getToggleState() || isOver || hasKeyboardFocus(false))
    {
        g.setColour(getToggleState() ? colours::accent : colours::borderStrong);
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.75f), metrics::controlCorner, 1.5f);
    }
}

ColourMapSelector::ColourMapSelector()
{
    for (const auto& [map, name] : { std::pair { ColourMap::inferno, "Inferno" }, { ColourMap::viridis, "Viridis" }, { ColourMap::phosphor, "Cyan phosphor" } })
    {
        auto* chip = chips.add(new Chip(map, name));
        chip->onClick = [this, chip]
        {
            setSelected(chip->map);
            if (onChange != nullptr)
                onChange(chip->map);
        };
        addAndMakeVisible(chip);
    }
    setSelected(ColourMap::inferno);
}

void ColourMapSelector::setSelected(ColourMap map)
{
    for (auto* chip : chips)
        chip->setToggleState(chip->map == map, juce::dontSendNotification);
}

int ColourMapSelector::getIdealWidth() const
{
    return chips.size() * 34;
}

void ColourMapSelector::resized()
{
    juce::FlexBox row;
    row.alignItems = juce::FlexBox::AlignItems::center;
    for (auto* chip : chips)
        row.items.add(juce::FlexItem(*chip).withFlex(1.0f).withHeight(18.0f).withMargin({ 0.0f, 1.0f, 0.0f, 1.0f }));
    row.performLayout(getLocalBounds());
}

//==============================================================================
Knob::Knob(Unit u) : unit(u)
{
    setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    setTextBoxStyle(juce::Slider::TextBoxBelow, false, 76, 18);
}

juce::String Knob::getTextFromValue(double value)
{
    switch (unit)
    {
        case Unit::hertz:
            return isPrecise ? juce::String(juce::roundToInt(value)) + " Hz" : symbols::kiloHertz(value);
        case Unit::seconds:
            return juce::String(value, isPrecise ? 2 : 1) + " s";
        case Unit::ratio:
            break;
    }
    return juce::String(value, isPrecise ? 3 : 2);
}

double Knob::getValueFromText(const juce::String& text)
{
    const auto number = text.trim().replaceCharacter(',', '.').getDoubleValue();
    // "19", "19k" and "19000" all mean the same: nobody wants 19 Hz here
    return unit == Unit::hertz && number < 1000.0 ? number * 1000.0 : number;
}

void Knob::updatePrecision()
{
    // Changing the text would close the editor of whoever is typing a value
    for (auto* child : getChildren())
        if (auto* label = dynamic_cast<juce::Label*>(child))
            if (label->isBeingEdited())
                return;

    const bool shouldBePrecise = isMouseOverOrDragging(true);
    if (isPrecise == shouldBePrecise)
        return;
    isPrecise = shouldBePrecise;
    updateText();
    repaint();
}

//==============================================================================
void StatusBar::setMessage(const juce::String& text, Level newLevel)
{
    if (message == text && level == newLevel)
        return;
    message = text;
    level = newLevel;
    repaint();
}

void StatusBar::setProgress(double progress)
{
    if (std::abs(progress - shownProgress) < 0.002)
        return;
    shownProgress = progress;
    repaint();
}

void StatusBar::setFormat(const juce::String& text)
{
    if (format == text)
        return;
    format = text;
    repaint();
}

void StatusBar::paint(juce::Graphics& g)
{
    const auto colour = level == Level::error ? colours::danger
                      : level == Level::warning ? colours::warn
                      : level == Level::info ? colours::accent : colours::textMuted;

    g.fillAll(colours::surface);
    if (level == Level::error)
        g.fillAll(colour.withAlpha(0.14f));
    g.setColour(colours::border);
    g.fillRect(getLocalBounds().removeFromTop(1));

    auto area = getLocalBounds().withTrimmedTop(1).reduced(metrics::padding, 0);
    area.removeFromRight(metrics::gap); // The corner that resizes the window

    const auto formatFont = fonts::mono();
    g.setFont(formatFont);
    g.setColour(colours::textMuted);
    g.drawText(format, area.removeFromRight(fonts::widthOf(formatFont, format) + 2), juce::Justification::centredRight, false);
    area.removeFromRight(metrics::padding);

    g.setColour(colour);
    g.fillEllipse(area.removeFromLeft(6).withSizeKeepingCentre(6, 6).toFloat());
    area.removeFromLeft(metrics::gap);

    if (shownProgress >= 0.0)
    {
        auto bar = area.removeFromRight(juce::jmin(220, area.getWidth() / 3)).withSizeKeepingCentre(juce::jmin(220, area.getWidth() / 3), 4).toFloat();
        g.setColour(colours::border);
        g.fillRoundedRectangle(bar, 2.0f);
        g.setColour(colours::accent);
        g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * (float)juce::jlimit(0.0, 1.0, shownProgress)), 2.0f);
        area.removeFromRight(metrics::padding);
    }

    g.setFont(fonts::sans());
    g.setColour(level == Level::idle ? colours::textMuted : colours::textPrimary);
    g.drawText(message, area, juce::Justification::centredLeft, true);
}

//==============================================================================
void DropOverlay::show(const juce::String& newTitle, const juce::String& newDetail, bool newWillWork)
{
    title = newTitle;
    detail = newDetail;
    willWork = newWillWork;
    setVisible(true);
    toFront(false);
    repaint();
}

void DropOverlay::paint(juce::Graphics& g)
{
    const auto colour = willWork ? colours::accent : colours::warn;
    g.fillAll(colours::scrim);

    // In the middle of the gap around the panels, where there is no text to cross
    juce::Path outline, dashed;
    outline.addRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f * (float)metrics::gap), metrics::corner);
    const float dashes[] = { 8.0f, 6.0f };
    juce::PathStrokeType(2.0f).createDashedStroke(dashed, outline, dashes, 2);
    g.setColour(colour);
    g.fillPath(dashed);

    auto area = getLocalBounds().withSizeKeepingCentre(juce::jmin(getWidth() - 60, 560), 96);
    drawPanel(g, area);
    area = area.reduced(metrics::padding, 20);
    g.setColour(colour);
    g.setFont(fonts::strong(fonts::heading));
    g.drawText(title, area.removeFromTop(30), juce::Justification::centred, true);
    g.setColour(colours::textPrimary);
    g.setFont(fonts::sans());
    g.drawText(detail, area.removeFromTop(24), juce::Justification::centred, true);
}

//==============================================================================
juce::Path icons::image()
{
    juce::Path path;
    path.addRoundedRectangle(0.0f, 0.1f, 1.0f, 0.8f, 0.08f);
    path.addEllipse(0.18f, 0.25f, 0.18f, 0.18f);
    path.startNewSubPath(0.02f, 0.78f);
    path.lineTo(0.35f, 0.52f);
    path.lineTo(0.55f, 0.7f);
    path.lineTo(0.74f, 0.45f);
    path.lineTo(0.98f, 0.7f);
    return path;
}

juce::Path icons::audioFile()
{
    juce::Path path;
    const float heights[] = { 0.2f, 0.5f, 0.9f, 0.6f, 1.0f, 0.4f, 0.7f, 0.25f };
    for (int i = 0; i < 8; ++i)
    {
        const float x = 0.06f + 0.125f * (float)i;
        path.startNewSubPath(x, 0.5f - heights[i] * 0.5f);
        path.lineTo(x, 0.5f + heights[i] * 0.5f);
    }
    return path;
}

juce::Path icons::sigil()
{
    // A contour made of a few frequencies
    juce::Path path;
    path.startNewSubPath(0.5f, 0.0f);
    path.lineTo(1.0f, 0.5f);
    path.lineTo(0.5f, 1.0f);
    path.lineTo(0.0f, 0.5f);
    path.closeSubPath();
    for (const auto& [y, half] : { std::pair { 0.35f, 0.16f }, { 0.5f, 0.27f }, { 0.65f, 0.16f } })
    {
        path.startNewSubPath(0.5f - half, y);
        path.lineTo(0.5f + half, y);
    }
    return path;
}

void icons::draw(juce::Graphics& g, const juce::Path& icon, juce::Rectangle<float> area, juce::Colour colour, float thickness)
{
    auto path = icon;
    path.applyTransform(juce::AffineTransform::scale(area.getWidth(), area.getHeight()).translated(area.getPosition()));
    g.setColour(colour);
    g.strokePath(path, juce::PathStrokeType(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}
