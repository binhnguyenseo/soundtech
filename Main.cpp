#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "BinaryData.h"
using namespace juce;
static String U (const char* s) { return String::fromUTF8 (s); }

struct PluginWindow : DocumentWindow
{
    std::function<void()> onClose;
    PluginWindow (AudioProcessorEditor* e) : DocumentWindow (e->getAudioProcessor()->getName(), Colours::black, closeButton)
    { setUsingNativeTitleBar (true); setContentOwned (e, true); setVisible (true); }
    void closeButtonPressed() override { onClose(); }
};

struct ProLook : LookAndFeel_V4
{
    const Colour gold { 0xfff5c96a }, navy { 0xff0e1a33 };
    ProLook()
    {
        setColour (ResizableWindow::backgroundColourId, navy);
        setColour (TextButton::textColourOffId, Colours::white);
        setColour (TextButton::textColourOnId, Colour (0xff101010));
        setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
    }
    void drawButtonBackground (Graphics& g, Button& b, const Colour&, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (1.5f);
        auto base = b.getToggleState() ? gold : Colour (0xff1e3158);
        if (over) base = base.brighter (0.15f);
        if (down) base = base.darker (0.3f);
        g.setGradientFill (ColourGradient (base.brighter (0.2f), 0, r.getY(), base.darker (0.35f), 0, r.getBottom(), false));
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (b.getToggleState() ? Colours::white : Colour (0xff4a68a8));
        g.drawRoundedRectangle (r, 6.0f, 1.2f);
    }
    void drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos, float from, float to, Slider&) override
    {
        auto c = Rectangle<int> (x, y, w, h).toFloat().getCentre();
        const float radius = (float) jmin (w, h) * 0.42f, angle = from + pos * (to - from);
        Path track, value;
        track.addCentredArc (c.x, c.y, radius, radius, 0, from, to, true);
        value.addCentredArc (c.x, c.y, radius, radius, 0, from, angle, true);
        g.setColour (Colour (0xff33476f)); g.strokePath (track, PathStrokeType (4.0f));
        g.setColour (gold);                g.strokePath (value, PathStrokeType (4.0f));
        g.setColour (Colour (0xff05080f)); g.fillEllipse (c.x - radius * 0.72f, c.y - radius * 0.72f, radius * 1.44f, radius * 1.44f);
        g.setColour (Colours::white);
        g.drawLine ({ c.getPointOnCircumference (radius * 0.25f, angle), c.getPointOnCircumference (radius * 0.68f, angle) }, 2.5f);
    }
};

class Studio : public Component, private AudioIODeviceCallback, private Timer
{
public:
    Studio()
    {
        setLookAndFeel (&look);
        formats.registerBasicFormats();
        thread.startThread();
        auto saved = parseXML (settings());
        devices.initialise (2, 2, saved.get(), true);
        selector = std::make_unique<AudioDeviceSelectorComponent> (devices, 1, 2, 2, 2, false, false, false, false);
        addAndMakeVisible (*selector);
        for (auto* b : { &beat, &play, &rec, &monitor, &withBeat }) addAndMakeVisible (b);
        for (int i = 0; i < 4; ++i)
        {
            slot[i].setButtonText (U ("+ Plugin ") + String (i + 1));
            slot[i].onClick = [this, i] { slotMenu (i); };
            addAndMakeVisible (slot[i]);
        }
        const char* names[] = { "Mic", "Vang", "Nhạc", "Tổng" };
        for (int i = 0; i < 4; ++i)
        {
            auto& k = knob[i];
            k.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle (Slider::TextBoxBelow, false, 60, 18);
            k.setRange (0.0, i == 1 ? 1.0 : 2.0, 0.01);
            k.setValue (i == 1 ? 0.2 : 1.0);
            k.onValueChange = [this, i] { level[i] = (float) knob[i].getValue(); };
            addAndMakeVisible (k);
            caption[i].setText (U (names[i]), dontSendNotification);
            caption[i].setJustificationType (Justification::centred);
            addAndMakeVisible (caption[i]);
        }
        monitor.setClickingTogglesState (true); withBeat.setClickingTogglesState (true);
        beat.onClick = [this] { choose ("*.wav;*.mp3;*.flac", [this] (File f) { loadBeat (f); }); };
        play.onClick = [this] { if (transport.isPlaying()) transport.stop(); else { transport.setPosition (0); transport.start(); } };
        rec.onClick  = [this] { writer != nullptr ? stopRecording() : startRecording(); };
        monitor.onClick  = [this] { listen = monitor.getToggleState(); };
        withBeat.onClick = [this] { mixBeat = withBeat.getToggleState(); };
        status.setText (U ("Chọn ASIO và soundcard. Đeo tai nghe trước khi bật nghe trực tiếp."), dontSendNotification);
        addAndMakeVisible (status);
        devices.addAudioCallback (this);
        startTimerHz (30);
        setSize (980, 640);
    }
    ~Studio() override
    {
        stopTimer();
        if (auto xml = devices.createStateXml()) { settings().getParentDirectory().createDirectory(); xml->writeTo (settings()); }
        devices.removeAudioCallback (this);
        stopRecording(); window.reset(); transport.setSource (nullptr);
        for (auto& p : plugin) p.reset();
        setLookAndFeel (nullptr);
    }
    void paint (Graphics& g) override
    {
        g.fillAll (look.navy);
        g.drawImageWithin (logo, 16, 8, 260, 56, RectanglePlacement::xLeft);
        g.setColour (look.gold); g.setFont (FontOptions (26.0f, Font::bold));
        g.drawText ("AI Pro", 284, 8, 120, 56, Justification::centredLeft);
        g.fillRect (0, 70, getWidth(), 2);
        for (int i = 0; i < 2; ++i)
        {
            auto m = Rectangle<int> (getWidth() - 48 + i * 18, 90, 12, getHeight() - 140);
            g.setColour (Colour (0xff05080f)); g.fillRect (m);
            const float v = jlimit (0.0f, 1.0f, (Decibels::gainToDecibels (shown[i]) + 60.0f) / 60.0f);
            g.setColour (shown[i] > 0.98f ? Colours::red : Colour (0xff63e6a4));
            g.fillRect (m.removeFromBottom (roundToInt (v * (float) m.getHeight())));
        }
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12).withTrimmedTop (68).withTrimmedRight (48);
        status.setBounds (r.removeFromBottom (26));
        auto bar = r.removeFromBottom (48);
        for (auto* b : { &beat, &play, &rec, &monitor, &withBeat }) b->setBounds (bar.removeFromLeft (r.getWidth() / 5).reduced (3));
        auto knobs = r.removeFromBottom (130);
        for (int i = 0; i < 4; ++i)
        {
            auto cell = knobs.removeFromLeft (r.getWidth() / 4);
            caption[i].setBounds (cell.removeFromTop (20)); knob[i].setBounds (cell);
        }
        auto inserts = r.removeFromRight (220);
        for (auto& s : slot) s.setBounds (inserts.removeFromTop (48).reduced (4));
        selector->setBounds (r);
    }
private:
    void timerCallback() override
    {
        for (int i = 0; i < 2; ++i) shown[i] = jmax (peak[i].exchange (0.0f), shown[i] * 0.85f);
        play.setToggleState (transport.isPlaying(), dontSendNotification);
        rec.setToggleState (writer != nullptr, dontSendNotification);
        repaint (getWidth() - 50, 88, 40, getHeight() - 134);
    }
    void slotMenu (int i)
    {
        if (plugin[i] == nullptr) return pickPlugin (i);
        PopupMenu menu;
        menu.addItem (1, U ("Mở giao diện")); menu.addItem (2, U ("Đổi plugin")); menu.addItem (3, U ("Gỡ plugin"));
        menu.showMenuAsync (PopupMenu::Options().withTargetComponent (slot[i]), [safe = SafePointer<Studio> (this), i] (int id)
        {
            if (safe == nullptr) return;
            if (id == 1) safe->openEditor (i);
            if (id == 2) safe->pickPlugin (i);
            if (id == 3) safe->setPlugin (i, nullptr);
        });
    }
    void setPlugin (int i, std::unique_ptr<AudioPluginInstance> p)
    {
        window.reset();
        slot[i].setButtonText (p != nullptr ? p->getName() : U ("+ Plugin ") + String (i + 1));
        slot[i].setToggleState (p != nullptr, dontSendNotification);
        const ScopedLock sl (lock); std::swap (plugin[i], p);
    }
    static File settings() { return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("SoundTech/audio.xml"); }
    void say (const String& s) { status.setText (s, dontSendNotification); }

    void choose (const String& pattern, std::function<void (File)> done)
    {
        chooser = std::make_unique<FileChooser> (U ("Chọn file"), File(), pattern);
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                              [done] (const FileChooser& c) { if (c.getResult() != File()) done (c.getResult()); });
    }
    void pickPlugin (int slotIndex)   // liệt kê VST3 trong thư mục chuẩn của hệ điều hành
    {
        VST3PluginFormat vst3;
        auto paths = vst3.searchPathsForPlugins (vst3.getDefaultLocationsToSearch(), true, false);
        if (paths.isEmpty()) return say (U ("Máy chưa có plugin VST3 nào"));
        PopupMenu menu;
        for (int i = 0; i < paths.size(); ++i) menu.addItem (i + 1, File (paths[i]).getFileNameWithoutExtension());
        menu.showMenuAsync (PopupMenu::Options().withTargetComponent (slot[slotIndex]),
                            [safe = SafePointer<Studio> (this), paths, slotIndex] (int id) { if (safe != nullptr && id > 0) safe->loadPlugin (slotIndex, File (paths[id - 1])); });
    }
    void loadPlugin (int i, const File& file)
    {
        auto* device = devices.getCurrentAudioDevice();
        if (device == nullptr) return say (U ("Hãy chọn soundcard trước"));
        VST3PluginFormat vst3;
        OwnedArray<PluginDescription> found;
        vst3.findAllTypesForFile (found, file.getFullPathName());
        if (found.isEmpty()) return say (U ("Không đọc được plugin này"));
        String error;
        auto p = vst3.createInstanceFromDescription (*found[0], device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples(), error);
        if (p == nullptr) return say (error);
        p->enableAllBuses();
        p->prepareToPlay (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
        say (U ("Đã nạp: ") + p->getName());
        setPlugin (i, std::move (p));
    }
    void openEditor (int i)
    {
        if (plugin[i] == nullptr || ! plugin[i]->hasEditor()) return say (U ("Plugin này không có giao diện"));
        window.reset();
        if (auto* e = plugin[i]->createEditorAndMakeActive())
        {
            window = std::make_unique<PluginWindow> (e);
            window->onClose = [this] { MessageManager::callAsync ([safe = SafePointer<Studio> (this)] { if (safe != nullptr) safe->window.reset(); }); };
            window->centreWithSize (window->getWidth(), window->getHeight());
        }
    }
    void loadBeat (const File& file)
    {
        if (auto* reader = formats.createReaderFor (file))
        {
            const double rate = reader->sampleRate;
            auto next = std::make_unique<AudioFormatReaderSource> (reader, true);
            transport.setSource (next.get(), 32768, &thread, rate);
            source = std::move (next);
            say ("Beat: " + file.getFileName());
        }
        else say (U ("Không đọc được file này"));
    }
    void startRecording()
    {
        auto* device = devices.getCurrentAudioDevice();
        if (device == nullptr) return say (U ("Hãy chọn soundcard trước"));
        auto file = File::getSpecialLocation (File::userDocumentsDirectory).getNonexistentChildFile ("soundtech-thu", ".wav");
        std::unique_ptr<OutputStream> stream = file.createOutputStream();
        if (stream == nullptr) return say (U ("Không tạo được file"));
        WavAudioFormat wav;
        auto w = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (device->getCurrentSampleRate()).withNumChannels (2).withBitsPerSample (24));
        if (w == nullptr) return say (U ("Không ghi được WAV"));
        auto threaded = std::make_unique<AudioFormatWriter::ThreadedWriter> (w.release(), thread, 65536);
        { const ScopedLock sl (lock); writer = std::move (threaded); }
        rec.setButtonText (U ("Dừng thu"));
        say (U ("Đang thu: ") + file.getFullPathName());
    }
    void stopRecording()
    {
        std::unique_ptr<AudioFormatWriter::ThreadedWriter> old;
        { const ScopedLock sl (lock); std::swap (old, writer); }
        rec.setButtonText (U ("Thu âm"));
    }

    void audioDeviceAboutToStart (AudioIODevice* d) override
    {
        const ScopedLock sl (lock);
        const int block = d->getCurrentBufferSizeSamples();
        buffer.setSize (64, block); music.setSize (2, block); take.setSize (2, block);
        transport.prepareToPlay (block, d->getCurrentSampleRate());
        for (auto& p : plugin) if (p != nullptr) p->prepareToPlay (d->getCurrentSampleRate(), block);
        reverb.setSampleRate (d->getCurrentSampleRate());
    }
    void audioDeviceStopped() override { transport.releaseResources(); }
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n, const AudioIODeviceCallbackContext&) override
    {
        const ScopedNoDenormals noDenormals;
        const ScopedLock sl (lock);
        for (int c = 0; c < numOut; ++c) FloatVectorOperations::clear (out[c], n);
        if (n > buffer.getNumSamples()) return;
        int channels = 2;
        for (auto& p : plugin)
            if (p != nullptr) channels = jmax (channels, p->getTotalNumInputChannels(), p->getTotalNumOutputChannels());
        AudioBuffer<float> voice (buffer.getArrayOfWritePointers(), jmin (channels, 64), n);
        voice.clear();
        for (int c = 0; c < numIn; ++c)           // mic mono/stereo gộp vào giữa
            for (int s = 0; s < 2; ++s) voice.addFrom (s, 0, in[c], n, level[0]);
        for (auto& p : plugin)
            if (p != nullptr) { midi.clear(); p->processBlock (voice, midi); }
        Reverb::Parameters rp; rp.wetLevel = level[1] * 0.5f; rp.dryLevel = 0.5f; rp.roomSize = 0.6f;
        reverb.setParameters (rp);
        reverb.processStereo (voice.getWritePointer (0), voice.getWritePointer (1), n);
        AudioSourceChannelInfo info (&music, 0, n);
        transport.getNextAudioBlock (info);
        music.applyGain (0, n, level[2]);
        if (writer != nullptr)
        {
            for (int c = 0; c < 2; ++c)
            {
                take.copyFrom (c, 0, voice, c, 0, n);
                if (mixBeat) take.addFrom (c, 0, music, c, 0, n);
            }
            writer->write (take.getArrayOfReadPointers(), n);
        }
        for (int c = 0; c < numOut; ++c)
        {
            FloatVectorOperations::copy (out[c], music.getReadPointer (c % 2), n);
            if (listen) FloatVectorOperations::add (out[c], voice.getReadPointer (c % 2), n);
            FloatVectorOperations::multiply (out[c], level[3], n);
        }
        peak[0] = jmax (peak[0].load(), voice.getMagnitude (0, n));
        peak[1] = jmax (peak[1].load(), music.getMagnitude (0, n));
    }

    AudioDeviceManager devices;
    std::unique_ptr<AudioDeviceSelectorComponent> selector;
    ProLook look;
    TextButton beat { U ("♫ Chọn beat") }, play { U ("▶ Phát / Dừng") }, rec { U ("● Thu âm") }, monitor { U ("Nghe trực tiếp") }, withBeat { U ("Thu kèm beat") };
    TextButton slot[4];
    Slider knob[4];
    Label caption[4];
    Image logo { ImageCache::getFromMemory (BinaryData::logo_png, BinaryData::logo_pngSize) };
    Reverb reverb;
    std::atomic<float> level[4] { 1.0f, 0.2f, 1.0f, 1.0f }, peak[2] { 0.0f, 0.0f };
    float shown[2] {};
    std::atomic<bool> mixBeat { false };
    Label status;
    std::unique_ptr<FileChooser> chooser;
    AudioFormatManager formats;
    TimeSliceThread thread { "disk" };
    std::unique_ptr<AudioFormatReaderSource> source;
    AudioTransportSource transport;
    std::unique_ptr<AudioPluginInstance> plugin[4];
    std::unique_ptr<PluginWindow> window;
    std::unique_ptr<AudioFormatWriter::ThreadedWriter> writer;
    AudioBuffer<float> buffer, music, take;
    MidiBuffer midi;
    CriticalSection lock;
    std::atomic<bool> listen { false };
};

class App : public JUCEApplication
{
    struct Window : DocumentWindow
    {
        Window() : DocumentWindow ("Sound Tech AI Pro", Colour (0xff0e1a33), allButtons)
        { setUsingNativeTitleBar (true); setContentOwned (new Studio(), true); centreWithSize (getWidth(), getHeight()); setVisible (true); }
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
    };
    std::unique_ptr<Window> window;
public:
    const String getApplicationName() override    { return "Soundtech AI Pro"; }
    const String getApplicationVersion() override { return "0.2.0"; }
    void initialise (const String&) override      { window = std::make_unique<Window>(); }
    void shutdown() override                      { window.reset(); }
};
START_JUCE_APPLICATION (App)
