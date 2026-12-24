#pragma once
/* SECTOR 3060: the SECTOR-9 engine inside the MPC 3060 processor.

   - S9ForwardParam: each of the engine's own parameters appears to the host as
     an "s9_<id>" parameter of SECTOR 3060, so the whole engine can be automated.
     Host -> engine through setValue; engine UI / state -> host through the
     engine parameter's listener (with gestures).
   - S9Window: the engine's full editor (every SECTOR-9 page) in its own window,
     under a strip that sets how the two engines share MIDI and audio. */

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

class MPC3060AudioProcessor;
class MPC3060AudioProcessorEditor;

class S9ForwardParam final : public juce::AudioProcessorParameterWithID,
                             private juce::AudioProcessorParameter::Listener
{
public:
    explicit S9ForwardParam (juce::RangedAudioParameter& t);
    ~S9ForwardParam() override { detach(); }

    void detach();   // before the engine goes away

    float getValue() const override                         { return target != nullptr ? target->getValue() : 0.0f; }
    void  setValue (float v) override;
    float getDefaultValue() const override                  { return target != nullptr ? target->getDefaultValue() : 0.0f; }
    int   getNumSteps() const override                      { return target != nullptr ? target->getNumSteps() : 0x7fffffff; }
    bool  isDiscrete() const override                       { return target != nullptr && target->isDiscrete(); }
    bool  isBoolean() const override                        { return target != nullptr && target->isBoolean(); }
    juce::String getText (float v, int len) const override  { return target != nullptr ? target->getText (v, len) : juce::String(); }
    float getValueForText (const juce::String& t) const override { return target != nullptr ? target->getValueForText (t) : 0.0f; }
    juce::String getLabel() const override                  { return target != nullptr ? target->getLabel() : juce::String(); }
    juce::StringArray getAllValueStrings() const override   { return target != nullptr ? target->getAllValueStrings() : juce::StringArray(); }

private:
    void parameterValueChanged (int, float v) override;
    void parameterGestureChanged (int, bool starting) override;

    juce::RangedAudioParameter* target = nullptr;
    std::atomic<int> fromHost { 0 };
};

class S9Window final : public juce::DocumentWindow
{
public:
    S9Window (MPC3060AudioProcessorEditor& owner, MPC3060AudioProcessor& processor, bool docked = false);
    ~S9Window() override;
    void closeButtonPressed() override;
    void activeWindowStatusChanged() override;
    void visibilityChanged() override;
    void showPage (int page, int pad);     // an S-9 ENGINE page (Sector9Editor::showPage) with this pad selected
    int  selectedPad() const;

private:
    void useSoftwareRenderer();
    class Content;
    MPC3060AudioProcessorEditor& owner;
    MPC3060AudioProcessor& processor;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (S9Window)
};
