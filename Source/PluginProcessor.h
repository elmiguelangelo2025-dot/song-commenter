#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <vector>

struct Report
{
    bool  ready = false;
    float seconds = 0.f;
    float overall = 0.f, ideas = 0.f, vocal = 0.f, bass = 0.f,
          treble = 0.f, stereo = 0.f, mastering = 0.f;
    juce::String advice;
};

class SongCommenterProcessor : public juce::AudioProcessor
{
public:
    SongCommenterProcessor();
    ~SongCommenterProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Song Commenter"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}

    Report buildReport() const;
    void requestReset() { resetRequested = true; }

private:
    struct Band
    {
        using Filter = juce::dsp::IIR::Filter<float>;
        Filter hp[2], lp[2];
        bool useHp = false, useLp = false;

        void prepare (double sr, float hpHz, float lpHz)
        {
            useHp = hpHz > 0.f;
            useLp = lpHz > 0.f;
            for (int c = 0; c < 2; ++c)
            {
                if (useHp) { hp[c].coefficients = juce::dsp::IIR::Coefficients<float>::makeHighPass (sr, hpHz); hp[c].reset(); }
                if (useLp) { lp[c].coefficients = juce::dsp::IIR::Coefficients<float>::makeLowPass  (sr, lpHz); lp[c].reset(); }
            }
        }

        float process (int c, float x)
        {
            if (useHp) x = hp[c].processSample (x);
            if (useLp) x = lp[c].processSample (x);
            return x;
        }
    };

    // One analysis window = 0.5 s of audio, stored as mean energies.
    struct Win
    {
        double total = 0, bass = 0, vocal = 0, vocalMid = 0, treble = 0,
               mid = 0, side = 0, bassMid = 0, bassSide = 0, ll = 0, rr = 0, lr = 0;
        float peak = 0.f;
        int clipped = 0;
    };

    static constexpr int kMaxWindows = 7200; // 1 hour of audio

    std::vector<Win> wins;
    std::atomic<int> numWins { 0 };
    std::atomic<bool> resetRequested { false };

    Band bassB, vocalB, trebleB;
    Win acc;
    int accCount = 0;
    int windowLen = 22050;
    double lastTime = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SongCommenterProcessor)
};
