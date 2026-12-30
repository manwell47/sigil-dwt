#pragma once

#include "SigilTheme.h"

/** What a juce::TextButton looks like. Plain unless told otherwise. */
enum class ButtonStyle { plain, primary, segment };
void setButtonStyle(juce::Button& button, ButtonStyle style);

class SigilLookAndFeel : public juce::LookAndFeel_V4
{
public:
    SigilLookAndFeel();

    juce::Typeface::Ptr getTypefaceForFont(const juce::Font& font) override;

    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height, float position,
                          float startAngle, float endAngle, juce::Slider&) override;
    juce::Label* createSliderTextBox(juce::Slider&) override;

    juce::Font getTextButtonFont(juce::TextButton&, int height) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool isOver, bool isDown) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool isOver, bool isDown) override;

    juce::Rectangle<int> getTooltipBounds(const juce::String&, juce::Point<int>, juce::Rectangle<int>) override;
    void drawTooltip(juce::Graphics&, const juce::String&, int width, int height) override;
    void drawCornerResizer(juce::Graphics&, int width, int height, bool isOver, bool isDragging) override;

private:
    juce::SharedResourcePointer<theme::Typefaces> typefaces;
};
