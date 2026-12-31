#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "EdgeMask.h"
#include "WatermarkDetector.h"

using namespace theme;

namespace
{
struct Preset
{
    const char* name;
    const char* tooltip;
    float frequency, intensity, length, blanking;
};

constexpr Preset presets[] = {
    { "Stealth",         "The quietest and the hardest to hear. The first to be lost in MP3 or Opus.", 19000.0f, 0.15f, 8.0f, 6.0f },
    { "Balanced",        "Easier to read, and it survives common lossy formats. A faint hiss in quiet passages.", 17000.0f, 0.40f, 4.0f, 3.0f },
    { "High definition", "The clearest picture, with audible hiss.", 16000.0f, 0.75f, 6.0f, 4.0f },
    { "Dense fill",      "Full intensity and short cycles: an effect for sound design, clearly audible.", 15000.0f, 1.0f, 1.5f, 1.0f } };

juce::StringArray getPresetTexts(const char* Preset::* member)
{
    juce::StringArray texts;
    for (const auto& preset : presets)
        texts.add(preset.*member);
    return texts;
}

steganography::RenderParameters getCurrentParameters(SteganographyProcessor& p)
{
    return { p.treeState.getRawParameterValue("targetFreq")->load(),
             p.treeState.getRawParameterValue("intensity")->load(),
             p.treeState.getRawParameterValue("duration")->load(),
             p.treeState.getRawParameterValue("blanking")->load() };
}

constexpr const char* imageExtensions = "png;jpg;jpeg";
} // namespace

//==============================================================================
ManualOverlay::ManualOverlay()
{
    closeButton.onClick = [this] { setVisible(false); };
    addAndMakeVisible(closeButton);

    manualText.setMultiLine(true);
    manualText.setReadOnly(true);
    manualText.setCaretVisible(false);
    manualText.setLineSpacing(1.15f);
    manualText.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    manualText.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    manualText.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    manualText.setColour(juce::TextEditor::shadowColourId, juce::Colours::transparentBlack);

    const auto add = [this](const juce::String& heading, const juce::String& body)
    {
        manualText.setFont(fonts::strong());
        manualText.setColour(juce::TextEditor::textColourId, colours::textPrimary);
        manualText.insertTextAtCaret(heading + "\n");
        manualText.setFont(fonts::sans());
        manualText.setColour(juce::TextEditor::textColourId, colours::textMuted);
        manualText.insertTextAtCaret(body + "\n\n");
    };

    // insertTextAtCaret does nothing on a read-only editor
    manualText.setReadOnly(false);
    add("What it does",
        "Draws the contours of an image in the spectrum of the audio, as a bank of quiet high-frequency sines that follows the level of the music.");
    add("Image",
        "Drop a PNG or JPG anywhere in the window, or click the image panel. Its contours come from a Sobel filter over the luminance and alpha channels, so transparent logos work too.");
    add("Controls",
        "Intensity: level of the image. The higher, the clearer the image and the more audible the noise.\n"
        "Frequency: the lowest frequency of the image, which takes up to 5 kHz above it. If the sample rate leaves no room, the band is narrowed or lowered, and turns amber.\n"
        "Length: duration of one complete image.\n"
        "Blanking: silence between one image and the next.\n"
        "Double-click a control to reset it, or click its figure to type a value.");
    add("Spectrogram",
        "The music is grey and the watermark has colour. It is drawn 30 times (+29.5 dB) louder than it is, unless you switch to the real level. The figures in dB below the spectrogram are always the real ones.\n"
        "Preview draws the image over its band, at the size it will have.");
    add("Render and Verify (standalone only)",
        "Render writes a watermarked copy of an audio file, as a 32-bit float WAV. Verify looks for the current image, with the current settings, in an audio file. "
        "Dropping an audio file on the window does one or the other, depending on the tab.\n"
        "The result of Verify is a similarity score, not legal proof, and a low score is inconclusive: MP3, AAC or Opus can erase the watermark.");
    add("Reading the image elsewhere",
        "Use a spectrogram with high resolution, up to 24 kHz and without tilt.");
    add("Licences",
        "Copyright (C) 2026 Manu Amigo.\n"
        "Free software under the GNU Affero General Public License, version 3 (AGPLv3). It comes with ABSOLUTELY NO WARRANTY.\n"
        "Source code and full license: https://github.com/manwell47/sigil-dwt\n\n"
        "Built with the JUCE framework (juce.com), used under the AGPLv3.\n"
        "VST is a registered trademark of Steinberg Media Technologies GmbH.\n"
        "Colour maps Inferno and Viridis by Nathaniel Smith and Stefan van der Walt (CC0).\n"
        "Fonts IBM Plex Sans and IBM Plex Mono, under the following licence:");
    add("SIL Open Font License", juce::String::fromUTF8(SigilFonts::OFL_txt, SigilFonts::OFL_txtSize).trim());
    manualText.setReadOnly(true);
    manualText.moveCaretToTop(false);
    addAndMakeVisible(manualText);
    setWantsKeyboardFocus(true);
}

juce::Rectangle<int> ManualOverlay::getPanel() const
{
    const int margin = 3 * metrics::padding;
    return getLocalBounds().withSizeKeepingCentre(juce::jmin(720, getWidth() - 2 * margin), getHeight() - 2 * margin);
}

void ManualOverlay::paint(juce::Graphics& g)
{
    g.fillAll(colours::scrim);
    drawPanel(g, getPanel());
    auto title = getPanel().reduced(2 * metrics::padding, metrics::padding).removeFromTop(28);
    const auto font = fonts::strong(fonts::heading);
    g.setColour(colours::textPrimary);
    g.setFont(font);
    g.drawText("Sigil DWT", title.removeFromLeft(fonts::widthOf(font, "Sigil DWT") + metrics::gap), juce::Justification::centredLeft, false);
    g.setColour(colours::textMuted);
    g.setFont(fonts::mono(fonts::body));
    g.drawText(ProjectInfo::versionString, title, juce::Justification::centredLeft, false);
}

void ManualOverlay::resized()
{
    auto area = getPanel().reduced(2 * metrics::padding, metrics::padding);
    closeButton.setBounds(area.removeFromTop(28).removeFromRight(72).withSizeKeepingCentre(72, metrics::buttonHeight));
    area.removeFromTop(metrics::gap);
    manualText.setBounds(area);
}

void ManualOverlay::mouseUp(const juce::MouseEvent& e)
{
    if (!getPanel().contains(e.getPosition()))
        setVisible(false);
}

bool ManualOverlay::keyPressed(const juce::KeyPress& key)
{
    if (key != juce::KeyPress::escapeKey)
        return false;
    setVisible(false);
    return true;
}

//==============================================================================
CanvasComponent::CanvasComponent(SteganographyProcessor& p) : processor(p)
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
    updateMask();
    startTimerHz(30);
}

CanvasComponent::~CanvasComponent()
{
    threadPool.removeAllJobs(true, 2000);
}

void CanvasComponent::updateMask()
{
    shownMaskRevision = processor.maskRevision.load();
    const auto mask = processor.getMaskCopy();
    constexpr int size = steganography::edgeMaskSize;
    maskImage = {};
    isBlank = false;
    if (mask.size() != (size_t)(size * size))
        return;

    isBlank = std::none_of(mask.begin(), mask.end(), [](float level) { return level > 0.05f; });
    // Same colours as in the spectrogram, leaving out the ones too dark to be seen here
    const auto* map = getColourMap(colourMap);
    maskImage = juce::Image(juce::Image::ARGB, size, size, true);
    juce::Image::BitmapData data(maskImage, juce::Image::BitmapData::writeOnly);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x)
        {
            const float level = juce::jlimit(0.0f, 1.0f, mask[(size_t)(y * size + x)]);
            data.setPixelColour(x, y, juce::Colour(0xff000000 | map[juce::roundToInt(255.0f * (0.45f + 0.4f * level))]).withAlpha(level));
        }
}

void CanvasComponent::setColourMap(ColourMap map)
{
    colourMap = map;
    updateMask();
    repaint();
}

void CanvasComponent::paint(juce::Graphics& g)
{
    drawPanel(g, getLocalBounds());
    auto area = getLocalBounds();
    auto header = area.removeFromTop(metrics::panelHeaderHeight).reduced(metrics::padding, 0);
    const auto titleFont = fonts::strong();
    g.setColour(colours::textPrimary);
    g.setFont(titleFont);
    g.drawText("Image", header.removeFromLeft(fonts::widthOf(titleFont, "Image") + metrics::padding), juce::Justification::centredLeft, false);
    g.setColour(colours::textMuted);
    g.setFont(fonts::sans());
    g.drawText(isProcessing ? "Finding contours" + symbols::ellipsis() : maskImage.isValid() && isMouseOver() ? juce::String("Click to replace") : fileName,
               header, juce::Justification::centredRight, true);

    area = area.withTrimmedLeft(metrics::padding).withTrimmedRight(metrics::padding).withTrimmedBottom(metrics::padding);
    const auto frame = area.toFloat().reduced(0.5f);
    g.setColour(colours::plot);
    g.fillRoundedRectangle(frame, metrics::controlCorner);

    if (maskImage.isValid() && !isBlank)
    {
        g.drawImageWithin(maskImage, area.getX() + metrics::gap, area.getY() + metrics::gap, area.getWidth() - 2 * metrics::gap, area.getHeight() - 2 * metrics::gap,
                          juce::RectanglePlacement::centred, false);
        return;
    }

    juce::Path outline, dashed;
    outline.addRoundedRectangle(frame, metrics::controlCorner);
    const float dashes[] = { 5.0f, 5.0f };
    juce::PathStrokeType(1.0f).createDashedStroke(dashed, outline, dashes, 2);
    g.setColour(isMouseOver() ? colours::accent : colours::borderStrong);
    g.fillPath(dashed);

    auto block = area.withSizeKeepingCentre(juce::jmin(area.getWidth() - 2 * metrics::padding, 300), 116);
    icons::draw(g, icons::image(), block.removeFromTop(44).withSizeKeepingCentre(48, 40).toFloat(), isBlank ? colours::warn : colours::accent, 1.75f);
    block.removeFromTop(metrics::padding);
    g.setColour(colours::textPrimary);
    g.setFont(fonts::strong(fonts::heading));
    g.drawText(isBlank ? "No contours found" : "Drop an image here", block.removeFromTop(26), juce::Justification::centred, true);
    g.setColour(colours::textMuted);
    g.setFont(fonts::sans());
    g.drawFittedText(isBlank ? "There is nothing to draw in the spectrum. Try an image with more contrast." : "or click to browse. PNG or JPG.",
                     block, juce::Justification::centredTop, 2, 1.0f);
}

void CanvasComponent::timerCallback()
{
    // The extraction is usually over between two ticks: do not rely on seeing it run
    const bool isNowProcessing = threadPool.getNumJobs() > 0;
    if (shownMaskRevision != processor.maskRevision.load())
        updateMask();
    else if (isProcessing == isNowProcessing)
        return;
    isProcessing = isNowProcessing;
    repaint();
}

void CanvasComponent::mouseUp(const juce::MouseEvent& e)
{
    if (e.mouseWasClicked() && onClick != nullptr)
        onClick();
}

juce::Result CanvasComponent::loadImage(const juce::File& file)
{
    const auto image = juce::ImageFileFormat::loadFrom(file);
    if (!image.isValid())
        return juce::Result::fail("Could not read " + file.getFileName() + ": it is damaged or not really an image.");

    fileName = file.getFileName();
    // On a worker thread, to prevent blocking the UI
    threadPool.addJob(new MaskJob(processor, image), true);
    repaint();
    return juce::Result::ok();
}

//==============================================================================
SteganographyEditor::SteganographyEditor(SteganographyProcessor& p)
    : AudioProcessorEditor(&p), audioProcessor(p),
      isStandalone(p.wrapperType == juce::AudioProcessor::wrapperType_Standalone),
      tabSelector({ "Embed", "Verify" }, { "Draw the image in the live audio or in a file", "Look for the image in an audio file" }),
      canvas(p), spectrogram(p),
      presetSelector(getPresetTexts(&Preset::name), getPresetTexts(&Preset::tooltip), 2)
{
    if (isStandalone)
        juce::LookAndFeel::setDefaultLookAndFeel(&lookAndFeel); // The window and the audio settings too
    audioFormats.registerBasicFormats();

    canvas.onClick = [this] { chooseImage(); };
    addAndMakeVisible(canvas);
    spectrogram.onColourMapChange = [this] { canvas.setColourMap(spectrogram.getColourMapInUse()); };
    addAndMakeVisible(spectrogram);
    verifyPanel.onClick = [this] { chooseAudio(); };
    addChildComponent(verifyPanel);

    aboutButton.setTooltip("Manual and licences");
    aboutButton.onClick = [this] { showManual(); };
    addAndMakeVisible(aboutButton);

    const auto setUpLabel = [this](juce::Label& label, const juce::String& text)
    {
        label.setText(text, juce::dontSendNotification);
        label.setFont(fonts::sans());
        label.setColour(juce::Label::textColourId, colours::textMuted);
        label.setBorderSize({});
        label.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(label);
    };

    const auto setUpControl = [&](Control& control, const char* parameter, const juce::String& tooltip)
    {
        setUpLabel(control.caption, control.caption.getText());
        control.caption.setJustificationType(juce::Justification::centred);
        control.knob.setTitle(control.caption.getText());
        control.knob.setTooltip(tooltip);
        addAndMakeVisible(control.knob);
        // Also sets the default value as the one to go back to with a double click
        control.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.treeState, parameter, control.knob);
    };
    setUpControl(intensity, "intensity", "Level of the image. The higher, the clearer and the more audible.");
    setUpControl(frequency, "targetFreq", "Lowest frequency of the image, which takes up to 5 kHz above it");
    setUpControl(length, "duration", "Duration of one complete image");
    setUpControl(blanking, "blanking", "Silence between one image and the next");

    setUpLabel(presetCaption, "Preset");
    presetSelector.onChange = [this](int index) { applyPreset(index); };
    addAndMakeVisible(presetSelector);

    if (isStandalone)
    {
        tabSelector.onChange = [this](int index) { setTab((Tab)index); };
        addAndMakeVisible(tabSelector);

        setUpLabel(actionCaption, {});
        setUpLabel(actionDetail, {});
        actionDetail.setFont(fonts::sans(fonts::small));
        actionDetail.setMinimumHorizontalScale(1.0f);
        setButtonStyle(actionButton, ButtonStyle::primary);
        actionButton.onClick = [this]
        {
            if (auto& task = getTask())
                task->cancel();
            else
                chooseAudio();
        };
        addAndMakeVisible(actionButton);
    }

    addAndMakeVisible(statusBar);
    addChildComponent(manualOverlay);
    addChildComponent(dropOverlay);

    setTab(Tab::embed);
    setLookAndFeel(&lookAndFeel); // With all the children in place: the sliders make their text boxes again

    const int width = audioProcessor.editorWidth.load(), height = audioProcessor.editorHeight.load();
    setResizable(true, true);
    setResizeLimits(metrics::minWidth, metrics::minHeight, metrics::maxWidth, metrics::maxHeight); // Already resizes
    setSize(width > 0 ? juce::jlimit(metrics::minWidth, metrics::maxWidth, width) : metrics::defaultWidth,
            height > 0 ? juce::jlimit(metrics::minHeight, metrics::maxHeight, height) : metrics::defaultHeight);
    startTimerHz(20);
}

SteganographyEditor::~SteganographyEditor()
{
    stopTimer();
    if (isStandalone)
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    setLookAndFeel(nullptr);
}

//==============================================================================
void SteganographyEditor::paint(juce::Graphics& g)
{
    g.fillAll(colours::bg);

    auto wordmark = wordmarkArea;
    icons::draw(g, icons::sigil(), wordmark.removeFromLeft(20).withSizeKeepingCentre(18, 18).toFloat(), colours::accent);
    wordmark.removeFromLeft(metrics::gap);
    const auto font = fonts::strong(fonts::heading);
    g.setFont(font);
    g.setColour(colours::textPrimary);
    g.drawText("Sigil", wordmark.removeFromLeft(fonts::widthOf(font, "Sigil") + 6), juce::Justification::centredLeft, false);
    g.setFont(fonts::sans(fonts::heading));
    g.setColour(colours::textMuted);
    g.drawText("DWT", wordmark, juce::Justification::centredLeft, false);

    drawPanel(g, controlsArea);
    g.setColour(colours::border);
    for (int x : separators)
        if (x > 0)
            g.fillRect(x, controlsArea.getY() + metrics::padding, 1, controlsArea.getHeight() - 2 * metrics::padding);
}

void SteganographyEditor::resized()
{
    auto area = getLocalBounds();
    manualOverlay.setBounds(area);
    statusBar.setBounds(area.removeFromBottom(metrics::statusHeight));
    dropOverlay.setBounds(area);

    auto header = area.removeFromTop(metrics::headerHeight).reduced(metrics::padding, 0);
    wordmarkArea = header.removeFromLeft(130);
    aboutButton.setBounds(header.removeFromRight(64).withSizeKeepingCentre(64, metrics::buttonHeight));
    if (isStandalone)
        tabSelector.setBounds(header.removeFromLeft(tabSelector.getIdealWidth() + 40).withSizeKeepingCentre(tabSelector.getIdealWidth() + 40, metrics::buttonHeight + 2));

    area = area.reduced(metrics::gap, 0).withTrimmedBottom(metrics::gap);
    controlsArea = area.removeFromBottom(metrics::controlsHeight);
    area.removeFromBottom(metrics::gap);

    // One third for the image, unless that is wider than what a square image needs
    using Track = juce::Grid::TrackInfo;
    const int imageWidth = juce::jmin(area.getWidth() / 3, area.getHeight() - metrics::panelHeaderHeight + metrics::padding, 460);
    juce::Grid main;
    main.templateRows = { Track(juce::Grid::Fr(1)) };
    main.templateColumns = { Track(juce::Grid::Px(imageWidth)), Track(juce::Grid::Fr(1)) };
    main.columnGap = juce::Grid::Px(metrics::gap);
    main.items = { juce::GridItem(canvas), juce::GridItem(spectrogram) };
    main.performLayout(area);
    verifyPanel.setBounds(spectrogram.getBounds());

    // Blocks of controls: every one has a caption on its first line
    constexpr int captionHeight = 18;
    auto controls = controlsArea.reduced(metrics::padding, metrics::gap);
    auto presetArea = controls.removeFromLeft(presetSelector.getIdealWidth());
    presetCaption.setBounds(presetArea.removeFromTop(captionHeight));
    presetSelector.setBounds(presetArea.reduced(0, 4));
    controls.removeFromLeft(metrics::padding);
    separators[0] = controls.getX();
    controls.removeFromLeft(metrics::padding);

    separators[1] = 0;
    if (isStandalone)
    {
        auto actionArea = controls.removeFromRight(148);
        actionCaption.setBounds(actionArea.removeFromTop(captionHeight));
        actionArea.removeFromTop(4);
        actionButton.setBounds(actionArea.removeFromTop(32));
        actionArea.removeFromTop(4);
        actionDetail.setBounds(actionArea.removeFromTop(16));
        controls.removeFromRight(metrics::padding);
        separators[1] = controls.getRight();
        controls.removeFromRight(metrics::padding);
    }

    juce::FlexBox captions, knobs;
    captions.justifyContent = knobs.justifyContent = juce::FlexBox::JustifyContent::center;
    for (auto* control : { &intensity, &frequency, &length, &blanking })
    {
        captions.items.add(juce::FlexItem(control->caption).withFlex(1.0f).withMaxWidth(150.0f));
        knobs.items.add(juce::FlexItem(control->knob).withFlex(1.0f).withMaxWidth(150.0f));
    }
    captions.performLayout(controls.removeFromTop(captionHeight));
    knobs.performLayout(controls);

    audioProcessor.editorWidth.store(getWidth());
    audioProcessor.editorHeight.store(getHeight());
}

//==============================================================================
void SteganographyEditor::setTab(Tab newTab)
{
    if (tab != newTab)
        showMessage({}, StatusBar::Level::idle);
    tab = newTab;
    const bool isVerify = tab == Tab::verify;
    tabSelector.setSelected((int)tab);
    spectrogram.setVisible(!isVerify);
    verifyPanel.setVisible(isVerify);
    // The detector does not use it
    intensity.knob.setEnabled(!isVerify);
    intensity.knob.setAlpha(isVerify ? 0.35f : 1.0f);
    intensity.caption.setAlpha(isVerify ? 0.35f : 1.0f);
    update();
}

void SteganographyEditor::applyPreset(int index)
{
    const auto& preset = presets[index];
    for (const auto& [id, value] : { std::pair { "targetFreq", preset.frequency }, { "intensity", preset.intensity },
                                     { "duration", preset.length }, { "blanking", preset.blanking } })
    {
        auto* parameter = audioProcessor.treeState.getParameter(id);
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        parameter->endChangeGesture();
    }
    update();
}

int SteganographyEditor::findCurrentPreset() const
{
    const auto now = getCurrentParameters(audioProcessor);
    const auto isNear = [](float a, float b, float tolerance) { return std::abs(a - b) < tolerance; };
    for (int i = 0; i < (int)std::size(presets); ++i)
        if (isNear(now.targetFreq, presets[i].frequency, 1.0f) && isNear(now.intensity, presets[i].intensity, 0.005f)
            && isNear(now.duration, presets[i].length, 0.005f) && isNear(now.blanking, presets[i].blanking, 0.005f))
            return i;
    return -1;
}

//==============================================================================
void SteganographyEditor::showMessage(const juce::String& text, StatusBar::Level level)
{
    message = text;
    messageLevel = level;
    messageTime = juce::Time::getMillisecondCounter();
    updateStatus();
}

void SteganographyEditor::update()
{
    for (auto* control : { &intensity, &frequency, &length, &blanking })
        control->knob.updatePrecision();
    if (const int preset = findCurrentPreset(); preset != presetSelector.getSelected())
        presetSelector.setSelected(preset);
    updateTasks();
    updateStatus();
}

void SteganographyEditor::updateTasks()
{
    if (offlineRender != nullptr && offlineRender->isFinished())
    {
        const auto result = offlineRender->getResult();
        const auto file = offlineRender->file;
        const bool wasCancelled = offlineRender->wasCancelled();
        offlineRender.reset();
        if (result.wasOk())
            showMessage("Saved to " + file.getFullPathName(), StatusBar::Level::info);
        else if (wasCancelled)
            showMessage("Render cancelled", StatusBar::Level::info);
        else
            showMessage("Render failed. " + result.getErrorMessage(), StatusBar::Level::error);
    }

    if (detection != nullptr)
    {
        verifyPanel.setProgress(detection->getProgress());
        if (detection->isFinished())
        {
            const auto result = detection->getResult();
            const auto fileName = detection->file.getFileName();
            const bool wasCancelled = detection->wasCancelled();
            detection.reset();
            if (result.wasOk())
                verifyPanel.showResult(fileName, *detectionResult, detectionParameters);
            else if (wasCancelled)
                verifyPanel.showIdle(audioProcessor.hasValidMask.load());
            else
                verifyPanel.showError(fileName, result.getErrorMessage());
        }
    }
    else if (verifyPanel.isIdle())
    {
        verifyPanel.showIdle(audioProcessor.hasValidMask.load());
    }

    if (!isStandalone)
        return;
    const bool isVerify = tab == Tab::verify, isWorking = getTask() != nullptr;
    actionCaption.setText(isVerify ? "Audio file" : "Offline render", juce::dontSendNotification);
    actionDetail.setText(isVerify ? "WAV, AIFF, FLAC, OGG" : "To 32-bit float WAV", juce::dontSendNotification);
    actionButton.setButtonText(isWorking ? juce::String("Cancel") : (isVerify ? "Verify file" : "Render file") + symbols::ellipsis());
}

void SteganographyEditor::updateStatus()
{
    const double sampleRate = audioProcessor.getSampleRate();
    statusBar.setFormat(sampleRate > 0.0 ? juce::String(sampleRate / 1000.0, sampleRate == std::floor(sampleRate / 1000.0) * 1000.0 ? 0 : 1) + " kHz" + symbols::dot()
                                               + (audioProcessor.getTotalNumInputChannels() > 1 ? "Stereo" : "Mono")
                                         : juce::String("No audio"));

    // The most urgent first: work in progress, the last thing that happened, and the state
    const auto* task = getTask() != nullptr ? getTask().get() : offlineRender != nullptr ? offlineRender.get() : detection.get();
    if (task != nullptr)
    {
        const double progress = juce::jlimit(0.0, 1.0, task->getProgress());
        statusBar.setProgress(progress);
        statusBar.setMessage((task == detection.get() ? "Verifying " : "Rendering ") + task->file.getFileName() + "  "
                                 + juce::String(juce::roundToInt(progress * 100.0)) + "%", StatusBar::Level::info);
        return;
    }
    statusBar.setProgress(-1.0);

    if (messageLevel == StatusBar::Level::info && juce::Time::getMillisecondCounter() - messageTime > 10000)
        message.clear();
    const auto band = steganography::SynthesisBand::forTarget(getCurrentParameters(audioProcessor).targetFreq, sampleRate > 0.0 ? sampleRate : 44100.0);
    if (message.isNotEmpty())
        statusBar.setMessage(message, messageLevel);
    else if (canvas.hasNoContours())
        statusBar.setMessage("This image has no contours: there is nothing to draw in the spectrum", StatusBar::Level::warning);
    else if (band.isSqueezed())
        statusBar.setMessage("Band limited to " + juce::String(band.low / 1000.0, 1) + symbols::dash() + juce::String(band.top / 1000.0, 1) + " kHz by the "
                                 + juce::String(sampleRate / 1000.0, 1) + " kHz sample rate", StatusBar::Level::warning);
    else if (!audioProcessor.hasValidMask.load())
        statusBar.setMessage("No image loaded", StatusBar::Level::idle);
    else
        statusBar.setMessage("Ready", StatusBar::Level::idle);
}

//==============================================================================
SteganographyEditor::FileKind SteganographyEditor::getKind(const juce::String& path) const
{
    const juce::File file(path);
    if (file.hasFileExtension(imageExtensions))
        return FileKind::image;
    if (isStandalone && audioFormats.findFormatForFileExtension(file.getFileExtension()) != nullptr)
        return FileKind::audio;
    return FileKind::unsupported;
}

juce::String SteganographyEditor::findUsable(const juce::StringArray& files) const
{
    for (const auto& file : files)
        if (getKind(file) != FileKind::unsupported)
            return file;
    return files[0];
}

bool SteganographyEditor::isInterestedInFileDrag(const juce::StringArray& files)
{
    return !files.isEmpty(); // Unsupported files get a message
}

void SteganographyEditor::fileDragEnter(const juce::StringArray& files, int, int)
{
    const auto path = findUsable(files);
    const auto name = juce::File(path).getFileName();
    const auto kind = getKind(path);
    if (kind == FileKind::image)
        dropOverlay.show("Drop to load the image", name, true);
    else if (kind == FileKind::unsupported)
        dropOverlay.show(isStandalone ? "Only images or audio files" : "Only PNG or JPG images", name, false);
    else if (getTask() != nullptr)
        dropOverlay.show("Wait until the current file is finished", name, false);
    else if (!audioProcessor.hasValidMask.load())
        dropOverlay.show("Load an image first", name, false);
    else if (tab == Tab::verify)
        dropOverlay.show("Drop to look for the image in this file", name, true);
    else
        dropOverlay.show("Drop to render a watermarked copy", name + symbols::dot() + "You choose where to save it", true);
}

void SteganographyEditor::fileDragExit(const juce::StringArray&)
{
    dropOverlay.setVisible(false);
}

void SteganographyEditor::filesDropped(const juce::StringArray& files, int, int)
{
    dropOverlay.setVisible(false);
    const juce::File file(findUsable(files));
    switch (getKind(file.getFullPathName()))
    {
        case FileKind::image:
            loadImage(file);
            break;
        case FileKind::audio:
            openAudio(file);
            break;
        case FileKind::unsupported:
            showMessage(file.getFileName() + (isStandalone ? " is neither a PNG or JPG image nor an audio file" : " is not a PNG or JPG image"), StatusBar::Level::error);
            break;
    }
}

void SteganographyEditor::loadImage(const juce::File& file)
{
    const auto result = canvas.loadImage(file);
    showMessage(result.getErrorMessage(), result.wasOk() ? StatusBar::Level::idle : StatusBar::Level::error);
}

void SteganographyEditor::chooseImage()
{
    fileChooser = std::make_unique<juce::FileChooser>("Select an image", juce::File::getSpecialLocation(juce::File::userHomeDirectory), "*.png;*.jpg;*.jpeg");
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this](const juce::FileChooser& chooser)
    {
        if (chooser.getResult() != juce::File())
            loadImage(chooser.getResult());
    });
}

bool SteganographyEditor::checkImage()
{
    if (audioProcessor.hasValidMask.load())
        return true;
    showMessage("Load an image first", StatusBar::Level::warning);
    return false;
}

void SteganographyEditor::chooseAudio()
{
    if (getTask() != nullptr || !checkImage())
        return;
    fileChooser = std::make_unique<juce::FileChooser>(tab == Tab::verify ? "Select the audio file to verify" : "Select the audio file to render",
                                                      juce::File::getSpecialLocation(juce::File::userHomeDirectory), audioFormats.getWildcardForAllFormats());
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this](const juce::FileChooser& chooser)
    {
        if (chooser.getResult().existsAsFile())
            openAudio(chooser.getResult());
    });
}

void SteganographyEditor::openAudio(const juce::File& file)
{
    if (getTask() != nullptr || !checkImage())
        return;
    if (tab == Tab::verify)
        startDetection(file);
    else
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer(this), file] // The chooser that called this may still be alive
        {
            if (safe != nullptr)
                safe->chooseOutput(file);
        });
}

void SteganographyEditor::chooseOutput(const juce::File& input)
{
    fileChooser = std::make_unique<juce::FileChooser>("Save the watermarked copy",
                                                      input.getParentDirectory().getChildFile(input.getFileNameWithoutExtension() + "_stego.wav"), "*.wav");
    const auto flags = juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting;
    fileChooser->launchAsync(flags, [this, input](const juce::FileChooser& chooser)
    {
        if (chooser.getResult() != juce::File() && offlineRender == nullptr)
            startOfflineRender(input, chooser.getResult());
    });
}

// Both work on copies of the settings, so they never touch the live processor.
void SteganographyEditor::startOfflineRender(const juce::File& input, const juce::File& output)
{
    showMessage({}, StatusBar::Level::idle);
    offlineRender = std::make_unique<BackgroundTask>(output,
        [input, output, parameters = getCurrentParameters(audioProcessor), mask = audioProcessor.getMaskCopy()](const auto& progress, const auto& shouldCancel)
        {
            return steganography::renderFile(input, output, parameters, mask, progress, shouldCancel);
        });
    update();
}

void SteganographyEditor::startDetection(const juce::File& file)
{
    showMessage({}, StatusBar::Level::idle);
    verifyPanel.showRunning(file.getFileName());
    detectionParameters = getCurrentParameters(audioProcessor);
    detectionResult = std::make_shared<steganography::DetectionResult>();
    detection = std::make_unique<BackgroundTask>(file,
        [file, parameters = detectionParameters, mask = audioProcessor.getMaskCopy(), found = detectionResult](const auto& progress, const auto& shouldCancel)
        {
            return steganography::detectWatermarkInFile(file, mask, parameters, *found, progress, shouldCancel);
        });
    update();
}
