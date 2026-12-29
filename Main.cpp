#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

using APVTS = juce::AudioProcessorValueTreeState;
using Coeffs = juce::IIRCoefficients;

static float dbGain (float db) { return juce::Decibels::decibelsToGain (db); }

// One filter per channel, sharing settings
struct Stereo
{
    juce::IIRFilter f[2];
    void set (const Coeffs& c) { for (auto& x : f) x.setCoefficients (c); }
    float run (int ch, float x) { return f[ch].processSingleSampleRaw (x); }
    void reset() { for (auto& x : f) x.reset(); }
};

// Cut-only dynamic band (low shelf or bell), stereo linked
struct DynBand
{
    Stereo detector, shaper;
    float env = 0, attack = 0, release = 0, freq = 100, q = 0.707f, thresh = 0, range = 0;
    bool shelf = false, listen = false;
    double sr = 44100;
    int counter = 0;

    void prepare (double rate, float attackMs, float releaseMs)
    {
        sr = rate;
        attack  = std::exp (-1000.0f / (attackMs  * (float) sr));
        release = std::exp (-1000.0f / (releaseMs * (float) sr));
        env = 0; counter = 0;
        detector.reset(); shaper.reset();
    }

    void set (float f, float newQ, float t, float r, bool l)
    {
        freq = f; q = newQ; thresh = t; range = r; listen = l;
        detector.set (shelf ? Coeffs::makeLowPass (sr, f)
                            : Coeffs::makeBandPass (sr, f, q));
    }

    void process (float* s, int channels)
    {
        float det[2] = { 0, 0 }, peak = 0;
        for (int c = 0; c < channels; ++c)
        {
            det[c] = detector.run (c, s[c]);
            peak = juce::jmax (peak, std::abs (det[c]));
        }
        const float k = peak > env ? attack : release;
        env = k * env + (1.0f - k) * peak;

        if (counter-- <= 0)
        {
            counter = 15;
            const float over = juce::Decibels::gainToDecibels (env) - thresh;
            const float g = dbGain (-juce::jlimit (0.0f, range, over));
            shaper.set (shelf ? Coeffs::makeLowShelf (sr, freq, 0.707, g)
                              : Coeffs::makePeakFilter (sr, freq, q, g));
        }
        for (int c = 0; c < channels; ++c)
        {
            const float y = shaper.run (c, s[c]);
            s[c] = listen ? det[c] : y;
        }
    }
};

class DreamStrip : public juce::AudioProcessor
{
public:
    DreamStrip()
        : AudioProcessor (BusesProperties()
              .withInput  ("Input",  juce::AudioChannelSet::stereo())
              .withOutput ("Output", juce::AudioChannelSet::stereo())),
          apvts (*this, nullptr, "STATE", layout()) {}

    static APVTS::ParameterLayout layout()
    {
        APVTS::ParameterLayout p;
        auto num = [&] (const char* id, const char* name, float lo, float hi, float def)
        {
            p.add (std::make_unique<juce::AudioParameterFloat> (
                juce::ParameterID { id, 1 }, name, juce::NormalisableRange<float> (lo, hi, 0.1f), def));
        };
        auto pick = [&] (const char* id, const char* name, juce::StringArray items, int def)
        {
            p.add (std::make_unique<juce::AudioParameterChoice> (
                juce::ParameterID { id, 1 }, name, items, def));
        };
        auto toggle = [&] (const char* id, const char* name)
        {
            p.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, name, false));
        };

        num ("in", "Input Trim (dB)", -18, 18, 0);
        pick ("hpf", "High-pass", { "Off", "30 Hz", "60 Hz", "80 Hz", "120 Hz" }, 0);

        pick ("dlFreq", "Low Dyn Freq", { "60 Hz", "130 Hz", "250 Hz" }, 1);
        num ("dlThr", "Low Dyn Threshold", -60, 0, -18);
        num ("dlRange", "Low Dyn Range", 0, 12, 0);
        pick ("dlSpeed", "Low Dyn Speed", { "Slow", "Fast" }, 0);
        toggle ("dlListen", "Low Dyn Listen");

        pick ("mFreq", "Mud Freq", { "250 Hz", "350 Hz", "450 Hz" }, 1);
        num ("mThr", "Mud Threshold", -60, 0, -24);
        num ("mRange", "Mud Range", 0, 8, 0);
        toggle ("mListen", "Mud Listen");

        pick ("hFreq", "Harsh Freq", { "2 kHz", "3 kHz", "4 kHz" }, 1);
        num ("hThr", "Harsh Threshold", -60, 0, -30);
        num ("hRange", "Harsh Range", 0, 8, 0);
        toggle ("hListen", "Harsh Listen");

        pick ("lsFreq", "EQ Low Freq", { "60 Hz", "130 Hz", "250 Hz" }, 0);
        num ("lsGain", "EQ Low Gain", -15, 15, 0);
        pick ("lmFreq", "EQ Low Mid Freq", { "250 Hz", "350 Hz", "450 Hz", "900 Hz" }, 1);
        num ("lmGain", "EQ Low Mid Gain", -15, 15, 0);
        pick ("lmQ", "EQ Low Mid Q", { "0.7", "1.4", "3" }, 1);
        pick ("hmFreq", "EQ High Mid Freq", { "900 Hz", "1.2 kHz", "1.6 kHz", "3 kHz" }, 2);
        num ("hmGain", "EQ High Mid Gain", -15, 15, 0);
        pick ("hmQ", "EQ High Mid Q", { "0.7", "1.4", "3" }, 1);
        pick ("hsFreq", "EQ High Freq", { "3 kHz", "6 kHz", "8 kHz" }, 1);
        num ("hsGain", "EQ High Gain", -15, 15, 0);

        num ("airBoost", "Air Boost (dB)", 0, 8, 0);
        num ("airSat", "Air Sat (%)", 0, 100, 0);
        num ("out", "Output Trim (dB)", -18, 18, 0);
        return p;
    }

    void prepareToPlay (double rate, int block) override
    {
        sr = rate;
        maxBlock = juce::jmax (1, block);
        os.initProcessing ((size_t) maxBlock);
        os.reset();
        const int latency = juce::roundToInt (os.getLatencyInSamples());
        setLatencySamples (latency);
        dryDelay.prepare ({ rate, (juce::uint32) maxBlock, 2 });
        dryDelay.setDelay ((float) latency);
        dryDelay.reset();
        wet.setSize (2, maxBlock);

        low.shelf = true;
        low.prepare (rate, 30, 250);
        mud.prepare (rate, 15, 150);
        harsh.prepare (rate, 5, 80);
        for (auto* f : { &hpf, &ls, &lm, &hm, &hs, &air, &satIn, &satOut })
            f->reset();
    }

    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto out = l.getMainOutputChannelSet();
        return out == l.getMainInputChannelSet()
            && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        update();
        for (int start = 0; start < buffer.getNumSamples(); start += maxBlock)
            chunk (buffer, start, juce::jmin (maxBlock, buffer.getNumSamples() - start));
    }

    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor (*this); }
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Dream Strip"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& data) override
    {
        if (auto xml = apvts.copyState().createXml())
            copyXmlToBinary (*xml, data);
    }

    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
    }

private:
    float val (const char* id) const { return apvts.getRawParameterValue (id)->load(); }
    int idx (const char* id) const { return (int) val (id); }

    void update()
    {
        const float hp[]  = { 20, 30, 60, 80, 120 };
        const float lf[]  = { 60, 130, 250 };
        const float mf[]  = { 250, 350, 450 };
        const float hf[]  = { 2000, 3000, 4000 };
        const float lmf[] = { 250, 350, 450, 900 };
        const float hmf[] = { 900, 1200, 1600, 3000 };
        const float hsf[] = { 3000, 6000, 8000 };
        const float qs[]  = { 0.7f, 1.4f, 3.0f };

        const bool fast = idx ("dlSpeed") == 1;
        low.attack  = std::exp (-1000.0f / ((fast ? 10.0f : 30.0f) * (float) sr));
        low.release = std::exp (-1000.0f / ((fast ? 100.0f : 250.0f) * (float) sr));

        low.set (lf[idx ("dlFreq")], 0.707f, val ("dlThr"), val ("dlRange"), val ("dlListen") > 0.5f);
        mud.set (mf[idx ("mFreq")], 1.4f, val ("mThr"), val ("mRange"), val ("mListen") > 0.5f);
        harsh.set (hf[idx ("hFreq")], 2.0f, val ("hThr"), val ("hRange"), val ("hListen") > 0.5f);

        hpf.set (Coeffs::makeHighPass (sr, hp[idx ("hpf")]));
        ls.set (Coeffs::makeLowShelf (sr, lf[idx ("lsFreq")], 0.707, dbGain (val ("lsGain"))));
        lm.set (Coeffs::makePeakFilter (sr, lmf[idx ("lmFreq")], qs[idx ("lmQ")], dbGain (val ("lmGain"))));
        hm.set (Coeffs::makePeakFilter (sr, hmf[idx ("hmFreq")], qs[idx ("hmQ")], dbGain (val ("hmGain"))));
        hs.set (Coeffs::makeHighShelf (sr, hsf[idx ("hsFreq")], 0.707, dbGain (val ("hsGain"))));
        air.set (Coeffs::makeHighShelf (sr, 8000, 0.707, dbGain (val ("airBoost"))));
        satIn.set (Coeffs::makeHighPass (sr, 4500));
        satOut.set (Coeffs::makeHighPass (sr, 8000));
    }

    void chunk (juce::AudioBuffer<float>& buffer, int start, int num)
    {
        const int channels = juce::jmin (2, buffer.getNumChannels());
        const float inGain = dbGain (val ("in")), outGain = dbGain (val ("out"));
        const float sat = val ("airSat") * 0.01f, drive = 1.0f + 12.0f * sat;
        const bool hpOn = idx ("hpf") > 0;

        for (int i = 0; i < num; ++i)
        {
            float s[2] = { 0, 0 };
            for (int c = 0; c < channels; ++c)
            {
                s[c] = buffer.getSample (c, start + i) * inGain;
                if (hpOn) s[c] = hpf.run (c, s[c]);
            }
            low.process (s, channels);
            mud.process (s, channels);
            harsh.process (s, channels);
            for (int c = 0; c < channels; ++c)
            {
                const float y = hs.run (c, hm.run (c, lm.run (c, ls.run (c, s[c]))));
                buffer.setSample (c, start + i, y);
                wet.setSample (c, i, satIn.run (c, y));
            }
        }

        // Saturate the highs at 4x sample rate
        juce::dsp::AudioBlock<float> block (wet.getArrayOfWritePointers(), (size_t) channels, (size_t) num);
        auto up = os.processSamplesUp (block);
        for (size_t c = 0; c < up.getNumChannels(); ++c)
        {
            auto* d = up.getChannelPointer (c);
            for (size_t i = 0; i < up.getNumSamples(); ++i)
                d[i] = (std::tanh (drive * d[i] + 0.2f) - std::tanh (0.2f)) / std::sqrt (drive);
        }
        os.processSamplesDown (block);

        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < num; ++i)
            {
                dryDelay.pushSample (c, buffer.getSample (c, start + i));
                const float dry = air.run (c, dryDelay.popSample (c));
                const float harmonics = satOut.run (c, wet.getSample (c, i));
                buffer.setSample (c, start + i, (dry + 0.35f * sat * harmonics) * outGain);
            }
    }

    APVTS apvts;
    double sr = 44100;
    int maxBlock = 512;
    Stereo hpf, ls, lm, hm, hs, air, satIn, satOut;
    DynBand low, mud, harsh;
    juce::dsp::Oversampling<float> os { 2, 2,
        juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true };
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> dryDelay { 1024 };
    juce::AudioBuffer<float> wet;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DreamStrip(); }
