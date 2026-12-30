#pragma once

#include "Widgets.h"
#include "WatermarkDetector.h"

/** Result of looking for the current image in an audio file. Only shows it: the editor does the work. */
class VerifyPanel : public juce::Component
{
public:
    VerifyPanel();

    void showIdle(bool hasImage);
    void showRunning(const juce::String& fileName);
    void setProgress(double newProgress);
    void showResult(const juce::String& fileName, const steganography::DetectionResult& result, const steganography::RenderParameters& parameters);
    void showError(const juce::String& fileName, const juce::String& error);

    bool isIdle() const { return state == State::idle; }
    juce::String getVerdict() const;

    std::function<void()> onClick; // Not while it is working

    void paint(juce::Graphics&) override;
    void mouseUp(const juce::MouseEvent&) override;

private:
    enum class State { idle, running, finished, failed };
    void setState(State newState, const juce::String& newFileName);
    void paintMessage(juce::Graphics&, juce::Rectangle<int>, const juce::String& title, const juce::String& detail, juce::Colour);
    void paintResult(juce::Graphics&, juce::Rectangle<int>);

    State state = State::idle;
    bool hasImage = false;
    double progress = 0.0;
    juce::String fileName, error;
    steganography::DetectionResult result;
    steganography::RenderParameters parameters;
};
