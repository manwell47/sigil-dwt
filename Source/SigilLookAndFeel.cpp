#include "SigilLookAndFeel.h"

namespace
{
const juce::Identifier styleProperty("sigilStyle");

ButtonStyle getButtonStyle(const juce::Button& button)
{
    return (ButtonStyle)(int)button.getProperties().getWithDefault(styleProperty, (int)ButtonStyle::plain);
}

juce::LookAndFeel_V4::ColourScheme makeScheme()
{
    using namespace theme::colours;
    // windowBackground, widgetBackground, menuBackground, outline, defaultText, defaultFill,
    // highlightedText, highlightedFill, menuText
    return { bg, surfaceRaised, surface, border, textPrimary, borderStrong, onAccent, accent, textPrimary };
}

juce::TextLayout layOutTooltip(const juce::String& text)
{
    juce::AttributedString string;
    string.setJustification(juce::Justification::topLeft);
    string.append(text, theme::fonts::sans(), theme::colours::textPrimary);
    juce::TextLayout layout;
    layout.createLayoutWithBalancedLineLengths(string, 320.0f);
    return layout;
}
} // namespace

void setButtonStyle(juce::Button& button, ButtonStyle style)
{
    button.getProperties().set(styleProperty, (int)style);
}

SigilLookAndFeel::SigilLookAndFeel()
    : LookAndFeel_V4(makeScheme())
{
    using namespace theme::colours;
    setDefaultSansSerifTypeface(typefaces->regular);

    setColour(juce::Slider::textBoxTextColourId, textPrimary);
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxHighlightColourId, accent.withAlpha(0.35f));
    setColour(juce::TextEditor::focusedOutlineColourId, accent);
    setColour(juce::TextEditor::highlightColourId, accent.withAlpha(0.35f));
    setColour(juce::TextEditor::highlightedTextColourId, textPrimary);
    setColour(juce::CaretComponent::caretColourId, accent);
    setColour(juce::ScrollBar::thumbColourId, borderStrong);
    setColour(juce::TextButton::buttonColourId, surfaceRaised);
    setColour(juce::TextButton::textColourOffId, textPrimary);
    setColour(juce::TextButton::textColourOnId, onAccent);
}

juce::Typeface::Ptr SigilLookAndFeel::getTypefaceForFont(const juce::Font& font)
{
    // Text of JUCE itself, such as the audio settings, asks for the generic fonts
    if (font.getTypefaceName() == juce::Font::getDefaultMonospacedFontName())
        return typefaces->mono;
    if (font.getTypefaceName() == juce::Font::getDefaultSansSerifFontName())
        return font.isBold() ? typefaces->semiBold : typefaces->regular;
    return LookAndFeel_V4::getTypefaceForFont(font);
}

void SigilLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float position,
                                        float startAngle, float endAngle, juce::Slider& slider)
{
    using namespace theme::colours;
    const auto area = juce::Rectangle<int>(x, y, width, height).toFloat();
    const auto centre = area.getCentre();
    const float radius = juce::jmin(area.getWidth(), area.getHeight()) * 0.5f - 2.0f;
    const float thickness = juce::jmax(2.5f, radius * 0.11f);
    const float angle = startAngle + position * (endAngle - startAngle);
    const bool isActive = slider.isMouseOverOrDragging(true) || slider.hasKeyboardFocus(true);

    const auto strokeArc = [&](float from, float to, juce::Colour colour)
    {
        juce::Path arc;
        arc.addCentredArc(centre.x, centre.y, radius - thickness * 0.5f, radius - thickness * 0.5f, 0.0f, from, to, true);
        g.setColour(colour);
        g.strokePath(arc, juce::PathStrokeType(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };
    strokeArc(startAngle, endAngle, border);
    if (slider.isEnabled() && position > 0.0f)
        strokeArc(startAngle, angle, isActive ? accent.brighter(0.3f) : accent);

    const float bodyRadius = radius - thickness * 2.2f;
    const auto body = juce::Rectangle<float>(bodyRadius * 2.0f, bodyRadius * 2.0f).withCentre(centre);
    g.setColour(isActive ? surfaceRaised.brighter(0.08f) : surfaceRaised);
    g.fillEllipse(body);
    g.setColour(isActive ? borderStrong.brighter(0.2f) : borderStrong);
    g.drawEllipse(body.reduced(0.5f), 1.0f);

    juce::Path pointer;
    pointer.addRoundedRectangle(-1.0f, -bodyRadius + 2.5f, 2.0f, bodyRadius * 0.5f, 1.0f);
    g.setColour(slider.isEnabled() ? textPrimary : textMuted);
    g.fillPath(pointer, juce::AffineTransform::rotation(angle).translated(centre));
}

juce::Label* SigilLookAndFeel::createSliderTextBox(juce::Slider& slider)
{
    auto* label = LookAndFeel_V4::createSliderTextBox(slider);
    label->setFont(theme::fonts::mono(theme::fonts::body));
    label->setBorderSize({});
    return label;
}

juce::Font SigilLookAndFeel::getTextButtonFont(juce::TextButton& button, int)
{
    return getButtonStyle(button) == ButtonStyle::primary ? theme::fonts::strong(theme::fonts::body) : theme::fonts::sans(theme::fonts::body);
}

void SigilLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour&, bool isOver, bool isDown)
{
    using namespace theme::colours;
    const auto style = getButtonStyle(button);
    const bool isOn = button.getToggleState();
    const auto area = button.getLocalBounds().toFloat().reduced(style == ButtonStyle::segment ? 2.0f : 0.5f);
    const float corner = style == ButtonStyle::segment ? theme::metrics::controlCorner - 1.0f : theme::metrics::controlCorner;

    auto fill = style == ButtonStyle::segment ? juce::Colours::transparentBlack : surfaceRaised;
    if (style == ButtonStyle::primary || isOn)
        fill = accent;
    if (isOver && button.isEnabled())
        fill = fill.isTransparent() ? border : fill.brighter(0.12f);
    if (isDown)
        fill = fill.darker(0.15f);
    g.setColour(fill.withMultipliedAlpha(button.isEnabled() ? 1.0f : 0.4f));
    g.fillRoundedRectangle(area, corner);

    if (style == ButtonStyle::plain && !isOn)
    {
        g.setColour(border);
        g.drawRoundedRectangle(area, corner, 1.0f);
    }
    if (button.hasKeyboardFocus(false))
    {
        g.setColour(textPrimary);
        g.drawRoundedRectangle(area, corner, 1.0f);
    }
}

void SigilLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool isOver, bool)
{
    using namespace theme::colours;
    const auto style = getButtonStyle(button);
    auto colour = style == ButtonStyle::segment && !isOver ? textMuted : textPrimary;
    if (style == ButtonStyle::primary || button.getToggleState())
        colour = onAccent;
    g.setColour(colour.withMultipliedAlpha(button.isEnabled() ? 1.0f : 0.5f));
    g.setFont(getTextButtonFont(button, button.getHeight()));
    g.drawText(button.getButtonText(), button.getLocalBounds().reduced(4, 0), juce::Justification::centred, true);
}

juce::Rectangle<int> SigilLookAndFeel::getTooltipBounds(const juce::String& text, juce::Point<int> position, juce::Rectangle<int> parent)
{
    const auto layout = layOutTooltip(text);
    const int width = (int)std::ceil(layout.getWidth()) + 2 * theme::metrics::gap;
    const int height = (int)std::ceil(layout.getHeight()) + 2 * theme::metrics::gap;
    return juce::Rectangle<int>(position.x > parent.getCentreX() ? position.x - width - 12 : position.x + 16,
                                position.y > parent.getCentreY() ? position.y - height - 6 : position.y + 14, width, height)
        .constrainedWithin(parent);
}

void SigilLookAndFeel::drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height)
{
    const auto area = juce::Rectangle<int>(width, height).toFloat();
    g.fillAll(theme::colours::surfaceRaised);
    g.setColour(theme::colours::borderStrong);
    g.drawRect(area, 1.0f);
    layOutTooltip(text).draw(g, area.reduced((float)theme::metrics::gap));
}

void SigilLookAndFeel::drawCornerResizer(juce::Graphics& g, int width, int height, bool isOver, bool isDragging)
{
    g.setColour(isOver || isDragging ? theme::colours::accent : theme::colours::borderStrong);
    const auto w = (float)width, h = (float)height;
    for (float offset : { 0.35f, 0.65f })
        g.drawLine(w * offset, h - 3.0f, w - 3.0f, h * offset, 1.0f);
}
