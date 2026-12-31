#pragma once

#include <JuceHeader.h>
#include "OfflineRenderer.h"
#include "PluginProcessor.h"
#include "SpectrogramComponent.h"
#include "VerifyPanel.h"

/**
 * @class MaskJob
 * @brief juce::ThreadPoolJob that turns an image into a mask on a background thread.
 */
class MaskJob : public juce::ThreadPoolJob
{
public:
    MaskJob(SteganographyProcessor& p, juce::Image img)
        : ThreadPoolJob("Mask Job"), processor(p), image(img)
    {
    }

    JobStatus runJob() override
    {
        processor.processImage(image);
        return jobHasFinished;
    }

private:
    SteganographyProcessor& processor;
    juce::Image image;
};

/** Long work on a file. The editor polls it from its timer, so nothing calls back into the UI. */
class BackgroundTask : private juce::Thread
{
public:
    using Work = std::function<juce::Result(const std::function<void(double)>& progress, const std::function<bool()>& shouldCancel)>;

    BackgroundTask(const juce::File& f, Work w) : juce::Thread("Sigil file task"), file(f), work(std::move(w)) { startThread(); }
    ~BackgroundTask() override { stopThread(10000); } // Before the members used by run() go away

    const juce::File file;
    void cancel() { signalThreadShouldExit(); }
    bool wasCancelled() const { return threadShouldExit(); }
    double getProgress() const { return progress.load(); }
    bool isFinished() const { return finished.load(); }
    const juce::Result& getResult() const { return result; } // Once finished

private:
    void run() override
    {
        result = work([this](double value) { progress.store(value); }, [this] { return threadShouldExit(); });
        finished.store(true);
    }

    Work work;
    juce::Result result = juce::Result::ok();
    std::atomic<double> progress { 0.0 };
    std::atomic<bool> finished { false };
};

/** Manual and licences, over the whole window. */
class ManualOverlay : public juce::Component
{
public:
    ManualOverlay();
    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseUp(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;

private:
    juce::Rectangle<int> getPanel() const;
    juce::TextButton closeButton { "Close" };
    juce::TextEditor manualText;
};

/** Panel with the current image, or rather its contours. A click chooses another one. */
class CanvasComponent : public juce::Component, public juce::Timer
{
public:
    CanvasComponent(SteganographyProcessor& p);
    ~CanvasComponent() override;

    void paint(juce::Graphics& g) override;
    void timerCallback() override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }

    /** The mask is extracted in the background. If it fails, the previous image stays. */
    juce::Result loadImage(const juce::File& file);
    void setColourMap(ColourMap map);
    bool hasNoContours() const { return isBlank; }

    std::function<void()> onClick;

private:
    void updateMask();

    SteganographyProcessor& processor;
    juce::ThreadPool threadPool { 1 };
    juce::Image maskImage;
    juce::String fileName;
    ColourMap colourMap = ColourMap::inferno;
    int shownMaskRevision = -1;
    bool isBlank = false;
    bool isProcessing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CanvasComponent)
};

/**
 * @class SteganographyEditor
 * @brief Main editor window. Only the standalone has the Verify tab and the offline render: a DAW
 *        already has its own export.
 */
class SteganographyEditor : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    SteganographyEditor(SteganographyProcessor&);
    ~SteganographyEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

    // An image is loaded, and an audio file is rendered or verified depending on the tab
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    enum class Tab { embed, verify };
    void setTab(Tab newTab);
    Tab getTab() const { return tab; }

    /** Refreshes whatever depends on the processor or on the file tasks. Called by a timer. */
    void update();

    // For the tests
    const StatusBar& getStatusBar() const { return statusBar; }
    const DropOverlay& getDropOverlay() const { return dropOverlay; }
    VerifyPanel& getVerifyPanel() { return verifyPanel; }
    SpectrogramComponent& getSpectrogram() { return spectrogram; }
    CanvasComponent& getCanvas() { return canvas; }
    juce::TextButton& getActionButton() { return actionButton; }
    SegmentedControl& getPresetSelector() { return presetSelector; }
    SegmentedControl& getTabSelector() { return tabSelector; }
    void showManual() { manualOverlay.setVisible(true); }
    void startOfflineRender(const juce::File& input, const juce::File& output);
    void startDetection(const juce::File& file);

private:
    void timerCallback() override { update(); }

    struct Control
    {
        Control(const juce::String& name, Knob::Unit unit) : knob(unit) { caption.setText(name, juce::dontSendNotification); }
        Knob knob;
        juce::Label caption;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    enum class FileKind { image, audio, unsupported };
    FileKind getKind(const juce::String& path) const;
    juce::String findUsable(const juce::StringArray& files) const;

    void applyPreset(int index);
    int findCurrentPreset() const;
    void loadImage(const juce::File& file);
    void chooseImage();
    void openAudio(const juce::File& file);
    void chooseAudio();
    void chooseOutput(const juce::File& input);
    bool checkImage(); // Says so if there is none
    void showMessage(const juce::String& text, StatusBar::Level level);
    void updateTasks();
    void updateStatus();
    std::unique_ptr<BackgroundTask>& getTask() { return tab == Tab::verify ? detection : offlineRender; }

    SteganographyProcessor& audioProcessor;
    const bool isStandalone;
    SigilLookAndFeel lookAndFeel; // Before the components that use it
    juce::AudioFormatManager audioFormats;

    SegmentedControl tabSelector;
    juce::TextButton aboutButton { "About" };
    CanvasComponent canvas;
    SpectrogramComponent spectrogram;
    VerifyPanel verifyPanel;
    SegmentedControl presetSelector;
    juce::Label presetCaption;
    Control intensity { "Intensity", Knob::Unit::ratio };
    Control frequency { "Frequency", Knob::Unit::hertz };
    Control length { "Length", Knob::Unit::seconds };
    Control blanking { "Blanking", Knob::Unit::seconds };
    juce::Label actionCaption, actionDetail;
    juce::TextButton actionButton;
    StatusBar statusBar;
    ManualOverlay manualOverlay;
    DropOverlay dropOverlay;
    juce::TooltipWindow tooltips { this, 600 };

    Tab tab = Tab::embed;
    juce::Rectangle<int> wordmarkArea, controlsArea;
    std::array<int, 2> separators {};

    juce::String message;
    StatusBar::Level messageLevel = StatusBar::Level::idle;
    juce::uint32 messageTime = 0;

    std::unique_ptr<juce::FileChooser> fileChooser;
    std::unique_ptr<BackgroundTask> offlineRender, detection;
    // Written by the detection, read once it has finished
    std::shared_ptr<steganography::DetectionResult> detectionResult;
    steganography::RenderParameters detectionParameters;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SteganographyEditor)
};
