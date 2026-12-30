#pragma once

#include <JuceHeader.h>

enum class ColourMap { inferno, viridis, phosphor };

/** 256 colours as 0xRRGGBB, from the quietest to the loudest. */
const juce::uint32* getColourMap(ColourMap map);
