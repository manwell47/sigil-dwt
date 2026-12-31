#pragma once

#include "ColourMap.h"
#include "SigilLookAndFeel.h"

/** Buttons side by side of which at most one is on, in one or more rows. */
class SegmentedControl : public juce::Component
{
public:
    explicit SegmentedControl(const juce::StringArray& names, const juce::StringArray& tooltips = {}, int rows = 1);

    /** -1 for none. Does not call onChange. */
    void setSelected(int index);
    int getSelected() const { return selected; }
    juce::TextButton& getButton(int index) { return *buttons[index]; }
    int getIdealWidth() const;

    std::function<void(int)> onChange; // Only when the user picks one

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    juce::OwnedArray<juce::TextButton> buttons;
    int selected = -1;
    int numRows;
};

/** One chip with the gradient of each colour map. */
class ColourMapSelector : public juce::Component
{
public:
    ColourMapSelector();
    void setSelected(ColourMap map);
    int getIdealWidth() const;
    std::function<void(ColourMap)> onChange;
    void resized() override;

private:
    struct Chip : juce::Button
    {
        Chip(ColourMap m, const juce::String& name);
        void paintButton(juce::Graphics&, bool isOver, bool isDown) override;
        ColourMap map;
    };
    juce::OwnedArray<Chip> chips;
};

/** Rotary control with its figure below: rounded at rest, exact while it is being used. */
class Knob : public juce::Slider
{
public:
    enum class Unit { ratio, hertz, seconds };
    explicit Knob(Unit unit);

    juce::String getTextFromValue(double value) override;
    double getValueFromText(const juce::String& text) override;

    /** To be called now and then: the mouse can leave through the figure, unseen by the slider. */
    void updatePrecision();

private:
    Unit unit;
    bool isPrecise = false;
};

/** One line at the bottom of the window: what is going on, and the current format. */
class StatusBar : public juce::Component
{
public:
    enum class Level { idle, info, warning, error };
    void setMessage(const juce::String& text, Level level);
    /** From 0 to 1; less than 0 to hide it. */
    void setProgress(double progress);
    void setFormat(const juce::String& text);

    const juce::String& getMessage() const { return message; }
    Level getLevel() const { return level; }
    void paint(juce::Graphics&) override;

private:
    juce::String message, format;
    Level level = Level::idle;
    double shownProgress = -1.0;
};

/** Covers the window while files are dragged over it, saying what dropping them will do. */
class DropOverlay : public juce::Component
{
public:
    DropOverlay() { setInterceptsMouseClicks(false, false); }
    void show(const juce::String& title, const juce::String& detail, bool willWork);
    void paint(juce::Graphics&) override;

private:
    juce::String title, detail;
    bool willWork = true;
};

/** Line drawings in a square of side 1, to be scaled and stroked. */
namespace icons
{
juce::Path image();
juce::Path audioFile();
juce::Path sigil();
void draw(juce::Graphics& g, const juce::Path& icon, juce::Rectangle<float> area, juce::Colour colour, float thickness = 1.5f);
}
