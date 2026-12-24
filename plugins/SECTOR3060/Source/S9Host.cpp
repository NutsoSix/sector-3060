#include "S9Host.h"
#include "MainPages.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "S9/S9Processor.h"
#include "S9/S9Editor.h"

//==============================================================================
S9ForwardParam::S9ForwardParam (juce::RangedAudioParameter& t)
    : juce::AudioProcessorParameterWithID (juce::ParameterID { "s9_" + t.getParameterID(), 1 },
                                           "S-9 " + t.getName (60),
                                           juce::AudioProcessorParameterWithIDAttributes().withLabel (t.getLabel())),
      target (&t)
{
    t.addListener (this);
}

void S9ForwardParam::detach()
{
    if (target != nullptr)
        target->removeListener (this);
    target = nullptr;
}

void S9ForwardParam::setValue (float v)
{
    if (target == nullptr)
        return;

    ++fromHost;
    target->setValueNotifyingHost (v);   // the engine's own listeners react
    --fromHost;
}

void S9ForwardParam::parameterValueChanged (int, float v)
{
    if (fromHost.load() == 0)
        sendValueChangedMessageToListeners (v);   // the engine moved it: tell the host
}

void S9ForwardParam::parameterGestureChanged (int, bool starting)
{
    if (fromHost.load() != 0)
        return;
    if (starting)
        beginChangeGesture();
    else
        endChangeGesture();
}

//==============================================================================
class S9Window::Content final : public juce::Component,
                                public FitsMainPage,
                                private juce::Timer
{
public:
    explicit Content (MPC3060AudioProcessor& p) : processor (p)
    {
        title.setText ("SECTOR 3060  /  S-9 ENGINE", juce::dontSendNotification);
        title.setFont (juce::FontOptions (14.0f, juce::Font::bold));
        title.setColour (juce::Label::textColourId, juce::Colour (0xffffb23e));
        addAndMakeVisible (title);

        route.addItem ("MIDI: OFF (sequencer tracks only)", 1);
        for (int ch = 1; ch <= 16; ++ch)
            route.addItem ("MIDI CH " + juce::String (ch) + " -> S-9, other channels -> pads", ch + 1);
        route.addItem ("ALL MIDI -> S-9 + pads", 18);
        route.addItem ("ALL MIDI -> S-9 only", 19);
        route.setSelectedId (processor.s9Route.load() + 1, juce::dontSendNotification);
        route.onChange = [this] { processor.s9Route.store (route.getSelectedId() - 1); };
        route.setTooltip ("Which incoming MIDI plays the S-9 engine. CLASSIC SEQ tracks set to S-9 play it whatever this says.");
        addAndMakeVisible (route);

        levelLabel.setText ("LEVEL", juce::dontSendNotification);
        levelLabel.setColour (juce::Label::textColourId, juce::Colour (0xff8b939c));
        addAndMakeVisible (levelLabel);
        level.setSliderStyle (juce::Slider::LinearHorizontal);
        level.setTextBoxStyle (juce::Slider::TextBoxRight, false, 62, 20);
        level.setRange (-60.0, 12.0, 0.1);
        level.setTextValueSuffix (" dB");
        level.setValue (processor.s9GainDb.load(), juce::dontSendNotification);
        level.onValueChange = [this] { processor.s9GainDb.store ((float) level.getValue()); };
        addAndMakeVisible (level);

        through.setButtonText ("THRU 3060 BUS");
        through.setTooltip ("Through the 3060 bus: drive, DAC, NAM, tone and filter shape the S-9 too");
        through.setToggleState (processor.s9ThroughBus.load(), juce::dontSendNotification);
        through.onClick = [this] { processor.s9ThroughBus.store (through.getToggleState()); };
        through.setColour (juce::ToggleButton::textColourId, juce::Colour (0xffdde3ea));
        addAndMakeVisible (through);

        editor.reset (processor.s9Engine().createEditorAndMakeActive());
        if (editor != nullptr)
        {
            // Fit the screen: the engine's editor keeps its 1280 x 860 design ratio.
            if (const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
            {
                const auto area = d->userBounds;
                const int maxW = juce::jmin (area.getWidth() - 40, (area.getHeight() - kStrip - 90) * 1280 / 860);
                if (maxW > 0 && editor->getWidth() > maxW)
                    editor->setSize (juce::jmax (800, maxW), juce::jmax (800, maxW) * 860 / 1280);
            }
            addAndMakeVisible (*editor);
        }

        setSize (juce::jmax (900, editor != nullptr ? editor->getWidth() : 900),
                 kStrip + (editor != nullptr ? editor->getHeight() : 600));
        startTimerHz (4);
    }

    ~Content() override
    {
        stopTimer();
        if (editor != nullptr)
        {
            removeChildComponent (editor.get());
            editor.reset();   // tells the engine its editor is gone
        }
    }

    Sector9Editor* engineEditor() const { return dynamic_cast<Sector9Editor*> (editor.get()); }

    void fitInto (int width, int height) override
    {
        if (editor == nullptr) { setSize (width, height); return; }
        editor->setResizable (false, false);      // the main window sets the size
        const int w = juce::jmax (800, juce::jmin (width, (height - kStrip) * 1280 / 860));
        editor->setSize (w, w * 860 / 1280);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff07080b));
        g.setColour (juce::Colour (0xff262b33));
        g.drawHorizontalLine (kStrip - 1, 0.0f, (float) getWidth());
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto strip = r.removeFromTop (kStrip).reduced (8, 5);
        title.setBounds (strip.removeFromLeft (220));
        route.setBounds (strip.removeFromLeft (330));
        strip.removeFromLeft (12);
        levelLabel.setBounds (strip.removeFromLeft (54));
        level.setBounds (strip.removeFromLeft (juce::jlimit (130, 210, strip.getWidth() - 160)));
        strip.removeFromLeft (12);
        through.setBounds (strip);
        if (editor != nullptr)
            editor->setBounds (r.withSize (editor->getWidth(), editor->getHeight()));
    }

    void childBoundsChanged (juce::Component* child) override
    {
        if (child == editor.get() && editor != nullptr)
        {
            const int w = juce::jmax (900, editor->getWidth());
            const int h = kStrip + editor->getHeight();
            if (w != getWidth() || h != getHeight())
                setSize (w, h);
        }
    }

private:
    void timerCallback() override
    {
        // Another view (or a loaded project) may have changed these.
        if (route.getSelectedId() != processor.s9Route.load() + 1)
            route.setSelectedId (processor.s9Route.load() + 1, juce::dontSendNotification);
        if (std::abs (level.getValue() - processor.s9GainDb.load()) > 0.05 && ! level.isMouseButtonDown())
            level.setValue (processor.s9GainDb.load(), juce::dontSendNotification);
        if (through.getToggleState() != processor.s9ThroughBus.load())
            through.setToggleState (processor.s9ThroughBus.load(), juce::dontSendNotification);
    }

    static constexpr int kStrip = 36;
    MPC3060AudioProcessor& processor;
    juce::Label title, levelLabel;
    juce::ComboBox route;
    juce::Slider level;
    juce::ToggleButton through;
    juce::TooltipWindow tips { this, 600 };
    std::unique_ptr<juce::AudioProcessorEditor> editor;
};

//==============================================================================
S9Window::S9Window (MPC3060AudioProcessorEditor& o, MPC3060AudioProcessor& p, bool docked)
    : juce::DocumentWindow ("SECTOR 3060 - S-9 ENGINE", juce::Colour (0xff07080b), juce::DocumentWindow::allButtons, ! docked),
      owner (o), processor (p)
{
    if (docked) { setDropShadowEnabled (false); setContentOwned (new Content (processor), false); return; }
    setUsingNativeTitleBar (true);
    setContentOwned (new Content (processor), true);
    setResizable (false, false);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
    useSoftwareRenderer();
    toFront (true);
}

void S9Window::showPage (int page, int pad)
{
    auto* content = dynamic_cast<Content*> (getContentComponent());
    if (auto* e = content != nullptr ? content->engineEditor() : nullptr)
    {
        e->state().pad = juce::jlimit (0, Sector9Processor::numPads - 1, pad);
        e->state().notify();
        if (page >= 0)
            e->showPage (page);
    }
}

int S9Window::selectedPad() const
{
    auto* content = dynamic_cast<Content*> (getContentComponent());
    auto* e = content != nullptr ? content->engineEditor() : nullptr;
    return e != nullptr ? e->state().pad : -1;
}

/* Inside a DAW, this second top-level window of the plugin could turn black
   with JUCE's Direct2D renderer. The software renderer (GDI) draws it the same
   way everywhere; the engine's UI is light enough for it. */
void S9Window::useSoftwareRenderer()
{
    if (auto* peer = getPeer())
    {
        const auto engines = peer->getAvailableRenderingEngines();
        const int software = engines.indexOf ("Software Renderer");
        peer->setCurrentRenderingEngine (software >= 0 ? software : 0);
    }
    repaint();
}

void S9Window::activeWindowStatusChanged()
{
    juce::DocumentWindow::activeWindowStatusChanged();
    if (auto* c = getContentComponent())
        c->repaint();   // a full redraw whenever it comes back
}

void S9Window::visibilityChanged()
{
    juce::DocumentWindow::visibilityChanged();
    if (isShowing())
        useSoftwareRenderer();
}

S9Window::~S9Window()
{
    clearContentComponent();
}

void S9Window::closeButtonPressed()
{
    owner.closePopWindow ("s9");
}
