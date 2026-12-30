#include "VerifyPanel.h"

using namespace theme;

VerifyPanel::VerifyPanel()
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void VerifyPanel::setState(State newState, const juce::String& newFileName)
{
    state = newState;
    fileName = newFileName;
    progress = 0.0;
    setMouseCursor(state == State::running ? juce::MouseCursor::NormalCursor : juce::MouseCursor::PointingHandCursor);
    repaint();
}

void VerifyPanel::showIdle(bool newHasImage)
{
    if (state == State::idle && hasImage == newHasImage)
        return;
    hasImage = newHasImage;
    setState(State::idle, {});
}

void VerifyPanel::showRunning(const juce::String& newFileName)
{
    setState(State::running, newFileName);
}

void VerifyPanel::setProgress(double newProgress)
{
    if (std::abs(newProgress - progress) < 0.002)
        return;
    progress = newProgress;
    repaint();
}

void VerifyPanel::showResult(const juce::String& newFileName, const steganography::DetectionResult& newResult, const steganography::RenderParameters& newParameters)
{
    result = newResult;
    parameters = newParameters;
    setState(State::finished, newFileName);
}

void VerifyPanel::showError(const juce::String& newFileName, const juce::String& newError)
{
    error = newError;
    setState(State::failed, newFileName);
}

juce::String VerifyPanel::getVerdict() const
{
    if (state != State::finished)
        return {};
    return result.isDetected() ? "Watermark found" : "Inconclusive";
}

void VerifyPanel::mouseUp(const juce::MouseEvent& e)
{
    if (state != State::running && e.mouseWasClicked() && onClick != nullptr)
        onClick();
}

void VerifyPanel::paint(juce::Graphics& g)
{
    drawPanel(g, getLocalBounds());

    auto area = getLocalBounds();
    auto header = area.removeFromTop(metrics::panelHeaderHeight).reduced(metrics::padding, 0);
    const auto titleFont = fonts::strong();
    g.setColour(colours::textPrimary);
    g.setFont(titleFont);
    g.drawText("Verify", header.removeFromLeft(fonts::widthOf(titleFont, "Verify") + metrics::padding), juce::Justification::centredLeft, false);
    g.setColour(colours::textMuted);
    g.setFont(fonts::sans());
    g.drawText(fileName, header, juce::Justification::centredRight, true);

    area = area.reduced(2 * metrics::padding, metrics::padding);
    switch (state)
    {
        case State::idle:
            if (hasImage)
                paintMessage(g, area, "Drop an audio file here", "or click to browse. Set the same frequency, length and blanking as when it was rendered.", colours::textPrimary);
            else
                paintMessage(g, area, "Load the image to look for first", "Then choose the audio file, with the same frequency, length and blanking as when it was rendered.", colours::textPrimary);
            break;
        case State::running:
            paintMessage(g, area, "Looking for the image" + symbols::ellipsis(), juce::String(juce::roundToInt(progress * 100.0)) + "%", colours::textPrimary);
            break;
        case State::failed:
            paintMessage(g, area, "Could not check this file", error, colours::danger);
            break;
        case State::finished:
            paintResult(g, area);
            break;
    }
}

void VerifyPanel::paintMessage(juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title, const juce::String& detail, juce::Colour colour)
{
    auto block = area.withSizeKeepingCentre(juce::jmin(area.getWidth(), 380), 130);
    icons::draw(g, icons::audioFile(), block.removeFromTop(44).withSizeKeepingCentre(52, 40).toFloat(),
                state == State::failed ? colours::danger : colours::accent, 2.0f);
    block.removeFromTop(metrics::padding);
    g.setColour(colour);
    g.setFont(fonts::strong(fonts::heading));
    g.drawText(title, block.removeFromTop(26), juce::Justification::centred, true);

    if (state == State::running)
    {
        const auto bar = block.removeFromTop(22).withSizeKeepingCentre(260, 4).toFloat();
        g.setColour(colours::border);
        g.fillRoundedRectangle(bar, 2.0f);
        g.setColour(colours::accent);
        g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * (float)juce::jlimit(0.0, 1.0, progress)), 2.0f);
    }
    g.setColour(colours::textMuted);
    g.setFont(state == State::running ? fonts::mono(fonts::body) : fonts::sans());
    g.drawFittedText(detail, block, juce::Justification::centredTop, 3, 1.0f);
}

void VerifyPanel::paintResult(juce::Graphics& g, juce::Rectangle<int> area)
{
    const bool found = result.isDetected();
    const auto colour = found ? colours::accent : colours::warn;
    const auto threshold = steganography::DetectionResult::threshold;
    area = area.withSizeKeepingCentre(juce::jmin(area.getWidth(), 520), juce::jmin(area.getHeight(), 250));

    // Score and verdict
    auto top = area.removeFromTop(62);
    const auto scoreFont = fonts::mono(fonts::display);
    const auto score = symbols::decimal(result.score, 2);
    g.setColour(colour);
    g.setFont(scoreFont);
    g.drawText(score, top.removeFromLeft(fonts::widthOf(scoreFont, score) + 2), juce::Justification::centredLeft, false);
    top.removeFromLeft(2 * metrics::padding);
    auto verdict = top.withSizeKeepingCentre(top.getWidth(), 46);
    g.setFont(fonts::strong(fonts::heading));
    g.drawText(getVerdict(), verdict.removeFromTop(26), juce::Justification::centredLeft, true);
    g.setColour(colours::textMuted);
    g.setFont(fonts::sans());
    g.drawText("Similarity to the image, from " + symbols::minus() + "1 to 1", verdict, juce::Justification::centredLeft, true);

    // Meter, only of the positive half: nothing below 0 can be a match
    area.removeFromTop(metrics::gap);
    auto meter = area.removeFromTop(36);
    const auto bar = meter.removeFromTop(10).toFloat();
    g.setColour(colours::border);
    g.fillRoundedRectangle(bar, 3.0f);
    g.setColour(colour);
    g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * (float)juce::jlimit(0.0, 1.0, result.score)), 3.0f);
    const float mark = bar.getX() + bar.getWidth() * (float)threshold;
    g.setColour(colours::textPrimary);
    g.fillRect(mark - 0.5f, bar.getY() - 3.0f, 1.5f, bar.getHeight() + 7.0f);
    g.setColour(colours::textMuted);
    g.setFont(fonts::mono());
    const auto scale = meter.withTrimmedTop(3).withHeight(18);
    g.drawText("0", scale, juce::Justification::centredLeft, false);
    g.drawText("1", scale, juce::Justification::centredRight, false);
    g.drawText("Threshold " + juce::String(threshold, 2), scale.withX(juce::roundToInt(mark) - 60).withWidth(120), juce::Justification::centred, false);

    // What it was compared with, at that moment
    area.removeFromTop(metrics::gap);
    const std::pair<const char*, juce::String> facts[] = {
        { "First full image", found ? juce::String(result.offset, 2) + " s" : symbols::dash() },
        { "Frequency", symbols::kiloHertz(parameters.targetFreq) },
        { "Length + blanking", juce::String(parameters.duration, 2) + " + " + juce::String(parameters.blanking, 2) + " s" } };
    auto row = area.removeFromTop(42);
    const int factWidth = row.getWidth() / 3;
    for (const auto& [name, figure] : facts)
    {
        auto cell = row.removeFromLeft(factWidth);
        g.setColour(colours::textMuted);
        g.setFont(fonts::sans(fonts::small));
        g.drawText(name, cell.removeFromTop(18), juce::Justification::centredLeft, true);
        g.setColour(colours::textPrimary);
        g.setFont(fonts::mono(fonts::body));
        g.drawText(figure, cell.removeFromTop(20), juce::Justification::centredLeft, true);
    }

    area.removeFromTop(metrics::gap);
    g.setColour(colours::textMuted);
    g.setFont(fonts::sans());
    g.drawFittedText(found ? "The spectrogram matches the current image and settings. This is a measure of similarity, not legal proof."
                           : "This does not mean that there is no watermark: lossy formats can erase it, and the image, frequency, length and blanking must be the same as when the file was rendered.",
                     area, juce::Justification::topLeft, 4, 1.0f);
}
