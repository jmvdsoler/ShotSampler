// Stretch quality bench: renders pure tones / two-tone signals through the Stretch engine and
// measures how far the output is from an ideal (artifact-free) shifted/stretched sinusoid.
//
// Metrics over an analysis window:
//   residual dB : energy NOT explained by the ideal sinusoid(s) at the expected frequency(ies)
//                 (least-squares fit). Lower is better; captures warble, frame-rate flutter, aliasing.
//   ripple dB   : peak-to-peak amplitude modulation (demodulated envelope, 2-period window).
//   phase deg   : standard deviation of the demodulated phase around its linear trend.

#include "dsp/Engine.h"
#include "dsp/WsolaStretcher.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

using namespace shotsampler;

namespace
{
    struct Rig
    {
        std::unique_ptr<Engine> enginePtr = std::make_unique<Engine>();
        Engine& engine = *enginePtr;
        double sr;
        int blockSize;
        int64_t pos = 0;
        std::vector<float> L, R;

        struct Ev { int64_t sample; juce::MidiMessage msg; bool done = false; };
        std::vector<Ev> events;

        explicit Rig (double sampleRate = 48000.0, int block = 128) : sr (sampleRate), blockSize (block)
        {
            engine.prepare (sr);
            engine.globals.velocity.store (0.0f);
            engine.globals.fadeEnabled.store (false);
        }

        void noteOn (double t, int note = 60)
        {
            events.push_back ({ (int64_t) std::llround (t * sr), juce::MidiMessage::noteOn (1, note, (juce::uint8) 127), false });
        }

        void render (double seconds)
        {
            const int64_t target = (int64_t) std::llround (seconds * sr);
            while (pos < target)
            {
                const int n = (int) juce::jmin<int64_t> ((int64_t) blockSize, target - pos);
                juce::AudioBuffer<float> buffer (2, n);
                juce::MidiBuffer midi;
                for (auto& ev : events)
                    if (! ev.done && ev.sample >= pos && ev.sample < pos + n)
                    {
                        midi.addEvent (ev.msg, (int) (ev.sample - pos));
                        ev.done = true;
                    }
                engine.process (buffer, midi);
                L.insert (L.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + n);
                R.insert (R.end(), buffer.getReadPointer (1), buffer.getReadPointer (1) + n);
                pos += n;
            }
        }
    };

    SampleAsset::Ptr toneAsset (double sr, double seconds, const std::function<double (double)>& fn)
    {
        auto* a = new SampleAsset();
        a->fileName = "tone";
        a->sourceSampleRate = sr;
        a->sourceChannels = 2;
        a->uid = 1;
        const int n = (int) std::llround (seconds * sr);
        a->audio.setSize (2, n);
        for (int i = 0; i < n; ++i)
        {
            const float v = (float) fn ((double) i / sr);
            a->audio.setSample (0, i, v);
            a->audio.setSample (1, i, v);
        }
        return a;
    }

    struct Metrics
    {
        double residualDb = 0.0;
        double rippleDb = 0.0;
        double phaseStdDeg = 0.0;
        double rmsOut = 0.0;
    };

    constexpr double kTwoPi = 6.283185307179586;

    /** Least-squares fit of sum_k (A_k cos(w_k n) + B_k sin(w_k n)); returns residual/lotal energy ratio in dB. */
    double residualDb (const std::vector<float>& x, double sr, double t0, double t1, const std::vector<double>& freqs)
    {
        const int a = (int) std::llround (t0 * sr);
        const int b = juce::jmin ((int) x.size(), (int) std::llround (t1 * sr));
        const int K = (int) freqs.size();
        const int M = 2 * K;

        std::vector<double> gram ((size_t) (M * M), 0.0), rhs ((size_t) M, 0.0);
        double energy = 0.0;

        std::vector<double> basis ((size_t) M);

        for (int i = a; i < b; ++i)
        {
            const double t = (double) (i - a) / sr;
            for (int k = 0; k < K; ++k)
            {
                basis[(size_t) (2 * k)]     = std::cos (kTwoPi * freqs[(size_t) k] * t);
                basis[(size_t) (2 * k + 1)] = std::sin (kTwoPi * freqs[(size_t) k] * t);
            }
            const double v = (double) x[(size_t) i];
            energy += v * v;
            for (int r = 0; r < M; ++r)
            {
                rhs[(size_t) r] += basis[(size_t) r] * v;
                for (int c = r; c < M; ++c)
                    gram[(size_t) (r * M + c)] += basis[(size_t) r] * basis[(size_t) c];
            }
        }

        for (int r = 0; r < M; ++r)
            for (int c = 0; c < r; ++c)
                gram[(size_t) (r * M + c)] = gram[(size_t) (c * M + r)];

        // Gaussian elimination with partial pivoting (small system).
        std::vector<double> coef ((size_t) M, 0.0);
        {
            std::vector<double> A = gram, bvec = rhs;
            for (int col = 0; col < M; ++col)
            {
                int piv = col;
                for (int r = col + 1; r < M; ++r)
                    if (std::abs (A[(size_t) (r * M + col)]) > std::abs (A[(size_t) (piv * M + col)]))
                        piv = r;
                if (piv != col)
                {
                    for (int c = col; c < M; ++c) std::swap (A[(size_t) (col * M + c)], A[(size_t) (piv * M + c)]);
                    std::swap (bvec[(size_t) col], bvec[(size_t) piv]);
                }
                const double d = A[(size_t) (col * M + col)];
                if (std::abs (d) < 1e-18) continue;
                for (int r = col + 1; r < M; ++r)
                {
                    const double f = A[(size_t) (r * M + col)] / d;
                    for (int c = col; c < M; ++c) A[(size_t) (r * M + c)] -= f * A[(size_t) (col * M + c)];
                    bvec[(size_t) r] -= f * bvec[(size_t) col];
                }
            }
            for (int r = M - 1; r >= 0; --r)
            {
                double s = bvec[(size_t) r];
                for (int c = r + 1; c < M; ++c) s -= A[(size_t) (r * M + c)] * coef[(size_t) c];
                const double d = A[(size_t) (r * M + r)];
                coef[(size_t) r] = std::abs (d) > 1e-18 ? s / d : 0.0;
            }
        }

        double explained = 0.0;
        for (int r = 0; r < M; ++r) explained += coef[(size_t) r] * rhs[(size_t) r];
        const double residual = juce::jmax (1e-20, energy - explained);
        return 10.0 * std::log10 (residual / juce::jmax (1e-20, energy));
    }

    /** Demodulated envelope ripple and phase wobble for a single tone. */
    void demodMetrics (const std::vector<float>& x, double sr, double t0, double t1, double freq,
                       double& rippleDb, double& phaseStdDeg)
    {
        const int a = (int) std::llround (t0 * sr);
        const int b = juce::jmin ((int) x.size(), (int) std::llround (t1 * sr));
        const int half = juce::jmax (4, (int) std::llround (sr / freq));   // 1 period each side
        const int W = 2 * half + 1;

        double sumW = 0.0;
        std::vector<double> win ((size_t) W);
        for (int j = 0; j < W; ++j)
        {
            const double u = (double) (j - half) / (double) half;
            win[(size_t) j] = 0.42 + 0.5 * std::cos (juce::MathConstants<double>::pi * u) + 0.08 * std::cos (2.0 * juce::MathConstants<double>::pi * u);
            sumW += win[(size_t) j];
        }

        double minA = 1e9, maxA = -1e9;
        std::vector<double> phases;
        phases.reserve ((size_t) (b - a));

        for (int i = a; i < b; i += 4)
        {
            double re = 0.0, im = 0.0;
            for (int j = -half; j <= half; ++j)
            {
                const int idx = i + j;
                if (idx < 0 || idx >= (int) x.size()) continue;
                const double w = win[(size_t) (j + half)];
                const double ang = kTwoPi * freq * (double) j / sr;
                re += w * (double) x[(size_t) idx] * std::cos (ang);
                im -= w * (double) x[(size_t) idx] * std::sin (ang);
            }
            const double A = 2.0 * std::sqrt (re * re + im * im) / sumW;
            minA = juce::jmin (minA, A);
            maxA = juce::jmax (maxA, A);
            phases.push_back (std::atan2 (im, re));
        }

        // unwrap
        for (size_t k = 1; k < phases.size(); ++k)
        {
            double d = phases[k] - phases[k - 1];
            while (d >  juce::MathConstants<double>::pi) { phases[k] -= kTwoPi; d -= kTwoPi; }
            while (d < -juce::MathConstants<double>::pi) { phases[k] += kTwoPi; d += kTwoPi; }
        }

        // remove linear trend, then std
        const double n = (double) phases.size();
        double mt = (n - 1.0) / 2.0, mp = 0.0;
        for (double p : phases) mp += p;
        mp /= n;
        double num = 0.0, den = 0.0;
        for (size_t k = 0; k < phases.size(); ++k)
        {
            const double t = (double) k - mt;
            num += t * (phases[k] - mp);
            den += t * t;
        }
        const double slope = den > 0.0 ? num / den : 0.0;
        double var = 0.0;
        for (size_t k = 0; k < phases.size(); ++k)
        {
            const double dev = (phases[k] - mp) - slope * ((double) k - mt);
            var += dev * dev;
        }
        var /= n;

        rippleDb = 20.0 * std::log10 (juce::jmax (1e-9, maxA) / juce::jmax (1e-9, minA));
        phaseStdDeg = std::sqrt (var) * 180.0 / juce::MathConstants<double>::pi;
    }

    enum class Sig { Sine, TwoTone, Harmonic, Chord };

    struct Case
    {
        Sig sig;
        double freq;      // sine / two-tone first frequency / harmonic fundamental
        double freq2;     // two-tone second frequency
        int harmonics;
        float semis;
        float timePct;
        int note;
        const char* label;
    };

    double rmsOf (const std::vector<float>& x, int a, int b)
    {
        double s = 0.0;
        for (int i = a; i < b; ++i) s += (double) x[(size_t) i] * (double) x[(size_t) i];
        return std::sqrt (s / juce::jmax (1, b - a));
    }
}

int main (int argc, char** argv)
{
    const bool verbose = argc > 1;
    const double sr = 48000.0;
    const double dur = 3.0;
    const double t0 = 0.7, t1 = 1.9;

    const Case cases[] = {
        { Sig::Sine,     440.0,  0.0,   1,  0.0f, 100.0f, 60, "440 Hz  pitch  0st  time 100% (S=1)" },
        { Sig::TwoTone,  440.0,  445.0, 1,  0.0f, 100.0f, 60, "440+445 Hz pitch 0st  time 100% (S=1)" },
        { Sig::Sine,     440.0,  0.0,   1,  3.0f, 100.0f, 60, "440 Hz  pitch +3st  time 100%" },
        { Sig::Sine,     440.0,  0.0,   1,  0.0f, 120.0f, 60, "440 Hz  pitch  0st  time 120%" },
        { Sig::Sine,     440.0,  0.0,   1,  7.0f, 100.0f, 60, "440 Hz  pitch +7st  time 100%" },
        { Sig::Sine,     440.0,  0.0,   1, -5.0f, 100.0f, 60, "440 Hz  pitch -5st  time 100%" },
        { Sig::Sine,     440.0,  0.0,   1,  0.0f,  75.0f, 60, "440 Hz  pitch  0st  time  75%" },
        { Sig::Sine,     440.0,  0.0,   1,  0.0f, 150.0f, 60, "440 Hz  pitch  0st  time 150%" },
        { Sig::Sine,     1000.0, 0.0,   1,  3.0f, 100.0f, 60, "1 kHz   pitch +3st  time 100%" },
        { Sig::Sine,     2500.0, 0.0,   1,  7.0f, 100.0f, 60, "2.5 kHz pitch +7st  time 100%" },
        { Sig::Harmonic, 220.0,  0.0,   8,  3.0f, 100.0f, 60, "harm x8 (220 Hz) pitch +3st time 100%" },
        { Sig::Harmonic, 220.0,  0.0,   8,  0.0f, 120.0f, 60, "harm x8 (220 Hz) pitch  0st time 120%" },
        { Sig::Harmonic, 220.0,  0.0,   8, -5.0f, 100.0f, 60, "harm x8 (220 Hz) pitch -5st time 100%" },
        { Sig::Harmonic, 220.0,  0.0,   8,  0.0f,  80.0f, 60, "harm x8 (220 Hz) pitch  0st time  80%" },
        { Sig::Harmonic, 110.0,  0.0,  12,  7.0f, 100.0f, 60, "harm x12 (110 Hz) pitch +7st time 100%" },
        { Sig::TwoTone,  440.0,  445.0, 1,  3.0f, 100.0f, 60, "440+445 Hz (beat 5 Hz) pitch +3st" },
        { Sig::TwoTone,  440.0,  445.0, 1,  0.0f, 120.0f, 60, "440+445 Hz (beat 5 Hz) time 120%" },
        { Sig::Chord,    261.63, 0.0,   3,  3.0f, 100.0f, 60, "chord C-E-G (3 tones) pitch +3st" },
        { Sig::Chord,    261.63, 0.0,   3,  0.0f, 120.0f, 60, "chord C-E-G (3 tones) time 120%" },
    };

    auto chordFreq = [] (int i) { const double ratio[] = { 1.0, 1.259921, 1.498307 }; return ratio[i]; };

    std::printf ("%-40s %10s %9s %9s %9s\n", "case", "resid dB", "ripple dB", "phase deg", "rms");
    std::printf ("----------------------------------------------------------------------------------------\n");

    for (const auto& c : cases)
    {
        Rig rig (sr, 64);

        double norm = 0.0;
        if (c.sig == Sig::Harmonic)
            for (int k = 1; k <= c.harmonics; ++k)
                norm += 1.0 / (double) k;

        auto asset = toneAsset (sr, dur, [&c, norm, &chordFreq] (double t)
        {
            if (c.sig == Sig::Sine)
                return std::sin (kTwoPi * c.freq * t);

            if (c.sig == Sig::TwoTone)
                return std::sin (kTwoPi * c.freq * t) + std::sin (kTwoPi * c.freq2 * t);

            if (c.sig == Sig::Chord)
            {
                double v = 0.0;
                for (int i = 0; i < c.harmonics; ++i)
                    v += std::sin (kTwoPi * c.freq * chordFreq (i) * t + 0.4 * (double) i);
                return v / (double) c.harmonics;
            }

            double v = 0.0;
            for (int k = 1; k <= c.harmonics; ++k)
                v += std::sin (kTwoPi * (double) k * c.freq * t + 0.3 * (double) k) / (double) k;
            return v / norm;
        });

        rig.engine.addAsset (asset);
        auto& p = rig.engine.slotAt (0).params;
        p.mode.store (1);
        p.semis.store (c.semis);
        p.timePct.store (c.timePct);
        rig.noteOn (0.0, c.note);
        rig.render (2.2);

        const double r = std::pow (2.0, ((double) c.semis + (double) (c.note - 60)) / 12.0);

        std::vector<double> freqs;
        if (c.sig == Sig::TwoTone)       { freqs.push_back (c.freq * r); freqs.push_back (c.freq2 * r); }
        else if (c.sig == Sig::Harmonic) { for (int k = 1; k <= c.harmonics; ++k) freqs.push_back ((double) k * c.freq * r); }
        else if (c.sig == Sig::Chord)    { for (int i = 0; i < c.harmonics; ++i) freqs.push_back (c.freq * chordFreq (i) * r); }
        else                             { freqs.push_back (c.freq * r); }

        const double res = residualDb (rig.L, sr, t0, t1, freqs);

        double ripple = 0.0, phaseStd = 0.0;
        if (c.sig == Sig::Sine)
            demodMetrics (rig.L, sr, t0, t1, c.freq * r, ripple, phaseStd);

        const double rms = rmsOf (rig.L, (int) (t0 * sr), (int) (t1 * sr));
        std::printf ("%-40s %10.2f %9.2f %9.2f %9.4f\n", c.label, res, ripple, phaseStd, rms);
    }

    if (argc > 2 && juce::String (argv[2]) == "direct")
    {
        // Isolate the stretchers from the engine: feed tones, read the stretched stream at rate S
        // (so the output pitch is input pitch * S and the output duration equals the input duration).
        const double stretchList[] = { 1.0, 1.189207115, 1.5, 0.8 };
        const double ratio[] = { 1.0, 1.259921, 1.498307 };

        for (double s : stretchList)
        {
            const int n = (int) (sr * 2.5);

            for (int kind = 0; kind < 3; ++kind)   // 0 = 440 Hz, 1 = 440+445 Hz beat, 2 = C-E-G chord
            {
                std::vector<float> in ((size_t) n);
                for (int i = 0; i < n; ++i)
                {
                    const double t = (double) i / sr;
                    double v = 0.0;
                    if (kind == 0) v = std::sin (kTwoPi * 440.0 * t);
                    else if (kind == 1) v = std::sin (kTwoPi * 440.0 * t) + std::sin (kTwoPi * 445.0 * t);
                    else v = (std::sin (kTwoPi * 261.63 * t) + std::sin (kTwoPi * 261.63 * ratio[1] * t + 0.4)
                              + std::sin (kTwoPi * 261.63 * ratio[2] * t + 0.8)) / 3.0;
                    in[(size_t) i] = (float) v;
                }

                std::vector<double> freqs;
                if (kind == 0)      freqs = { 440.0 * s };
                else if (kind == 1) freqs = { 440.0 * s, 445.0 * s };
                else                freqs = { 261.63 * s, 261.63 * ratio[1] * s, 261.63 * ratio[2] * s };

                auto run = [&] (auto& stretcher, const char* name)
                {
                    stretcher.reset (in.data(), in.data(), 0, n, false, s);
                    std::vector<float> out;
                    for (double pos = 0.0; pos < n * s - 10.0; pos += s)
                    {
                        float l = 0.0f, r = 0.0f;
                        if (! stretcher.readAt (pos, l, r)) break;
                        out.push_back (l);
                    }
                    const double res = residualDb (out, sr, 0.3, 0.9, freqs);
                    double maxDiff = 0.0;
                    for (size_t i = 5000; i < 100000 && i < out.size() && i < in.size(); ++i)
                        maxDiff = juce::jmax (maxDiff, std::abs ((double) out[i] - (double) in[i]));

                    std::printf ("  S=%.3f %-14s %-6s residual %8.2f dB  maxDiff(s=1) %.6f\n", s,
                                 kind == 0 ? "440 Hz" : (kind == 1 ? "440+445 Hz" : "chord C-E-G"), name, res, maxDiff);

                    if (argc > 3 && kind == 1 && name[0] == 'P' && std::abs (s - 1.189207115) < 1.0e-6)
                    {
                        if (FILE* f = std::fopen (argv[3], "wb"))
                        {
                            std::fwrite (out.data(), sizeof (float), out.size(), f);
                            std::fclose (f);
                        }
                    }
                };

                WsolaStretcher ws;
                PvStretcher pv;
                run (ws, "WSOLA");
                run (pv, "PV");
            }
        }
    }

    if (argc > 2 && juce::String (argv[2]) == "burst")
    {
        // Percussive check: sharp kick-like attack at t = 0 plus a bright decaying burst at t = 0.20 s.
        const int n = (int) (sr * 0.55);
        std::vector<float> in ((size_t) n, 0.0f);
        for (int i = 0; i < n; ++i)
        {
            const double t = (double) i / sr;
            double v = 0.9 * std::exp (-t * 16.0) * std::sin (kTwoPi * (55.0 + 120.0 * std::exp (-t * 45.0)) * t);
            if (t >= 0.2)
            {
                const double u = t - 0.2;
                v += 0.5 * std::exp (-u * 60.0) * std::sin (kTwoPi * 5200.0 * u);
            }
            in[(size_t) i] = (float) v;
        }

        const double stretchList[] = { 1.0, 1.189207115, 1.5 };
        for (double s : stretchList)
        {
            for (int who = 0; who < 2; ++who)
            {
                std::vector<float> out;
                auto collect = [&] (auto& stretcher)
                {
                    stretcher.reset (in.data(), in.data(), 0, n, false, s);
                    for (double pos = 0.0; pos < n * s - 10.0; pos += s)
                    {
                        float l = 0.0f, r = 0.0f;
                        if (! stretcher.readAt (pos, l, r)) break;
                        out.push_back (l);
                    }
                };

                if (who == 0) { WsolaStretcher ws; collect (ws); }
                else          { PvStretcher pv;   collect (pv); }

                // envelope (2 ms RMS windows)
                const int win = 96;
                std::vector<double> env;
                for (size_t i = 0; i + (size_t) win < out.size(); i += win / 2)
                {
                    double e = 0.0;
                    for (int j = 0; j < win; ++j) e += (double) out[i + (size_t) j] * out[i + (size_t) j];
                    env.push_back (std::sqrt (e / (double) win));
                }
                const double dt = (double) (win / 2) / sr;

                // first burst: peak & rise time (10% -> 90% of its peak) inside [0, 0.18*s]
                const int firstEnd = (int) (0.18 * s / dt);
                double peak1 = 0.0; int peak1i = 0;
                for (int i = 0; i < firstEnd && i < (int) env.size(); ++i)
                    if (env[(size_t) i] > peak1) { peak1 = env[(size_t) i]; peak1i = i; }
                double t10 = 0.0, t90 = 0.0;
                for (int i = 0; i <= peak1i; ++i)
                {
                    if (t10 == 0.0 && env[(size_t) i] >= 0.1 * peak1) t10 = i * dt;
                    if (t90 == 0.0 && env[(size_t) i] >= 0.9 * peak1) { t90 = i * dt; }
                }

                // second burst (bright 5.2 kHz ping): isolate it with a 2nd-difference high-pass,
                // then measure its envelope (2 ms RMS), onset (15% of its peak) and peak.
                std::vector<double> hp (out.size(), 0.0);
                for (size_t i = 2; i < out.size(); ++i)
                    hp[i] = (double) out[i] - 2.0 * (double) out[i - 1] + (double) out[i - 2];

                std::vector<double> env2;
                for (size_t i = 0; i + (size_t) win < hp.size(); i += win / 2)
                {
                    double e = 0.0;
                    for (int j = 0; j < win; ++j) e += hp[i + (size_t) j] * hp[i + (size_t) j];
                    env2.push_back (std::sqrt (e / (double) win));
                }

                int a2 = (int) (0.10 * s / dt), b2 = juce::jmin ((int) env2.size(), (int) (0.45 * s / dt));
                double peak2 = 0.0; int peak2i = 0;
                for (int i = a2; i < b2; ++i)
                    if (env2[(size_t) i] > peak2) { peak2 = env2[(size_t) i]; peak2i = i; }
                int on2 = a2;
                for (int i = a2; i < b2; ++i)
                    if (env2[(size_t) i] >= 0.15 * peak2) { on2 = i; break; }

                // reference values of the unprocessed input
                std::printf ("  S=%.3f %-6s kick peak %.3f at %.1f ms, rise(10-90%%) %.1f ms | 2nd ping: onset %.1f ms (expected %.1f), peak at %.1f ms, hp peak ratio %.3f\n",
                             s, who == 0 ? "WSOLA" : "PV", peak1, peak1i * dt * 1000.0, (t90 - t10) * 1000.0,
                             on2 * dt * 1000.0, 200.0 * s, peak2i * dt * 1000.0, peak2);
            }
        }
    }

    if (verbose)
    {
        // harness self-check: an ideal two-tone must be explained almost completely by the fit
        std::vector<float> ideal ((size_t) (sr * 2.2), 0.0f);
        for (size_t i = 0; i < ideal.size(); ++i)
        {
            const double t = (double) i / sr;
            ideal[i] = (float) (std::sin (kTwoPi * 498.0 * t) + std::sin (kTwoPi * 504.0 * t));
        }
        std::printf ("\nself-check ideal 498+504 Hz two-tone residual: %.2f dB\n",
                     residualDb (ideal, sr, t0, t1, { 498.0, 504.0 }));
    }

    return 0;
}
