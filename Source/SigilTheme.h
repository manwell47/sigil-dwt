#pragma once

#include <JuceHeader.h>
#include "SigilFonts.h"

/** Every colour, font and distance of the UI. Components must not have any of their own. */
namespace theme
{

namespace colours
{
const juce::Colour bg            { 0xff0b0e12 };
const juce::Colour surface       { 0xff12161c }; // Panels
const juce::Colour surfaceRaised { 0xff1b212a }; // Controls on a panel
const juce::Colour plot          { 0xff07090c };
const juce::Colour border        { 0xff272e38 };
const juce::Colour borderStrong  { 0xff465263 };
const juce::Colour textPrimary   { 0xffe6eaf0 };
const juce::Colour textMuted     { 0xff95a1b1 };
const juce::Colour accent        { 0xff4fc3d9 }; // Whatever can be operated, and the normal state
const juce::Colour onAccent      { 0xff06161a };
const juce::Colour warn          { 0xfff2a93b }; // What is shown is not what it seems
const juce::Colour danger        { 0xffff6b5e };
const juce::Colour music         { 0xff8794a8 }; // The loudest dry signal in the spectrogram
const juce::Colour scrim         { 0xd9060810 };
} // namespace colours

namespace metrics
{
constexpr int gap = 8;
constexpr int padding = 12;
constexpr int headerHeight = 44;
constexpr int panelHeaderHeight = 36;
constexpr int readoutHeight = 26;
constexpr int statusHeight = 26;
constexpr int buttonHeight = 24;
constexpr int controlsHeight = 108;
constexpr float corner = 6.0f;
constexpr float controlCorner = 4.0f;

constexpr int minWidth = 780, minHeight = 500;
constexpr int defaultWidth = 1100, defaultHeight = 700;
constexpr int maxWidth = 2560, maxHeight = 1600;
} // namespace metrics

struct Typefaces
{
    juce::Typeface::Ptr regular  = load(SigilFonts::IBMPlexSansRegular_ttf, SigilFonts::IBMPlexSansRegular_ttfSize);
    juce::Typeface::Ptr semiBold = load(SigilFonts::IBMPlexSansSemiBold_ttf, SigilFonts::IBMPlexSansSemiBold_ttfSize);
    juce::Typeface::Ptr mono     = load(SigilFonts::IBMPlexMonoRegular_ttf, SigilFonts::IBMPlexMonoRegular_ttfSize);

private:
    static juce::Typeface::Ptr load(const char* data, int size) { return juce::Typeface::createSystemTypefaceFor(data, (size_t)size); }
};

namespace fonts
{
constexpr float small = 11.0f, body = 12.5f, title = 13.0f, heading = 17.0f, display = 46.0f;

inline juce::Font make(juce::Typeface::Ptr Typefaces::* face, float size)
{
    juce::SharedResourcePointer<Typefaces> typefaces; // The look and feel keeps them loaded
    return juce::Font(juce::FontOptions((*typefaces).*face).withPointHeight(size));
}

inline juce::Font sans(float size = body)      { return make(&Typefaces::regular, size); }
inline juce::Font strong(float size = title)   { return make(&Typefaces::semiBold, size); }
/** For any figure: all the digits have the same width. */
inline juce::Font mono(float size = small)     { return make(&Typefaces::mono, size); }

inline int widthOf(const juce::Font& font, const juce::String& text)
{
    return juce::roundToInt(std::ceil(juce::GlyphArrangement::getStringWidth(font, text)));
}
} // namespace fonts

/** Characters out of ASCII, whatever the source charset of the compiler. */
namespace symbols
{
inline juce::String times()    { return juce::CharPointer_UTF8("\xc3\x97"); }
inline juce::String minus()    { return juce::CharPointer_UTF8("\xe2\x88\x92"); }
inline juce::String dash()     { return juce::CharPointer_UTF8("\xe2\x80\x93"); }
inline juce::String dot()      { return juce::CharPointer_UTF8(" \xc2\xb7 "); }
inline juce::String ellipsis() { return juce::CharPointer_UTF8("\xe2\x80\xa6"); }

inline juce::String decimal(double value, int decimals)
{
    return (value < 0.0 ? minus() : juce::String()) + juce::String(std::abs(value), decimals);
}

inline juce::String kiloHertz(double hertz) { return juce::String(hertz / 1000.0, 1) + " kHz"; }
} // namespace symbols

inline void drawPanel(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    const auto area = bounds.toFloat().reduced(0.5f);
    g.setColour(colours::surface);
    g.fillRoundedRectangle(area, metrics::corner);
    g.setColour(colours::border);
    g.drawRoundedRectangle(area, metrics::corner, 1.0f);
}

} // namespace theme
