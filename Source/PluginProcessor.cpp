#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cmath>

//==============================================================================
SongCommenterProcessor::SongCommenterProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    wins.resize ((size_t) kMaxWindows);
}

bool SongCommenterProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainInputChannelSet()  == juce::AudioChannelSet::stereo()
        && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void SongCommenterProcessor::prepareToPlay (double sampleRate, int)
{
    windowLen = juce::jmax (1, (int) (0.5 * sampleRate));
    bassB.prepare   (sampleRate, 0.f,    150.f);   // < 150 Hz
    vocalB.prepare  (sampleRate, 300.f,  4000.f);  // 300 Hz - 4 kHz
    trebleB.prepare (sampleRate, 6000.f, 0.f);     // > 6 kHz
    acc = Win();
    accCount = 0;
}

//==============================================================================
// Audio thread: pure pass-through. We only measure, never modify the audio.
void SongCommenterProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    if (resetRequested.exchange (false))
    {
        numWins.store (0);
        acc = Win();
        accCount = 0;
    }

    bool playing = true;
    if (auto* ph = getPlayHead())
    {
        if (auto pos = ph->getPosition())
        {
            playing = pos->getIsPlaying();
            if (auto t = pos->getTimeInSeconds())
            {
                // Playhead jumped back (rewind / restart) -> start a fresh analysis
                if (playing && *t < lastTime - 0.01)
                {
                    numWins.store (0);
                    acc = Win();
                    accCount = 0;
                }
                lastTime = *t;
            }
        }
    }

    if (! playing || buffer.getNumChannels() < 2)
        return;

    const float* l = buffer.getReadPointer (0);
    const float* r = buffer.getReadPointer (1);
    const int n = buffer.getNumSamples();

    for (int i = 0; i < n; ++i)
    {
        const float L = l[i], R = r[i];

        const float bl = bassB.process   (0, L), br = bassB.process   (1, R);
        const float vl = vocalB.process  (0, L), vr = vocalB.process  (1, R);
        const float tl = trebleB.process (0, L), tr = trebleB.process (1, R);

        const double M = 0.5 * (L + R), S = 0.5 * (L - R);

        acc.total    += 0.5 * (L * L + R * R);
        acc.mid      += M * M;
        acc.side     += S * S;
        acc.bass     += 0.5 * (bl * bl + br * br);
        acc.bassMid  += 0.25 * (bl + br) * (bl + br);
        acc.bassSide += 0.25 * (bl - br) * (bl - br);
        acc.vocal    += 0.5 * (vl * vl + vr * vr);
        acc.vocalMid += 0.25 * (vl + vr) * (vl + vr);
        acc.treble   += 0.5 * (tl * tl + tr * tr);
        acc.ll       += L * L;
        acc.rr       += R * R;
        acc.lr       += L * R;

        const float a = juce::jmax (std::abs (L), std::abs (R));
        acc.peak = juce::jmax (acc.peak, a);
        if (a >= 0.999f)
            ++acc.clipped;

        if (++accCount >= windowLen)
        {
            const double inv = 1.0 / (double) accCount;
            Win w = acc;
            w.total *= inv; w.bass *= inv; w.vocal *= inv; w.vocalMid *= inv; w.treble *= inv;
            w.mid *= inv; w.side *= inv; w.bassMid *= inv; w.bassSide *= inv;
            w.ll *= inv; w.rr *= inv; w.lr *= inv;

            const int idx = numWins.load (std::memory_order_relaxed);
            // ignore near-silence (below about -50 dB RMS) and stop when full
            if (w.total > 1e-5 && idx < kMaxWindows)
            {
                wins[(size_t) idx] = w;
                numWins.store (idx + 1, std::memory_order_release);
            }
            acc = Win();
            accCount = 0;
        }
    }
}

//==============================================================================
static float clamp10 (float v) { return juce::jlimit (0.0f, 10.0f, v); }

static float toDb (double x) { return 10.0f * std::log10 ((float) std::max (x, 1e-12)); }

// 8.5-10 inside [lo,hi]; loses 1 point per `perPoint` dB outside.
static float rangeScore (float v, float lo, float hi, float perPoint)
{
    const float c = 0.5f * (lo + hi), hw = 0.5f * (hi - lo);
    if (v >= lo && v <= hi)
        return 10.0f - 1.5f * std::abs (v - c) / hw;
    const float dev = v < lo ? lo - v : v - hi;
    return clamp10 (8.5f - dev / perPoint);
}

static float stdev (const std::vector<float>& v)
{
    if (v.size() < 2) return 0.f;
    double m = 0; for (float x : v) m += x; m /= (double) v.size();
    double s = 0; for (float x : v) s += (x - m) * (x - m);
    return (float) std::sqrt (s / (double) v.size());
}

static float percentile (std::vector<float> v, float p)
{
    std::sort (v.begin(), v.end());
    const int i = juce::jlimit (0, (int) v.size() - 1, (int) (p * (float) (v.size() - 1)));
    return v[(size_t) i];
}

//==============================================================================
Report SongCommenterProcessor::buildReport() const
{
    Report r;
    const int n = numWins.load (std::memory_order_acquire);
    r.seconds = 0.5f * (float) n;
    if (n < 30)                       // need ~15 s of audio
        return r;

    double sT = 0, sB = 0, sVM = 0, sTr = 0, sM = 0, sS = 0, sBM = 0, sBS = 0, sLL = 0, sRR = 0, sLR = 0;
    float peak = 0.f;
    long clipped = 0;
    std::vector<float> dbLoud, dbBass, dbVoc, dbTre;
    dbLoud.reserve ((size_t) n); dbBass.reserve ((size_t) n);
    dbVoc.reserve ((size_t) n);  dbTre.reserve ((size_t) n);

    for (int i = 0; i < n; ++i)
    {
        const Win& w = wins[(size_t) i];
        sT += w.total; sB += w.bass; sVM += w.vocalMid; sTr += w.treble;
        sM += w.mid;   sS += w.side; sBM += w.bassMid;  sBS += w.bassSide;
        sLL += w.ll;   sRR += w.rr;  sLR += w.lr;
        peak = juce::jmax (peak, w.peak);
        clipped += w.clipped;

        dbLoud.push_back (toDb (w.total));
        dbBass.push_back (toDb (w.bass     / (w.total + 1e-12)));
        dbVoc .push_back (toDb (w.vocalMid / (w.total + 1e-12)));
        dbTre .push_back (toDb (w.treble   / (w.total + 1e-12)));
    }

    // ---- Band balance (energy relative to total) --------------------------
    const float bassDb = toDb (sB  / sT);
    const float vocDb  = toDb (sVM / sT);
    const float treDb  = toDb (sTr / sT);

    r.bass   = rangeScore (bassDb, -4.5f,  -1.5f, 1.5f);
    r.vocal  = rangeScore (vocDb,  -8.0f,  -3.5f, 1.5f);
    r.treble = rangeScore (treDb,  -27.0f, -16.0f, 2.0f);

    // ---- Stereo -----------------------------------------------------------
    const float sideDb     = toDb (sS / std::max (sM, 1e-12));
    const float corr       = (float) (sLR / std::sqrt (sLL * sRR + 1e-24));
    const float bassSideDb = toDb (sBS / std::max (sBM, 1e-12));

    float st = rangeScore (sideDb, -12.0f, -3.0f, 2.0f);
    if (corr < 0.2f)        st -= (0.2f - corr) * 8.0f;
    if (bassSideDb > -15.f) st -= juce::jmin (3.0f, (bassSideDb + 15.0f) / 3.0f);
    r.stereo = clamp10 (st);

    // ---- Mastering --------------------------------------------------------
    const float loudDb = toDb (sT / (double) n);
    const float peakDb = 20.0f * std::log10 (std::max (peak, 1e-6f));
    const float crest  = peakDb - loudDb;

    const float sLoud  = rangeScore (loudDb, -14.0f, -8.0f, 2.0f);
    const float sCrest = rangeScore (crest,   8.0f, 14.0f, 2.0f);
    const float clipPen = clipped == 0 ? 0.0f
                                       : juce::jlimit (1.0f, 5.0f, 1.0f + std::log10 ((float) clipped));
    r.mastering = clamp10 (0.6f * sLoud + 0.4f * sCrest - clipPen);

    // ---- Ideas / creativity (proxy: variety + development over time) ------
    const float variation = (stdev (dbBass) + stdev (dbVoc) + stdev (dbTre)) / 3.0f
                          + 0.25f * (percentile (dbLoud, 0.9f) - percentile (dbLoud, 0.1f));
    r.ideas = clamp10 (juce::jmin (9.5f, 1.5f + 1.8f * variation));

    // ---- Overall ----------------------------------------------------------
    r.overall = clamp10 (0.20f * r.ideas + 0.15f * r.vocal + 0.15f * r.bass
                       + 0.10f * r.treble + 0.15f * r.stereo + 0.25f * r.mastering);

    // ---- Advice: the weakest areas first ----------------------------------
    std::vector<std::pair<float, juce::String>> tips;
    auto add = [&tips] (float score, const juce::String& text)
    {
        if (score < 7.5f) tips.push_back ({ score, text });
    };

    add (r.mastering,
         clipped > 0   ? "Clipping detected: lower the gain into your limiter and keep peaks under -1 dB."
       : loudDb < -14.f ? "Track is quiet: add gentle limiting/gain, aim for roughly -14 to -9 dB RMS."
       :                  "Over-compressed or too loud: back off the limiter to keep punch and dynamics.");

    add (r.vocal,
         vocDb < -8.f ? "Vocal range is buried: raise the lead, cut 200-500 Hz clutter in other tracks, add 2-4 kHz presence."
                      : "Mids dominate: lower the lead or thin out competing mid-range instruments.");

    add (r.bass,
         bassDb < -4.5f ? "Bass is thin: lift kick/bass or add low end around 60-120 Hz."
                        : "Low end is overpowering: tame 60-150 Hz and clear the mud.");

    add (r.stereo,
         corr < 0.2f            ? "Phase problems: check widening effects and test the mix in mono."
       : bassSideDb > -15.f     ? "Keep kick and bass centred (mono below 150 Hz)."
       : sideDb < -12.f         ? "Mix is too narrow: pan or widen pads, guitars and percussion."
       :                          "Stereo image is too wide: bring more elements toward the centre.");

    add (r.treble,
         treDb < -27.f ? "Top end is dull: add a gentle air boost around 8-12 kHz or brighter hats/cymbals."
                       : "Highs are harsh: de-ess and tame 6-10 kHz.");

    add (r.ideas, "Arrangement feels static: add contrast between sections (drop-outs, risers, filter sweeps, new layers) and automate mix moves.");

    std::sort (tips.begin(), tips.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });

    if (tips.empty())
        r.advice = "Strong across the board. Polish: A/B against a reference track and check on headphones and a phone speaker.";
    else
        for (size_t i = 0; i < tips.size() && i < 3; ++i)
            r.advice += "- " + tips[i].second + "\n";

    r.ready = true;
    return r;
}

//==============================================================================
juce::AudioProcessorEditor* SongCommenterProcessor::createEditor()
{
    return new SongCommenterEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SongCommenterProcessor();
}
