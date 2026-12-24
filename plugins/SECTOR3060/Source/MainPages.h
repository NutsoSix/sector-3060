#pragma once

// The pages inside the main window: SEQUENCE, SWING, PROGRAM, LIBRARY and the
// native ones, under a tab bar whose first tab goes back to the pads. Each page
// is the content of its window class, built "docked": that window never appears
// on the desktop, its content is shown here. OWN WINDOW opens the real window.

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

// A page with its own shape says how it fits an area (it may stay smaller).
struct FitsMainPage
{
    virtual ~FitsMainPage() = default;
    virtual void fitInto (int width, int height) = 0;
    virtual float largest() const { return 1.0f; }    // a small panel may be drawn bigger
};

class MainPages final : public juce::Component
{
public:
    struct Tab { juce::String page, name; };

    // choose: a tab was clicked ("" = the pads). ownWindow: open this page as its own window.
    MainPages (std::vector<Tab> list, std::function<void (const juce::String&)> choose,
               std::function<void (const juce::String&)> ownWindow)
        : tabs (std::move (list))
    {
        setOpaque (true);
        for (const auto& t : tabs)
        {
            auto* b = buttons.add (new juce::TextButton (t.name));
            b->setColour (juce::TextButton::buttonColourId, juce::Colour (0xff1b1e24));
            b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffffb23e));
            b->setColour (juce::TextButton::textColourOffId, juce::Colour (0xffdde3ea));
            b->setColour (juce::TextButton::textColourOnId, juce::Colour (0xff14161a));
            b->setWantsKeyboardFocus (false);
            b->onClick = [choose, page = t.page] { choose (page); };
            addAndMakeVisible (b);
        }
        own.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff101216));
        own.setColour (juce::TextButton::textColourOffId, juce::Colour (0xff8b939c));
        own.setWantsKeyboardFocus (false);
        own.onClick = [this, ownWindow] { if (current.isNotEmpty()) ownWindow (juce::String (current)); };
        addAndMakeVisible (own);
    }

    ~MainPages() override { show ({}, nullptr); }

    const juce::String& page() const noexcept { return current; }

    void show (const juce::String& page, juce::Component* newContent)
    {
        if (content != nullptr && content != newContent)
            content->setVisible (false);
        current = page;
        content = newContent;
        for (int i = 0; i < buttons.size(); ++i)
            buttons[i]->setToggleState (tabs[(size_t) i].page == page, juce::dontSendNotification);
        if (content != nullptr)
        {
            if (content->getParentComponent() != this)
                addChildComponent (content.getComponent());
            resized();
            content->setVisible (true);
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff08090b));
        g.setColour (juce::Colour (0xff3a3f46));
        g.drawHorizontalLine (kBar - 1, 0.0f, (float) getWidth());
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto bar = r.removeFromTop (kBar).reduced (4, 4);
        own.setBounds (bar.removeFromRight (juce::jmin (110, bar.getWidth() / 7)));
        bar.removeFromRight (8);
        // Tabs share the bar by the length of their names.
        int letters = 0;
        for (const auto& t : tabs) letters += t.name.length() + 3;
        const int width = juce::jmin (bar.getWidth(), letters * 11);
        int x = 0, done = 0;
        for (int i = 0; i < buttons.size(); ++i)
        {
            done += tabs[(size_t) i].name.length() + 3;
            const int end = width * done / juce::jmax (1, letters);
            buttons[i]->setBounds (bar.getX() + x, bar.getY(), end - x - 3, bar.getHeight());
            x = end;
        }

        if (content == nullptr || r.isEmpty()) return;
        if (auto* fits = dynamic_cast<FitsMainPage*> (content.getComponent()))
        {
            content->setTransform ({});
            fits->fitInto (r.getWidth(), r.getHeight());
            const float scale = juce::jmin (fits->largest(), (float) r.getWidth() / (float) juce::jmax (1, content->getWidth()),
                                                  (float) r.getHeight() / (float) juce::jmax (1, content->getHeight()));
            const float x0 = (float) r.getX() + ((float) r.getWidth() - scale * (float) content->getWidth()) * 0.5f;
            const float y0 = (float) r.getY() + ((float) r.getHeight() - scale * (float) content->getHeight()) * 0.5f;
            content->setTopLeftPosition (0, 0);
            content->setTransform (juce::AffineTransform::scale (scale).translated (std::floor (x0), std::floor (y0)));
        }
        else
            content->setBounds (r);
    }

    // The main window's drawing: JUCE's Direct2D renderer can turn black inside a DAW (a page then shows as a
    // black box), so while a page is up the window draws with the software renderer, as the own windows do.
    // The host makes a new window whenever it shows the plugin again, hence both callbacks.
    void visibilityChanged() override { useSoftwareRenderer(); }
    void parentHierarchyChanged() override { useSoftwareRenderer(); }

    void useSoftwareRenderer()
    {
        if (! isVisible()) return;
        if (auto* peer = getPeer())
            if (const int software = peer->getAvailableRenderingEngines().indexOf ("Software Renderer");
                software >= 0 && peer->getCurrentRenderingEngine() != software)
                peer->setCurrentRenderingEngine (software);
        repaint();
    }

    static constexpr int kBar = 32;

private:
    std::vector<Tab> tabs;
    juce::OwnedArray<juce::TextButton> buttons;
    juce::TextButton own { "OWN WINDOW" };
    juce::String current;
    juce::Component::SafePointer<juce::Component> content;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainPages)
};
