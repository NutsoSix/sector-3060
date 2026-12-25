#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <vector>

#include "midi2/NoteDetail.h"
#include "dsp/Params.h"
#include "dsp/PadRig.h"
#include "dsp/ReferenceSystem.h"
#include "dsp/SampleStore.h"
#include "dsp/Voice.h"
#include "dsp/BusStages.h"
#include "dsp/NamMatrix.h"
#include "dsp/AbletonPreset.h"
#include "dsp/Groove.h"
#include "dsp/Seq.h"
#include "dsp/AbletonLive.h"
#include "Library.h"

#include <functional>
#include "dsp/nam/NamLoader.h"

class Sector9Processor;
class S9ForwardParam;
struct S9Source;

class MPC3060AudioProcessor : public juce::AudioProcessor,
                              private juce::Timer
{
public:
    MPC3060AudioProcessor();
    ~MPC3060AudioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Factory Kit"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    /* ---- UI bridge --------------------------------------------------------- */
    juce::var getSnapshot();
    juce::var getPadState (int pad) const;
    juce::var setPadState (int pad, const juce::var& state);
    juce::var capturePadMemory (int pad);
    juce::var clearPadMemory (int pad);
    juce::var getPeaks (int pad, int buckets) const;
    juce::var getMeter() const;
    juce::var getNamInfo() const;
    juce::var getMatrixState() const;
    juce::var selectMatrixDest (int dest);
    juce::var rememberMatrixAmount (float amount);

    void triggerPad (int pad, float velocity);
    void selectPad (int pad);
    void setBank (int bank);
    int  getBank() const noexcept { return activeBank.load (std::memory_order_relaxed); }
    int  getSelectedPad() const noexcept { return selectedPad.load (std::memory_order_relaxed); }

    void panic();

    /* ---- NAM matrix -------------------------------------------------------- */
    void setNamModel (const juce::String& modelName, int status);
    void loadNamModelFromFile (const juce::File& file);
    void loadNamModelFromData (const juce::String& fileName, const juce::String& base64);
    void clearNamModel();
    juce::String getNamModelName() const { return namModelName; }

    /* ---- sample library ---------------------------------------------------- */
    juce::File getSampleDirectory() const;
    juce::var importSampleFile (int pad, const juce::File& file);
    juce::var importSampleFromBase64 (int pad, const juce::String& filename,
                                      const juce::String& base64);
    void clearPad (int pad);
    void clearAllPads();

    bool isPadMissing (int pad) const noexcept;
    juce::String getPadSampleName (int pad) const;

    /* ---- Ableton / DAW exchange (v1.4.1) ------------------------------------
       Out: render pads "as played" (voice + MPC bus, without the NAM model and
       limiter) to WAV files the editor drags into the DAW. Each drag gets its
       own folder, so a later drag never overwrites a file a Live set uses.
       In: a Live .adg/.adv/.alc preset's samples onto the pads of the active
       bank (Drum Rack pads keep their note layout). */
    juce::StringArray exportSlotsForDrag (const juce::Array<int>& slots, juce::String& folder);
    juce::var importAbletonPreset (int pad, const juce::String& fileName, const juce::String& base64);

    /* v1.6.0: any Live document (.adg .adv .alc .als .agr). args: name,
       base64, target (kit | notes | both), program, pad (slot in the program
       to start a non-drum kit at), seq, track. */
    juce::var importLive (const juce::var& args);

    /* v1.6.0 LIBRARY (PluginProcessorLibrary.cpp): sources, search, disk
       images (SECTOR-9 readers), audition, loading, managed samples, history. */
    juce::var libraryCommand (const juce::String& cmd, const juce::var& args);

    /* ---- MPC groove for DAW MIDI (v1.4.1, dsp/Groove.h) --------------------- */
    juce::var getGrooveState() const;
    juce::var setGrooveState (const juce::var& state);
    juce::var applyGrooveLayout (int layout);
    juce::File exportGrooveFile();   // Ableton .agr of the current global swing

    /* ---- CLASSIC SEQ (v1.5.0, dsp/Seq.h, PluginProcessorSeq.cpp) -------------
       Programs (4 kits x 64 pads), sequences (64 x 16 tracks), songs. One
       command entry point serves the pop-out windows. */
    juce::var seqCommand (const juce::String& command, const juce::var& args);
    juce::File exportSequenceMidi (int seqIndex, int track, bool baked);
    int  getActiveProgram() const noexcept { return activeProgram.load (std::memory_order_relaxed); }
    juce::var importSampleToProgramPad (int program, int programPad, const juce::File& file);
    juce::var loadProgramFile (int program, const juce::File& file);

    /* ---- SECTOR 3060: the SECTOR-9 engine (PluginProcessorS9.cpp) ----------
       s9Route: 0 MIDI off (sequencer tracks only), 1-16 that channel plays the
       engine and the others the pads, 17 all MIDI to both, 18 all to S-9 only. */
    static constexpr int kS9RouteAll = 17, kS9RouteOnly = 18;
    Sector9Processor& s9Engine() { return *s9; }
    std::atomic<int>   s9Route { 2 };
    std::atomic<float> s9GainDb { 0.0f };
    std::atomic<bool>  s9ThroughBus { true };    // new instances: the S-9 through the MPC's DAC, drive and NAM. Projects keep theirs.
    juce::var s9Load (const juce::var& args);

    /* The main page's S-9 controls (PluginProcessorS9Face.cpp). */
    std::atomic<int>   faceHit { 0 };    // a click on the S-9 side for the recorder: note << 8 | velocity 1-127
    juce::File         s9DropFolder;     // for tests: where dropped files are kept (empty = Documents/SECTOR-9/Dropped)
    juce::var s9FaceCommand (const juce::String& cmd, const juce::var& args);
    void addS9FaceSnapshot (juce::DynamicObject& root);

    /* PAD SOURCE (1.2.0): what the 16 pads on the main panel, and the MIDI
       that ROUTE gives the pads, play. Switches set the S-9 engine's own
       PADS / KEYS mode to match; the engine's mode changing (S-9 window, a
       program load, automation) moves the source with it. */
    enum PadSource
    {
        kSrcMpc = 0,      // the 3060 pads
        kSrcS9Pads,       // S-9 pads 1-16 (every bank)
        kSrcS9Keys,       // S-9 keys: pad = note 36 + bank pad (A01 = C1 … D16)
        kSrcS9Split,      // S-9 pads on 36-51, keys on every other note
        kSrcLayer,        // MPC + S-9 pads, both sound
        kSrcSmart,        // MPC where a pad is loaded, S-9 pad where it is empty
        kSrcMpcKeys,      // MPC pads on 36-99, S-9 keys on every other note
        kNumPadSources
    };
    /* One sound per pad (PluginProcessorOnePad.cpp): the MPC and S-9 pads are the same pads.
       False only for an older project that used the S-9's own pads, until MERGE. */
    std::atomic<bool> onePad { false };
    enum { kKeysProgram = -1, kKeysOff = -2 };       // else a pad of the active program, 0..63
    std::atomic<int> keysFrom { kKeysProgram };      // what the keys (and the pads set to KEY) play
    juce::var onePadCommand (const juce::String& cmd, const juce::var& args);
    juce::var mergeOnePad();
    void setOnePad (bool on);                        // off: the pads apart, as in an older project
    void syncOnePad();                               // padN parameters <-> the bank on screen
    void viewOnePad (int pad);
    bool dacBusy() const;                            // a sound is being rendered through the S-9's DAC
    float programStripValue (const juce::String& id) const;
    void addOnePadSnapshot (juce::DynamicObject& root) const;

    static const char* padSourceName (int source);
    int  getPadSource() const noexcept { return padSource.load (std::memory_order_relaxed); }
    void setPadSource (int source);              // message thread: also sets the S-9 mode
    void syncPadSourceFromEngine();              // message thread: follow the S-9 mode
    juce::String lastPadSourceNote;              // why the source last changed by itself, for the UI
    void addPadSourceSnapshot (juce::DynamicObject& root);   // message thread: getSnapshot's PAD SOURCE fields

private:
    struct OneState;
    std::shared_ptr<OneState> one;
    bool lastS9SetOk = true;                         // message thread: the last sound put on a pad from the S-9's side
    void createOnePad();
    void keepForUndo (const juce::String& what, const std::vector<int>& slots, int group = 0);
    bool undoOnePad();
    void afterOnePadChange();
    static void adoptLoop (mpc::PadSnapshot& ps, int start, int end, int type, int dwell, int root);
    bool installS9Source (int slot, const S9Source& source, std::function<void (mpc::PadSnapshot&)> adjust = nullptr);
    void padSetFromS9 (int pad, const S9Source& source);
    void serviceDac();
    void addOneToTrigger (int slot, const mpc::PadSnapshot& ps, mpc::VoiceTrigger& t, int key) const;
    float oneRandom() noexcept;
    void addModStart (int slot, mpc::VoiceTrigger& t, float rnd, float held) noexcept;
    void limitDacVoices (const mpc::PadSnapshot& ps) noexcept;
    void controlVoices (int at, int len) noexcept;
    void beginOneBlock (double bpm, bool hasPosition, double ppq, double bar) noexcept;
    void endOneBlock (int numSamples) noexcept;
    int  keysSlot() const noexcept;
    bool padNeedsRelease (int slot) const noexcept;
    void playKey (int64_t time, int note, float velocity, bool on, bool fromSeq) noexcept;
    bool routeToKeys (const juce::MidiMessage& msg, int offset, float velocity, bool& toPads) noexcept;
    bool padAsKey (int slot, float velocity, bool on, int at, int varType, float varValue) noexcept;
    void uiPadPressed (int slot, int64_t at) noexcept;
    void uiPadReleased() noexcept;
    void takeS9PageNotes (int64_t nextBlock) noexcept;
    void notePadHit (int slot) noexcept;
    juce::String oneModText (int slot) const;
    void setOneModText (int slot, const juce::String& text);
    void saveOnePad (juce::ValueTree& tree);
    void loadOnePad (const juce::ValueTree& tree);
    void finishOnePadLoad (const juce::ValueTree& tree);
    void addOnePadState (juce::DynamicObject& o, int slot) const;
    static void readOnePadState (const juce::var& state, mpc::PadSnapshot& ps);
    int  uiUpAfter = -1;                             // audio thread: the mouse went up after this many clicks
    std::vector<float> pastL, pastR;                 // pads past the MPC's bus

    void createS9Engine();
    void destroyS9Engine();
    void prepareS9 (double sampleRate, int blockSize);
    bool routeToS9 (const juce::MidiMessage&, int offset, bool& toPads);
    void queueS9Note (int64_t time, int note, float velocity, bool on);
    void renderS9 (int numSamples, int64_t blockStartClock, float* outL, float* outR, bool throughBus);
    void saveS9State (juce::ValueTree&);
    void loadS9State (const juce::ValueTree&);

    std::unique_ptr<Sector9Processor> s9;
    std::vector<S9ForwardParam*> s9Forwards;
    juce::AudioBuffer<float> s9Buffer;
    juce::MidiBuffer s9Midi;
    struct S9Note { int64_t time = 0; int note = 0; float velocity = 0.0f; bool on = false; };
    std::array<S9Note, 1024> s9Queue {};
    int s9QueueCount = 0;

    std::atomic<int> padSource { kSrcMpc };
    int lastEngineKeys = -1;                       // message thread: the S-9 mode syncPadSourceFromEngine saw
    std::array<uint8_t, 128> noteRoute {};         // audio thread: a held note went to S-9 (1), the pads (2), or both (3)
    std::array<uint8_t, 128> noteS9 {};            // audio thread: the note S-9 got for it
    // Pads path for one MIDI message under the PAD SOURCE: returns true when the 3060 pads still play it.
    bool padSourceMidi (const juce::MidiMessage&, int offset, bool alreadyToS9);
    // A main-panel pad click: true when the 3060 pad plays it (S-9 gets its note queued here).
    bool padSourceClick (int programPad, int slot, float velocity);

    static BusesProperties makeBuses();

    int  activeSlotBase() const noexcept
    {
        return activeProgram.load (std::memory_order_relaxed) * mpc::kSlotsPerProgram
             + activeBank.load (std::memory_order_relaxed) * mpc::kNumPads;
    }

    mpc::GrooveSettings grooveSettings() const noexcept;
    mpc::PadGroove padGrooveOf (const mpc::PadSnapshot& ps) const noexcept;
    void updateLatency();

    struct ScheduledNote
    {
        int64_t time = 0;     // absolute sample clock
        int     slot = 0;     // absolute slot (program x 64 + bank x 16 + pad)
        float   velocity = 0.0f;
        bool    on = true;
        int     varType = -1; // 16 LEVELS variation
        float   varValue = 0.0f;
        bool    fromSeq = false;
        int     key = -1;     // >= 0: a key of KEYS
    };

    void scheduleNote (int64_t time, int slot, float velocity, bool on,
                       int varType = -1, float varValue = 0.0f, bool fromSeq = false, int key = -1);
    void makeTrigger (int slot, int pad, float velocity, mpc::VoiceTrigger& t,
                      int varType = -1, float varValue = 0.0f, int key = -1) const;
    juce::File renderSlotToWav (int slot, const juce::File& dir) const;
    juce::var importSampleToSlot (int slot, const juce::File& file);
    struct UiEvent
    {
        int   type = 0;  // 0 trigger, 1 select pad, 2 bank, 3 panic, 4 program-pad hit, 5 the mouse let go of a pad
        int   pad = 0;
        int   step = 0;
        float velocity = 0.0f;
        bool  on = false;
        int   varType = -1;
        float varValue = 0.0f;
    };

    void pushEvent (const UiEvent& e);
    void drainEvents();

    void triggerVoice (int slot, float velocity, int varType = -1, float varValue = 0.0f, int key = -1);

    // ---- CLASSIC SEQ internals (PluginProcessorSeq.cpp) ---------------------
    void timerCallback() override;
    void publishModel();
    template <typename Fn> void editModel (Fn&& fn, bool undoable = true)
    {
        if (undoable)
            pushUndo();
        fn (model);
        publishModel();
    }
    void pushUndo();
    juce::var seqStateJson (bool full) const;
    juce::var programStateJson (int program) const;
    void drainRecorded();
    void setSequenceParam (int seqIndex);
    void setMuteParam (int track, bool muted);
    int  requestedSequence() const noexcept;
    uint32_t muteMaskFromParams() const noexcept;
    mpc::seq::PlayContext playContext() const noexcept;
    mpc::PadGroove padGrooveFor (int program, int pad) const noexcept;
    void copyProgram (int from, int to);
    void clearProgram (int program);
    juce::var saveProgramFile (int program);
    void renderSeqBlock (double ppqStart, double blockBeats, double samplesPerBeat,
                         bool running, int early, int numSamples);
    void mapLevels (int& programPad, float& velocity, int& varType, float& varValue) const noexcept;
    notedetail::Reader noteDetail;       // velocity finer than MIDI 1.0 (Source/midi2)
    void recordHit (double ppq, int programPad, float velocity, int varType, float varValue, bool on);
    void renderClick (float* outL, float* outR, int numSamples);
    void updatePadSnapshotFromSample (int slot, bool missing);
    juce::var makePadStateJson (int slot) const;

    std::unique_ptr<mpc::SampleData> loadSampleFile (const juce::File& file,
                                                     juce::String& error, bool stereo = false);
    void installSampleAsync (int slot, const juce::File& file,
                             const juce::String& displayName,
                             const juce::String& libraryRef,
                             std::function<void (mpc::PadSnapshot&)> adjust = nullptr,
                             std::function<void (const mpc::SampleData*)> installed = nullptr,
                             bool restoring = false);     // a project or program: the pad's settings are already there
public:
    static std::vector<juce::File> resolveAbletonRefs (const std::vector<mpc::AbletonSampleRef>& refs,
                                                       const juce::Array<juce::File>& extraRoots = {});
private:
    juce::var loadLiveKit (mpc::LiveKit kit, int program, int startPad,
                           const juce::File& docFolder = {}, const juce::String& source = {});

    // Library internals
    mpc::LibraryState& library();
    void noteSampleMeta (const juce::String& ref, const juce::String& name,
                         const juce::String& file, const juce::String& source);
    // v1.6.0: a kit or disk program loaded into a program that still holds
    // other samples adds its name ("808 CORE + S1000 DRUMS"); into an empty
    // (or fully replaced) program it becomes the name.
    juce::String joinedProgramName (int program, const juce::String& add, const std::vector<int>& replacedSlots) const;
    int beginImport (const juce::String& what, const juce::String& source,
                     const std::vector<int>& slots, bool notes = false);
    juce::var installFileToSlot (int slot, const juce::File& src,
                                 std::function<void (mpc::PadSnapshot&)> adjust, const juce::String& source);
    void setPreview (std::unique_ptr<mpc::PreviewClip> clip);
    void renderPreview (float* l, float* r, int n) noexcept;
    void freeRetiredPreviews();
    juce::var diskState (const mpc::LibSource& s);
    void mountDisk (const juce::String& id);
    std::shared_ptr<disk::Image> diskImage (const juce::String& id);
    void restoreSamplesFromState();

    void cacheParameters();
    juce::var anvilStateJson (int program, int pad) const;
    juce::var anvilCommand (const juce::String& cmd, const juce::var& args);
    void writePadState (const mpc::PadSnapshot& s, juce::ValueTree& target) const;
    void readPadState (const juce::ValueTree& source, mpc::PadSnapshot& s) const;

    mpc::ParamPointers params;
    mpc::PadStateStore padStore;
    mpc::SampleArena samples;
    mpc::NamMatrix matrixMemory;

    std::array<mpc::Voice, mpc::kMaxVoices> voices {};
    mpc::AnvilRack<mpc::kMaxVoices> anvilRack;      // the ANVIL strips of the pads that have one on
    std::array<std::atomic<bool>, mpc::kNumSlots> missing {};
    std::array<std::atomic<uint32_t>, mpc::kNumSlots> padActivity {};
    std::array<std::atomic<float>, mpc::kNumSlots> padVelocity {};

    mpc::JitterSource jitter;
    mpc::DriveStage drive;
    mpc::ConverterStage converter;
    mpc::EngineTone engineTone;
    mpc::OutputFilter filter;
    mpc::MasterLimiter limiter;
    // v1.6.0 REFERENCE SYSTEM on the master, before the limiter (zero latency).
    mpc::ReferenceSystem refSys;
    std::vector<float> refDryL, refDryR;
    bool refWasOn = false;
    std::atomic<float>* pRefOn = nullptr; std::atomic<float>* pRefRoom = nullptr;
    std::atomic<float>* pRefStage = nullptr; std::atomic<float>* pRefWall = nullptr;
    std::atomic<float>* pRefMix = nullptr;
    void processReferenceSystem (float* l, float* r, int n) noexcept;

    juce::AudioFormatManager formatManager;
    juce::ThreadPool importPool { 1 };
    std::shared_ptr<std::atomic<bool>> aliveFlag;

    double currentSampleRate = 48000.0;
    int    currentBlockSize = 512;
    mpc::RenderContext activeRenderContext;

    std::atomic<int>  activeBank { 0 };
    std::atomic<int>  activeProgram { 0 };
    std::atomic<int>  selectedPad { 0 };
    juce::RangedAudioParameter* faceGesture = nullptr;   // message thread: the S-9 knob being dragged on the main page
    int               faceNote = -1;                     // message thread: the S-9 note held from the main page
    std::atomic<int>  voiceCount { 0 };
    std::atomic<float> meterL { 0.0f };
    std::atomic<float> meterR { 0.0f };
    std::atomic<float> gainReduction { 0.0f };
    std::atomic<uint32_t> cpuLoad { 0 };
    std::atomic<int>  namStatus { 0 }; // 0 none, 1 loaded, 2 approx, 3 bypassed

    juce::String namModelName;

    /* Real NAM inference. Loading happens on namPool; the finished chains are
       published on the message thread and read by the audio thread through
       atomics. Old chains are kept alive past the swap so a block already
       inside process() never sees freed memory. */
    std::shared_ptr<NamChain> activeNamL;
    std::shared_ptr<NamChain> activeNamR;
    std::atomic<NamChain*> activeNamLPtr { nullptr };
    std::atomic<NamChain*> activeNamRPtr { nullptr };
    struct RetiredNam { std::shared_ptr<NamChain> chain; juce::uint32 time = 0; };
    std::vector<RetiredNam> retiredNam;
    juce::ThreadPool namPool { 1 };
    std::atomic<bool> namLoading { false };
    std::atomic<int> namRequest { 0 };
    std::atomic<float> namOutputGain { 1.0f };
    juce::String namError;
    juce::String namPath;

    void retireNamChains();

    // ---- groove: global settings (message thread writes, audio thread reads)
    std::atomic<int>   grooveGrid { (int) mpc::SwingGrid::Sixteenths };
    std::atomic<int>   grooveSteps { (int) mpc::SwingSteps::WholePercent };
    std::atomic<int>   grooveEarly { (int) mpc::EarlyMode::Off };
    std::atomic<bool>  groovePpq96 { false };
    std::atomic<bool>  grooveLive { false };
    std::atomic<float> grooveAccent { 0.0f };
    std::atomic<int>   earlySamples { 1200 };

    // ---- groove: note queue (audio thread only)
    static constexpr int kQueueCapacity = 1024;
    std::array<ScheduledNote, kQueueCapacity> noteQueue {};
    int     noteQueueCount = 0;
    int64_t sampleClock = 0;
    std::array<int64_t, 128> noteDelay {};
    std::array<int64_t, 128> noteOnAt {};
    std::array<int, 128> noteSlot {};
    bool    wasPlaying = false;
    int64_t liveAnchor = -1;
    int64_t lastLiveNote = -1;

    struct UiTrigger { int slot = 0; float velocity = 0.0f; int programPad = 0; int varType = -1; float varValue = 0.0f; bool mainPanel = false; };
    std::array<UiTrigger, 64> uiTriggers {};
    int uiTriggerCount = 0;

    // ---- CLASSIC SEQ: model (message thread) and its published copy ----------
    mpc::seq::Model model;                               // message thread
    std::unique_ptr<mpc::seq::Model> liveOwner;          // what the audio thread reads
    std::atomic<const mpc::seq::Model*> liveModel { nullptr };
    struct RetiredModel { std::unique_ptr<mpc::seq::Model> m; juce::uint32 time = 0; };
    std::vector<RetiredModel> retiredModels;

    // ---- v1.6.0 LIBRARY -------------------------------------------------------------
    std::unique_ptr<mpc::LibraryState> lib;
    std::atomic<int> pendingInstalls { 0 };
    std::unique_ptr<mpc::PreviewClip> previewOwned;               // message thread
    std::atomic<mpc::PreviewClip*> previewClip { nullptr };      // read by the audio thread
    struct RetiredPreview { std::unique_ptr<mpc::PreviewClip> clip; juce::uint32 time = 0; };
    std::vector<RetiredPreview> retiredPreviews;
    mpc::PreviewClip* previewPlaying = nullptr;                   // audio thread
    double previewPos = 0.0;                                      // audio thread
    std::vector<mpc::seq::Model> undoStack, redoStack;
    juce::CriticalSection modelLock;                     // publish / retire bookkeeping
    std::atomic<int> modelVersion { 0 };
    struct OpenNote { int seq = 0; int track = 0; int tick = 0; };
    std::map<int, OpenNote> openRecorded;                // pad -> recorded note awaiting its note-off

    std::atomic<float>* seqParam = nullptr;
    std::array<std::atomic<float>*, mpc::seq::kTracks> muteParams {};

    // settings (message thread writes, audio thread reads)
    std::atomic<int>   seqSync { 0 };          // 0 follow DAW, 1 free (own clock only)
    std::atomic<bool>  seqEnabled { true };    // internal sequencer plays
    std::atomic<bool>  freePlay { false };     // own clock running (PLAY in the window)
    std::atomic<bool>  songMode { false };
    std::atomic<int>   recMode { 0 };          // 0 off, 1 REC (replace), 2 OVERDUB
    std::atomic<int>   recTrack { 0 };
    std::atomic<int>   metroMode { 1 };        // 0 off, 1 while recording, 2 always
    std::atomic<float> metroLevel { 0.5f };
    std::atomic<bool>  countIn { true };
    std::atomic<int>   repeatValue { mpc::seq::Nv16 };
    std::atomic<uint64_t> repeatMask { 0 };    // held program pads (note repeat)
    std::atomic<float> repeatVel { 0.8f };
    std::atomic<bool>  levelsOn { false };
    std::atomic<int>   levelsType { 0 };
    std::atomic<int>   levelsSource { 0 };     // program pad
    std::atomic<uint32_t> soloMask { 0 };
    std::atomic<int>   editSeq { 0 };          // last sequence the UI showed

    // audio thread -> UI
    std::atomic<int>    dispSeq { 0 };
    std::atomic<double> dispTick { 0.0 };
    std::atomic<bool>   dispRunning { false };
    std::atomic<int>    dispSongStep { -1 };
    std::atomic<double> dispPpq { 0.0 };
    std::atomic<int>    dispCountIn { 0 };

    // audio thread state
    mpc::seq::Player player;
    bool    seqWasRunning = false;
    double  seqExpectedPpq = 0.0;
    double  freePpq = 0.0;
    bool    freeWasPlaying = false;
    double  repeatScanned = 0.0;
    double  repeatFreePpq = 0.0;
    uint64_t lastRepeatMask = 0;
    double  lastPpqStart = 0.0;
    bool    lastRunning = false;
    double  lastBpm = 120.0;

    // click (metronome)
    int     clickRemaining = 0;
    double  clickPhase = 0.0;
    double  clickFreq = 1000.0;
    float   clickAmp = 0.0f;
    int64_t clickAt = -1;
    double  clickNextFreq = 1000.0;
    float   clickNextAmp = 0.0f;

    // recorded notes, audio -> message thread
    struct RecNote { int seq = 0; int track = 0; int tick = 0; int pad = 0; int vel = 100;
                     bool on = true; int varType = -1; float varValue = 0.0f; float velFine = 0.0f; };
    static constexpr int kRecCapacity = 1024;
    std::array<RecNote, kRecCapacity> recFifo {};
    std::atomic<int> recWrite { 0 };
    std::atomic<int> recRead { 0 };
    int  recLastTick = -1;           // message thread: REC replace / erase sweep
    int  recLastSeq = -1;
    bool recUndoPushed = false;
    uint64_t eraseMask = 0;          // message thread: pads held with ERASE
    bool eraseAll = false;

    // separate outputs: latency-aligning delay per aux channel
    static constexpr int kAuxDelaySize = 1 << 16;
    std::vector<float> auxDelay;     // kNumAuxOuts * 2 * kAuxDelaySize
    int auxDelayPos = 0;

    static constexpr int kEventCapacity = 256;
    std::array<UiEvent, kEventCapacity> uiEvents {};
    std::atomic<int> uiWrite { 0 };
    std::atomic<int> uiRead { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MPC3060AudioProcessor)
};
