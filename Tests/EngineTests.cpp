#include "dsp/Engine.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

using namespace shotsampler;

// ================================================================================================
// Tiny test harness
// ================================================================================================

static int gChecks = 0;
static int gFailures = 0;
static const char* gCurrentTest = "";

static void checkImpl (bool ok, const char* expr, int line)
{
    ++gChecks;
    if (! ok)
    {
        ++gFailures;
        std::printf ("  [FAIL] %s (line %d): %s\n", gCurrentTest, line, expr);
    }
}

static void checkNearImpl (double actual, double expected, double tol, const char* expr, int line)
{
    ++gChecks;
    if (! (std::abs (actual - expected) <= tol))
    {
        ++gFailures;
        std::printf ("  [FAIL] %s (line %d): %s -> actual %.6f, expected %.6f (tol %.6f)\n",
                     gCurrentTest, line, expr, actual, expected, tol);
    }
}

#define CHECK(cond) checkImpl ((cond), #cond, __LINE__)
#define CHECK_NEAR(actual, expected, tol) checkNearImpl ((actual), (expected), (tol), #actual, __LINE__)

static constexpr double kL = 0.70710678118;   // equal-power centre pan

// ================================================================================================
// Helpers
// ================================================================================================

static SampleAsset::Ptr makeAsset (const juce::String& name, double sr, double seconds,
                                   const std::function<float (int, double)>& fn)
{
    auto* a = new SampleAsset();
    a->fileName = name;
    a->sourceSampleRate = sr;
    a->sourceChannels = 2;
    a->uid = juce::Time::getHighResolutionTicks() + (juce::int64) (a);
    const int n = (int) std::lround (seconds * sr);
    a->audio.setSize (2, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = (double) i / sr;
        a->audio.setSample (0, i, fn (0, t));
        a->audio.setSample (1, i, fn (1, t));
    }
    return a;
}

static SampleAsset::Ptr dcAsset (const juce::String& name, float value, double seconds = 10.0)
{
    return makeAsset (name, 48000.0, seconds, [value] (int, double) { return value; });
}

static SampleAsset::Ptr sineAsset (const juce::String& name, double freq, double seconds, double sr = 48000.0)
{
    return makeAsset (name, sr, seconds, [freq] (int, double t)
    {
        return (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * t);
    });
}

struct Rig
{
    std::unique_ptr<Engine> enginePtr = std::make_unique<Engine>();   // Engine is big: keep it off the stack
    Engine& engine = *enginePtr;
    double sr;
    int blockSize;
    int64_t pos = 0;
    std::vector<float> L, R;

    struct Ev { int64_t sample; juce::MidiMessage msg; bool done = false; };
    std::vector<Ev> events;

    explicit Rig (double sampleRate = 48000.0, int block = 128)
        : sr (sampleRate), blockSize (block)
    {
        engine.prepare (sr);
        engine.globals.velocity.store (0.0f);   // tests assume full velocity gain unless they set it
    }

    void noteOn (double t, int note = 60, int vel = 127)
    {
        events.push_back ({ (int64_t) std::llround (t * sr), juce::MidiMessage::noteOn (1, note, (juce::uint8) vel), false });
    }

    void noteOff (double t, int note = 60)
    {
        events.push_back ({ (int64_t) std::llround (t * sr), juce::MidiMessage::noteOff (1, note), false });
    }

    /** Renders until absolute time 'seconds' (block sizes kept small; sample-accurate event offsets). */
    void render (double seconds)
    {
        const int64_t target = (int64_t) std::llround (seconds * sr);

        while (pos < target)
        {
            const int n = (int) juce::jmin<int64_t> ((int64_t) blockSize, target - pos);
            juce::AudioBuffer<float> buffer (2, n);
            juce::MidiBuffer midi;

            for (auto& ev : events)
            {
                if (! ev.done && ev.sample >= pos && ev.sample < pos + n)
                {
                    midi.addEvent (ev.msg, (int) (ev.sample - pos));
                    ev.done = true;
                }
            }

            engine.process (buffer, midi);

            L.insert (L.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + n);
            R.insert (R.end(), buffer.getReadPointer (1), buffer.getReadPointer (1) + n);
            pos += n;
        }
    }

    float at (double t) const
    {
        const auto i = (size_t) juce::jlimit<int64_t> (0, (int64_t) L.size() - 1, (int64_t) std::llround (t * sr));
        return L[i];
    }

    float atR (double t) const
    {
        const auto i = (size_t) juce::jlimit<int64_t> (0, (int64_t) R.size() - 1, (int64_t) std::llround (t * sr));
        return R[i];
    }
};

static double measureFrequency (const std::vector<float>& buf, double sr, double t0, double t1)
{
    const int a = juce::jmax (1, (int) (t0 * sr));
    const int b = juce::jmin ((int) buf.size() - 1, (int) (t1 * sr));

    int crossings = 0;
    double first = -1.0, last = -1.0;

    for (int i = a; i <= b; ++i)
    {
        const float prev = buf[(size_t) i - 1];
        const float cur  = buf[(size_t) i];

        if (prev <= 0.0f && cur > 0.0f)
        {
            const double frac = (double) (-prev) / (double) (cur - prev);
            const double t = (double) (i - 1) + frac;
            if (first < 0.0) first = t;
            last = t;
            ++crossings;
        }
    }

    if (crossings < 2)
        return 0.0;

    return (double) (crossings - 1) * sr / (last - first);
}

static double lastAudibleTime (const std::vector<float>& buf, double sr, float threshold = 1.0e-3f)
{
    for (int i = (int) buf.size() - 1; i >= 0; --i)
        if (std::abs (buf[(size_t) i]) > threshold)
            return (double) (i + 1) / sr;
    return 0.0;
}

static bool writeWav (const juce::File& file, double sr, int channels, double seconds,
                      const std::function<float (int, double)>& fn)
{
    file.deleteFile();
    auto fos = file.createOutputStream();
    if (fos == nullptr)
        return false;

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (fos.get(), sr, (unsigned int) channels, 24, {}, 0));
    if (writer == nullptr)
        return false;

    fos.release();   // the writer owns the stream now

    const int n = (int) std::lround (seconds * sr);
    juce::AudioBuffer<float> buf (channels, n);
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < channels; ++c)
            buf.setSample (c, i, fn (c, (double) i / sr));

    writer->writeFromAudioSampleBuffer (buf, 0, n);
    writer.reset();
    return true;
}

// ================================================================================================
// Tests
// ================================================================================================

static void testNaturalSortAndOrder()
{
    gCurrentTest = "natural sort / order";
    auto ePtr = std::make_unique<Engine>();
    Engine& e = *ePtr;
    e.prepare (48000);

    e.addAsset (dcAsset ("Kick 10", 0.1f));
    e.addAsset (dcAsset ("kick 2", 0.1f));
    e.addAsset (dcAsset ("Snare 1", 0.1f));
    e.addAsset (dcAsset ("Clap", 0.1f));
    e.addAsset (dcAsset ("Kick 02", 0.1f));

    CHECK (e.getNumSlots() == 5);
    CHECK (e.slotAt (0).fileName == "Clap");
    CHECK (e.slotAt (1).fileName == "kick 2");      // "Kick 2" goes before "Kick 10" (numeric chunks)
    CHECK (e.slotAt (2).fileName == "Kick 02");     // same numeric value as "kick 2": tie -> insertion order
    CHECK (e.slotAt (3).fileName == "Kick 10");
    CHECK (e.slotAt (4).fileName == "Snare 1");

    // inserting in the middle keeps the order and finds the new index
    const int idx = e.addAsset (dcAsset ("Hihat 3", 0.1f));
    CHECK (idx == 1);
    CHECK (e.slotAt (1).fileName == "Hihat 3");
    CHECK (e.slotAt (2).fileName == "kick 2");
    CHECK (e.slotAt (4).fileName == "Kick 10");

    // colours are assigned and not all the same
    CHECK (e.slotAt (0).colourArgb != 0);
    CHECK (e.slotAt (0).colourArgb != e.slotAt (1).colourArgb);
}

static void testMaxSlots()
{
    gCurrentTest = "max 30 slots";
    auto ePtr = std::make_unique<Engine>();
    Engine& e = *ePtr;
    e.prepare (48000);

    int accepted = 0;
    for (int i = 0; i < 32; ++i)
        if (e.addAsset (dcAsset ("S" + juce::String (100 + i), 0.1f), {}, nullptr, 0) >= 0)
            ++accepted;

    CHECK (accepted == 30);
    CHECK (e.getNumSlots() == 30);

    juce::String msg;
    CHECK (e.addFile (juce::File ("C:\\no_existe_shot.wav"), msg) == -1);
    CHECK (msg.isNotEmpty());
}

static void testSequential()
{
    gCurrentTest = "sequential order";
    Rig rig;
    rig.engine.globals.fadeEnabled.store (false);

    rig.engine.addAsset (dcAsset ("A", -1.0f));
    rig.engine.addAsset (dcAsset ("B", 0.5f));
    rig.engine.addAsset (dcAsset ("C", 0.25f));

    const int idA = rig.engine.slotIdAt (0);
    const int idB = rig.engine.slotIdAt (1);
    const int idC = rig.engine.slotIdAt (2);

    rig.noteOn (0.00);
    rig.render (0.04);
    CHECK (rig.engine.getLastTriggeredSlot() == idA);
    CHECK_NEAR (rig.at (0.02), kL * -1.0, 0.004);

    rig.noteOn (0.05);
    rig.render (0.09);
    CHECK (rig.engine.getLastTriggeredSlot() == idB);
    CHECK_NEAR (rig.at (0.07), kL * 0.5, 0.004);
    CHECK_NEAR (rig.at (0.0499), kL * -1.0, 0.004);          // hard cut right before the trigger
    CHECK_NEAR (rig.at (0.05), kL * 0.5, 0.0006);            // new sample full level at trigger sample

    rig.noteOn (0.10);
    rig.render (0.14);
    CHECK (rig.engine.getLastTriggeredSlot() == idC);
    CHECK_NEAR (rig.at (0.12), kL * 0.25, 0.004);

    rig.noteOn (0.15);
    rig.render (0.19);
    CHECK (rig.engine.getLastTriggeredSlot() == idA);        // wrapped to the start
    CHECK_NEAR (rig.at (0.17), kL * -1.0, 0.004);

    rig.noteOn (0.20);
    rig.render (0.24);
    CHECK (rig.engine.getLastTriggeredSlot() == idB);
    CHECK_NEAR (rig.at (0.22), kL * 0.5, 0.004);
}

static void testRandomBag()
{
    gCurrentTest = "random shuffle bag";
    Rig rig;
    rig.engine.globals.randomMode.store (true);
    rig.engine.globals.allowRepeat.store (false);
    rig.engine.globals.fadeEnabled.store (false);

    for (int i = 0; i < 5; ++i)
        rig.engine.addAsset (dcAsset ("S" + juce::String (i + 1), 0.1f));

    std::vector<int> picks;
    for (int k = 0; k < 60; ++k)
    {
        const double t = k * 0.02;
        rig.noteOn (t);
        rig.render (t + 0.01);
        picks.push_back (rig.engine.getLastTriggeredSlot());
    }

    bool adjacentOk = true;
    for (size_t k = 1; k < picks.size(); ++k)
        if (picks[k] == picks[k - 1])
            adjacentOk = false;
    CHECK (adjacentOk);

    bool bagsOk = true;
    for (size_t b = 0; b + 5 <= picks.size(); b += 5)
    {
        bool seen[5] = { false, false, false, false, false };
        for (size_t j = 0; j < 5; ++j)
        {
            const int id = picks[b + j];
            if (id < 0 || id >= 5 || seen[id]) { bagsOk = false; break; }
            seen[id] = true;
        }
    }
    CHECK (bagsOk);

    // every sample is actually used
    for (int id = 0; id < 5; ++id)
        CHECK (std::find (picks.begin(), picks.end(), id) != picks.end());
}

static void testRandomTwoSamples()
{
    gCurrentTest = "random with 2 samples";
    Rig rig;
    rig.engine.globals.randomMode.store (true);
    rig.engine.globals.allowRepeat.store (false);
    rig.engine.globals.fadeEnabled.store (false);
    rig.engine.addAsset (dcAsset ("A", 0.1f));
    rig.engine.addAsset (dcAsset ("B", 0.1f));

    std::vector<int> picks;
    for (int k = 0; k < 20; ++k)
    {
        const double t = k * 0.02;
        rig.noteOn (t);
        rig.render (t + 0.01);
        picks.push_back (rig.engine.getLastTriggeredSlot());
    }

    bool alternates = true;
    for (size_t k = 1; k < picks.size(); ++k)
        if (picks[k] == picks[k - 1])
            alternates = false;
    CHECK (alternates);

    // allow repeat ON -> pure random, repetition possible
    Rig rig2;
    rig2.engine.globals.randomMode.store (true);
    rig2.engine.globals.allowRepeat.store (true);
    rig2.engine.globals.fadeEnabled.store (false);
    rig2.engine.addAsset (dcAsset ("A", 0.1f));
    rig2.engine.addAsset (dcAsset ("B", 0.1f));

    std::vector<int> p2;
    for (int k = 0; k < 200; ++k)
    {
        const double t = k * 0.02;
        rig2.noteOn (t);
        rig2.render (t + 0.01);
        p2.push_back (rig2.engine.getLastTriggeredSlot());
    }

    bool sawA = false, sawB = false, sawRepeat = false;
    for (size_t k = 0; k < p2.size(); ++k)
    {
        if (p2[k] == p2[0]) sawA = true; else sawB = true;
        if (k > 0 && p2[k] == p2[k - 1]) sawRepeat = true;
    }
    CHECK (sawA && sawB);
    CHECK (sawRepeat);

    // single sample always repeats
    Rig rig3;
    rig3.engine.globals.randomMode.store (true);
    rig3.engine.globals.fadeEnabled.store (false);
    rig3.engine.addAsset (dcAsset ("Only", 0.1f));
    int last = -2;
    bool same = true;
    for (int k = 0; k < 5; ++k)
    {
        const double t = k * 0.02;
        rig3.noteOn (t);
        rig3.render (t + 0.01);
        const int id = rig3.engine.getLastTriggeredSlot();
        if (last != -2 && id != last) same = false;
        last = id;
    }
    CHECK (same);
}

static void testChokeFade()
{
    gCurrentTest = "choke fade (sample accurate, block 37)";
    Rig rig (48000.0, 37);
    rig.engine.globals.fadeEnabled.store (true);
    rig.engine.globals.fadeMs.store (100.0f);
    rig.engine.globals.doubleHitMs.store (80.0f);

    rig.engine.addAsset (dcAsset ("A", -1.0f));
    rig.engine.addAsset (dcAsset ("B", 1.0f));

    rig.noteOn (0.0);
    rig.noteOn (0.2);          // 200 ms later: outside the double-hit window -> full 100 ms fade
    rig.render (0.40);

    CHECK_NEAR (rig.at (0.10), -kL, 0.004);                 // A alone
    CHECK_NEAR (rig.at (0.20), 0.0, 0.01);                  // trigger sample: A still ~full, B full (no fade-in)
    CHECK_NEAR (rig.at (0.25), kL * 0.5, 0.01);             // 50 ms into a 100 ms raised-cosine fade -> half
    CHECK_NEAR (rig.at (0.32), kL, 0.004);                  // A gone, B alone
    CHECK_NEAR (rig.at (0.39), kL, 0.004);
    CHECK_NEAR (rig.atR (0.25), kL * 0.5, 0.01);            // centred pan: R mirrors L

    // monotonic fade: sample shortly after trigger should be lower than at half, higher than at the end
    const float early = std::abs (rig.at (0.205));
    const float mid   = std::abs (rig.at (0.25));
    const float late  = std::abs (rig.at (0.295));
    CHECK (early < mid);
    CHECK (mid < late);
    CHECK (late < kL);
}

static void testHardCut()
{
    gCurrentTest = "hard cut when fade is off";
    Rig rig (48000.0, 64);
    rig.engine.globals.fadeEnabled.store (false);
    rig.engine.addAsset (dcAsset ("A", -1.0f));
    rig.engine.addAsset (dcAsset ("B", 1.0f));

    rig.noteOn (0.0);
    rig.noteOn (0.2);
    rig.render (0.30);

    CHECK_NEAR (rig.at (0.1999), -kL, 0.001);
    CHECK_NEAR (rig.at (0.20), kL, 0.0005);
    CHECK_NEAR (rig.at (0.25), kL, 0.0005);
}

static void testDoubleHitWindow()
{
    gCurrentTest = "double-hit window -> micro fade";
    Rig rig (48000.0, 37);
    rig.engine.globals.fadeEnabled.store (true);
    rig.engine.globals.fadeMs.store (100.0f);
    rig.engine.globals.doubleHitMs.store (80.0f);

    rig.engine.addAsset (dcAsset ("A", -1.0f));
    rig.engine.addAsset (dcAsset ("B", 1.0f));
    rig.engine.addAsset (dcAsset ("C", 0.0f));

    rig.noteOn (0.0);         // A
    rig.noteOn (0.03);        // B, 30 ms later -> rapid: A gets only the ~3 ms anti-click fade
    rig.noteOn (0.15);        // C (silent), 120 ms after B -> full 100 ms fade for B
    rig.render (0.30);

    CHECK_NEAR (rig.at (0.02), -kL, 0.004);
    CHECK_NEAR (rig.at (0.03), 0.0, 0.01);                  // B full, A still ~full
    CHECK_NEAR (rig.at (0.03 + 0.0015), kL * 0.5, 0.01);    // middle of the 3 ms micro-fade (144 samples)
    CHECK_NEAR (rig.at (0.03 + 0.004), kL, 0.004);          // A gone, B full: double hit sounds complete
    CHECK_NEAR (rig.at (0.1499), kL, 0.004);

    CHECK_NEAR (rig.at (0.15), kL, 0.004);                  // C starts silent, B still full
    CHECK_NEAR (rig.at (0.20), kL * 0.5, 0.01);             // 50 ms into B's 100 ms fade
    CHECK_NEAR (rig.at (0.26), 0.0, 0.003);                 // B finished
}

static void testDoubleHitDisabled()
{
    gCurrentTest = "double-hit disabled (window 0)";
    Rig rig (48000.0, 64);
    rig.engine.globals.fadeEnabled.store (true);
    rig.engine.globals.fadeMs.store (100.0f);
    rig.engine.globals.doubleHitMs.store (0.0f);

    rig.engine.addAsset (dcAsset ("A", -1.0f));
    rig.engine.addAsset (dcAsset ("B", 1.0f));

    rig.noteOn (0.0);
    rig.noteOn (0.02);
    rig.render (0.30);

    CHECK_NEAR (rig.at (0.02), 0.0, 0.01);
    CHECK_NEAR (rig.at (0.07), kL * 0.5, 0.01);             // full fade, not the micro fade
    CHECK_NEAR (rig.at (0.14), kL, 0.004);
}

static void testGate()
{
    gCurrentTest = "gate (note length)";
    Rig rig;
    rig.engine.globals.velocity.store (0.0f);
    rig.engine.globals.releaseMs.store (10.0f);

    rig.engine.addAsset (dcAsset ("Long", 1.0f, 2.0));
    rig.engine.addAsset (dcAsset ("Short", 0.5f, 0.05f));

    auto& longSlot = rig.engine.slotAt (0);
    longSlot.params.gate.store (true);

    rig.noteOn (0.0);
    rig.noteOff (0.10);
    rig.render (0.20);

    CHECK_NEAR (rig.at (0.05), kL, 0.004);
    CHECK_NEAR (rig.at (0.10), kL, 0.006);                  // release starts
    CHECK_NEAR (rig.at (0.105), kL * 0.5, 0.012);           // half of the 10 ms release fade
    CHECK_NEAR (rig.at (0.112), 0.0, 0.002);                // silent after the release

    // one-shot: note-off does not stop it (fresh rig so the sequential pointer does not matter)
    Rig rigOneShot;
    rigOneShot.engine.addAsset (dcAsset ("Long", 1.0f, 2.0));
    rigOneShot.noteOn (0.0);
    rigOneShot.noteOff (0.10);
    rigOneShot.render (2.2);
    CHECK_NEAR (rigOneShot.at (0.05), kL, 0.004);
    CHECK_NEAR (rigOneShot.at (0.30), kL, 0.004);           // still playing long after note-off
    CHECK_NEAR (lastAudibleTime (rigOneShot.L, rigOneShot.sr), 2.0, 0.01);

    // gated sample shorter than the note: ends naturally
    Rig rig2;
    rig2.engine.globals.releaseMs.store (10.0f);
    rig2.engine.addAsset (dcAsset ("Short", 0.5f, 0.05f));
    rig2.engine.slotAt (0).params.gate.store (true);
    rig2.noteOn (0.0);
    rig2.noteOff (0.5);
    rig2.render (0.7);
    CHECK_NEAR (rig2.at (0.02), kL * 0.5, 0.004);
    CHECK_NEAR (rig2.at (0.10), 0.0, 0.0001);
    CHECK_NEAR (lastAudibleTime (rig2.L, rig2.sr), 0.05, 0.003);
}

static void testResamplePitch()
{
    gCurrentTest = "resample pitch tracking";

    auto run = [] (int note, float cents, double expectedFreq, double expectedDur)
    {
        Rig rig;
        rig.engine.addAsset (sineAsset ("Sine", 100.0, 1.0));
        rig.engine.slotAt (0).params.cents.store (cents);
        rig.noteOn (0.0, note);
        rig.render (expectedDur + 0.3);

        const double f = measureFrequency (rig.L, rig.sr, 0.03, expectedDur * 0.9);
        CHECK_NEAR (f, expectedFreq, 1.5);

        const double end = lastAudibleTime (rig.L, rig.sr);
        CHECK_NEAR (end, expectedDur, 0.03);
    };

    run (60, 0.0f, 100.0, 1.0);                       // C5 = original
    run (72, 0.0f, 200.0, 0.5);                       // +12 semitones: double pitch, half duration
    run (67, 0.0f, 100.0 * 1.498307, 1.0 / 1.498307); // +7 semitones
    run (48, 0.0f, 50.0, 2.0);                        // -12 semitones (sample repeats content slower); duration 2 s
    run (60, 100.0f, 100.0 * 1.059463, 1.0 / 1.059463); // +100 cents
}

static void testStretch()
{
    gCurrentTest = "stretch mode (WSOLA)";

    auto run = [] (const juce::String& label, int note, float semis, float cents, float timePct,
                   double expectedFreq, double expectedDur)
    {
        Rig rig;
        rig.engine.addAsset (sineAsset ("Sine", 100.0, 1.0));
        auto& p = rig.engine.slotAt (0).params;
        p.mode.store (1);
        p.semis.store (semis);
        p.cents.store (cents);
        p.timePct.store (timePct);

        rig.noteOn (0.0, note);
        rig.render (expectedDur + 0.25);

        const double t0 = 0.15;
        const double t1 = juce::jmax (t0 + 0.1, expectedDur * 0.8);
        const double f = measureFrequency (rig.L, rig.sr, t0, t1);
        CHECK_NEAR (f, expectedFreq, 3.0);

        const double end = lastAudibleTime (rig.L, rig.sr);
        CHECK_NEAR (end, expectedDur, 0.09);

        bool finite = true;
        float peak = 0.0f;
        for (float v : rig.L)
        {
            if (! std::isfinite (v)) finite = false;
            peak = juce::jmax (peak, std::abs (v));
        }
        CHECK (finite);
        CHECK (peak > 0.3f && peak < 1.3f);

        std::printf ("    %-34s freq %.2f Hz (exp %.2f), end %.3f s (exp %.3f), peak %.3f\n",
                     label.toRawUTF8(), f, expectedFreq, end, expectedDur, peak);
    };

    run ("pitch +12, time 100%", 60, 12.0f, 0.0f, 100.0f, 200.0, 1.0);
    run ("pitch 0, time 50%", 60, 0.0f, 0.0f, 50.0f, 100.0, 0.5);
    run ("pitch +7, time 200%", 60, 7.0f, 0.0f, 200.0f, 100.0 * 1.498307, 2.0);
    run ("pitch 0, time 100% (S=1)", 60, 0.0f, 0.0f, 100.0f, 100.0, 1.0);
    run ("note C6 tracking, time 100%", 72, 0.0f, 0.0f, 100.0f, 200.0, 1.0);
    run ("pitch -5, time 150%", 60, -5.0f, 0.0f, 150.0f, 100.0 * 0.749154, 1.5);
    run ("pitch +12, time 50% (S=1)", 60, 12.0f, 0.0f, 50.0f, 200.0, 0.5);
    run ("pitch 0, time 300% (UI +200)", 60, 0.0f, 0.0f, 300.0f, 100.0, 3.0);

    // Extreme negative Time (UI -200 % -> 0.1 %): the 1 s sample must last ~1 ms, not the extra
    // vocoder hop tail. The stream is clamped to the exact Time duration.
    {
        Rig rig;
        rig.engine.addAsset (sineAsset ("Sine", 440.0, 1.0));
        auto& p = rig.engine.slotAt (0).params;
        p.mode.store (1);
        p.timePct.store (kTimeMinPct);
        rig.noteOn (0.0);
        rig.render (0.2);

        const double end = lastAudibleTime (rig.L, rig.sr);
        std::printf ("    pitch 0, time 0.1%% (UI -200)       end %.5f s (exp 0.001)\n", end);
        CHECK (end > 0.0005 && end <= 0.0015);
        CHECK_NEAR (rig.at (0.01), 0.0, 1e-5);

        bool finite = true;
        float peak = 0.0f;
        for (float v : rig.L)
        {
            if (! std::isfinite (v)) finite = false;
            peak = juce::jmax (peak, std::abs (v));
        }
        CHECK (finite);
        CHECK (peak > 0.05f);
    }
}

/** Energy of a signal NOT explained by a single sinusoid at a known frequency (dB relative to total). */
static double singleToneResidualDb (const std::vector<float>& x, double sr, int a, int b, double freq)
{
    const double w = 2.0 * juce::MathConstants<double>::pi * freq;

    // Exact 2x2 least-squares fit of A*sin(wt) + B*cos(wt) (full Gram matrix, not just its diagonal).
    double sx = 0.0, cx = 0.0, ss = 0.0, cc = 0.0, sc = 0.0, energy = 0.0;

    for (int i = a; i < b; ++i)
    {
        const double t = (double) (i - a) / sr;
        const double si = std::sin (w * t);
        const double co = std::cos (w * t);
        const double v = (double) x[(size_t) i];

        sx += v * si;
        cx += v * co;
        ss += si * si;
        cc += co * co;
        sc += si * co;
        energy += v * v;
    }

    const double det = ss * cc - sc * sc;
    double fitEnergy = 0.0;

    if (std::abs (det) > 1.0e-18)
    {
        const double A = (cc * sx - sc * cx) / det;
        const double B = (ss * cx - sc * sx) / det;
        fitEnergy = A * sx + B * cx;
    }

    return 10.0 * std::log10 (juce::jmax (1.0e-25, energy - fitEnergy) / juce::jmax (1.0e-25, energy));
}

static void testStretchTransparency()
{
    gCurrentTest = "stretch transparency / purity";

    // S = 1 (pitch 0, time 100%): the Stretch engine must reproduce the input almost exactly.
    {
        Rig rig;
        rig.engine.addAsset (sineAsset ("Sine", 440.0, 1.0));
        rig.engine.slotAt (0).params.mode.store (1);
        rig.noteOn (0.0);
        rig.render (1.0);

        const double res = singleToneResidualDb (rig.L, rig.sr, (int) (0.25 * rig.sr), (int) (0.85 * rig.sr), 440.0);
        std::printf ("    stretch S=1 (pitch 0, time 100%%): residual %.1f dB\n", res);
        CHECK (res < -80.0);
    }

    // Stretch with pitch + time change on a single tone: expected frequency, artefacts far below the signal.
    {
        Rig rig;
        rig.engine.addAsset (sineAsset ("Sine", 440.0, 1.5));
        rig.engine.slotAt (0).params.mode.store (1);
        rig.engine.slotAt (0).params.semis.store (3.0f);
        rig.engine.slotAt (0).params.timePct.store (120.0f);
        rig.noteOn (0.0);
        rig.render (1.8);

        const double expected = 440.0 * std::pow (2.0, 3.0 / 12.0);
        const double res = singleToneResidualDb (rig.L, rig.sr, (int) (0.3 * rig.sr), (int) (0.9 * rig.sr), expected);
        std::printf ("    stretch pitch +3st time 120%%: residual %.1f dB\n", res);
        CHECK (res < -70.0);
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 1.8, 0.12);   // 1.5 s * 120% (+ vocoder tail)
    }

    // Resample mode (band-limited sinc): arbitrary interval, almost no interpolation artefacts.
    {
        Rig rig;
        rig.engine.addAsset (sineAsset ("Sine", 1000.0, 1.5));
        rig.engine.slotAt (0).params.semis.store (3.0f);
        rig.noteOn (0.0);
        rig.render (1.4);

        const double expected = 1000.0 * std::pow (2.0, 3.0 / 12.0);
        const double res = singleToneResidualDb (rig.L, rig.sr, (int) (0.1 * rig.sr), (int) (0.45 * rig.sr), expected);
        std::printf ("    resample 1 kHz pitch +3st: residual %.1f dB\n", res);
        CHECK (res < -80.0);
    }
}

static void testStartEndReverse()
{
    gCurrentTest = "start/end trim and reverse";
    auto ramp = [] (int, double t) { return (float) t; };   // 0 -> 1 over 1 s

    {
        Rig rig;
        rig.engine.globals.fadeEnabled.store (false);
        rig.engine.addAsset (makeAsset ("Ramp", 48000.0, 1.0, ramp));
        rig.engine.slotAt (0).params.start.store (0.5f);
        rig.engine.slotAt (0).params.end.store (1.0f);
        rig.noteOn (0.0);
        rig.render (0.8);

        CHECK_NEAR (rig.at (0.0), 0.5 * kL, 0.006);
        CHECK_NEAR (rig.at (0.24), 0.74 * kL, 0.008);
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 0.5, 0.01);
        CHECK_NEAR (rig.at (0.55), 0.0, 0.0005);
    }

    {
        Rig rig;
        rig.engine.globals.fadeEnabled.store (false);
        rig.engine.addAsset (makeAsset ("Ramp", 48000.0, 1.0, ramp));
        rig.engine.slotAt (0).params.reverse.store (true);
        rig.noteOn (0.0);
        rig.render (1.2);

        CHECK_NEAR (rig.at (0.0), 1.0 * kL, 0.006);
        CHECK_NEAR (rig.at (0.25), 0.75 * kL, 0.008);
        CHECK_NEAR (rig.at (0.49), 0.51 * kL, 0.008);
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 1.0, 0.01);
    }

    {
        Rig rig;
        rig.engine.globals.fadeEnabled.store (false);
        rig.engine.addAsset (makeAsset ("Ramp", 48000.0, 1.0, ramp));
        rig.engine.slotAt (0).params.start.store (0.8f);
        rig.engine.slotAt (0).params.end.store (0.2f);      // swapped internally
        rig.noteOn (0.0);
        rig.render (0.8);

        CHECK_NEAR (rig.at (0.0), 0.2 * kL, 0.006);
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 0.6, 0.012);
    }
}

static void testGainPanVelocityMaster()
{
    gCurrentTest = "gain / pan / velocity / master";

    {
        Rig rig;
        rig.engine.addAsset (dcAsset ("DC", 1.0f));
        rig.engine.slotAt (0).params.gainDb.store (6.0f);
        rig.noteOn (0.0);
        rig.render (0.05);
        CHECK_NEAR (rig.at (0.02), kL * 1.995262, 0.004);
        CHECK_NEAR (rig.atR (0.02), kL * 1.995262, 0.004);
    }

    {
        Rig rig;
        rig.engine.addAsset (dcAsset ("DC", 1.0f));
        rig.engine.slotAt (0).params.pan.store (-1.0f);
        rig.noteOn (0.0);
        rig.render (0.05);
        CHECK_NEAR (rig.at (0.02), 1.0, 0.004);
        CHECK_NEAR (rig.atR (0.02), 0.0, 0.0005);
    }

    {
        Rig rig;
        rig.engine.globals.velocity.store (100.0f);
        rig.engine.addAsset (dcAsset ("DC", 1.0f));
        rig.noteOn (0.0, 60, 64);
        rig.render (0.05);
        CHECK_NEAR (rig.at (0.02), kL * (64.0 / 127.0), 0.004);
    }

    {
        Rig rig;
        rig.engine.globals.masterDb.store (-6.0f);
        rig.engine.addAsset (dcAsset ("DC", 1.0f));
        rig.noteOn (0.0);
        rig.render (0.05);
        CHECK_NEAR (rig.at (0.02), kL * 0.501187, 0.004);
    }
}

static void testAudition()
{
    gCurrentTest = "audition (click to listen)";
    Rig rig;
    rig.engine.globals.fadeMs.store (30.0f);
    rig.engine.globals.doubleHitMs.store (80.0f);
    rig.engine.addAsset (dcAsset ("A", -1.0f));
    rig.engine.addAsset (dcAsset ("B", 1.0f));

    const int idA = rig.engine.slotIdAt (0);
    const int idB = rig.engine.slotIdAt (1);

    rig.engine.auditionSlot (1);
    rig.render (0.05);
    CHECK (rig.engine.getLastTriggeredSlot() == idB);
    CHECK_NEAR (rig.at (0.02), kL, 0.004);

    // auditions do not advance the sequential pointer
    rig.noteOn (0.10);
    rig.render (0.15);
    CHECK (rig.engine.getLastTriggeredSlot() == idA);
    CHECK_NEAR (rig.at (0.14), -kL, 0.004);

    rig.noteOn (0.20);
    rig.render (0.25);
    CHECK (rig.engine.getLastTriggeredSlot() == idB);
    CHECK_NEAR (rig.at (0.24), kL, 0.004);
}

static bool approxEqual (float a, float b, float tol = 1.0e-6f) { return std::abs (a - b) <= tol; }

static void testSaveLoad()
{
    gCurrentTest = "state save/load (embedded audio)";

    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("ShotSamplerTests_" + juce::String::toHexString (juce::Time::currentTimeMillis()));
    dir.createDirectory();

    const auto f1 = dir.getChildFile ("b_zeta.wav");
    const auto f2 = dir.getChildFile ("a_alpha.wav");

    CHECK (writeWav (f1, 44100.0, 1, 0.5, [] (int, double t) { return (float) (0.5 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * t)); }));
    CHECK (writeWav (f2, 48000.0, 2, 0.3, [] (int c, double t) { return (float) ((c == 0 ? 0.6 : -0.4) * std::sin (2.0 * juce::MathConstants<double>::pi * 330.0 * t)); }));

    auto aPtr = std::make_unique<Engine>();
    Engine& a = *aPtr;
    a.prepare (48000.0);

    juce::String err;
    const int i1 = a.addFile (f1, err);
    const int i2 = a.addFile (f2, err);
    CHECK (i1 == 0);
    CHECK (i2 == 0);                                  // "a_alpha.wav" sorts before "b_zeta.wav"
    CHECK (a.getNumSlots() == 2);
    CHECK (a.slotAt (0).fileName == "a_alpha.wav");   // natural order
    CHECK (a.slotAt (1).fileName == "b_zeta.wav");
    CHECK (a.slotAt (0).owner->sourceChannels == 2);
    CHECK (a.slotAt (1).owner->sourceChannels == 1);
    CHECK_NEAR (a.slotAt (0).owner->sourceSampleRate, 48000.0, 0.001);
    CHECK_NEAR (a.slotAt (1).owner->sourceSampleRate, 44100.0, 0.001);

    // mono file duplicated to both channels
    CHECK (approxEqual (a.slotAt (1).owner->audio.getSample (0, 100), a.slotAt (1).owner->audio.getSample (1, 100), 1.0e-7f));
    // embedded original bytes
    CHECK (a.slotAt (0).owner->originalFile.getSize() == (size_t) f2.getSize());
    CHECK (a.slotAt (0).colourArgb != 0);

    a.globals.randomMode.store (true);
    a.globals.allowRepeat.store (true);
    a.globals.fadeEnabled.store (false);
    a.globals.fadeMs.store (77.0f);
    a.globals.doubleHitMs.store (55.0f);
    a.globals.releaseMs.store (22.0f);
    a.globals.velocity.store (33.0f);
    a.globals.masterDb.store (-3.5f);
    a.globals.startRandomMs.store (42.0f);
    a.globals.fadeRandomMs.store (2500.0f);          // beyond the classic 500 ms cap (proportional range)
    a.globals.fadeRandomCurve.store (65.0f);
    a.globals.trimLinkAll.store (true);              // state v9
    a.globals.allowStartClick.store (true);          // state v10
    a.globals.applyAllLink.store (true);             // state v10

    auto& p = a.slotAt (0).params;
    p.gainDb.store (-4.5f);
    p.pan.store (0.25f);
    p.semis.store (3.0f);
    p.cents.store (-20.0f);
    p.timePct.store (150.0f);
    p.start.store (0.1f);
    p.end.store (0.9f);
    p.mode.store (1);
    p.reverse.store (true);
    p.gate.store (true);
    p.trimPct.store (25.0f);
    a.slotAt (1).params.trimPct.store (12.5f);
    a.slotAt (1).params.timePct.store (300.0f);      // extreme Time round-trips (UI +200 %)

    const juce::MemoryBlock state = a.saveState();
    CHECK (state.getSize() > 1000);

    // remove the source files: the state must still restore everything
    CHECK (f1.deleteFile());
    CHECK (f2.deleteFile());

    auto bPtr = std::make_unique<Engine>();
    Engine& b = *bPtr;
    b.prepare (48000.0);
    CHECK (b.loadState (state.getData(), state.getSize()));
    CHECK (b.getNumSlots() == 2);
    CHECK (b.slotAt (0).fileName == "a_alpha.wav");
    CHECK (b.slotAt (1).fileName == "b_zeta.wav");
    CHECK (b.slotAt (0).params.start.load() == 0.1f);
    CHECK (b.slotAt (0).filePath == a.slotAt (0).filePath);
    CHECK (b.slotAt (0).colourArgb == a.slotAt (0).colourArgb);
    CHECK (b.slotAt (1).colourArgb == a.slotAt (1).colourArgb);

    CHECK (b.globals.randomMode.load() == true);
    CHECK (b.globals.allowRepeat.load() == true);
    CHECK (b.globals.fadeEnabled.load() == false);
    CHECK_NEAR (b.globals.fadeMs.load(), 77.0, 1e-4);
    CHECK_NEAR (b.globals.doubleHitMs.load(), 55.0, 1e-4);
    CHECK_NEAR (b.globals.releaseMs.load(), 22.0, 1e-4);
    CHECK_NEAR (b.globals.velocity.load(), 33.0, 1e-4);
    CHECK_NEAR (b.globals.masterDb.load(), -3.5, 1e-4);
    CHECK_NEAR (b.globals.startRandomMs.load(), 42.0, 1e-4);
    CHECK_NEAR (b.globals.fadeRandomMs.load(), 2500.0, 1e-3);
    CHECK_NEAR (b.globals.fadeRandomCurve.load(), 65.0, 1e-4);   // state v6
    CHECK (b.globals.trimLinkAll.load() == true);                // state v9 ("Aplicar a todos" Trim)
    CHECK (b.globals.allowStartClick.load() == true);            // state v10 ("Permitir clic")
    CHECK (b.globals.applyAllLink.load() == true);               // state v10 ("Aplicar a todos" Modo/Reverse/Gate)

    const auto& q = b.slotAt (0).params;
    CHECK_NEAR (q.gainDb.load(), -4.5, 1e-5);
    CHECK_NEAR (q.pan.load(), 0.25, 1e-5);
    CHECK_NEAR (q.semis.load(), 3.0, 1e-5);
    CHECK_NEAR (q.cents.load(), -20.0, 1e-5);
    CHECK_NEAR (q.timePct.load(), 150.0, 1e-5);
    CHECK_NEAR (q.start.load(), 0.1, 1e-5);
    CHECK_NEAR (q.end.load(), 0.9, 1e-5);
    CHECK (q.mode.load() == 1);
    CHECK (q.reverse.load() == true);
    CHECK (q.gate.load() == true);
    CHECK_NEAR (q.trimPct.load(), 25.0, 1e-5);               // Trim knob round-trips (state v8)
    CHECK_NEAR (b.slotAt (1).params.timePct.load(), 300.0, 1e-5);   // extreme Time round-trips

    // untouched slot keeps defaults; its Trim knob value round-trips too
    CHECK_NEAR (b.slotAt (1).params.gainDb.load(), 0.0, 1e-6);
    CHECK (b.slotAt (1).params.mode.load() == 0);
    CHECK_NEAR (b.slotAt (1).params.trimPct.load(), 12.5, 1e-4);

    // decoded audio identical
    const auto& srcA = a.slotAt (0).owner->audio;
    const auto& srcB = b.slotAt (0).owner->audio;
    CHECK (srcA.getNumSamples() == srcB.getNumSamples());
    bool audioOk = srcA.getNumSamples() == srcB.getNumSamples();
    if (audioOk)
    {
        for (int ch = 0; ch < 2 && audioOk; ++ch)
            for (int i = 0; i < srcA.getNumSamples(); i += 97)
                if (! approxEqual (srcA.getSample (ch, i), srcB.getSample (ch, i)))
                    audioOk = false;
    }
    CHECK (audioOk);

    // garbage and truncated states are rejected without touching the engine
    const unsigned char garbage[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    auto cPtr = std::make_unique<Engine>();
    Engine& c = *cPtr;
    c.prepare (48000.0);
    CHECK (! c.loadState (garbage, sizeof (garbage)));
    CHECK (c.getNumSlots() == 0);
    CHECK (! c.loadState (state.getData(), 40));
    CHECK (c.getNumSlots() == 0);

    // loading over existing content replaces it
    CHECK (b.loadState (state.getData(), state.getSize()));
    CHECK (b.getNumSlots() == 2);

    // replace keeps parameters, changes asset, re-sorts
    const auto f3 = dir.getChildFile ("c_new.wav");
    CHECK (writeWav (f3, 48000.0, 2, 0.2, [] (int, double) { return 0.25f; }));
    juce::String err2;
    const int newUi = b.replaceSlotFile (0, f3, err2);
    CHECK (newUi == 1);                               // "b_zeta.wav" < "c_new.wav"
    CHECK (b.slotAt (1).fileName == "c_new.wav");
    CHECK_NEAR (b.slotAt (1).params.gainDb.load(), -4.5, 1e-5);   // parameters follow the slot
    CHECK (b.getNumSlots() == 2);

    // remove
    b.removeSlot (0);
    CHECK (b.getNumSlots() == 1);
    CHECK (b.slotAt (0).fileName == "c_new.wav");

    dir.deleteRecursively();
}

static void testResetParams()
{
    gCurrentTest = "reset slot params";
    auto ePtr = std::make_unique<Engine>();
    Engine& e = *ePtr;
    e.prepare (48000.0);
    e.addAsset (dcAsset ("A", 0.1f));
    auto& p = e.slotAt (0).params;
    p.gainDb.store (5.0f);
    p.semis.store (7.0f);
    p.gate.store (true);
    const uint32_t rev = e.getStateRevision();
    e.resetSlotParams (0);
    CHECK (e.getStateRevision() != rev);
    CHECK_NEAR (p.gainDb.load(), 0.0, 1e-6);
    CHECK_NEAR (p.semis.load(), 0.0, 1e-6);
    CHECK_NEAR (p.timePct.load(), 100.0, 1e-6);
    CHECK (p.gate.load() == false);
}

static void testVoicePoolStress()
{
    gCurrentTest = "voice pool stress";
    Rig rig (48000.0, 64);
    rig.engine.globals.fadeEnabled.store (true);
    rig.engine.globals.fadeMs.store (500.0f);
    rig.engine.globals.doubleHitMs.store (0.0f);

    for (int i = 0; i < 10; ++i)
        rig.engine.addAsset (dcAsset ("S" + juce::String (i), 0.05f * (float) (i + 1), 5.0));

    // 120 rapid triggers, each one as late as 1 sample after the previous -> every voice is fading with 500 ms
    for (int k = 0; k < 120; ++k)
        rig.noteOn ((double) k * 0.001, 60 + (k % 12));

    rig.render (1.0);

    bool finite = true;
    for (float v : rig.L)
        if (! std::isfinite (v)) finite = false;
    CHECK (finite);
    CHECK (rig.engine.getActiveVoiceCount() <= kMaxVoices);
    CHECK (rig.engine.getActiveVoiceCount() >= 1);
}

static void testStartRandomizer()
{
    gCurrentTest = "start randomizer (Inicio RND)";
    auto ramp = [] (int, double t) { return (float) t; };   // 2 s ramp: value == time in seconds

    // start marker at 0.25 (0.5 s into the 2 s ramp), random offset up to 100 ms on every trigger
    Rig rig (48000.0, 64);
    rig.engine.globals.fadeEnabled.store (false);
    rig.engine.globals.allowStartClick.store (true);   // measure the raw jitter (anti-click micro-fade off)
    rig.engine.addAsset (makeAsset ("Ramp", 48000.0, 2.0, ramp));
    rig.engine.slotAt (0).params.start.store (0.25f);
    rig.engine.globals.startRandomMs.store (100.0f);

    std::vector<float> offsets;
    for (int k = 0; k < 48; ++k)
    {
        const double t = 0.15 * (double) k;     // 7200 samples apart: exact
        rig.noteOn (t);
        rig.render (t + 0.01);
        offsets.push_back (rig.at (t) / (float) kL - 0.5f);   // extra seconds beyond the Start marker
    }

    float mn = 1.0e9f, mx = -1.0e9f;
    bool inRange = true;
    for (float o : offsets)
    {
        if (! std::isfinite (o) || o < -0.0005f || o > 0.1001f)
            inRange = false;
        mn = juce::jmin (mn, o);
        mx = juce::jmax (mx, o);
    }
    CHECK (inRange);
    CHECK (mx - mn > 0.04f);     // really varies between triggers
    CHECK (mn < 0.03f);          // can be almost zero
    CHECK (mx > 0.07f);          // can be close to the configured maximum

    // knob at 0 -> no offset at all: starts exactly on the Start marker
    Rig rig0 (48000.0, 64);
    rig0.engine.globals.fadeEnabled.store (false);
    rig0.engine.globals.allowStartClick.store (true);
    rig0.engine.addAsset (makeAsset ("Ramp", 48000.0, 2.0, ramp));
    rig0.engine.slotAt (0).params.start.store (0.25f);
    rig0.engine.globals.startRandomMs.store (0.0f);
    rig0.noteOn (0.0);
    rig0.render (0.05);
    CHECK_NEAR (rig0.at (0.0) / kL, 0.5, 0.001);            // first rendered sample sits on the Start marker

    // reversed sample: the jitter still moves the region start (logical start) forward
    Rig rigRev (48000.0, 64);
    rigRev.engine.globals.fadeEnabled.store (false);
    rigRev.engine.globals.allowStartClick.store (true);
    rigRev.engine.addAsset (makeAsset ("Ramp", 48000.0, 2.0, ramp));
    rigRev.engine.slotAt (0).params.reverse.store (true);
    rigRev.engine.slotAt (0).params.start.store (0.1f);   // 0.2 s
    rigRev.engine.globals.startRandomMs.store (50.0f);    // 0..0.05 s -> stream starts between 1.95 s and 2.0 s of the ramp
    bool revOk = true;
    for (int k = 0; k < 20; ++k)
    {
        const double t = 0.15 * (double) k;
        rigRev.noteOn (t);
        rigRev.render (t + 0.01);
        const float v = rigRev.at (t) / (float) kL;
        if (! std::isfinite (v) || v < 1.999f - 0.05f - 0.002f || v > 2.0f + 0.001f)
            revOk = false;
    }
    CHECK (revOk);

    // jitter as large as the trimmed region: clamps to the last sample of the region (no crash, never past End)
    Rig rigClamp (48000.0, 64);
    rigClamp.engine.globals.fadeEnabled.store (false);
    rigClamp.engine.globals.allowStartClick.store (true);
    rigClamp.engine.addAsset (makeAsset ("Ramp", 48000.0, 2.0, ramp));
    rigClamp.engine.slotAt (0).params.start.store (0.9f);   // 1.8 s
    rigClamp.engine.slotAt (0).params.end.store (1.0f);     // 2.0 s -> 0.2 s region
    rigClamp.engine.globals.startRandomMs.store (200.0f);   // up to 0.2 s of jitter
    bool clampOk = true;
    for (int k = 0; k < 30; ++k)
    {
        const double t = 0.15 * (double) k;
        rigClamp.noteOn (t);
        rigClamp.render (t + 0.01);
        const float v = rigClamp.at (t) / (float) kL;
        if (! std::isfinite (v) || v < 1.8f - 0.001f || v > 2.0f + 0.001f)
            clampOk = false;
    }
    CHECK (clampOk);
}

static void testStartAntiClick()
{
    gCurrentTest = "Inicio RND anti-click (Permitir clic)";

    // Default OFF: a ~3 ms raised-cosine fade-in removes the click when starting at a random point.
    {
        Rig rig;
        rig.engine.globals.fadeEnabled.store (false);
        rig.engine.addAsset (dcAsset ("DC", 1.0f, 0.5f));
        rig.engine.globals.startRandomMs.store (50.0f);
        // allowStartClick defaults to false
        rig.noteOn (0.0);
        rig.render (0.01);

        const int n3ms = (int) std::lround (0.003 * rig.sr);   // 144 samples
        CHECK_NEAR (rig.at (0.0), 0.0, 1e-5);
        CHECK_NEAR (rig.at ((double) (n3ms / 2) / rig.sr), kL * 0.5, 0.002);   // 1.5 ms -> 50 % of a raised cosine
        CHECK_NEAR (rig.at ((double) (n3ms - 1) / rig.sr), kL, 0.002);
        CHECK_NEAR (rig.at ((double) n3ms / rig.sr), kL, 1e-4);
        CHECK_NEAR (rig.at (0.005), kL, 1e-4);
    }

    // ON: the user deliberately allows the click: sample 0 is already at full level.
    {
        Rig rig;
        rig.engine.globals.fadeEnabled.store (false);
        rig.engine.globals.allowStartClick.store (true);
        rig.engine.addAsset (dcAsset ("DC", 1.0f, 0.5f));
        rig.engine.globals.startRandomMs.store (50.0f);
        rig.noteOn (0.0);
        rig.render (0.01);

        CHECK_NEAR (rig.at (0.0), kL, 0.002);
        CHECK_NEAR (rig.at ((double) 24 / rig.sr), kL, 0.002);
    }

    // Inicio RND = 0: no anti-click fade-in either way (the sample starts on the Start marker).
    {
        Rig rig;
        rig.engine.globals.fadeEnabled.store (false);
        rig.engine.addAsset (dcAsset ("DC", 1.0f, 0.5f));
        rig.noteOn (0.0);
        rig.render (0.01);

        CHECK_NEAR (rig.at (0.0), kL, 1e-4);
    }
}

static void testFadeRandomMax()
{
    gCurrentTest = "Fade RND proportional maximum";

    CHECK_NEAR (fadeRandomMaxMs (-1.0), 500.0, 1e-3);
    CHECK_NEAR (fadeRandomMaxMs (0.0), 500.0, 1e-3);
    CHECK_NEAR (fadeRandomMaxMs (0.25), 500.0, 1e-3);
    CHECK_NEAR (fadeRandomMaxMs (0.5), 500.0, 1e-3);
    CHECK_NEAR (fadeRandomMaxMs (0.8), 800.0, 1e-2);
    CHECK_NEAR (fadeRandomMaxMs (3.0), 3000.0, 1e-2);
    CHECK_NEAR (fadeRandomMaxMs (13.8), 13800.0, 1e-1);
    CHECK_NEAR (fadeRandomMaxMs (1000.0), kFadeRandomMaxMsLimit, 1e-2);

    // Engine cap: a 0.8 s sample with a huge stored Fade RND (10000 ms) fades at most 800 ms, so
    // early in the sample almost all triggers are at full level (uncapped 0..10000 ms would be
    // fading in most of them). Each trigger is spaced 150 ms apart.
    Rig rig;
    rig.engine.globals.fadeEnabled.store (false);
    rig.engine.addAsset (dcAsset ("DC", 1.0f, 0.8));
    rig.engine.globals.fadeRandomMs.store (10000.0f);

    int fullAt50ms = 0;
    for (int k = 0; k < 24; ++k)
    {
        const double t0 = 0.15 * (double) k;
        rig.noteOn (t0);
        rig.render (t0 + 0.06);
        if (rig.at (t0 + 0.05) > 0.99f * (float) kL)
            ++fullAt50ms;
    }
    CHECK (fullAt50ms >= 18);   // expected ~22-23 with the 800 ms cap
}

static void testApplyAllParams()
{
    gCurrentTest = "Aplicar a todos (Modo / Reverse / Gate)";

    auto ePtr = std::make_unique<Engine>();
    Engine& e = *ePtr;
    e.prepare (48000.0);
    e.addAsset (dcAsset ("A", 0.25f, 0.1));
    e.addAsset (dcAsset ("B", 0.25f, 0.1));
    e.addAsset (dcAsset ("C", 0.25f, 0.1));
    CHECK (e.getNumSlots() == 3);
    if (e.getNumSlots() != 3)
        return;

    CHECK (e.globals.applyAllLink.load() == false);

    // Unlinked: Mode, Reverse and Gate only change the selected sample.
    e.setSlotMode (0, 1);
    e.setSlotReverse (0, true);
    e.setSlotGate (0, true);
    CHECK (e.slotAt (0).params.mode.load() == 1);
    CHECK (e.slotAt (0).params.reverse.load() == true);
    CHECK (e.slotAt (0).params.gate.load() == true);
    CHECK (e.slotAt (1).params.mode.load() == 0);
    CHECK (e.slotAt (1).params.reverse.load() == false);
    CHECK (e.slotAt (1).params.gate.load() == false);
    CHECK (e.slotAt (2).params.mode.load() == 0);

    // Turning the link ON applies the selected sample's three values to every sample.
    e.globals.applyAllLink.store (true);
    e.applySlotParamsToAll (0);
    for (int i = 0; i < 3; ++i)
    {
        CHECK (e.slotAt (i).params.mode.load() == 1);
        CHECK (e.slotAt (i).params.reverse.load() == true);
        CHECK (e.slotAt (i).params.gate.load() == true);
    }

    // Linked: changing any of the three on one sample changes every sample.
    e.setSlotMode (1, 0);
    e.setSlotReverse (1, false);
    e.setSlotGate (1, false);
    for (int i = 0; i < 3; ++i)
    {
        CHECK (e.slotAt (i).params.mode.load() == 0);
        CHECK (e.slotAt (i).params.reverse.load() == false);
        CHECK (e.slotAt (i).params.gate.load() == false);
    }

    e.setSlotMode (2, 1);
    e.setSlotReverse (2, true);
    e.setSlotGate (2, true);
    for (int i = 0; i < 3; ++i)
    {
        CHECK (e.slotAt (i).params.mode.load() == 1);
        CHECK (e.slotAt (i).params.reverse.load() == true);
        CHECK (e.slotAt (i).params.gate.load() == true);
    }

    // A sample added while the link is ON inherits Mode, Reverse and Gate from the shared values.
    CHECK (e.addAsset (dcAsset ("D", 0.25f, 0.1)) >= 0);
    CHECK (e.getNumSlots() == 4);
    if (e.getNumSlots() == 4)
    {
        CHECK (e.slotAt (3).fileName == "D");
        CHECK (e.slotAt (3).params.mode.load() == 1);
        CHECK (e.slotAt (3).params.reverse.load() == true);
        CHECK (e.slotAt (3).params.gate.load() == true);
    }

    // Reset with the link ON resets Mode, Reverse and Gate on every sample.
    e.resetSlotParams (1);
    for (int i = 0; i < e.getNumSlots(); ++i)
    {
        CHECK (e.slotAt (i).params.mode.load() == 0);
        CHECK (e.slotAt (i).params.reverse.load() == false);
        CHECK (e.slotAt (i).params.gate.load() == false);
    }

    // Link OFF decouples the samples again.
    e.setSlotMode (2, 1);
    e.setSlotGate (2, true);
    for (int i = 0; i < e.getNumSlots(); ++i)
    {
        CHECK (e.slotAt (i).params.mode.load() == 1);
        CHECK (e.slotAt (i).params.gate.load() == true);
    }

    e.globals.applyAllLink.store (false);
    e.setSlotReverse (0, true);
    CHECK (e.slotAt (0).params.reverse.load() == true);
    CHECK (e.slotAt (1).params.reverse.load() == false);

    e.setSlotMode (1, 0);
    CHECK (e.slotAt (0).params.mode.load() == 1);
    CHECK (e.slotAt (1).params.mode.load() == 0);
    CHECK (e.slotAt (2).params.mode.load() == 1);

    e.setSlotGate (2, false);
    CHECK (e.slotAt (0).params.gate.load() == true);
    CHECK (e.slotAt (1).params.gate.load() == true);
    CHECK (e.slotAt (2).params.gate.load() == false);
}

static void testTimeMapping()
{
    gCurrentTest = "Time bipolar mapping (-200..+200 %)";

    CHECK_NEAR (timePctFromOffset (0.0f), 100.0f, 1e-4);
    CHECK_NEAR (timePctFromOffset (50.0f), 150.0f, 1e-4);
    CHECK_NEAR (timePctFromOffset (200.0f), 300.0f, 1e-3);
    CHECK_NEAR (timePctFromOffset (-50.0f), 50.0f, 1e-4);
    CHECK_NEAR (timePctFromOffset (-99.0f), 1.0f, 1e-4);
    CHECK_NEAR (timePctFromOffset (-149.5f), std::pow (0.1f, 0.5f), 1e-4);   // geometric half = 0.316 %
    CHECK_NEAR (timePctFromOffset (-200.0f), 0.1f, 1e-3);
    CHECK_NEAR (timePctFromOffset (999.0f), 300.0f, 1e-3);
    CHECK_NEAR (timePctFromOffset (-999.0f), 0.1f, 1e-3);

    for (float off : { -200.0f, -150.0f, -120.0f, -99.0f, -50.0f, 0.0f, 37.0f, 200.0f })
        CHECK_NEAR (timeOffsetFromPct (timePctFromOffset (off)), off, 0.05f);
    for (float pct : { 0.1f, 0.5f, 1.0f, 50.0f, 100.0f, 150.0f, 300.0f })
        CHECK_NEAR (timePctFromOffset (timeOffsetFromPct (pct)), pct, 1e-2f * pct + 1e-3f);
}

static void testRemoveAll()
{
    gCurrentTest = "remove all slots (Quitar todo)";
    Rig rig;
    rig.engine.globals.fadeEnabled.store (false);
    rig.engine.addAsset (dcAsset ("A", 1.0f));
    rig.engine.addAsset (dcAsset ("B", 0.5f));
    rig.engine.addAsset (dcAsset ("C", 0.25f));
    CHECK (rig.engine.getNumSlots() == 3);

    rig.noteOn (0.0);
    rig.render (0.03);
    CHECK_NEAR (rig.at (0.02), kL, 0.004);

    const uint32_t counterBefore = rig.engine.getTriggerCounter();
    const int lastBefore = rig.engine.getLastTriggeredSlot();

    rig.engine.removeAllSlots();
    CHECK (rig.engine.getNumSlots() == 0);
    CHECK (rig.engine.findUiIndexForSlotId (0) == -1);
    CHECK (rig.engine.findUiIndexForSlotId (lastBefore) == -1);

    // nothing new can be triggered; the voice that was already playing is not cut abruptly
    rig.noteOn (0.05);
    rig.render (0.08);
    CHECK (rig.engine.getTriggerCounter() == counterBefore);
    CHECK (rig.engine.getLastTriggeredSlot() == lastBefore);
    CHECK_NEAR (rig.at (0.07), kL, 0.004);

    // the engine stays usable afterwards
    rig.engine.addAsset (dcAsset ("D", -1.0f));
    CHECK (rig.engine.getNumSlots() == 1);
    rig.noteOn (0.10);
    rig.render (0.13);
    CHECK (rig.engine.getTriggerCounter() == counterBefore + 1);
    CHECK_NEAR (rig.at (0.12), -kL, 0.004);

    // state round-trip after clearing (and after re-adding)
    rig.engine.removeAllSlots();
    const juce::MemoryBlock emptyState = rig.engine.saveState();
    auto e2 = std::make_unique<Engine>();
    e2->prepare (48000.0);
    e2->addAsset (dcAsset ("X", 0.1f));
    CHECK (e2->loadState (emptyState.getData(), emptyState.getSize()));
    CHECK (e2->getNumSlots() == 0);
}

static juce::MemoryBlock makeOldState (int version, float startRandomMs)
{
    juce::MemoryBlock block;
    juce::MemoryOutputStream os (block, false);
    os.writeInt (0x5348534D);   // magic 'SHSM'
    os.writeInt (version);
    os.writeBool (true);        // random
    os.writeBool (false);       // allow repeat
    os.writeBool (true);        // fade enabled
    os.writeFloat (55.0f);      // fadeMs
    os.writeFloat (90.0f);      // doubleHitMs
    os.writeFloat (15.0f);      // releaseMs
    os.writeFloat (50.0f);      // velocity
    os.writeFloat (-2.0f);      // masterDb
    if (version >= 2) os.writeFloat (startRandomMs);
    if (version >= 3) os.writeFloat (0.0f);
    if (version >= 4) os.writeBool (false);
    if (version >= 6) os.writeFloat (0.0f);   // fadeRandomCurve (v6+; v7 has the same global layout)
    if (version >= 9) os.writeBool (true);    // trimLinkAll (v9; absent in v8 and older)
    os.writeInt (0);            // no slots
    return block;
}

static void testStateV1Compatibility()
{
    gCurrentTest = "state v1-v8 compatibility";

    // Global-only states: v1..v7 load with the defaults of every field introduced later.
    // (v7 only existed briefly before the single Trim knob; its layout matches v6.)
    for (int version = 1; version <= 7; ++version)
    {
        const juce::MemoryBlock block = makeOldState (version, 123.0f);

        auto ePtr = std::make_unique<Engine>();
        Engine& e = *ePtr;
        e.prepare (48000.0);
        e.globals.startRandomMs.store (77.0f);
        e.globals.fadeRandomMs.store (88.0f);

        CHECK (e.loadState (block.getData(), block.getSize()));
        CHECK (e.getNumSlots() == 0);
        CHECK (e.globals.randomMode.load() == true);
        CHECK (e.globals.allowRepeat.load() == false);
        CHECK (e.globals.fadeEnabled.load() == true);
        CHECK_NEAR (e.globals.fadeMs.load(), 55.0, 1e-4);
        CHECK_NEAR (e.globals.doubleHitMs.load(), 90.0, 1e-4);
        CHECK_NEAR (e.globals.releaseMs.load(), 15.0, 1e-4);
        CHECK_NEAR (e.globals.velocity.load(), 50.0, 1e-4);
        CHECK_NEAR (e.globals.masterDb.load(), -2.0, 1e-4);
        CHECK_NEAR (e.globals.startRandomMs.load(), version >= 2 ? 123.0 : 0.0, 1e-4);
        CHECK_NEAR (e.globals.fadeRandomMs.load(), 0.0, 1e-6);   // absent before v3 -> 0
        CHECK_NEAR (e.globals.fadeRandomCurve.load(), 0.0, 1e-6); // absent before v6 -> 0 (raised cosine)
        CHECK (! e.isManualOrder());                             // manual order flag only exists since v4
    }

    // State v9 (ShotSampler 1.2.1): the new v10 flags ("Permitir clic" and the right-column
    // "Aplicar a todos") are absent and must load OFF, keeping trimLinkAll as saved.
    {
        const juce::MemoryBlock block = makeOldState (9, 123.0f);
        auto ePtr = std::make_unique<Engine>();
        Engine& e = *ePtr;
        e.prepare (48000.0);
        e.globals.trimLinkAll.store (false);
        e.globals.allowStartClick.store (true);
        e.globals.applyAllLink.store (true);
        CHECK (e.loadState (block.getData(), block.getSize()));
        CHECK (e.globals.trimLinkAll.load() == true);
        CHECK (e.globals.allowStartClick.load() == false);
        CHECK (e.globals.applyAllLink.load() == false);
    }

    // A v4..v7 project with one slot. Old versions applied Trim to the Start/End markers over the
    // full sample (start 0.15, end 0.85 here); on load that playable region is migrated into the
    // sample's physical trim window (playback stays identical) and the handles become 0..1.
    // v5 adds the per-slot Trim flag; v6/v7 add Fade RND curve and an old trim-extra float (ignored).
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("ShotSamplerStateOld_" + juce::String::toHexString (juce::Time::currentTimeMillis()));
    dir.createDirectory();
    const auto f = dir.getChildFile ("old.wav");
    CHECK (writeWav (f, 48000.0, 2, 0.5, [] (int, double t) { return (t >= 0.2 && t < 0.4) ? 0.5f : 0.0f; }));

    juce::MemoryBlock bytes;
    CHECK (f.loadFileAsData (bytes));

    auto makeLegacySlotState = [&] (int version, bool trimOn)
    {
        juce::MemoryBlock block;
        juce::MemoryOutputStream os (block, false);
        os.writeInt (0x5348534D);   // magic 'SHSM'
        os.writeInt (version);
        os.writeBool (false);       // random
        os.writeBool (false);       // allow repeat
        os.writeBool (true);        // fade enabled
        os.writeFloat (30.0f);
        os.writeFloat (80.0f);
        os.writeFloat (10.0f);
        os.writeFloat (70.0f);
        os.writeFloat (0.0f);
        os.writeFloat (0.0f);       // startRandomMs (v2)
        os.writeFloat (0.0f);       // fadeRandomMs (v3)
        os.writeBool (false);       // manualOrder (v4)
        if (version >= 6)
            os.writeFloat (0.0f);   // fadeRandomCurve (v6)
        os.writeInt (1);            // one slot

        os.writeString ("old.wav");
        os.writeString (f.getFullPathName());
        os.writeInt ((int) 0xFF112233u);
        os.writeFloat (0.0f);       // gain
        os.writeFloat (0.0f);       // pan
        os.writeFloat (0.0f);       // semis
        os.writeFloat (0.0f);       // cents
        os.writeFloat (100.0f);     // time
        os.writeFloat (0.15f);      // start
        os.writeFloat (0.85f);      // end
        os.writeInt (0);            // mode
        os.writeBool (false);       // reverse
        os.writeBool (false);       // gate
        if (version >= 5)
            os.writeBool (trimOn);  // trim flag (v5)
        if (version >= 6)
            os.writeFloat (35.0f);  // v6 trimExtraMs / v7 trimExtraPct (ignored: superseded by trimPct)
        os.writeInt ((int) bytes.getSize());
        os.write (bytes.getData(), bytes.getSize());
        return block;
    };

    for (int version : { 4, 5, 6, 7 })
    {
        const juce::MemoryBlock block = makeLegacySlotState (version, true);

        auto ePtr = std::make_unique<Engine>();
        Engine& e = *ePtr;
        e.prepare (48000.0);
        CHECK (e.loadState (block.getData(), block.getSize()));
        CHECK (e.getNumSlots() == 1);

        if (e.getNumSlots() == 1)
        {
            const auto& p = e.slotAt (0).params;
            const auto* asset = e.slotAt (0).owner.get();
            CHECK (asset != nullptr);
            if (asset != nullptr)
            {
                CHECK (asset->getFullNumSamples() == 24000);
                CHECK (asset->getTrimStart() == 3600);      // 0.15 * 24000 (old Start marker)
                CHECK (asset->getTrimEnd()   == 20400);     // 0.85 * 24000 (old End marker)
                CHECK_NEAR (asset->lengthSeconds(), 0.35, 1e-4);   // same playable region as before
            }
            CHECK_NEAR (p.trimPct.load(), kTrimDefaultPct, 1e-6);   // old Trim ON -> default 50 % knob
            CHECK_NEAR (p.start.load(), 0.0, 1e-6);     // handles at the ends of the physically cut sample
            CHECK_NEAR (p.end.load(), 1.0, 1e-6);
            CHECK_NEAR (e.globals.fadeRandomCurve.load(), 0.0, 1e-6);
        }
    }

    // Old Trim OFF state (v6/v7): full sample kept, saved Start/End markers preserved, Trim knob at 0 %
    for (int version : { 6, 7 })
    {
        const juce::MemoryBlock block = makeLegacySlotState (version, false);

        auto ePtr = std::make_unique<Engine>();
        Engine& e = *ePtr;
        e.prepare (48000.0);
        CHECK (e.loadState (block.getData(), block.getSize()));
        CHECK (e.getNumSlots() == 1);

        if (e.getNumSlots() == 1)
        {
            const auto& p = e.slotAt (0).params;
            const auto* asset = e.slotAt (0).owner.get();
            CHECK (asset != nullptr);
            if (asset != nullptr)
            {
                CHECK (asset->getTrimStart() == 0);
                CHECK (asset->getTrimEnd() == 24000);
                CHECK_NEAR (asset->lengthSeconds(), 0.5, 1e-6);
            }
            CHECK_NEAR (p.trimPct.load(), 0.0, 1e-6);
            CHECK_NEAR (p.start.load(), 0.15, 1e-5);
            CHECK_NEAR (p.end.load(), 0.85, 1e-5);
        }
    }

    // State v8 (ShotSampler 1.2.0, just before "Aplicar a todos"): per-slot trimPct with Start/End
    // relative to the physically cut sample, and no global trimLinkAll flag yet.
    {
        juce::MemoryBlock block;
        {
            juce::MemoryOutputStream os (block, false);
            os.writeInt (0x5348534D);   // magic 'SHSM'
            os.writeInt (8);
            os.writeBool (false);       // random
            os.writeBool (false);       // allow repeat
            os.writeBool (true);        // fade enabled
            os.writeFloat (30.0f);
            os.writeFloat (80.0f);
            os.writeFloat (10.0f);
            os.writeFloat (70.0f);
            os.writeFloat (0.0f);
            os.writeFloat (0.0f);       // startRandomMs
            os.writeFloat (0.0f);       // fadeRandomMs
            os.writeBool (false);       // manualOrder
            os.writeFloat (0.0f);       // fadeRandomCurve
            os.writeInt (1);            // one slot

            os.writeString ("old.wav");
            os.writeString (f.getFullPathName());
            os.writeInt ((int) 0xFF112233u);
            os.writeFloat (0.0f);       // gain
            os.writeFloat (0.0f);       // pan
            os.writeFloat (0.0f);       // semis
            os.writeFloat (0.0f);       // cents
            os.writeFloat (100.0f);     // time
            os.writeFloat (0.1f);       // start (relative to the cut sample)
            os.writeFloat (0.9f);       // end
            os.writeInt (0);            // mode
            os.writeBool (false);       // reverse
            os.writeBool (false);       // gate
            os.writeFloat (100.0f);     // trimPct (v8)
            os.writeInt ((int) bytes.getSize());
            os.write (bytes.getData(), bytes.getSize());
        }

        auto ePtr = std::make_unique<Engine>();
        Engine& e = *ePtr;
        e.prepare (48000.0);
        e.globals.trimLinkAll.store (true);
        CHECK (e.loadState (block.getData(), block.getSize()));
        CHECK (e.getNumSlots() == 1);
        CHECK (e.globals.trimLinkAll.load() == false);      // absent before v9 -> OFF
        if (e.getNumSlots() == 1)
        {
            const auto& p = e.slotAt (0).params;
            const auto* asset = e.slotAt (0).owner.get();
            CHECK_NEAR (p.trimPct.load(), 100.0, 1e-5);
            CHECK_NEAR (p.start.load(), 0.1, 1e-5);         // manual handles preserved
            CHECK_NEAR (p.end.load(), 0.9, 1e-5);
            CHECK (asset != nullptr);
            if (asset != nullptr)
            {
                CHECK (asset->getTrimStart() == 9504);      // tone 0.20..0.40 + 2 ms margins (at any threshold)
                CHECK (asset->getTrimEnd()   == 19296);
                CHECK_NEAR (asset->lengthSeconds(), 0.204, 1e-4);
            }
        }
    }

    dir.deleteRecursively();

    // future versions are rejected
    juce::MemoryBlock block = makeOldState (1, 0.0f);
    block[7] = 99;
    auto ePtr = std::make_unique<Engine>();
    Engine& e = *ePtr;
    e.prepare (48000.0);
    CHECK (! e.loadState (block.getData(), block.getSize()));
}

static void testWavPackLoading()
{
    gCurrentTest = "WavPack (.wv) loading";

    CHECK (SampleLoader::isSupportedExtension ("C:\\x\\Attack Snare 01.wv"));
    CHECK (SampleLoader::isSupportedExtension ("C:\\x\\KICK.WV"));
    CHECK (SampleLoader::isSupportedExtension ("C:\\x\\loop.flac"));

    // FL Studio's bundled packs ship .wv files; use one of them as a real-world decoder check.
    const juce::File snareDir ("C:\\Program Files\\Image-Line\\FL Studio 2026\\Data\\Patches\\Packs\\Drums (ModeAudio)\\Snares");
    juce::Array<juce::File> wvFiles;
    snareDir.findChildFiles (wvFiles, juce::File::findFiles, false, "*.wv");
    wvFiles.sort();

    if (wvFiles.isEmpty())
    {
        std::printf ("    (no FL Studio .wv pack found on this machine: decoder check skipped)\n");
        return;
    }

    SampleLoader loader;
    int checked = 0;

    // Decode a spread of files from the pack and verify plausible audio + engine integration.
    for (int idx = 0; idx < wvFiles.size() && checked < 6; idx += juce::jmax (1, wvFiles.size() / 6))
    {
        const auto& f = wvFiles.getReference (idx);
        juce::String err;
        auto asset = loader.loadFromFile (f, err);

        CHECK (asset != nullptr);
        if (asset == nullptr)
        {
            std::printf ("    failed: %s -> %s\n", f.getFileName().toRawUTF8(), err.toRawUTF8());
            continue;
        }

        const int n = asset->audio.getNumSamples();
        CHECK (n > 200);
        CHECK (asset->sourceSampleRate >= 8000.0 && asset->sourceSampleRate <= 192000.0);
        CHECK (asset->audio.getNumChannels() == 2);

        double energy = 0.0, peak = 0.0;
        bool finite = true;
        for (int i = 0; i < n; ++i)
        {
            const float v = asset->audio.getSample (0, i);
            if (! std::isfinite (v)) finite = false;
            energy += (double) v * v;
            peak = juce::jmax (peak, (double) std::abs (v));
        }
        CHECK (finite);
        CHECK (peak > 0.01);                                    // real audio, not silence
        CHECK (peak < 4.0);
        CHECK (std::sqrt (energy / n) > 0.001);

        // the original (compressed) .wv bytes are kept for embedding in the plugin state
        CHECK (asset->originalFile.getSize() == (size_t) f.getSize());

        // a .wv added to the engine plays through the whole pipeline
        Rig rig;
        const int ui = rig.engine.addFile (f, err);
        CHECK (ui >= 0);
        if (ui >= 0)
        {
            rig.noteOn (0.0);
            rig.render (juce::jmin (0.25, (double) n / asset->sourceSampleRate * 0.9));
            double outEnergy = 0.0;
            bool outFinite = true;
            for (float v : rig.L) { if (! std::isfinite (v)) outFinite = false; outEnergy += (double) v * v; }
            CHECK (outFinite);
            CHECK (outEnergy > 1.0e-4);
        }

        std::printf ("    decoded %s: %.1f ms, %.0f Hz, %d ch, peak %.2f\n",
                     f.getFileName().toRawUTF8(), 1000.0 * (double) n / asset->sourceSampleRate,
                     asset->sourceSampleRate, asset->sourceChannels, peak);

        ++checked;
    }

    CHECK (checked > 0);

    for (int idx : { 95, 190 })
    {
        if (idx < wvFiles.size())
        {
            const auto& f = wvFiles.getReference (idx);
            juce::String err;
            auto asset = loader.loadFromFile (f, err);
            std::printf ("    probe %s -> %s (%s)\n", f.getFileName().toRawUTF8(), asset != nullptr ? "ok" : "FAIL", err.toRawUTF8());
            CHECK (asset != nullptr);
        }
    }

    // state round-trip must re-decode the embedded WavPack bytes (decoder selection by magic, not extension)
    {
        const auto f = wvFiles.getFirst();
        juce::String err;
        auto aPtr = std::make_unique<Engine>();
        Engine& a = *aPtr;
        a.prepare (48000.0);
        CHECK (a.addFile (f, err) == 0);
        const juce::MemoryBlock state = a.saveState();

        auto bPtr = std::make_unique<Engine>();
        Engine& b = *bPtr;
        b.prepare (48000.0);
        CHECK (b.loadState (state.getData(), state.getSize()));
        CHECK (b.getNumSlots() == 1);
        if (b.getNumSlots() == 1)
        {
            const auto& sa = a.slotAt (0).owner->audio;
            const auto& sb = b.slotAt (0).owner->audio;
            CHECK (sa.getNumSamples() == sb.getNumSamples());
            bool same = sa.getNumSamples() == sb.getNumSamples();
            for (int i = 0; same && i < sa.getNumSamples(); i += 7)
                if (! approxEqual (sa.getSample (0, i), sb.getSample (0, i)))
                    same = false;
            CHECK (same);
        }
    }
}

static void testFadeRandomizer()
{
    gCurrentTest = "end fade randomizer (Fade RND)";

    auto dc = [] (float value, double seconds)
    {
        return makeAsset ("DC", 48000.0, seconds, [value] (int, double) { return value; });
    };

    // 1) Fade RND off: full level until the very end of the region.
    {
        Rig rig;
        rig.engine.addAsset (dc (1.0f, 1.0));
        rig.noteOn (0.0);
        rig.render (1.05);
        CHECK_NEAR (rig.at (0.05), kL, 0.002);
        CHECK_NEAR (rig.at (0.95), kL, 0.002);
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 1.0, 0.003);
    }

    // 2) One trigger with Fade RND = 200 ms: full level at the start, raised-cosine fade that always
    //    completes exactly on the End marker; length is random in [0, 200 ms].
    {
        Rig rig;
        rig.engine.globals.fadeRandomMs.store (200.0f);
        rig.engine.addAsset (dc (1.0f, 1.0));
        rig.noteOn (0.0);
        rig.render (1.1);

        CHECK_NEAR (rig.at (0.02), kL, 0.002);                    // untouched at the beginning
        CHECK_NEAR (rig.at (0.795), kL, 0.002);                   // fade cannot start before 0.8 s
        CHECK_NEAR (rig.at (1.001), 0.0, 0.001);                  // silence after the End marker
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 1.0, 0.006); // ends on the End marker

        // measure the fade length from the 50%-level crossing (cosine midpoint); 0 = no fade drawn
        double fadeLen = 0.0;
        for (int i = (int) (0.79 * rig.sr); i < (int) (1.0 * rig.sr); ++i)
        {
            if (rig.L[(size_t) i] >= 0.5f * (float) kL && rig.L[(size_t) i + 1] < 0.5f * (float) kL)
            {
                fadeLen = 2.0 * (1.0 - ((double) i + 0.5) / rig.sr);
                break;
            }
        }

        CHECK (fadeLen >= 0.0 && fadeLen <= 0.205);

        if (fadeLen > 0.02)
        {
            // cosine shape: 25% progress -> 0.854, 75% progress -> 0.146 of the full level
            const double at25 = rig.at (1.0 - 0.75 * fadeLen) / kL;
            const double at75 = rig.at (1.0 - 0.25 * fadeLen) / kL;
            CHECK_NEAR (at25, 0.8536, 0.02);
            CHECK_NEAR (at75, 0.1464, 0.02);
        }

        // smooth, never negative, never above the full level
        bool smooth = true;
        for (int i = (int) (0.79 * rig.sr); i < (int) (1.0 * rig.sr); ++i)
            if (rig.L[(size_t) i + 1] > rig.L[(size_t) i] + 1.0e-4f || rig.L[(size_t) i] < -1.0e-5f || rig.L[(size_t) i] > (float) kL + 1.0e-4f)
                smooth = false;
        CHECK (smooth);
    }

    // 3) Random every trigger: 16 triggers, each fade length is uniform in [0, 200 ms].
    {
        Rig rig;
        rig.engine.globals.fadeRandomMs.store (200.0f);
        rig.engine.addAsset (dc (1.0f, 1.0));

        std::vector<double> fades;
        bool endOk = true;

        for (int k = 0; k < 16; ++k)
        {
            const double t0 = 1.15 * (double) k;
            rig.noteOn (t0);
            rig.render (t0 + 1.05);

            const int a = (int) std::llround ((t0 + 0.79) * rig.sr);
            const int b = (int) std::llround ((t0 + 1.0) * rig.sr);
            double fade = 0.0;

            for (int i = a; i < b; ++i)
                if (rig.L[(size_t) i] >= 0.5f * (float) kL && rig.L[(size_t) i + 1] < 0.5f * (float) kL)
                {
                    fade = 2.0 * (1.0 - ((double) (i + 0.5) / rig.sr - t0));
                    break;
                }

            fades.push_back (fade);

            if (std::abs (rig.at (t0 + 1.0) + 0.0) > 0.03 || std::abs (rig.at (t0 + 1.03)) > 0.001)
                endOk = false;
        }

        double mn = 1.0e9, mx = -1.0e9;
        bool inRange = true;
        for (double f : fades)
        {
            if (f < -0.002 || f > 0.205) inRange = false;
            mn = juce::jmin (mn, f);
            mx = juce::jmax (mx, f);
        }

        CHECK (endOk);
        CHECK (inRange);
        CHECK (mx - mn > 0.08);
        CHECK (mn < 0.06);
        CHECK (mx > 0.14);
    }

    // 4) Clamping: Fade RND (500 ms) larger than the sample (80 ms) -> fade covers the whole region
    //    but playback still starts at full level.
    {
        Rig rig;
        rig.engine.globals.fadeRandomMs.store (500.0f);
        rig.engine.addAsset (dc (1.0f, 0.08));
        rig.noteOn (0.0);
        rig.render (0.12);

        CHECK_NEAR (rig.at (0.0), kL, 0.003);
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 0.08, 0.004);
        CHECK_NEAR (rig.at (0.085), 0.0, 0.0005);

        bool nonIncreasing = true;
        for (int i = 1; i < (int) (0.08 * rig.sr); ++i)
            if (rig.L[(size_t) i] > rig.L[(size_t) i - 1] + 1.0e-4f || rig.L[(size_t) i] > (float) kL + 1.0e-4f || rig.L[(size_t) i] < -1.0e-5f)
                nonIncreasing = false;
        CHECK (nonIncreasing);
    }

    // 5) Stretch mode: the fade lives on the source timeline. With Time 120% it lasts 1.2x longer in
    //    output time and the voice ends on the stretched End marker (1.0 s * 1.2 = 1.2 s).
    {
        Rig rig;
        rig.engine.addAsset (sineAsset ("Sine", 200.0, 1.0));
        rig.engine.slotAt (0).params.mode.store (1);
        rig.engine.slotAt (0).params.timePct.store (120.0f);
        rig.engine.globals.fadeRandomMs.store (100.0f);
        rig.noteOn (0.0);
        rig.render (1.35);

        auto rmsWin = [&rig] (double a, double b)
        {
            double s = 0.0;
            for (int i = (int) (a * rig.sr); i < (int) (b * rig.sr); ++i)
                s += (double) rig.L[(size_t) i] * (double) rig.L[(size_t) i];
            return std::sqrt (s / ((b - a) * rig.sr));
        };

        CHECK_NEAR (rmsWin (0.80, 0.95), kL * 0.70710678, 0.015);     // full level before the fade zone
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 1.2, 0.05);      // ends on the stretched End marker
        CHECK (rmsWin (1.24, 1.34) < 0.002);
        CHECK_NEAR (rmsWin (0.02, 0.10), kL * 0.70710678, 0.015);     // attack untouched
    }

    // 6) Reverse: the fade is still applied at the end of playback.
    {
        Rig rig;
        rig.engine.globals.fadeRandomMs.store (150.0f);
        rig.engine.addAsset (dc (1.0f, 1.0));
        rig.engine.slotAt (0).params.reverse.store (true);
        rig.noteOn (0.0);
        rig.render (1.1);

        CHECK_NEAR (rig.at (0.05), kL, 0.002);
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 1.0, 0.006);
        CHECK_NEAR (rig.at (1.001), 0.0, 0.001);
    }

    // 7) Fade RND together with Inicio RND: first played sample is at full level and the sound still
    //    ends (with its fade) on the End marker.
    {
        Rig rig;
        rig.engine.globals.allowStartClick.store (true);   // raw start at full level (no anti-click)
        rig.engine.addAsset (dc (1.0f, 1.0));
        rig.engine.globals.startRandomMs.store (80.0f);
        rig.engine.globals.fadeRandomMs.store (120.0f);
        rig.noteOn (0.0);
        rig.render (1.1);

        double first = -1.0;
        for (int i = 0; i < 10; ++i)
            if (rig.L[(size_t) i] > 1.0e-4f) { first = rig.L[(size_t) i]; break; }

        CHECK_NEAR (first, kL, 0.004);

        // The random start offset shortens the region: the fade completes at 1.0 s - offset
        // (offset is in [0, 80 ms]).
        const double end = lastAudibleTime (rig.L, rig.sr);
        CHECK (end <= 1.006 && end >= 1.0 - 0.0805 - 0.006);
        CHECK_NEAR (rig.at (1.001), 0.0, 0.001);
    }

    // 8) "Curva RND" (fadeRandomCurve 0..100 %): shapes the Fade RND fade-out without changing
    //    its random length. 0 % keeps the plain raised cosine; higher values make the fade more
    //    pronounced (the voice gain becomes cos-curve ^ (1 + 3 * curve/100): 1x .. 4x).
    {
        // 1 ms constant sample, Fade RND max 500 ms: almost always the fade covers the whole
        // 1 ms region, so the shape can be measured at 25 % and 50 % of the fade. (A random fade
        // shorter than 1 ms has probability 0.2 % per trigger; retry a few times if that happens.)
        Rig rig;
        rig.engine.globals.fadeEnabled.store (false);
        rig.engine.globals.fadeRandomMs.store (500.0f);
        rig.engine.globals.fadeRandomCurve.store (100.0f);
        rig.engine.addAsset (dc (1.0f, 0.001));

        // readPos is incremented before the fade factor is evaluated, so output sample 11 is at
        // 12/48 = 25 % of the fade and sample 23 is at 24/48 = 50 %.
        const double i25 = 11.0 / 48000.0, i50 = 23.0 / 48000.0;
        const double exp25 = std::pow (0.5 * (1.0 + std::cos (juce::MathConstants<double>::pi * 0.25)), 4.0);
        const double exp50 = 0.0625;   // 0.5^4
        bool gotFullFade = false;

        for (int k = 0; k < 8 && ! gotFullFade; ++k)
        {
            const double t0 = 0.01 * (double) k;
            rig.noteOn (t0);
            rig.render (t0 + 0.004);
            const double at25 = rig.at (t0 + i25) / kL;
            const double at50 = rig.at (t0 + i50) / kL;
            if (std::abs (at25 - exp25) < 0.04 && std::abs (at50 - exp50) < 0.03)
                gotFullFade = true;
        }

        CHECK (gotFullFade);   // curve 100 % reaches ~0.531 at 25 % and ~0.0625 at 50 % of the fade

        // 50 % curve -> exponent 2.5 at the 25 % point (0.673), still between 0 % and 100 %
        Rig rig50;
        rig50.engine.globals.fadeEnabled.store (false);
        rig50.engine.globals.fadeRandomMs.store (500.0f);
        rig50.engine.globals.fadeRandomCurve.store (50.0f);
        rig50.engine.addAsset (dc (1.0f, 0.001));

        const double exp25b = std::pow (0.5 * (1.0 + std::cos (juce::MathConstants<double>::pi * 0.25)), 2.5);
        bool gotMid = false;
        for (int k = 0; k < 8 && ! gotMid; ++k)
        {
            const double t0 = 0.01 * (double) k;
            rig50.noteOn (t0);
            rig50.render (t0 + 0.004);
            if (std::abs (rig50.at (t0 + i25) / kL - exp25b) < 0.04)
                gotMid = true;
        }
        CHECK (gotMid);

        // The curve knob has no effect while Fade RND is 0: full level until the End marker.
        Rig rigOff;
        rigOff.engine.globals.fadeEnabled.store (false);
        rigOff.engine.globals.fadeRandomMs.store (0.0f);
        rigOff.engine.globals.fadeRandomCurve.store (100.0f);
        rigOff.engine.addAsset (dc (1.0f, 0.08));
        rigOff.noteOn (0.0);
        rigOff.render (0.10);
        CHECK_NEAR (rigOff.at (0.01) / kL, 1.0, 0.005);
        CHECK_NEAR (rigOff.at (0.04) / kL, 1.0, 0.005);
        CHECK_NEAR (rigOff.at (0.075) / kL, 1.0, 0.005);
        CHECK_NEAR (rigOff.at (0.085), 0.0, 0.001);
    }
}

static void testAutoTrim()
{
    gCurrentTest = "Trim (physical cut, FL-style)";

    // 1 s asset: lead silence, DC body, tail silence (all times in seconds)
    auto padded = [] (float level, double lead, double body, double tail)
    {
        return makeAsset ("Padded", 48000.0, lead + body + tail, [=] (int, double t)
        {
            return (t >= lead && t < lead + body) ? level : 0.0f;
        });
    };

    // ---------- computeAutoTrimSamples / computeAutoTrim directly ----------
    {
        auto a = padded (0.5f, 0.30, 0.40, 0.30);
        const TrimRegion r = computeAutoTrim (*a);
        CHECK_NEAR (r.start, 0.30 - 0.002, 0.0002);    // 2 ms pre-roll margin
        CHECK_NEAR (r.end,   0.70 + 0.002, 0.0002);    // 2 ms post-roll margin

        const TrimSampleRange s = computeAutoTrimSamples (*a);
        CHECK (s.start == 14304);                      // (0.30 - 0.002) * 48000
        CHECK (s.end   == 33696);                      // (0.70 + 0.002) * 48000
    }

    // silent asset stays whole
    {
        auto a = makeAsset ("Silence", 48000.0, 1.0, [] (int, double) { return 0.0f; });
        const TrimRegion r = computeAutoTrim (*a);
        CHECK_NEAR (r.start, 0.0, 1e-6);
        CHECK_NEAR (r.end, 1.0, 1e-6);
    }

    // material that fills the asset is not trimmed at all
    {
        auto a = dcAsset ("DC", 1.0f, 0.5);
        const TrimRegion r = computeAutoTrim (*a);
        CHECK_NEAR (r.start, 0.0, 1e-6);
        CHECK_NEAR (r.end, 1.0, 1e-6);
    }

    // negative DC (peak is taken on |sample|) and threshold relative to the peak:
    // a -80 dBFS noise floor in the padding is removed when the body peaks at 0.5 (-66 dB relative)
    {
        auto neg = makeAsset ("Neg", 48000.0, 1.0, [] (int, double t)
        {
            return (t >= 0.25 && t < 0.75) ? -0.5f : 0.0f;
        });
        const TrimRegion rn = computeAutoTrim (*neg);
        CHECK_NEAR (rn.start, 0.25 - 0.002, 0.0002);
        CHECK_NEAR (rn.end,   0.75 + 0.002, 0.0002);

        auto noisy = makeAsset ("Noisy", 48000.0, 1.0, [] (int, double t)
        {
            if (t >= 0.25 && t < 0.75)
                return 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * t);
            return 0.0001f;
        });
        const TrimRegion r = computeAutoTrim (*noisy);
        CHECK (r.start > 0.240f && r.start < 0.260f);
        CHECK (r.end   > 0.740f && r.end   < 0.760f);
    }

    // ---------- every loaded sample is physically trimmed by default (Trim 50 % = -60 dB) ----------
    {
        Rig rig;
        rig.engine.addAsset (padded (0.5f, 0.30, 0.20, 0.50));   // 1.0 s file: tone 0.30..0.50
        rig.engine.addAsset (padded (0.5f, 0.10, 0.30, 0.10));   // 0.5 s file: tone 0.10..0.40
        rig.engine.addAsset (dcAsset ("Full", 0.5f, 0.5));

        CHECK (rig.engine.getNumSlots() == 3);
        if (rig.engine.getNumSlots() == 3)
        {
            for (int i = 0; i < 3; ++i)
            {
                CHECK_NEAR (rig.engine.slotAt (i).params.trimPct.load(), kTrimDefaultPct, 1e-6);
                // Start/End are never moved by the trim: they stay at the ends of the cut sample.
                CHECK_NEAR (rig.engine.slotAt (i).params.start.load(), 0.0, 1e-6);
                CHECK_NEAR (rig.engine.slotAt (i).params.end.load(), 1.0, 1e-6);
            }

            // order: "Full" first, then the two "Padded" in insertion order
            CHECK (rig.engine.slotAt (0).fileName == "Full");
            const auto* full = rig.engine.slotAt (0).owner.get();
            CHECK (full->getTrimStart() == 0 && full->getTrimEnd() == 24000);
            CHECK_NEAR (full->lengthSeconds(), 0.5, 1e-6);

            // slot 1: 1 s file -> physically cut to 0.298..0.502 s (204 ms)
            const auto* a1 = rig.engine.slotAt (1).owner.get();
            CHECK (a1->getFullNumSamples() == 48000);
            CHECK (a1->getTrimStart() == 14304);
            CHECK (a1->getTrimEnd()   == 24096);
            CHECK_NEAR (a1->lengthSeconds(), 0.204, 1e-4);

            // slot 2: 0.5 s file -> physically cut to 0.098..0.402 s (304 ms)
            const auto* a2 = rig.engine.slotAt (2).owner.get();
            CHECK (a2->getFullNumSamples() == 24000);
            CHECK (a2->getTrimStart() == 4704);
            CHECK (a2->getTrimEnd()   == 19296);
            CHECK_NEAR (a2->lengthSeconds(), 0.304, 1e-4);
        }
    }

    // ---------- the sample is cut physically; Start/End stay at the ends; Trim 0 % restores everything ----------
    {
        Rig rig (48000.0, 64);
        rig.engine.globals.fadeEnabled.store (false);
        rig.engine.addAsset (padded (0.5f, 0.50, 0.25, 0.25));     // 1 s file: 0.5 s silence + 0.25 s tone + 0.25 s silence

        auto& p = rig.engine.slotAt (0).params;
        auto* asset = rig.engine.slotAt (0).owner.get();
        CHECK_NEAR (p.trimPct.load(), 50.0, 1e-6);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);                    // handles never move with the trim
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);
        CHECK (asset->getFullNumSamples() == 48000);              // full decoded audio is preserved
        CHECK (asset->getTrimStart() == 23904);                    // 0.498 s
        CHECK (asset->getTrimEnd()   == 36096);                    // 0.752 s
        CHECK_NEAR (asset->lengthSeconds(), 0.254, 1e-4);          // the sample itself is now 254 ms long

        rig.noteOn (0.0);
        rig.render (0.10);
        CHECK_NEAR (rig.at (0.001), 0.0, 1e-4);                    // 2 ms pre-roll margin is silent
        CHECK_NEAR (rig.at (0.010) / kL, 0.5, 0.01);              // tone already playing at 10 ms
        CHECK_NEAR (rig.at (0.050) / kL, 0.5, 0.01);

        // Trim 0 %: no trim, the full sample (leading + trailing silence) is back; handles still at 0..1
        rig.engine.setSlotTrim (0, 0.0f);
        CHECK_NEAR (p.trimPct.load(), 0.0, 1e-6);
        CHECK (asset->getTrimStart() == 0 && asset->getTrimEnd() == 48000);
        CHECK_NEAR (asset->lengthSeconds(), 1.0, 1e-6);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);

        Rig rigOff (48000.0, 64);
        rigOff.engine.globals.fadeEnabled.store (false);
        rigOff.engine.addAsset (padded (0.5f, 0.50, 0.25, 0.25));
        rigOff.engine.setSlotTrim (0, 0.0f);
        rigOff.noteOn (0.0);
        rigOff.render (0.60);
        CHECK_NEAR (rigOff.at (0.40), 0.0, 1e-4);                  // still in the leading silence
        CHECK_NEAR (rigOff.at (0.51) / kL, 0.5, 0.01);             // tone starts at 0.50 s
        CHECK_NEAR (rigOff.at (0.60) / kL, 0.5, 0.01);

        // Trim 50 % again: the sample is cut physically again; Start/End still 0..1
        rigOff.engine.setSlotTrim (0, kTrimDefaultPct);
        const auto& po = rigOff.engine.slotAt (0).params;
        const auto* ao = rigOff.engine.slotAt (0).owner.get();
        CHECK_NEAR (po.trimPct.load(), 50.0, 1e-6);
        CHECK_NEAR (po.start.load(), 0.0, 1e-6);
        CHECK_NEAR (po.end.load(), 1.0, 1e-6);
        CHECK (ao->getTrimStart() == 23904 && ao->getTrimEnd() == 36096);
        CHECK_NEAR (ao->lengthSeconds(), 0.254, 1e-4);

        // Manual Start/End handles over the cut sample are kept when the Trim knob is moved (the knob
        // cuts the sample underneath, the handles themselves do not move).
        rigOff.engine.slotAt (0).params.start.store (0.2f);
        rigOff.engine.slotAt (0).params.end.store (0.8f);
        rigOff.engine.setSlotTrim (0, 80.0f);                      // -38.4 dB: the digital-silence padding is cut the same
        CHECK_NEAR (po.trimPct.load(), 80.0, 1e-6);
        CHECK_NEAR (po.start.load(), 0.2f, 1e-6);
        CHECK_NEAR (po.end.load(), 0.8f, 1e-6);
        CHECK (ao->getTrimStart() == 23904 && ao->getTrimEnd() == 36096);

        // and playback of the trimmed sample honours those manual handles (20 %..80 % of 254 ms = 152 ms)
        rigOff.noteOn (1.0);
        rigOff.render (1.40);
        const size_t from = (size_t) std::llround (1.0 * rigOff.sr);
        double played = 0.0;
        for (size_t i = rigOff.L.size(); i-- > from; )
        {
            if (std::abs (rigOff.L[i]) > 1.0e-3f)
            {
                played = (double) (i + 1) / rigOff.sr - 1.0;
                break;
            }
        }
        CHECK (played > 0.148 && played < 0.158);
    }

    // ---------- "Reiniciar parámetros" returns to the defaults, Trim 50 % included ----------
    {
        auto ePtr = std::make_unique<Engine>();
        Engine& e = *ePtr;
        e.prepare (48000.0);
        e.addAsset (padded (0.5f, 0.30, 0.30, 0.40));             // 1 s file: tone 0.30..0.60
        auto& p = e.slotAt (0).params;
        const auto* asset = e.slotAt (0).owner.get();

        e.setSlotTrim (0, 0.0f);
        p.gainDb.store (4.0f);
        p.start.store (0.1f);
        p.end.store (0.9f);
        CHECK_NEAR (p.trimPct.load(), 0.0, 1e-6);
        CHECK (asset->getTrimStart() == 0 && asset->getTrimEnd() == 48000);

        e.resetSlotParams (0);
        CHECK_NEAR (p.trimPct.load(), kTrimDefaultPct, 1e-6);      // default 50 % (-60 dB)
        CHECK_NEAR (p.gainDb.load(), 0.0, 1e-6);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);                    // handles back to the ends of the cut sample
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);
        CHECK (asset->getTrimStart() == 14304);                    // 0.298 s
        CHECK (asset->getTrimEnd()   == 28896);                    // 0.602 s
        CHECK_NEAR (asset->lengthSeconds(), 0.304, 1e-4);
    }

    // ---------- single Trim knob: physically cuts the sample like FL Studio's TRIM ----------
    {
        // Threshold mapping: 0 % = no trim; just above 0 % ~ -100 dB; 50 % (default) = -60 dB;
        // 100 % = -24 dB relative to the peak (most aggressive).
        CHECK_NEAR (trimThresholdDb (10.0f), -92.0, 1e-4);
        CHECK_NEAR (trimThresholdDb (25.0f), -80.0, 1e-4);
        CHECK_NEAR (trimThresholdDb (50.0f), -60.0, 1e-4);
        CHECK_NEAR (trimThresholdDb (75.0f), -42.0, 1e-4);
        CHECK_NEAR (trimThresholdDb (100.0f), -24.0, 1e-4);
        CHECK_NEAR (trimThresholdDb (-10.0f), -100.0, 1e-4);     // clamped to 0..100 %
        CHECK_NEAR (trimThresholdDb (250.0f), -24.0, 1e-4);

        // 1 s file: a 0.25 s tone (peak 0.5) padded with constant low-level noise (0.004 = -41.9 dB
        // below the peak). The default 50 % (-60 dB) keeps that noise floor, exactly like a real
        // sample whose tail never reaches digital silence; raising the knob above ~76 % cuts it away.
        auto noisyTone = makeAsset ("NoisyTone", 48000.0, 1.0, [] (int, double t)
        {
            if (t >= 0.50 && t < 0.75)
                return 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * t);
            return 0.004f;
        });

        // computeAutoTrim directly: at -40 dB (above the noise floor) only the tone + 2 ms margin remain.
        const TrimRegion r = computeAutoTrim (*noisyTone, -40.0f);
        CHECK_NEAR (r.start, 0.50 - 0.002, 0.0005);
        CHECK_NEAR (r.end,   0.75 + 0.002, 0.0005);

        // a decaying one-shot (exponential envelope, tau = 120 ms): at 100 % the quiet tail below
        // -24 dB relative to the peak is trimmed away; the attack at the start is never delayed.
        auto decay = makeAsset ("Decay", 48000.0, 1.0, [] (int, double t)
        {
            return (float) (std::exp (-t / 0.12) * std::sin (2.0 * juce::MathConstants<double>::pi * 100.0 * t));
        });
        const TrimRegion base = computeAutoTrim (*decay);
        const TrimRegion loud  = computeAutoTrim (*decay, trimThresholdDb (100.0f));
        CHECK (base.end > 0.80f && base.end < 0.86f);            // -60 dB tail kept almost whole
        CHECK (loud.end > 0.30f && loud.end < 0.37f);            // -24 dB: only the loud part of the tail
        CHECK (loud.end < base.end);
        CHECK_NEAR (base.start, 0.0, 1e-6);
        CHECK_NEAR (loud.start, 0.0, 1e-6);

        // a silent asset stays whole at any threshold
        auto silent = makeAsset ("Silent", 48000.0, 1.0, [] (int, double) { return 0.0f; });
        const TrimRegion rSil = computeAutoTrim (*silent, trimThresholdDb (100.0f));
        CHECK_NEAR (rSil.start, 0.0, 1e-6);
        CHECK_NEAR (rSil.end, 1.0, 1e-6);

        Rig rig (48000.0, 64);
        rig.engine.globals.fadeEnabled.store (false);
        rig.engine.addAsset (noisyTone);
        auto& p = rig.engine.slotAt (0).params;
        auto* asset = rig.engine.slotAt (0).owner.get();

        // Default Trim 50 % (-60 dB): the -41.9 dB noise floor is above the threshold -> whole file kept.
        CHECK_NEAR (p.trimPct.load(), 50.0, 1e-6);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);
        CHECK (asset->getTrimStart() == 0 && asset->getTrimEnd() == 48000);
        CHECK_NEAR (asset->lengthSeconds(), 1.0, 1e-6);

        // 58 % (-54.24 dB, still below the noise floor): kept as well.
        rig.engine.setSlotTrim (0, 58.0f);
        CHECK_NEAR (p.trimPct.load(), 58.0, 1e-5);
        CHECK (asset->getTrimStart() == 0 && asset->getTrimEnd() == 48000);
        CHECK_NEAR (asset->lengthSeconds(), 1.0, 1e-6);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);                  // handles untouched
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);

        // 80 % (-38.4 dB, above the noise floor): the sample itself is cut to the tone + 2 ms margins.
        const TrimSampleRange exp80 = computeAutoTrimSamples (*noisyTone, trimThresholdDb (80.0f));
        CHECK (exp80.start > 23900 && exp80.start < 23910);      // ~0.498 s
        CHECK (exp80.end   > 36090 && exp80.end   < 36100);      // ~0.752 s
        rig.engine.setSlotTrim (0, 80.0f);
        CHECK_NEAR (p.trimPct.load(), 80.0, 1e-5);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);                  // Start/End do not move
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);
        CHECK (asset->getTrimStart() == exp80.start);
        CHECK (asset->getTrimEnd()   == exp80.end);
        CHECK_NEAR (asset->lengthSeconds(), 0.254, 0.002);

        // Playback now starts at the tone: the 0.5 s noise pre-roll is gone and only the 2 ms margin
        // (quiet noise, far below the tone) precedes it. The trimmed sample lasts 254 ms.
        rig.noteOn (0.0);
        rig.render (0.40);
        CHECK (std::abs (rig.at (0.001) / kL) < 0.01f);          // only the quiet 2 ms margin, no tone yet
        CHECK (std::abs (rig.at (0.005) / kL) > 0.05f);          // tone already playing at 5 ms
        CHECK_NEAR (lastAudibleTime (rig.L, rig.sr), 0.254, 0.006);

        // knob clamps to 0..100 %; at 100 % (-24 dB) the tone itself (peak 0.5) is still kept
        const TrimSampleRange exp100 = computeAutoTrimSamples (*noisyTone, trimThresholdDb (100.0f));
        rig.engine.setSlotTrim (0, 250.0f);
        CHECK_NEAR (p.trimPct.load(), 100.0, 1e-5);
        CHECK (asset->getTrimStart() == exp100.start && asset->getTrimEnd() == exp100.end);
        CHECK_NEAR (asset->lengthSeconds(), 0.254, 0.002);

        // 0 % = no trim: the whole file is restored (including the noise pre-roll and tail)
        rig.engine.setSlotTrim (0, -5.0f);
        CHECK_NEAR (p.trimPct.load(), 0.0, 1e-5);
        CHECK (asset->getTrimStart() == 0 && asset->getTrimEnd() == 48000);
        CHECK_NEAR (asset->lengthSeconds(), 1.0, 1e-6);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);

        // 0 % is also "no trim" for a sample with digital-silence padding (nothing is cut at all)
        Rig paddedRig (48000.0, 64);
        paddedRig.engine.addAsset (padded (0.5f, 0.50, 0.25, 0.25));
        paddedRig.engine.setSlotTrim (0, 0.0f);
        CHECK (paddedRig.engine.slotAt (0).owner->getTrimStart() == 0);
        CHECK (paddedRig.engine.slotAt (0).owner->getTrimEnd() == 48000);
        CHECK_NEAR (paddedRig.engine.slotAt (0).owner->lengthSeconds(), 1.0, 1e-6);

        // The trim window can never collapse: even at 100 % the peak sample is above the threshold, so
        // the cut sample is always at least one sample long (here: 0.1 ms burst + 2 ms margins each side).
        Rig peakOnly (48000.0, 64);
        peakOnly.engine.addAsset (makeAsset ("PeakOnly", 48000.0, 0.5, [] (int, double t)
        {
            return (t >= 0.25 && t < 0.2501) ? 1.0f : 0.0f;      // a single 0.1 ms burst
        }));
        peakOnly.engine.setSlotTrim (0, 100.0f);
        const auto* pa = peakOnly.engine.slotAt (0).owner.get();
        CHECK (pa->getTrimEnd() > pa->getTrimStart());
        CHECK (pa->getTrimLength() == 197);                       // 0.1 ms burst + 2 x 2 ms margins
        CHECK (pa->getTrimStart() == (int) std::llround (0.25 * 48000.0) - 96);
        CHECK (pa->getTrimEnd()   == (int) std::llround (0.25 * 48000.0) + 5 + 96);
        CHECK_NEAR (pa->lengthSeconds(), 197.0 / 48000.0, 1e-5);
        CHECK_NEAR (peakOnly.engine.slotAt (0).params.start.load(), 0.0, 1e-6);
        CHECK_NEAR (peakOnly.engine.slotAt (0).params.end.load(), 1.0, 1e-6);
        peakOnly.noteOn (0.0);
        peakOnly.render (0.30);
        bool finite = true;
        for (float v : peakOnly.L)
            if (! std::isfinite (v)) finite = false;
        CHECK (finite);
    }

    // ---------- replace file follows the Trim knob; state round-trip keeps trim + manual handles ----------
    {
        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getChildFile ("ShotSamplerTrim_" + juce::String::toHexString (juce::Time::currentTimeMillis()));
        dir.createDirectory();
        const auto fa = dir.getChildFile ("a.wav");
        const auto fb = dir.getChildFile ("b.wav");
        CHECK (writeWav (fa, 48000.0, 2, 0.5, [] (int, double t) { return (t >= 0.10 && t < 0.30) ? 0.4f : 0.0f; }));
        CHECK (writeWav (fb, 48000.0, 2, 0.5, [] (int, double t) { return (t >= 0.20 && t < 0.45) ? 0.4f : 0.0f; }));

        auto ePtr = std::make_unique<Engine>();
        Engine& e = *ePtr;
        e.prepare (48000.0);

        // both files are 0.5 s = 24000 samples:
        //   fa tone 0.10..0.30 -> physically cut to samples [4704, 14496) at 50 % (0.098..0.302 s)
        //   fb tone 0.20..0.45 -> physically cut to samples [9504, 21696) at 50 % (0.198..0.452 s)
        juce::String err;
        CHECK (e.addFile (fa, err) >= 0);
        auto& p = e.slotAt (0).params;
        const auto* a = e.slotAt (0).owner.get();
        CHECK_NEAR (p.trimPct.load(), kTrimDefaultPct, 1e-6);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);
        CHECK (a->getTrimStart() == 4704 && a->getTrimEnd() == 14496);
        CHECK_NEAR (a->lengthSeconds(), 0.204, 1e-4);

        // Replacing the file keeps the Trim knob (50 %) and cuts the new audio; handles back to 0..1
        CHECK (e.replaceSlotFile (0, fb, err) >= 0);
        const auto* b = e.slotAt (0).owner.get();
        CHECK_NEAR (p.trimPct.load(), kTrimDefaultPct, 1e-6);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);
        CHECK (b->getTrimStart() == 9504 && b->getTrimEnd() == 21696);
        CHECK_NEAR (b->lengthSeconds(), 0.254, 1e-4);

        // Trim 0 % (no trim): replacing the file leaves the full new sample
        e.setSlotTrim (0, 0.0f);
        CHECK (e.replaceSlotFile (0, fa, err) >= 0);
        const auto* a2 = e.slotAt (0).owner.get();
        CHECK_NEAR (p.trimPct.load(), 0.0, 1e-6);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);
        CHECK (a2->getTrimStart() == 0 && a2->getTrimEnd() == 24000);
        CHECK_NEAR (a2->lengthSeconds(), 0.5, 1e-6);

        // Trim 50 % again: the current file is cut physically; handles still at the ends
        e.setSlotTrim (0, kTrimDefaultPct);
        CHECK (a2->getTrimStart() == 4704 && a2->getTrimEnd() == 14496);
        CHECK_NEAR (p.start.load(), 0.0, 1e-6);
        CHECK_NEAR (p.end.load(), 1.0, 1e-6);

        // State round-trip (v8): slot "a" = Trim 0 % + manual handles 0.2..0.8; slot "b" = Trim 37 %
        // (threshold -70.4 dB, same physical cut as 50 % on digital silence) + manual handles 0.25..0.75
        // relative to the cut sample.
        CHECK (e.addFile (fb, err) >= 0);
        const int idxB = e.findUiIndexForSlotId (1);
        CHECK (idxB >= 0);
        if (idxB >= 0)
        {
            const int ia = e.findUiIndexForSlotId (0);
            const int ib = e.findUiIndexForSlotId (1);
            if (ia >= 0 && ib >= 0)
            {
                CHECK (e.slotAt (ia).fileName == "a.wav");
                CHECK (e.slotAt (ib).fileName == "b.wav");

                e.setSlotTrim (ia, 0.0f);
                e.slotAt (ia).params.start.store (0.2f);
                e.slotAt (ia).params.end.store (0.8f);

                e.setSlotTrim (ib, 37.0f);
                CHECK (e.slotAt (ib).owner->getTrimStart() == 9504);
                CHECK (e.slotAt (ib).owner->getTrimEnd() == 21696);
                e.slotAt (ib).params.start.store (0.25f);
                e.slotAt (ib).params.end.store (0.75f);
            }
        }

        const juce::MemoryBlock state = e.saveState();
        auto e2Ptr = std::make_unique<Engine>();
        Engine& e2 = *e2Ptr;
        e2.prepare (48000.0);
        CHECK (e2.loadState (state.getData(), state.getSize()));
        CHECK (e2.getNumSlots() == 2);
        if (e2.getNumSlots() == 2)
        {
            CHECK (e2.slotAt (0).fileName == "a.wav");
            CHECK_NEAR (e2.slotAt (0).params.trimPct.load(), 0.0, 1e-6);
            CHECK_NEAR (e2.slotAt (0).params.start.load(), 0.2, 1e-6);
            CHECK_NEAR (e2.slotAt (0).params.end.load(), 0.8, 1e-6);
            CHECK (e2.slotAt (0).owner->getTrimStart() == 0);
            CHECK (e2.slotAt (0).owner->getTrimEnd() == 24000);
            CHECK_NEAR (e2.slotAt (0).owner->lengthSeconds(), 0.5, 1e-6);

            CHECK (e2.slotAt (1).fileName == "b.wav");
            CHECK_NEAR (e2.slotAt (1).params.trimPct.load(), 37.0, 1e-4);
            CHECK_NEAR (e2.slotAt (1).params.start.load(), 0.25, 1e-6);
            CHECK_NEAR (e2.slotAt (1).params.end.load(), 0.75, 1e-6);
            CHECK (e2.slotAt (1).owner->getTrimStart() == 9504);
            CHECK (e2.slotAt (1).owner->getTrimEnd() == 21696);
            CHECK_NEAR (e2.slotAt (1).owner->lengthSeconds(), 0.254, 1e-4);
        }

        dir.deleteRecursively();
    }
}

static void testTrimApplyToAll()
{
    gCurrentTest = "Trim: Aplicar a todos";

    auto padded = [] (const juce::String& name, float level, double lead, double body, double tail)
    {
        return makeAsset (name, 48000.0, lead + body + tail, [=] (int, double t)
        {
            return (t >= lead && t < lead + body) ? level : 0.0f;
        });
    };
    auto noisy = [] (const juce::String& name)
    {
        return makeAsset (name, 48000.0, 1.0, [] (int, double t)
        {
            if (t >= 0.50 && t < 0.75)
                return 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * t);
            return 0.004f;
        });
    };

    auto ePtr = std::make_unique<Engine>();
    Engine& e = *ePtr;
    e.prepare (48000.0);

    // Natural sort order afterwards: Noise A, Pad A, Pad B
    e.addAsset (padded ("Pad A", 0.5f, 0.30, 0.20, 0.50));    // digital-silence padding: cut at 50 %
    e.addAsset (noisy ("Noise A"));                           // -41.9 dB noise floor: kept whole at 50 %
    e.addAsset (padded ("Pad B", 0.5f, 0.50, 0.25, 0.25));
    CHECK (e.getNumSlots() == 3);
    if (e.getNumSlots() != 3)
        return;

    CHECK (e.slotAt (0).fileName == "Noise A");
    CHECK (e.slotAt (1).fileName == "Pad A");
    CHECK (e.slotAt (2).fileName == "Pad B");

    const auto* noiseA = e.slotAt (0).owner.get();
    const auto* padA   = e.slotAt (1).owner.get();
    const auto* padB   = e.slotAt (2).owner.get();

    for (int i = 0; i < 3; ++i)
    {
        CHECK_NEAR (e.slotAt (i).params.trimPct.load(), 50.0, 1e-6);
        CHECK_NEAR (e.slotAt (i).params.start.load(), 0.0, 1e-6);
        CHECK_NEAR (e.slotAt (i).params.end.load(), 1.0, 1e-6);
    }
    CHECK (noiseA->getTrimStart() == 0 && noiseA->getTrimEnd() == 48000);   // noise above -60 dB
    CHECK (padA->getTrimStart() == 14304 && padA->getTrimEnd() == 24096);
    CHECK (padB->getTrimStart() == 23904 && padB->getTrimEnd() == 36096);
    CHECK (e.globals.trimLinkAll.load() == false);

    // --- unlinked: changing Trim on one sample leaves the others alone ---
    e.setSlotTrim (0, 80.0f);                             // Noise A
    CHECK_NEAR (e.slotAt (0).params.trimPct.load(), 80.0, 1e-5);
    CHECK_NEAR (e.slotAt (1).params.trimPct.load(), 50.0, 1e-6);
    CHECK_NEAR (e.slotAt (2).params.trimPct.load(), 50.0, 1e-6);
    const TrimSampleRange exp80 = computeAutoTrimSamples (*noiseA, trimThresholdDb (80.0f));
    CHECK (noiseA->getTrimStart() == exp80.start);        // Noise A is now cut physically
    CHECK (noiseA->getTrimEnd() == exp80.end);
    CHECK (padA->getTrimStart() == 14304);                // Pad A untouched (still 50 %)
    CHECK (padB->getTrimStart() == 23904);                // Pad B untouched

    // --- "Aplicar a todos" ON: the knob's value (80 %, from selected Noise A) goes to every sample ---
    e.globals.trimLinkAll.store (true);
    e.setSlotTrim (0, 80.0f);
    for (int i = 0; i < 3; ++i)
    {
        CHECK_NEAR (e.slotAt (i).params.trimPct.load(), 80.0, 1e-5);
        CHECK_NEAR (e.slotAt (i).params.start.load(), 0.0, 1e-6);   // handles still at the ends
        CHECK_NEAR (e.slotAt (i).params.end.load(), 1.0, 1e-6);
    }
    CHECK (noiseA->getTrimStart() == exp80.start && noiseA->getTrimEnd() == exp80.end);
    CHECK (padA->getTrimStart() == 14304 && padA->getTrimEnd() == 24096);   // same cut as 50 % (digital silence)
    CHECK (padB->getTrimStart() == 23904 && padB->getTrimEnd() == 36096);

    // Manual handles on one sample are preserved while the linked knob changes every sample.
    e.slotAt (1).params.start.store (0.2f);
    e.slotAt (1).params.end.store (0.8f);

    // --- linked: moving the knob on any sample (here Pad B) applies to all ---
    const TrimSampleRange exp100 = computeAutoTrimSamples (*noiseA, trimThresholdDb (100.0f));
    e.setSlotTrim (2, 100.0f);
    for (int i = 0; i < 3; ++i)
        CHECK_NEAR (e.slotAt (i).params.trimPct.load(), 100.0, 1e-5);
    CHECK (noiseA->getTrimStart() == exp100.start && noiseA->getTrimEnd() == exp100.end);
    CHECK_NEAR (e.slotAt (1).params.start.load(), 0.2f, 1e-6);   // manual handles did not move
    CHECK_NEAR (e.slotAt (1).params.end.load(), 0.8f, 1e-6);

    // --- linked: 0 % restores every sample in full ---
    e.setSlotTrim (1, 0.0f);
    for (int i = 0; i < 3; ++i)
    {
        CHECK_NEAR (e.slotAt (i).params.trimPct.load(), 0.0, 1e-5);
        const auto* a = e.slotAt (i).owner.get();
        CHECK (a->getTrimStart() == 0 && a->getTrimEnd() == a->getFullNumSamples());
    }

    // --- linked: samples added later inherit the shared Trim % ---
    e.setSlotTrim (0, 60.0f);                             // -52.8 dB: Noise A's -41.9 dB floor is still kept
    for (int i = 0; i < 3; ++i)
        CHECK_NEAR (e.slotAt (i).params.trimPct.load(), 60.0, 1e-5);

    CHECK (e.addAsset (noisy ("Noise B")) >= 0);          // sorted: Noise A, Noise B, Pad A, Pad B
    CHECK (e.getNumSlots() == 4);
    if (e.getNumSlots() == 4)
    {
        CHECK (e.slotAt (1).fileName == "Noise B");
        const auto& pn = e.slotAt (1).params;
        const auto* nb = e.slotAt (1).owner.get();
        CHECK_NEAR (pn.trimPct.load(), 60.0, 1e-5);
        CHECK_NEAR (pn.start.load(), 0.0, 1e-6);
        CHECK_NEAR (pn.end.load(), 1.0, 1e-6);
        CHECK (nb->getTrimStart() == 0 && nb->getTrimEnd() == 48000);   // kept whole at 60 %
    }

    e.setSlotTrim (3, 80.0f);                             // linked: every sample (Noise B included) -> 80 %
    CHECK (e.addAsset (noisy ("Noise C")) >= 0);          // sorted: Noise A, Noise B, Noise C, Pad A, Pad B
    CHECK (e.getNumSlots() == 5);
    if (e.getNumSlots() == 5)
    {
        for (int i = 0; i < 5; ++i)
            CHECK_NEAR (e.slotAt (i).params.trimPct.load(), 80.0, 1e-5);
        CHECK (e.slotAt (2).fileName == "Noise C");
        const auto* nc = e.slotAt (2).owner.get();
        const TrimSampleRange expC = computeAutoTrimSamples (*nc, trimThresholdDb (80.0f));
        CHECK (expC.start > 23900 && expC.end < 36100);
        CHECK (nc->getTrimStart() == expC.start);         // the new sample is already physically cut at 80 %
        CHECK (nc->getTrimEnd() == expC.end);
        CHECK_NEAR (nc->lengthSeconds(), 0.254, 0.002);
        CHECK_NEAR (e.slotAt (2).params.start.load(), 0.0, 1e-6);
        CHECK_NEAR (e.slotAt (2).params.end.load(), 1.0, 1e-6);
    }

    // --- unlinked again: only the selected sample changes ---
    e.globals.trimLinkAll.store (false);
    e.setSlotTrim (0, 0.0f);                              // Noise A -> 0 %
    CHECK_NEAR (e.slotAt (0).params.trimPct.load(), 0.0, 1e-5);
    CHECK (noiseA->getTrimStart() == 0 && noiseA->getTrimEnd() == 48000);
    CHECK_NEAR (e.slotAt (1).params.trimPct.load(), 80.0, 1e-5);   // the others stay at 80 %
    CHECK_NEAR (e.slotAt (2).params.trimPct.load(), 80.0, 1e-5);
    CHECK_NEAR (e.slotAt (3).params.trimPct.load(), 80.0, 1e-5);
    CHECK_NEAR (e.slotAt (4).params.trimPct.load(), 80.0, 1e-5);
}

static void testManualOrder()
{
    gCurrentTest = "manual order (drag to reorder)";

    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("ShotSamplerManualOrder_" + juce::String::toHexString (juce::Time::currentTimeMillis()));
    dir.createDirectory();

    for (auto* n : { "a.wav", "b.wav", "c.wav", "d.wav", "e.wav", "aa.wav" })
        CHECK (writeWav (dir.getChildFile (n), 48000.0, 2, 0.05, [] (int, double) { return 0.1f; }));

    auto ePtr = std::make_unique<Engine>();
    Engine& e = *ePtr;
    e.prepare (48000.0);

    juce::String err;
    for (auto* n : { "a.wav", "b.wav", "c.wav", "d.wav" })
        CHECK (e.addFile (dir.getChildFile (n), err) >= 0);

    auto orderNames = [&e]
    {
        juce::StringArray a;
        for (int i = 0; i < e.getNumSlots(); ++i)
            a.add (e.slotAt (i).fileName);
        return a.joinIntoString (",");
    };

    CHECK (orderNames() == "a.wav,b.wav,c.wav,d.wav");
    CHECK (! e.isManualOrder());

    // "drag" a (0) to position 2 -> b, c, a, d  (switches to manual mode)
    e.moveSlot (0, 2);
    CHECK (e.isManualOrder());
    CHECK (orderNames() == "b.wav,c.wav,a.wav,d.wav");

    // new samples are appended at the end in manual mode (not re-sorted)
    CHECK (e.addFile (dir.getChildFile ("e.wav"), err) >= 0);
    CHECK (orderNames() == "b.wav,c.wav,a.wav,d.wav,e.wav");

    // move e (4) to position 1 -> b, e, c, a, d
    e.moveSlot (4, 1);
    CHECK (orderNames() == "b.wav,e.wav,c.wav,a.wav,d.wav");

    // removing keeps the manual order
    e.removeSlot (1);   // e
    CHECK (orderNames() == "b.wav,c.wav,a.wav,d.wav");

    // replacing a file keeps its position in manual mode
    const int pos = e.replaceSlotFile (2, dir.getChildFile ("e.wav"), err);   // a -> e
    CHECK (pos == 2);
    CHECK (orderNames() == "b.wav,c.wav,e.wav,d.wav");

    // state round-trip keeps the manual order and the manual flag
    const juce::MemoryBlock state = e.saveState();
    auto e2Ptr = std::make_unique<Engine>();
    Engine& e2 = *e2Ptr;
    e2.prepare (48000.0);
    CHECK (e2.loadState (state.getData(), state.getSize()));
    CHECK (e2.isManualOrder());
    {
        juce::StringArray loaded;
        for (int i = 0; i < e2.getNumSlots(); ++i)
            loaded.add (e2.slotAt (i).fileName);
        CHECK (loaded.joinIntoString (",") == "b.wav,c.wav,e.wav,d.wav");
    }

    // adding after load still appends (manual mode)
    CHECK (e2.addFile (dir.getChildFile ("a.wav"), err) >= 0);
    CHECK (e2.slotAt (e2.getNumSlots() - 1).fileName == "a.wav");

    // back to automatic: sorted by name
    e2.sortByName();
    CHECK (! e2.isManualOrder());
    CHECK (e2.slotAt (0).fileName == "a.wav");
    CHECK (e2.slotAt (1).fileName == "b.wav");

    // adding in automatic mode inserts at its name position
    CHECK (e2.addFile (dir.getChildFile ("aa.wav"), err) >= 0);
    CHECK (e2.slotAt (1).fileName == "aa.wav");

    // clearing everything resets to automatic mode
    e2.moveSlot (0, 3);
    CHECK (e2.isManualOrder());
    e2.removeAllSlots();
    CHECK (! e2.isManualOrder());

    // states from older versions load in automatic mode
    {
        const juce::MemoryBlock old = makeOldState (3, 10.0f);
        auto e3Ptr = std::make_unique<Engine>();
        Engine& e3 = *e3Ptr;
        e3.prepare (48000.0);
        CHECK (e3.loadState (old.getData(), old.getSize()));
        CHECK (! e3.isManualOrder());
    }

    dir.deleteRecursively();
}

// ================================================================================================
// main
// ================================================================================================

int main()
{
    testNaturalSortAndOrder();
    testMaxSlots();
    testSequential();
    testRandomBag();
    testRandomTwoSamples();
    testChokeFade();
    testHardCut();
    testDoubleHitWindow();
    testDoubleHitDisabled();
    testGate();
    testResamplePitch();
    testStretch();
    testStretchTransparency();
    testStartEndReverse();
    testGainPanVelocityMaster();
    testAudition();
    testSaveLoad();
    testResetParams();
    testVoicePoolStress();
    testStartRandomizer();
    testStartAntiClick();
    testFadeRandomizer();
    testFadeRandomMax();
    testTimeMapping();
    testApplyAllParams();
    testAutoTrim();
    testTrimApplyToAll();
    testWavPackLoading();
    testManualOrder();
    testRemoveAll();
    testStateV1Compatibility();

    std::printf ("\n%d checks, %d failures\n", gChecks, gFailures);
    return gFailures == 0 ? 0 : 1;
}
