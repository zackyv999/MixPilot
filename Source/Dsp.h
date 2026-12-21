#pragma once
// MixPilot - DSP building blocks: filters, loudness meter, spectrum analyser,
// the per-track corrector and the master chain. Nothing here allocates on the audio thread.

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "SharedBus.h"

namespace mp
{
inline float dbToGain (float db) { return std::pow (10.0f, db / 20.0f); }
inline float gainToDb (float g)  { return 20.0f * std::log10 (std::max (g, 1.0e-9f)); }
inline double powToDb (double p) { return 10.0 * std::log10 (std::max (p, 1.0e-20)); }

//==============================================================================
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

    inline float process (float x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }
    void reset() { z1 = z2 = 0; }
    void setIdentity() { b0 = 1; b1 = b2 = a1 = a2 = 0; }

    enum Type { LowPass, HighPass, AllPass, Peak, LowShelf, HighShelf };

    void set (Type t, double fs, double f, double q, double gainDb)
    {
        f = juce::jlimit (5.0, fs * 0.45, f);
        const double A = std::pow (10.0, gainDb / 40.0), w0 = juce::MathConstants<double>::twoPi * f / fs;
        const double cs = std::cos (w0), sn = std::sin (w0), alpha = sn / (2.0 * q), sA = std::sqrt (A);
        double B0, B1, B2, A0, A1, A2;
        switch (t)
        {
            case LowPass:  B0 = (1 - cs) / 2; B1 = 1 - cs; B2 = (1 - cs) / 2; A0 = 1 + alpha; A1 = -2 * cs; A2 = 1 - alpha; break;
            case HighPass: B0 = (1 + cs) / 2; B1 = -(1 + cs); B2 = (1 + cs) / 2; A0 = 1 + alpha; A1 = -2 * cs; A2 = 1 - alpha; break;
            case AllPass:  B0 = 1 - alpha; B1 = -2 * cs; B2 = 1 + alpha; A0 = 1 + alpha; A1 = -2 * cs; A2 = 1 - alpha; break;
            case Peak:     B0 = 1 + alpha * A; B1 = -2 * cs; B2 = 1 - alpha * A; A0 = 1 + alpha / A; A1 = -2 * cs; A2 = 1 - alpha / A; break;
            case LowShelf:
                B0 = A * ((A + 1) - (A - 1) * cs + 2 * sA * alpha); B1 = 2 * A * ((A - 1) - (A + 1) * cs);
                B2 = A * ((A + 1) - (A - 1) * cs - 2 * sA * alpha); A0 = (A + 1) + (A - 1) * cs + 2 * sA * alpha;
                A1 = -2 * ((A - 1) + (A + 1) * cs); A2 = (A + 1) + (A - 1) * cs - 2 * sA * alpha; break;
            case HighShelf: default:
                B0 = A * ((A + 1) + (A - 1) * cs + 2 * sA * alpha); B1 = -2 * A * ((A - 1) + (A + 1) * cs);
                B2 = A * ((A + 1) + (A - 1) * cs - 2 * sA * alpha); A0 = (A + 1) - (A - 1) * cs + 2 * sA * alpha;
                A1 = 2 * ((A - 1) - (A + 1) * cs); A2 = (A + 1) - (A - 1) * cs - 2 * sA * alpha; break;
        }
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }
};

//==============================================================================
// ITU-R BS.1770 loudness (K-weighted, gated integrated + momentary + short-term).
class LoudnessMeter
{
public:
    LoudnessMeter() { blocks.resize (kMaxBlocks, 0.0f); }

    void prepare (double sampleRate)
    {
        fs = sampleRate;
        for (int c = 0; c < 2; ++c)
        {
            // stage 1: high shelf (head effect)
            {
                const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
                const double K = std::tan (juce::MathConstants<double>::pi * f0 / fs);
                const double Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
                const double a0 = 1.0 + K / Q + K * K;
                auto& s = shelf[c];
                s.b0 = (Vh + Vb * K / Q + K * K) / a0; s.b1 = 2.0 * (K * K - Vh) / a0; s.b2 = (Vh - Vb * K / Q + K * K) / a0;
                s.a1 = 2.0 * (K * K - 1.0) / a0; s.a2 = (1.0 - K / Q + K * K) / a0; s.reset();
            }
            // stage 2: RLB high-pass
            {
                const double f0 = 38.13547087602444, Q = 0.5003270373238773;
                const double K = std::tan (juce::MathConstants<double>::pi * f0 / fs);
                const double d = 1.0 + K / Q + K * K;
                auto& h = rlb[c];
                h.b0 = 1.0; h.b1 = -2.0; h.b2 = 1.0; h.a1 = 2.0 * (K * K - 1.0) / d; h.a2 = (1.0 - K / Q + K * K) / d; h.reset();
            }
        }
        subLen = juce::jmax (1, (int) std::round (fs * 0.1));
        subAcc = 0; subCount = 0; ringPos = 0; subsSeen = 0;
        ring.fill (0.0);
    }

    void process (const juce::AudioBuffer<float>& buf, bool learning)
    {
        const int nch = juce::jmin (2, buf.getNumChannels()), n = buf.getNumSamples();
        for (int i = 0; i < n; ++i)
        {
            double sum = 0;
            for (int c = 0; c < nch; ++c)
            {
                const float y = rlb[c].process (shelf[c].process (buf.getReadPointer (c)[i]));
                sum += (double) y * y;
            }
            if (nch == 1) sum *= 2.0; // treat mono as dual-mono
            subAcc += sum;
            if (++subCount >= subLen)
            {
                ring[(size_t) ringPos] = subAcc / subLen;
                ringPos = (ringPos + 1) % kRing;
                subAcc = 0; subCount = 0; ++subsSeen;

                const double m = average (4), s = average (30);
                momentaryLufs.store ((float) (-0.691 + powToDb (m)));
                shortTermLufs.store ((float) (-0.691 + powToDb (s)));

                if (learning && subsSeen >= 4)
                {
                    const int c = count.load (std::memory_order_relaxed);
                    if (c < kMaxBlocks) { blocks[(size_t) c] = (float) m; count.store (c + 1, std::memory_order_release); }
                }
            }
        }
    }

    void resetLearn() { count.store (0); }
    int learnedBlocks() const { return count.load(); }

    // Gated integrated loudness of everything captured while learning (message thread).
    double integratedLufs() const
    {
        const int n = count.load (std::memory_order_acquire);
        const double absGate = std::pow (10.0, (-70.0 + 0.691) / 10.0);
        double s1 = 0; int n1 = 0;
        for (int i = 0; i < n; ++i) if (blocks[(size_t) i] > absGate) { s1 += blocks[(size_t) i]; ++n1; }
        if (n1 == 0) return -100.0;
        const double relGate = (s1 / n1) * 0.1;
        double s2 = 0; int n2 = 0;
        for (int i = 0; i < n; ++i) if (blocks[(size_t) i] > absGate && blocks[(size_t) i] > relGate) { s2 += blocks[(size_t) i]; ++n2; }
        return n2 > 0 ? -0.691 + powToDb (s2 / n2) : -100.0;
    }

    std::atomic<float> momentaryLufs { -100.0f }, shortTermLufs { -100.0f };

private:
    static constexpr int kRing = 30, kMaxBlocks = 36000; // 1 hour of 100 ms steps
    double average (int k) const
    {
        double s = 0;
        for (int i = 1; i <= k; ++i) s += ring[(size_t) ((ringPos - i + kRing) % kRing)];
        return s / k;
    }
    double fs = 44100.0;
    Biquad shelf[2], rlb[2];
    int subLen = 4410, subCount = 0, ringPos = 0, subsSeen = 0;
    double subAcc = 0;
    std::array<double, kRing> ring {};
    std::vector<float> blocks;
    std::atomic<int> count { 0 };
};

//==============================================================================
// Spectrum + level + stereo analysis of one signal. Publishes into a TrackSlot.
class Analyzer
{
public:
    static constexpr int kOrder = 13, kSize = 1 << kOrder, kHop = kSize / 4;

    Analyzer() : fft (kOrder)
    {
        fifo.resize (kSize, 0.0f);
        fftData.resize (kSize * 2, 0.0f);
        window.resize (kSize);
        for (int i = 0; i < kSize; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) (kSize - 1));
    }

    void prepare (double sampleRate)
    {
        fs = sampleRate;
        const double binHz = fs / kSize;
        for (int b = 0; b < kNumBands; ++b)
        {
            int lo = (int) std::ceil (bandLowEdgeHz (b) / binHz), hi = (int) std::floor (bandHighEdgeHz (b) / binHz);
            if (hi < lo) lo = hi = (int) std::round (bandCentreHz (b) / binHz);
            binLo[(size_t) b] = juce::jlimit (1, kSize / 2 - 1, lo);
            binHi[(size_t) b] = juce::jlimit (1, kSize / 2 - 1, hi);
        }
        for (int c = 0; c < 2; ++c) { lowLp[c].set (Biquad::LowPass, fs, 150.0, 0.707, 0); lowLp[c].reset(); }
        loudness.prepare (fs);
        fifoPos = 0;
        std::fill (fifo.begin(), fifo.end(), 0.0f);
        resetLearn();
    }

    void resetLearn()
    {
        bandSum.fill (0); totalFrames = activeFrames = 0;
        lowMid = lowSide = sLL = sRR = sLR = 0;
        learnPeak = 0.0f;
        loudness.resetLearn();
        if (slot != nullptr) slot->clearLearned();
    }

    void setSlot (TrackSlot* s) { slot = s; }

    void process (const juce::AudioBuffer<float>& buf, bool learning)
    {
        const int n = buf.getNumSamples(), nch = buf.getNumChannels();
        if (nch == 0 || n == 0) return;
        const float* L = buf.getReadPointer (0);
        const float* R = buf.getReadPointer (nch > 1 ? 1 : 0);

        float blockPeak = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float l = L[i], r = R[i];
            blockPeak = std::max (blockPeak, std::max (std::abs (l), std::abs (r)));
            fifo[(size_t) fifoPos++] = 0.5f * (l + r);
            if (fifoPos == kSize)
            {
                analyseFrame (learning);
                std::memmove (fifo.data(), fifo.data() + kHop, sizeof (float) * (kSize - kHop));
                fifoPos = kSize - kHop;
            }
            if (learning)
            {
                const double ll = lowLp[0].process (l), lr = lowLp[1].process (r);
                const double m = 0.5 * (ll + lr), s = 0.5 * (ll - lr);
                lowMid += m * m; lowSide += s * s;
                sLL += (double) l * l; sRR += (double) r * r; sLR += (double) l * r;
            }
        }

        loudness.process (buf, learning);
        if (learning) learnPeak = std::max (learnPeak, blockPeak);

        if (slot != nullptr)
        {
            const float prev = slot->livePeakDb.load();
            slot->livePeakDb.store (std::max (gainToDb (blockPeak), prev - 1.5f));
            slot->liveShortLufs.store (loudness.shortTermLufs.load());
            if (learning)
            {
                slot->learnPeakDb.store (gainToDb (learnPeak));
                slot->lowMidPow.store (lowMid); slot->lowSidePow.store (lowSide);
                slot->sumLL.store (sLL); slot->sumRR.store (sRR); slot->sumLR.store (sLR);
            }
        }
    }

    LoudnessMeter loudness;

private:
    void analyseFrame (bool learning)
    {
        double ms = 0;
        for (int i = 0; i < kSize; ++i)
        {
            fftData[(size_t) i] = fifo[(size_t) i] * window[(size_t) i];
            ms += (double) fifo[(size_t) i] * fifo[(size_t) i];
        }
        ms /= kSize;
        std::fill (fftData.begin() + kSize, fftData.end(), 0.0f);
        fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

        const bool active = ms > 1.0e-7; // ~ -70 dBFS
        if (learning) { totalFrames += 1; if (active) activeFrames += 1; }

        for (int b = 0; b < kNumBands; ++b)
        {
            double p = 0;
            for (int k = binLo[(size_t) b]; k <= binHi[(size_t) b]; ++k) p += (double) fftData[(size_t) k] * fftData[(size_t) k];
            if (learning && active) bandSum[(size_t) b] += p;
            if (slot != nullptr)
            {
                const float db = (float) powToDb (p / (kSize * kSize));
                const float old = slot->liveBandDb[(size_t) b].load();
                slot->liveBandDb[(size_t) b].store (db > old ? db : std::max (db, old - 3.0f));
            }
        }
        if (learning && slot != nullptr)
        {
            for (int b = 0; b < kNumBands; ++b) slot->learnBandSum[(size_t) b].store (bandSum[(size_t) b]);
            slot->learnTotalFrames.store (totalFrames);
            slot->learnActiveFrames.store (activeFrames);
        }
    }

    juce::dsp::FFT fft;
    double fs = 44100.0;
    std::vector<float> fifo, fftData, window;
    int fifoPos = 0;
    std::array<int, kNumBands> binLo {}, binHi {};
    std::array<double, kNumBands> bandSum {};
    double totalFrames = 0, activeFrames = 0, lowMid = 0, lowSide = 0, sLL = 0, sRR = 0, sLR = 0;
    float learnPeak = 0.0f;
    Biquad lowLp[2];
    TrackSlot* slot = nullptr;
};

//==============================================================================
// Makes everything below `hz` mono: a 24 dB/oct (Linkwitz-Riley) low cut on the side signal.
// The mid goes through the matching all-pass (same level, same phase shift as the side filter),
// so sounds near the crossover keep their place in the stereo image.
struct MonoLows
{
    Biquad hp1, hp2, ap; bool on = false;
    void set (double fs, float hz)
    {
        const bool wasOn = on;
        on = hz > 0;
        if (! on) return;
        hp1.set (Biquad::HighPass, fs, hz, 0.7071, 0);
        hp2.set (Biquad::HighPass, fs, hz, 0.7071, 0);
        ap.set (Biquad::AllPass, fs, hz, 0.7071, 0);
        if (! wasOn) { hp1.reset(); hp2.reset(); ap.reset(); }   // keep running filters going, or a settings change would click
    }
    void process (juce::AudioBuffer<float>& buf)
    {
        if (! on || buf.getNumChannels() < 2) return;
        float* L = buf.getWritePointer (0); float* R = buf.getWritePointer (1);
        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            const float m = ap.process (0.5f * (L[i] + R[i]));
            const float s = hp2.process (hp1.process (0.5f * (L[i] - R[i])));
            L[i] = m + s; R[i] = m - s;
        }
    }
};

//==============================================================================
// Applies the fix that the master computed for this track.
class TrackCorrector
{
public:
    void prepare (double sampleRate)
    {
        fs = sampleRate;
        gain.reset (fs, 0.08);
        applied = -1; appliedAmount = -1.0f;
        for (auto& c : hp) for (auto& f : c) f.reset();
        for (auto& c : bells) for (auto& f : c) f.reset();
    }

    void update (const TrackSlot& slot, float amount)
    {
        const int v = slot.fixVersion.load();
        if (v == applied && std::abs (amount - appliedAmount) < 1.0e-3f) return;
        applied = v; appliedAmount = amount;
        const Fix f = slot.readFix();

        hpOn = f.hpfHz > 0.0f && amount > 0.0f;
        for (auto& c : hp)
        {
            c[0].set (Biquad::HighPass, fs, f.hpfHz, 0.541, 0);  // 4th-order Butterworth
            c[1].set (Biquad::HighPass, fs, f.hpfHz, 1.307, 0);
        }
        for (size_t i = 0; i < 3; ++i)
        {
            bellOn[i] = std::abs (f.bellDb[i]) > 0.05f && f.bellHz[i] > 0.0f && amount > 0.0f;
            for (auto& c : bells)
                if (bellOn[i]) c[i].set (Biquad::Peak, fs, f.bellHz[i], f.bellQ[i], f.bellDb[i] * amount);
        }
        mono.set (fs, amount > 0.0f ? f.monoBelowHz : 0.0f);
        gain.setTargetValue (dbToGain (f.gainDb * amount));
    }

    void process (juce::AudioBuffer<float>& buf)
    {
        const int nch = juce::jmin (2, buf.getNumChannels()), n = buf.getNumSamples();
        for (int c = 0; c < nch; ++c)
        {
            float* d = buf.getWritePointer (c);
            for (int i = 0; i < n; ++i)
            {
                float x = d[i];
                if (hpOn) x = hp[c][1].process (hp[c][0].process (x));
                for (size_t k = 0; k < 3; ++k) if (bellOn[k]) x = bells[c][k].process (x);
                d[i] = x;
            }
        }
        mono.process (buf);
        gain.applyGain (buf, n);
    }

private:
    double fs = 44100.0;
    Biquad hp[2][2], bells[2][3];
    bool hpOn = false; bool bellOn[3] { false, false, false };
    MonoLows mono;
    juce::LinearSmoothedValue<float> gain { 1.0f };
    int applied = -1; float appliedAmount = -1.0f;
};

//==============================================================================
// Master chain: input gain -> tonal EQ -> mono lows -> glue compressor -> look-ahead limiter.
class MasterChain
{
public:
    struct Settings
    {
        std::array<float, kNumRegions> eqDb {};
        float inGainDb = 0, compThresh = -12, compRatio = 2, attackMs = 30, releaseMs = 120;
        float ceilingDb = -1, monoHz = 0;
    };

    void prepare (double sampleRate)
    {
        fs = sampleRate;
        look = juce::jmax (1, (int) std::round (fs * 0.003));
        for (auto& d : delay) { d.assign ((size_t) look + 1, 0.0f); }
        dPos = 0; holdVal = 1.0f; holdCount = 0; env = 1.0f; compEnv = 0.0f;
        inGain.reset (fs, 0.1);
        attackCoef = 1.0f - std::exp (-4.0f / (float) look);
        limRelease = 1.0f - std::exp (-1.0f / (float) (0.08 * fs));
        for (auto& c : eq) for (auto& f : c) f.reset();
        applySettings();
    }

    int latency() const { return look; }

    void setSettings (const Settings& s) { settings = s; applySettings(); }

    void process (juce::AudioBuffer<float>& buf)
    {
        const int nch = juce::jmin (2, buf.getNumChannels()), n = buf.getNumSamples();
        if (nch == 0) return;
        inGain.applyGain (buf, n);

        for (int c = 0; c < nch; ++c)
        {
            float* d = buf.getWritePointer (c);
            for (int i = 0; i < n; ++i)
            {
                float x = d[i];
                for (size_t k = 0; k < kNumRegions; ++k) if (eqOn[k]) x = eq[c][k].process (x);
                d[i] = x;
            }
        }
        mono.process (buf);

        float* L = buf.getWritePointer (0);
        float* R = buf.getWritePointer (nch > 1 ? 1 : 0);
        const float ceil = dbToGain (settings.ceilingDb);
        float maxGr = 0.0f;
        const float T = settings.compThresh, Rt = settings.compRatio, W = 6.0f;

        for (int i = 0; i < n; ++i)
        {
            // glue compressor (stereo-linked, soft knee)
            const float xdb = gainToDb (std::max (std::abs (L[i]), std::abs (R[i])));
            float y;
            if (2.0f * (xdb - T) < -W) y = xdb;
            else if (2.0f * std::abs (xdb - T) <= W) y = xdb + (1.0f / Rt - 1.0f) * std::pow (xdb - T + W / 2, 2.0f) / (2.0f * W);
            else y = T + (xdb - T) / Rt;
            const float gr = y - xdb;
            compEnv = gr < compEnv ? compA * compEnv + (1 - compA) * gr : compR * compEnv + (1 - compR) * gr;
            const float cg = dbToGain (compEnv);
            float l = L[i] * cg, r = R[i] * cg;

            // look-ahead limiter
            const float peak = std::max (std::abs (l), std::abs (r));
            const float req = peak > ceil ? ceil / peak : 1.0f;
            if (req <= holdVal) { holdVal = req; holdCount = look; }
            else if (holdCount > 0) --holdCount;
            else holdVal = req;
            env += (holdVal - env) * (holdVal < env ? attackCoef : limRelease);

            const float dl = delay[0][(size_t) dPos], dr = delay[1][(size_t) dPos];
            delay[0][(size_t) dPos] = l; delay[1][(size_t) dPos] = r;
            dPos = (dPos + 1) % (look + 1);

            L[i] = juce::jlimit (-ceil, ceil, dl * env);
            if (nch > 1) R[i] = juce::jlimit (-ceil, ceil, dr * env);
            maxGr = std::min (maxGr, compEnv + gainToDb (env));
        }
        const float old = grDb.load();
        grDb.store (maxGr < old ? maxGr : old + (maxGr - old) * 0.2f);
    }

    std::atomic<float> grDb { 0.0f };

private:
    void applySettings()
    {
        for (size_t k = 0; k < kNumRegions; ++k)
        {
            const float g = settings.eqDb[k];
            eqOn[k] = std::abs (g) > 0.05f;
            const auto type = k == 0 ? Biquad::LowShelf : (k == kNumRegions - 1 ? Biquad::HighShelf : Biquad::Peak);
            for (auto& c : eq) c[k].set (type, fs, regions()[k].eqHz, type == Biquad::Peak ? 0.9 : 0.707, g);
        }
        mono.set (fs, settings.monoHz);
        inGain.setTargetValue (dbToGain (settings.inGainDb));
        compA = std::exp (-1.0f / (float) (settings.attackMs * 0.001 * fs));
        compR = std::exp (-1.0f / (float) (settings.releaseMs * 0.001 * fs));
    }

    double fs = 44100.0;
    Settings settings;
    Biquad eq[2][kNumRegions];
    bool eqOn[kNumRegions] {};
    MonoLows mono;
    juce::LinearSmoothedValue<float> inGain { 1.0f };
    float compA = 0.99f, compR = 0.999f, compEnv = 0.0f;
    std::vector<float> delay[2];
    int look = 128, dPos = 0, holdCount = 0;
    float holdVal = 1.0f, env = 1.0f, attackCoef = 0.1f, limRelease = 0.001f;
};
} // namespace mp
