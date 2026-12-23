#include "RefSysWindow.h"

#include "MainPages.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"

namespace
{
const juce::Colour kBg (0xff0b0d12), kPanel (0xff151922), kInk (0xffd8dde8),
                   kDim (0xff7d8597), kCyan (0xff38d9f5), kPink (0xffff3fa4);
}

class RefSysWindow::Content final : public juce::Component,
                                    public FitsMainPage
{
public:
    explicit Content (MPC3060AudioProcessor& p)
    {
        onBtn.setClickingTogglesState (true);
        onBtn.setColour (juce::TextButton::buttonColourId, kPanel);
        onBtn.setColour (juce::TextButton::buttonOnColourId, kCyan.withAlpha (0.85f));
        onBtn.setColour (juce::TextButton::textColourOffId, kDim);
        onBtn.setColour (juce::TextButton::textColourOnId, kBg);
        onBtn.onStateChange = [this] { onBtn.setButtonText (onBtn.getToggleState() ? "REFERENCE SYSTEM ON" : "REFERENCE SYSTEM OFF"); };
        onBtn.setTooltip ("The whole SECTOR 3060 mix (pads and S-9) plays on the reference system, before the limiter");
        addAndMakeVisible (onBtn);
        onAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (p.apvts, "ref_on", onBtn);
        onBtn.onStateChange();

        const char* ids[]   { "ref_room", "ref_stage", "ref_wall", "ref_mix" };
        const char* names[] { "ROOM", "STAGE", "WALL BASS", "MIX" };
        const char* tips[]  { "Early reflections from the side and back walls (7 to 27 ms), for depth",
                              "Width with a locked centre: the speakers disappear",
                              "Boundary bass from the front wall: 0 to +5 dB at 90 Hz",
                              "Dry mix / reference system" };
        for (int k = 0; k < 4; ++k)
        {
            auto& s = knobs[(size_t) k];
            s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 18);
            s.setColour (juce::Slider::rotarySliderFillColourId, k == 3 ? kPink : kCyan);
            s.setColour (juce::Slider::rotarySliderOutlineColourId, kPanel.brighter (0.25f));
            s.setColour (juce::Slider::thumbColourId, kInk);
            s.setColour (juce::Slider::textBoxTextColourId, kInk);
            s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            s.setTooltip (tips[k]);
            addAndMakeVisible (s);
            atts[(size_t) k] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (p.apvts, ids[k], s);
            auto& l = labels[(size_t) k];
            l.setText (names[k], juce::dontSendNotification);
            l.setJustificationType (juce::Justification::centred);
            l.setColour (juce::Label::textColourId, kDim);
            l.setFont (juce::FontOptions (12.0f, juce::Font::bold));
            addAndMakeVisible (l);
        }
        setSize (520, 300);
    }

    void fitInto (int, int) override { setSize (520, 300); }
    float largest() const override { return 1.7f; }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (kBg);
        g.setColour (kInk);
        g.setFont (juce::FontOptions (17.0f, juce::Font::bold));
        g.drawText ("REFERENCE SYSTEM", 20, 14, 300, 22, juce::Justification::centredLeft);
        g.setColour (kDim);
        g.setFont (juce::FontOptions (12.0f));
        g.drawFittedText ("Your mix on an ultra-high-end hi-fi rig in a listening room: full-range towers near "
                          "the wall, linear monoblocks, low-loss cabling. Zero latency, no compression.",
                          20, 38, getWidth() - 40, 32, juce::Justification::topLeft, 2);
        g.setColour (kPanel);
        g.fillRoundedRectangle (juce::Rectangle<float> (14.0f, 120.0f, (float) getWidth() - 28.0f, 166.0f), 8.0f);
    }

    void resized() override
    {
        onBtn.setBounds (20, 78, getWidth() - 40, 32);
        const int w = (getWidth() - 40) / 4;
        for (int k = 0; k < 4; ++k)
        {
            labels[(size_t) k].setBounds (20 + k * w, 128, w, 18);
            knobs[(size_t) k].setBounds (20 + k * w + 6, 148, w - 12, 130);
        }
    }

private:
    juce::TextButton onBtn { "REFERENCE SYSTEM OFF" };
    std::array<juce::Slider, 4> knobs;
    std::array<juce::Label, 4> labels;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> onAtt;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 4> atts;
    juce::TooltipWindow tips { this, 600 };
};

RefSysWindow::RefSysWindow (MPC3060AudioProcessorEditor& o, MPC3060AudioProcessor& p, bool docked)
    : juce::DocumentWindow ("SECTOR 3060 - REF SYS", kBg, juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton, ! docked),
      owner (o)
{
    if (docked) { setDropShadowEnabled (false); setContentOwned (new Content (p), false); return; }
    setUsingNativeTitleBar (true);
    setContentOwned (new Content (p), true);
    setResizable (false, false);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
    useSoftwareRenderer();
    toFront (true);
}

// Same reason as S9Window: a second top-level plugin window can turn black
// with Direct2D inside a DAW; the software renderer draws it everywhere.
void RefSysWindow::useSoftwareRenderer()
{
    if (auto* peer = getPeer())
    {
        const auto engines = peer->getAvailableRenderingEngines();
        const int software = engines.indexOf ("Software Renderer");
        peer->setCurrentRenderingEngine (software >= 0 ? software : 0);
    }
    repaint();
}

void RefSysWindow::activeWindowStatusChanged()
{
    juce::DocumentWindow::activeWindowStatusChanged();
    if (auto* c = getContentComponent())
        c->repaint();
}

void RefSysWindow::visibilityChanged()
{
    juce::DocumentWindow::visibilityChanged();
    if (isShowing())
        useSoftwareRenderer();
}

RefSysWindow::~RefSysWindow()
{
    clearContentComponent();
}

void RefSysWindow::closeButtonPressed()
{
    owner.closePopWindow ("refsys");
}
