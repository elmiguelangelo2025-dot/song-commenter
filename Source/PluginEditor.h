#pragma once
#include "PluginProcessor.h"

class SongCommenterEditor : public juce::AudioProcessorEditor,
                            private juce::Timer
{
public:
    explicit SongCommenterEditor (SongCommenterProcessor& p)
        : juce::AudioProcessorEditor (&p), proc (p)
    {
        setSize (480, 570);
        addAndMakeVisible (resetBtn);
        resetBtn.onClick = [this] { proc.requestReset(); rep = Report(); repaint(); };
        startTimerHz (2);
    }

    ~SongCommenterEditor() override { stopTimer(); }

    void resized() override
    {
        resetBtn.setBounds (16, getHeight() - 46, getWidth() - 32, 30);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff15171c));

        g.setColour (juce::Colours::white);
        g.setFont (20.0f);
        g.drawText ("Song Commenter", 16, 10, getWidth() - 32, 28, juce::Justification::centredLeft);

        g.setColour (juce::Colours::grey);
        g.setFont (12.0f);
        const juce::String status = rep.ready
            ? "Analysed " + juce::String ((int) rep.seconds) + " s of audio. Keep playing to refine."
            : "Play the full song (need 15 s, heard " + juce::String ((int) rep.seconds) + " s)";
        g.drawText (status, 16, 38, getWidth() - 32, 20, juce::Justification::centredLeft);

        if (! rep.ready)
            return;

        auto colourFor = [] (float s)
        {
            return s >= 7.5f ? juce::Colour (0xff4cc38a)
                 : s >= 5.0f ? juce::Colour (0xffe8b04a)
                             : juce::Colour (0xffe5605a);
        };

        // Overall
        g.setColour (juce::Colour (0xff22252d));
        g.fillRoundedRectangle (16.0f, 66.0f, (float) getWidth() - 32.0f, 64.0f, 10.0f);
        g.setColour (juce::Colours::white);
        g.setFont (14.0f);
        g.drawText ("OVERALL", 30, 74, 120, 20, juce::Justification::centredLeft);
        g.setColour (colourFor (rep.overall));
        g.setFont (38.0f);
        g.drawText (juce::String (rep.overall, 1) + " / 10", 30, 86, getWidth() - 60, 40, juce::Justification::centredLeft);

        // Category rows
        struct Row { const char* name; float v; };
        const Row rows[] = {
            { "Ideas / creativity", rep.ideas },
            { "Vocal presence",     rep.vocal },
            { "Bass",               rep.bass },
            { "Treble",             rep.treble },
            { "Stereo spread",      rep.stereo },
            { "Mastering success",  rep.mastering }
        };

        int y = 144;
        for (const auto& r : rows)
        {
            g.setColour (juce::Colours::white);
            g.setFont (14.0f);
            g.drawText (r.name, 16, y, 140, 24, juce::Justification::centredLeft);

            const float barX = 160.0f, barW = (float) getWidth() - 160.0f - 70.0f;
            g.setColour (juce::Colour (0xff2b2f38));
            g.fillRoundedRectangle (barX, (float) y + 6.0f, barW, 12.0f, 6.0f);
            g.setColour (colourFor (r.v));
            g.fillRoundedRectangle (barX, (float) y + 6.0f, barW * juce::jlimit (0.02f, 1.0f, r.v / 10.0f), 12.0f, 6.0f);

            g.setColour (juce::Colours::white);
            g.drawText (juce::String (r.v, 1), getWidth() - 62, y, 46, 24, juce::Justification::centredRight);
            y += 34;
        }

        g.setColour (juce::Colours::white);
        g.setFont (14.0f);
        g.drawText ("What needs improvement", 16, y + 6, getWidth() - 32, 22, juce::Justification::centredLeft);
        g.setColour (juce::Colours::lightgrey);
        g.setFont (13.0f);
        g.drawFittedText (rep.advice, 16, y + 30, getWidth() - 32, getHeight() - y - 90,
                          juce::Justification::topLeft, 8);
    }

private:
    void timerCallback() override
    {
        rep = proc.buildReport();
        repaint();
    }

    SongCommenterProcessor& proc;
    Report rep;
    juce::TextButton resetBtn { "Reset analysis" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SongCommenterEditor)
};
