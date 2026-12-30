#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "OfflineRenderer.h"
#include "WatermarkDetector.h"

static steganography::RenderParameters getCurrentParameters(SteganographyProcessor& p)
{
    return { p.treeState.getRawParameterValue("targetFreq")->load(),
             p.treeState.getRawParameterValue("intensity")->load(),
             p.treeState.getRawParameterValue("duration")->load(),
             p.treeState.getRawParameterValue("blanking")->load() };
}

// Works on copies of the settings, so it never touches the live processor.
class OfflineRenderThread : public juce::ThreadWithProgressWindow
{
public:
    OfflineRenderThread(SteganographyProcessor& p, const juce::File& in, const juce::File& out, std::function<void()> finished)
        : juce::ThreadWithProgressWindow("Rendering Offline...", true, true),
          inFile(in), outFile(out), parameters(getCurrentParameters(p)), mask(p.getMaskCopy()), onFinished(std::move(finished))
    {
    }

    ~OfflineRenderThread() override
    {
        stopThread(10000); // Before the members used by run() go away
    }

    void run() override
    {
        setProgress(-1.0);
        setStatusMessage("Initializing...");

        result = steganography::renderFile(inFile, outFile, parameters, mask,
            [this](double progress) {
                setProgress(progress);
                setStatusMessage("Rendering... " + juce::String(juce::roundToInt(progress * 100.0)) + "%");
            },
            [this] { return threadShouldExit(); });
    }

    void threadComplete(bool userPressedCancel) override
    {
        if (result.wasOk())
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::InfoIcon, "Render complete", "Saved to:\n" + outFile.getFullPathName());
        else if (!userPressedCancel)
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon, "Render failed", result.getErrorMessage());

        const auto finished = onFinished;
        finished(); // Deletes this object
    }

private:
    juce::File inFile;
    juce::File outFile;
    steganography::RenderParameters parameters;
    std::vector<float> mask;
    std::function<void()> onFinished;
    juce::Result result = juce::Result::fail("The render did not finish.");
};

// Works on copies too.
class DetectionThread : public juce::ThreadWithProgressWindow
{
public:
    DetectionThread(SteganographyProcessor& p, const juce::File& f, std::function<void()> finished)
        : juce::ThreadWithProgressWindow("Looking for the watermark...", true, true),
          file(f), parameters(getCurrentParameters(p)), mask(p.getMaskCopy()), onFinished(std::move(finished))
    {
    }

    ~DetectionThread() override
    {
        stopThread(10000); // Before the members used by run() go away
    }

    void run() override
    {
        setProgress(-1.0);
        setStatusMessage(file.getFileName());
        result = steganography::detectWatermarkInFile(file, mask, parameters, detection,
            [this](double progress) { setProgress(progress); },
            [this] { return threadShouldExit(); });
    }

    void threadComplete(bool userPressedCancel) override
    {
        const auto score = "Score: " + juce::String(detection.score, 2) + " (threshold: " + juce::String(steganography::DetectionResult::threshold, 2) + ")\n\n";
        if (result.wasOk() && detection.isDetected())
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::InfoIcon, "Watermark found",
                score + "The spectrogram matches the current image and settings. First full image at "
                      + juce::String(detection.offset, 2) + " s.\n\nThis is a similarity measure, not legal proof.");
        else if (result.wasOk())
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::InfoIcon, "Inconclusive",
                score + "This does not mean that there is no watermark: lossy formats can erase it, and the image, "
                        "frequency, length and blanking must be the same as when the file was rendered.");
        else if (!userPressedCancel)
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon, "Detection failed", result.getErrorMessage());

        const auto finished = onFinished;
        finished(); // Deletes this object
    }

private:
    juce::File file;
    steganography::RenderParameters parameters;
    std::vector<float> mask;
    std::function<void()> onFinished;
    steganography::DetectionResult detection;
    juce::Result result = juce::Result::fail("The detection did not finish.");
};

//==============================================================================
ManualOverlay::ManualOverlay()
{
    closeButton.setButtonText("X");
    closeButton.onClick = [this] { setVisible(false); };
    addAndMakeVisible(closeButton);
    
    manualText.setMultiLine(true);
    manualText.setReturnKeyStartsNewLine(true);
    manualText.setReadOnly(true);
    manualText.setScrollbarsShown(true);
    manualText.setCaretVisible(false);
    manualText.setPopupMenuEnabled(true);
    manualText.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    manualText.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    manualText.setColour(juce::TextEditor::shadowColourId, juce::Colours::transparentBlack);
    
    juce::String manualContent = 
        "DWT STEGANOGRAPHY - PRO MANUAL\n\n"
        "Draws the contours of an image in the spectrum of the audio, as a bank of quiet high-frequency sines that follows the level of the music.\n\n"
        "1. INGESTION:\n"
        "   Drag and drop any JPG or transparent PNG into the left canvas.\n\n"
        "2. PROCESSING:\n"
        "   The Dual Sobel filter analyzes Luminance & Alpha channels to extract high-precision contours, "
        "   preserving the topology of complex typography and images perfectly.\n\n"
        "3. CONTROLS:\n"
        "   - INTENSITY: Level of the image. The higher, the clearer the image and the more audible the noise.\n"
        "   - FREQ (Hz): The lowest frequency of the image, which takes up to 5 kHz above it. If the sample rate leaves no room, the band is narrowed or lowered and the spectrogram says so.\n"
        "   - LENGTH (s): The duration of one complete image cycle.\n"
        "   - BLANKING (s): Silence between cycles to separate images.\n\n"
        "4. VIEW:\n"
        "   The spectrogram draws the watermark 30 times (+30 dB) louder than it is, unless you switch it to its real level. "
        "The figure in dBFS is always the real one.\n\n"
        "5. DETECTION (standalone only):\n"
        "   Looks for the current image, with the current settings, in an audio file. It gives a similarity score, not legal proof, "
        "and a low score is inconclusive: MP3, AAC or Opus can erase the watermark.\n\n"
        "6. ROUTING:\n"
        "   For best results, use a spectrum analyzer downstream (like FabFilter Pro-Q3) with high resolution and tilt set to 0.0dB/oct.\n\n"
        "==========================================================\n"
        "LEGAL LICENSES & ATTRIBUTIONS\n"
        "==========================================================\n\n"
        "Copyright (C) 2026 Manu Amigo.\n"
        "Free software under the GNU Affero General Public License, version 3 (AGPLv3). It comes with ABSOLUTELY NO WARRANTY.\n"
        "Source code and full license: https://github.com/manwell47/sigil-dwt\n\n"
        "Built with the JUCE framework (juce.com), used under the AGPLv3.\n"
        "VST is a registered trademark of Steinberg Media Technologies GmbH.\n";

    manualText.setFont(juce::Font("Inter", 15.0f, juce::Font::plain));
    manualText.setColour(juce::TextEditor::textColourId, juce::Colours::lightgrey);
    manualText.setText(manualContent, false);
    
    addAndMakeVisible(manualText);
}

void ManualOverlay::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colours::black.withAlpha(0.7f));
    
    juce::Rectangle<float> box = getLocalBounds().reduced(50).toFloat();
    g.setColour(juce::Colour(0xff181818));
    g.fillRoundedRectangle(box, 10.0f);
    
    g.setColour(juce::Colour(0xff333333));
    g.drawRoundedRectangle(box, 10.0f, 2.0f);
}

void ManualOverlay::resized()
{
    auto box = getLocalBounds().reduced(50);
    closeButton.setBounds(box.getRight() - 40, box.getY() + 10, 30, 30);
    manualText.setBounds(box.reduced(30).withTrimmedTop(30));
}

//==============================================================================
CanvasComponent::CanvasComponent(SteganographyProcessor& p)
    : processor(p), threadPool(1) // 1 worker thread for the mask extraction
{
    startTimerHz(30); // 30 FPS for loading animation
}

CanvasComponent::~CanvasComponent()
{
    threadPool.removeAllJobs(true, 2000);
}

void CanvasComponent::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff181818)); // Slightly darker background

    // Draw the generated mask if available, else draw the loaded image
    const auto mask = processor.getMaskCopy();
    if (mask.size() == 320 * 320 && std::none_of(mask.begin(), mask.end(), [](float level) { return level > 0.05f; }))
    {
        g.setColour(juce::Colours::orange);
        g.setFont(14.0f);
        g.drawFittedText("This image has no contours: there is nothing to draw in the spectrum.", getLocalBounds().reduced(20), juce::Justification::centred, 3);
    }
    else if (mask.size() == 320 * 320)
    {
        // Instead of drawing the raw image, we draw the 320x320 mask with our custom gradient
        juce::Image maskImage(juce::Image::ARGB, 320, 320, true);
        {
            juce::Image::BitmapData data(maskImage, juce::Image::BitmapData::writeOnly);
            
            juce::Colour colourStart(0xffb51bc9); // Purple
            juce::Colour colourEnd(juce::Colours::darkorange);
            
            for (int y = 0; y < 320; ++y)
            {
                for (int x = 0; x < 320; ++x)
                {
                    float val = mask[y * 320 + x];
                    if (val > 0.05f)
                    {
                        juce::Colour pixelCol = colourStart.interpolatedWith(colourEnd, y / 320.0f);
                        data.setPixelColour(x, y, pixelCol.withAlpha(val));
                    }
                }
            }
        }
        
        g.drawImageWithin(maskImage, 10, 10, getWidth() - 20, getHeight() - 20, juce::RectanglePlacement::centred, false);
    }
    else if (currentImage.isValid())
    {
        g.drawImageWithin(currentImage, 10, 10, getWidth() - 20, getHeight() - 20, juce::RectanglePlacement::centred, false);
    }
    else
    {
        float cx = getWidth() / 2.0f;
        float cy = getHeight() / 2.0f;
        
        // Premium Plus Icon (drawn with two rounded rectangles)
        g.setColour(juce::Colour(0xffc222ff).withAlpha(0.3f)); // Subtle Purple tint
        g.fillRoundedRectangle(cx - 18.0f, cy - 35.0f - 2.5f, 36.0f, 5.0f, 2.5f); // Horizontal
        g.fillRoundedRectangle(cx - 2.5f, cy - 35.0f - 18.0f, 5.0f, 36.0f, 2.5f); // Vertical
        
        // Premium Typography
        g.setColour(juce::Colours::white.withAlpha(0.85f));
        g.setFont(juce::Font(18.0f, juce::Font::bold));
        g.drawText("Drag & Drop Image", 0, (int)cy - 5, getWidth(), 20, juce::Justification::centred, true);
        
        g.setColour(juce::Colours::grey.withAlpha(0.6f));
        g.setFont(juce::Font(14.0f, juce::Font::plain));
        g.drawText("or click to browse files", 0, (int)cy + 18, getWidth(), 20, juce::Justification::centred, true);
    }
    
    // Loading animation overlay
    if (isProcessingImage)
    {
        g.fillAll(juce::Colours::black.withAlpha(0.6f));
        
        float cx = getWidth() / 2.0f;
        float cy = getHeight() / 2.0f;
        
        // Cyber-scanner line moving up and down
        float scanY = 10.0f + std::fmod(loadingAngle * 50.0f, (float)getHeight() - 20.0f);
        
        juce::ColourGradient grad(juce::Colour(0x00c222ff), 0, scanY - 20,
                                  juce::Colour(0xffc222ff), 0, scanY, false);
        grad.addColour(1.0f, juce::Colour(0x00c222ff)); // Fade out below
        
        g.setGradientFill(grad);
        g.fillRect(10.0f, scanY - 20.0f, (float)getWidth() - 20.0f, 40.0f);
        
        g.setColour(juce::Colour(0xffc222ff));
        g.drawLine(10.0f, scanY, (float)getWidth() - 10.0f, scanY, 2.0f);
        
        g.setColour(juce::Colours::white);
        g.setFont(juce::Font(14.0f, juce::Font::bold));
        g.drawText("EXTRACTING MASK...", 0, (int)cy - 10, getWidth(), 20, juce::Justification::centred, false);
    }
    
    if (message.isNotEmpty())
    {
        auto area = getLocalBounds().reduced(10).removeFromBottom(40);
        g.setColour(juce::Colours::black.withAlpha(0.8f));
        g.fillRect(area);
        g.setColour(juce::Colours::orange);
        g.setFont(14.0f);
        g.drawFittedText(message, area.reduced(5, 0), juce::Justification::centred, 2);
    }
    
    // Drag & Drop Border
    if (isDragActive)
    {
        float alpha = 0.5f + 0.5f * std::sin(loadingAngle * 10.0f);
        g.setColour(juce::Colour(0xffc222ff).withAlpha(alpha));
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(2.0f), 8.0f, 4.0f);
    }
    else
    {
        g.setColour(juce::Colour(0xff333333));
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 8.0f, 2.0f);
    }
}

void CanvasComponent::resized()
{
}

void CanvasComponent::timerCallback()
{
    // The extraction is usually over between two ticks: do not rely on seeing it run
    const int revision = processor.maskRevision.load();
    if (shownMaskRevision != revision)
    {
        shownMaskRevision = revision;
        repaint();
    }
    
    bool isNowProcessing = (threadPool.getNumJobs() > 0);
    
    if (isProcessingImage != isNowProcessing)
    {
        isProcessingImage = isNowProcessing;
        repaint(); // Force repaint when state changes
    }
    
    if (isProcessingImage)
    {
        loadingAngle += 0.2f; // Spin speed
        repaint();
    }
}

void CanvasComponent::mouseDown(const juce::MouseEvent& e)
{
    juce::ignoreUnused(e);
    
    fileChooser = std::make_unique<juce::FileChooser>(
        "Select an image to inject...",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory),
        "*.png;*.jpg;*.jpeg");
        
    auto chooserFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    
    fileChooser->launchAsync(chooserFlags, [this](const juce::FileChooser& fc) {
        auto file = fc.getResult();
        if (file != juce::File())
            loadImage(file);
    });
}

bool CanvasComponent::loadImage(const juce::File& file)
{
    const bool isSupported = file.hasFileExtension("png;jpg;jpeg");
    const auto image = isSupported ? juce::ImageFileFormat::loadFrom(file) : juce::Image();
    if (image.isValid())
    {
        message.clear();
        currentImage = image;
        // Extract the mask on a worker thread to prevent Audio/UI blocking
        threadPool.addJob(new MaskJob(processor, currentImage.createCopy()), true);
    }
    else
    {
        message = isSupported ? "Could not read " + file.getFileName() + ": it is damaged or not really an image."
                              : file.getFileName() + " is not a PNG or JPG image.";
    }
    repaint();
    return image.isValid();
}

bool CanvasComponent::isInterestedInFileDrag(const juce::StringArray& files)
{
    return !files.isEmpty(); // Unsupported files get a message
}

void CanvasComponent::fileDragEnter(const juce::StringArray& files, int x, int y)
{
    juce::ignoreUnused(files, x, y);
    isDragActive = true;
    repaint();
}

void CanvasComponent::fileDragExit(const juce::StringArray& files)
{
    juce::ignoreUnused(files);
    isDragActive = false;
    repaint();
}

void CanvasComponent::filesDropped(const juce::StringArray& files, int x, int y)
{
    juce::ignoreUnused(x, y);
    isDragActive = false;
    for (const auto& file : files)
        if (loadImage(juce::File(file)))
            break;
}

//==============================================================================
SteganographyEditor::SteganographyEditor (SteganographyProcessor& p)
    : AudioProcessorEditor (&p), audioProcessor (p), canvas(p), spectrogram(p)
{
    addAndMakeVisible(canvas);
    addAndMakeVisible(spectrogram);
    addAndMakeVisible(aboutButton);

    if (audioProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
    {
        addAndMakeVisible(offlineRenderButton);
        offlineRenderButton.onClick = [this]() { startOfflineRender(); };
        addAndMakeVisible(detectButton);
        detectButton.onClick = [this]() { startDetection(); };
    }

    setLookAndFeel(&premiumLookAndFeel);

    shadowEffect.setShadowProperties({juce::Colours::black.withAlpha(0.6f), 15, juce::Point<int>(0, 8)});
    canvas.setComponentEffect(&shadowEffect);
    spectrogram.setComponentEffect(&shadowEffect);

    auto setupSlider = [this](juce::Slider& slider, juce::Label& label, const juce::String& text, const juce::String& paramID, std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>& attach) {
        slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 60, 16);
        slider.setColour(juce::Slider::thumbColourId, juce::Colour(0xffc222ff));
        slider.setColour(juce::Slider::rotarySliderFillColourId, juce::Colours::darkorange);
        addAndMakeVisible(slider);
        
        label.setText(text, juce::dontSendNotification);
        label.setJustificationType(juce::Justification::centred);
        label.setFont(12.0f);
        label.setColour(juce::Label::textColourId, juce::Colours::grey);
        addAndMakeVisible(label);
        
        attach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.treeState, paramID, slider);
    };

    setupSlider(intensitySlider, intensityLabel, "Intensity", "intensity", intensityAttach);
    setupSlider(targetFreqSlider, targetFreqLabel, "Freq (Hz)", "targetFreq", targetFreqAttach);
    setupSlider(durationSlider, durationLabel, "Length (s)", "duration", durationAttach);
    setupSlider(blankingSlider, blankingLabel, "Blanking (s)", "blanking", blankingAttach);

    aboutButton.onClick = [this]() {
        manualOverlay.setVisible(true);
    };

    addAndMakeVisible(manualOverlay);
    manualOverlay.setVisible(false);

    presetComboBox.addItem("Stealth Watermark (Invisible)", 1);
    presetComboBox.addItem("Balanced Print (Standard)", 2);
    presetComboBox.addItem("High Definition (Maximum Clarity)", 3);
    presetComboBox.addItem("Dense Fill / Creative", 4);
    
    presetComboBox.setJustificationType(juce::Justification::centred);
    presetComboBox.setTextWhenNothingSelected("Select Factory Preset...");
    addAndMakeVisible(presetComboBox);
    
    presetComboBox.onChange = [this]() {
        int id = presetComboBox.getSelectedId();
        if (id == 1) {
            audioProcessor.treeState.getParameter("targetFreq")->setValueNotifyingHost(audioProcessor.treeState.getParameter("targetFreq")->convertTo0to1(19000.0f));
            audioProcessor.treeState.getParameter("intensity")->setValueNotifyingHost(audioProcessor.treeState.getParameter("intensity")->convertTo0to1(0.15f));
            audioProcessor.treeState.getParameter("duration")->setValueNotifyingHost(audioProcessor.treeState.getParameter("duration")->convertTo0to1(8.0f));
            audioProcessor.treeState.getParameter("blanking")->setValueNotifyingHost(audioProcessor.treeState.getParameter("blanking")->convertTo0to1(6.0f));
        } else if (id == 2) {
            audioProcessor.treeState.getParameter("targetFreq")->setValueNotifyingHost(audioProcessor.treeState.getParameter("targetFreq")->convertTo0to1(17000.0f));
            audioProcessor.treeState.getParameter("intensity")->setValueNotifyingHost(audioProcessor.treeState.getParameter("intensity")->convertTo0to1(0.40f));
            audioProcessor.treeState.getParameter("duration")->setValueNotifyingHost(audioProcessor.treeState.getParameter("duration")->convertTo0to1(4.0f));
            audioProcessor.treeState.getParameter("blanking")->setValueNotifyingHost(audioProcessor.treeState.getParameter("blanking")->convertTo0to1(3.0f));
        } else if (id == 3) {
            audioProcessor.treeState.getParameter("targetFreq")->setValueNotifyingHost(audioProcessor.treeState.getParameter("targetFreq")->convertTo0to1(16000.0f));
            audioProcessor.treeState.getParameter("intensity")->setValueNotifyingHost(audioProcessor.treeState.getParameter("intensity")->convertTo0to1(0.75f));
            audioProcessor.treeState.getParameter("duration")->setValueNotifyingHost(audioProcessor.treeState.getParameter("duration")->convertTo0to1(6.0f));
            audioProcessor.treeState.getParameter("blanking")->setValueNotifyingHost(audioProcessor.treeState.getParameter("blanking")->convertTo0to1(4.0f));
        } else if (id == 4) {
            audioProcessor.treeState.getParameter("targetFreq")->setValueNotifyingHost(audioProcessor.treeState.getParameter("targetFreq")->convertTo0to1(15000.0f));
            audioProcessor.treeState.getParameter("intensity")->setValueNotifyingHost(audioProcessor.treeState.getParameter("intensity")->convertTo0to1(1.0f));
            audioProcessor.treeState.getParameter("duration")->setValueNotifyingHost(audioProcessor.treeState.getParameter("duration")->convertTo0to1(1.5f));
            audioProcessor.treeState.getParameter("blanking")->setValueNotifyingHost(audioProcessor.treeState.getParameter("blanking")->convertTo0to1(1.0f));
        }
    };

    setSize (1000, 530); // Taller to accommodate top preset bar
}

SteganographyEditor::~SteganographyEditor()
{
    setLookAndFeel(nullptr);
}

void SteganographyEditor::paint (juce::Graphics& g)
{
    juce::ColourGradient bgGrad(juce::Colour(0xff2a2a35), getWidth() / 2.0f, getHeight() / 2.0f,
                                juce::Colour(0xff0d0d12), 0.0f, 0.0f, true);
    g.setGradientFill(bgGrad);
    g.fillAll();
}

void SteganographyEditor::resized()
{
    auto area = getLocalBounds().reduced(10);
    
    // Top bar for Presets
    auto topArea = area.removeFromTop(30);
    presetComboBox.setBounds(topArea.withSizeKeepingCentre(400, 24));
    
    area.removeFromTop(10);
    
    // Bottom bar for About button and Offline Render
    auto bottomArea = area.removeFromBottom(25);
    aboutButton.setBounds(bottomArea.removeFromRight(150));
    
    if (audioProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
    {
        offlineRenderButton.setBounds(bottomArea.removeFromLeft(150));
        bottomArea.removeFromLeft(10);
        detectButton.setBounds(bottomArea.removeFromLeft(150));
    }
    
    area.removeFromBottom(10);
    
    // Controls panel
    auto controlsArea = area.removeFromBottom(90);
    int controlWidth = controlsArea.getWidth() / 4;
    
    auto layoutControl = [&](juce::Slider& s, juce::Label& l, juce::Rectangle<int> bounds) {
        l.setBounds(bounds.removeFromTop(20));
        s.setBounds(bounds);
    };
    
    layoutControl(intensitySlider, intensityLabel, controlsArea.removeFromLeft(controlWidth));
    layoutControl(targetFreqSlider, targetFreqLabel, controlsArea.removeFromLeft(controlWidth));
    layoutControl(durationSlider, durationLabel, controlsArea.removeFromLeft(controlWidth));
    layoutControl(blankingSlider, blankingLabel, controlsArea.removeFromLeft(controlWidth));
    
    area.removeFromBottom(15);
    
    // Split remaining area in half horizontally for Canvas and Spectrogram
    int halfWidth = area.getWidth() / 2;
    canvas.setBounds(area.removeFromLeft(halfWidth).reduced(5));
    spectrogram.setBounds(area.reduced(5));
    
    manualOverlay.setBounds(getLocalBounds());
}

void SteganographyEditor::startOfflineRender()
{
    if (!audioProcessor.hasValidMask.load())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::InfoIcon, "No image yet", "Load an image first. If you have just loaded one, wait until its analysis finishes.");
        return;
    }

    fileChooser = std::make_unique<juce::FileChooser>("Select input audio file...", 
                                                      juce::File::getSpecialLocation(juce::File::userHomeDirectory),
                                                      "*.wav;*.aif;*.aiff;*.flac");

    auto chooserFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;

    fileChooser->launchAsync(chooserFlags, [this](const juce::FileChooser& fc) {
        auto inFile = fc.getResult();
        if (inFile.existsAsFile())
        {
            fileChooser = std::make_unique<juce::FileChooser>("Save output audio file...", 
                                                              inFile.getParentDirectory().getChildFile(inFile.getFileNameWithoutExtension() + "_stego.wav"),
                                                              "*.wav");
                                                              
            auto saveFlags = juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting;
            
            fileChooser->launchAsync(saveFlags, [this, inFile](const juce::FileChooser& fcSave) {
                auto outFile = fcSave.getResult();
                if (outFile != juce::File())
                {
                    offlineRender = std::make_unique<OfflineRenderThread>(audioProcessor, inFile, outFile,
                                                                          [this] { offlineRender.reset(); });
                    offlineRender->launchThread();
                }
            });
        }
    });
}

void SteganographyEditor::startDetection()
{
    if (!audioProcessor.hasValidMask.load())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::InfoIcon, "No image yet", "Load the image to look for, and set the same frequency, length and blanking as when the file was rendered.");
        return;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    fileChooser = std::make_unique<juce::FileChooser>("Select the audio file to analyse...",
                                                      juce::File::getSpecialLocation(juce::File::userHomeDirectory),
                                                      formats.getWildcardForAllFormats());
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this](const juce::FileChooser& fc) {
        const auto file = fc.getResult();
        if (file.existsAsFile())
        {
            detection = std::make_unique<DetectionThread>(audioProcessor, file, [this] { detection.reset(); });
            detection->launchThread();
        }
    });
}
