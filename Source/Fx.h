#pragma once
// Effects framework for the send buses (plain C++, no JUCE, so it can be tested on its own).
//  - fx::def(type) describes an effect: name, modes and parameters in real units
//  - fx::DelayFx, fx::ReverbFx are the DSP objects
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace fx
{
constexpr int kMaxParams = 16;
constexpr float kPi = 3.14159265358979f;

enum Type { None = 0, Delay = 1, Reverb = 2, NumTypes = 3 };

struct ParamDef
{
    const char* key;
    const char* label;
    float lo, hi, def;
    bool log;
    const char* unit;
    const char* opts;      // '|' separated labels for select parameters, otherwise nullptr
};

struct Def
{
    const char* name;
    const char* modes;     // '|' separated
    int numParams;
    ParamDef p[kMaxParams];
};

inline const Def& def (int type)
{
    static const Def none { "- none -", "", 0, {} };
    static const Def delay { "Delay", "Stereo|Ping-pong|Dual head", 15, {
        { "sync",  "Sync",             0.0f,   12.0f,  0.0f,   false, "",   "Free|1/1|1/2|1/4 dotted|1/4|1/4 triplet|1/8 dotted|1/8|1/8 triplet|1/16 dotted|1/16|1/16 triplet|1/32" },
        { "time",  "Time (free)",      8.0f,   3000.0f, 350.0f, true, "ms", nullptr },
        { "ratio", "Ratio R:L / head 2", 0.0f, 6.0f,   0.0f,   false, "",   "1 : 1|3 : 4|2 : 3|1 : 2|3 : 2|4 : 3|2 : 1" },
        { "fb",    "Feedback",         0.0f,   1.1f,   0.40f,  false, "%",  nullptr },
        { "cross", "Cross-feed",       0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "hpf",   "Feedback high-pass", 20.0f, 2000.0f, 80.0f, true, "Hz", nullptr },
        { "lpf",   "Feedback low-pass", 400.0f, 20000.0f, 7000.0f, true, "Hz", nullptr },
        { "res",   "Filter resonance", 0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "drive", "Feedback drive",   0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "rate",  "Mod rate",         0.05f,  20.0f,  0.8f,   true,  "Hz", nullptr },
        { "depth", "Mod depth",        0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "shape", "Mod shape",        0.0f,   2.0f,   0.0f,   false, "",   "Sine|Triangle|Smooth random" },
        { "fmod",  "Filter mod",       0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "glide", "Time glide",       5.0f,   600.0f, 40.0f,  true,  "ms", nullptr },
        { "hold",  "Hold",             0.0f,   1.0f,   0.0f,   false, "",   "Off|Freeze" } } };
    static const Def reverb { "Reverb", "Plate|Hall|Room|Bloom", 13, {
        { "pre",    "Pre-delay",       0.0f,    500.0f,  20.0f,   false, "ms", nullptr },
        { "decay",  "Decay",           0.2f,    30.0f,   2.4f,    true,  "s",  nullptr },
        { "size",   "Size",            0.0f,    1.0f,    0.5f,    false, "%",  nullptr },
        { "diff",   "Diffusion",       0.0f,    1.0f,    0.9f,    false, "%",  nullptr },
        { "hdamp",  "High damping",    1000.0f, 20000.0f, 7000.0f, true, "Hz", nullptr },
        { "ldamp",  "Low damping",     0.0f,    1.0f,    0.0f,    false, "%",  nullptr },
        { "lowcut", "Input low cut",   20.0f,   1000.0f, 100.0f,  true,  "Hz", nullptr },
        { "hicut",  "Input high cut",  1000.0f, 20000.0f, 14000.0f, true, "Hz", nullptr },
        { "mrate",  "Mod rate",        0.05f,   5.0f,    0.7f,    true,  "Hz", nullptr },
        { "mdepth", "Mod depth",       0.0f,    1.0f,    0.35f,   false, "%",  nullptr },
        { "width",  "Width",           0.0f,    1.5f,    1.0f,    false, "%",  nullptr },
        { "freeze", "Freeze",          0.0f,    1.0f,    0.0f,    false, "",   "Off|Freeze" },
        { "bloom",  "Bloom amount", 0.0f, 1.0f,    0.6f,    false, "%",  nullptr } } };
    switch (type)
    {
        case Delay:  return delay;
        case Reverb: return reverb;
        default:     return none;
    }
}

// ---------------------------------------------------------------- helpers

inline float coefLP (float fc, double sr)
{
    fc = std::max (5.0f, std::min (fc, (float) (0.49 * sr)));
    return 1.0f - std::exp (-2.0f * kPi * fc / (float) sr);
}

inline float softClip (float v)               // gentle limiter for feedback loops
{
    const float a = std::fabs (v);
    if (a <= 0.9f)
        return v;
    const float s = v < 0.0f ? -1.0f : 1.0f;
    return s * (0.9f + 0.1f * std::tanh ((a - 0.9f) * 10.0f));
}

struct Line
{
    std::vector<float> b;
    unsigned mask = 0, w = 0;

    void init (int minSize)
    {
        int s = 16;
        while (s < minSize + 8)
            s <<= 1;
        b.assign ((size_t) s, 0.0f);
        mask = (unsigned) s - 1u;
        w = 0;
    }
    void clear() { std::fill (b.begin(), b.end(), 0.0f); w = 0; }
    inline void push (float x) { b[w & mask] = x; ++w; }
    inline float tap (int d) const { return b[(w - (unsigned) d) & mask]; }       // d = 1 is the newest sample

    inline float tapLin (float d) const
    {
        const int i0 = (int) d;
        const float f = d - (float) i0;
        return tap (i0) * (1.0f - f) + tap (i0 + 1) * f;
    }
    // 4-point Hermite (d >= 2)
    inline float tapFrac (float d) const
    {
        const int i0 = (int) d;
        const float f = d - (float) i0;
        const float a = tap (i0 - 1), bb = tap (i0), c = tap (i0 + 1), e = tap (i0 + 2);
        const float c1 = 0.5f * (c - a), c2 = a - 2.5f * bb + 2.0f * c - 0.5f * e, c3 = 0.5f * (e - a) + 1.5f * (bb - c);
        return ((c3 * f + c2) * f + c1) * f + bb;
    }
};

// Zero-delay-feedback state-variable filter (stable while the cutoff moves).
struct Svf
{
    float ic1 = 0, ic2 = 0, a1 = 0, a2 = 0, a3 = 0, k = 1;
    void reset() { ic1 = ic2 = 0.0f; }
    void setup (float fc, float q, double sr)
    {
        const float g = std::tan (kPi * std::min (std::max (fc, 5.0f), (float) (0.45 * sr)) / (float) sr);
        k = 1.0f / q;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    inline void run (float x, float& low, float& high)
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        low = v2;
        high = x - k * v1 - v2;
    }
};

struct Rng
{
    uint32_t s = 22222u;
    inline float next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float) (s & 0xFFFFFFu) / 8388608.0f - 1.0f; }
};

// ---------------------------------------------------------------- delay

// Clean digital stereo delay with a filtered, saturating, modulated feedback path.
// Modes: 0 stereo, 1 ping-pong, 2 dual head. (Tape / BBD / 12-bit modes can be added as further modes.)
class DelayFx
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        const int size = (int) (6.4 * sr) + 64;
        lineL.init (size);
        lineR.init (size);
        reset();
    }

    void reset()
    {
        lineL.clear();
        lineR.clear();
        for (int c = 0; c < 2; ++c)
        {
            hp[c].reset();
            lp[c].reset();
            rndCur[c] = rndTgt[c] = 0.0f;
        }
        curL = curR = -1.0f;
        ph = 0.0;
        rng = Rng();
    }

    // p: parameters in real units (see def(Delay)). inL/inR are read, wetL/wetR written.
    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p, double bpm)
    {
        static const float beats[13] = { 0.0f, 4.0f, 2.0f, 1.5f, 1.0f, 0.6666667f, 0.75f, 0.5f, 0.3333333f, 0.375f, 0.25f, 0.1666667f, 0.125f };
        static const float ratios[7] = { 1.0f, 0.75f, 0.6666667f, 0.5f, 1.5f, 1.3333333f, 2.0f };

        const int sync = std::max (0, std::min (12, (int) std::lround (p[0])));
        const float timeMs = p[1];
        const float ratio = ratios[std::max (0, std::min (6, (int) std::lround (p[2])))];
        const float fb = std::max (0.0f, std::min (1.1f, p[3]));
        const float cross = p[4];
        const float hpHz = p[5], lpHz = p[6];
        const float q = 0.7f + p[7] * 3.8f;
        const float drive = p[8];
        const double rate = (double) p[9];
        const float depth = p[10];
        const int shape = std::max (0, std::min (2, (int) std::lround (p[11])));
        const float fmod = p[12];
        const float glideMs = p[13];
        const bool hold = p[14] > 0.5f;

        double baseSec = sync > 0 ? (double) beats[sync] * 60.0 / std::max (20.0, bpm) : (double) timeMs * 0.001;
        baseSec = std::max (0.008, std::min (3.0, baseSec));
        const float tgtL = (float) (baseSec * sr);
        const float tgtR = tgtL * (mode == 2 ? 1.0f : ratio);          // dual head: both channels share the main time
        const float head2 = tgtL * ratio;

        const float k = 1.0f - std::exp (-1.0f / (glideMs * 0.001f * (float) sr));
        const float modSamples = depth * 0.008f * (float) sr;
        const float g = 1.0f + drive * 5.0f;
        const float fbg = hold ? 1.0f : fb;
        const float inGain = hold ? 0.0f : 1.0f;
        const double dph = rate / sr;

        if (curL < 0.0f)
        {
            curL = tgtL;
            curR = tgtR;
        }

        for (int i = 0; i < n; ++i)
        {
            curL += (tgtL - curL) * k;
            curR += (tgtR - curR) * k;

            // LFO (right channel runs a quarter cycle behind for stereo movement)
            ph += dph;
            if (ph >= 1.0)
            {
                ph -= 1.0;
                for (int c = 0; c < 2; ++c)
                    rndTgt[c] = rng.next();
            }
            const float lfoL = lfoValue (shape, (float) ph, 0);
            const float lfoR = lfoValue (shape, (float) std::fmod (ph + 0.25, 1.0), 1);

            const float dL = std::max (2.0f, curL + modSamples * lfoL);
            const float dR = std::max (2.0f, curR + modSamples * lfoR);
            float xL = lineL.tapFrac (dL);
            float xR = lineR.tapFrac (dR);
            if (mode == 2)                                              // second head on each channel
            {
                const float d2L = std::max (2.0f, head2 * (curL / tgtL) + modSamples * lfoR);
                const float d2R = std::max (2.0f, head2 * (curR / std::max (1.0f, tgtR)) + modSamples * lfoL);
                xL = 0.5f * (xL + lineL.tapFrac (d2L));
                xR = 0.5f * (xR + lineR.tapFrac (d2R));
            }
            wetL[i] = xL;
            wetR[i] = xR;

            float yL = xL, yR = xR;
            if (! hold)
            {
                if (i % 16 == 0)                                        // filter coefficients, modulated by the LFO
                {
                    const float mod = std::pow (2.0f, fmod * 2.0f * lfoL);
                    const float lpEff = std::min (20000.0f, std::max (200.0f, lpHz * mod));
                    for (int c = 0; c < 2; ++c)
                    {
                        hp[c].setup (hpHz, 0.7f, sr);
                        lp[c].setup (lpEff, q, sr);
                    }
                }
                yL = feedbackFilter (0, yL, g, drive);
                yR = feedbackFilter (1, yR, g, drive);
            }

            float pushL, pushR;
            if (mode == 1)                                              // ping-pong: bounces left <-> right
            {
                const float mono = 0.5f * (inL[i] + inR[i]) * inGain;
                pushL = mono + yR * fbg;
                pushR = yL * fbg;
            }
            else
            {
                const float fl = (1.0f - cross) * yL + cross * yR;
                const float fr = (1.0f - cross) * yR + cross * yL;
                pushL = inL[i] * inGain + fl * fbg;
                pushR = inR[i] * inGain + fr * fbg;
            }
            lineL.push (softClip (pushL));
            lineR.push (softClip (pushR));
        }
    }

private:
    inline float lfoValue (int shape, float phase, int c)
    {
        if (shape == 0)
            return std::sin (2.0f * kPi * phase);
        if (shape == 1)
            return 4.0f * std::fabs (phase - 0.5f) - 1.0f;              // triangle
        rndCur[c] += (rndTgt[c] - rndCur[c]) * 0.0008f * (float) (48000.0 / sr) * 8.0f;   // smooth random
        return rndCur[c];
    }

    inline float feedbackFilter (int c, float v, float g, float drive)
    {
        float low, high, tmp;
        hp[c].run (v, tmp, high);
        v = high;
        lp[c].run (v, low, tmp);
        v = low;
        if (drive > 0.001f)
            v = std::tanh (g * v) / g;                                  // unity gain for small signals
        return v;
    }

    double sr = 48000.0;
    Line lineL, lineR;
    Svf hp[2], lp[2];
    float curL = -1.0f, curR = -1.0f;
    float rndCur[2] = { 0, 0 }, rndTgt[2] = { 0, 0 };
    double ph = 0.0;
    Rng rng;
};

// ---------------------------------------------------------------- reverb

// Four algorithms behind one parameter set:
//   0 Plate : Dattorro (1997) plate with every control exposed (the design behind Valley Plateau)
//   1 Hall  : 16-line feedback delay network, long lines, Householder mixing, modulated, two-band damping
//   2 Room  : the same network with short lines plus a set of early reflections
//   3 Bloom : Hall with a regenerating diffuser in front, so the tail swells after each onset
class ReverbFx
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        // --- plate
        const double base = sr / 29761.0, maxS = 2.1;
        auto L = [&] (int n) { return (int) (n * base * maxS) + 96; };
        const int ial[4] = { 142, 107, 379, 277 };
        for (int i = 0; i < 4; ++i) pia[i].init (L (ial[i]));
        mapL.init (L (672)); d1L.init (L (4453)); ap2L.init (L (1800)); d2L.init (L (3720));
        mapR.init (L (908)); d1R.init (L (4217)); ap2R.init (L (2656)); d2R.init (L (3163));
        // --- shared pre-delay
        preL.init ((int) (0.52 * sr));
        preR.init ((int) (0.52 * sr));
        // --- FDN
        for (int i = 0; i < kN; ++i)
        {
            fl[i].init ((int) (0.42 * sr) + 64);
            apl[i].init ((int) (0.03 * sr) + 64);
        }
        auto walsh = [] (int k, int idx) { int v = k & idx, c = 0; while (v) { c += v & 1; v >>= 1; } return (c & 1) ? -1.0f : 1.0f; };
        for (int i = 0; i < kN; ++i)                                     // orthogonal Walsh patterns: no L/R correlation
        {
            sgnL[i] = walsh (5, i);
            sgnR[i] = walsh (6, i);
            injL[i] = 0.30f * walsh (9, i);
            injR[i] = 0.30f * walsh (10, i);
        }
        const int fial[4] = { 241, 307, 421, 503 }, fiar[4] = { 263, 331, 397, 541 };
        for (int i = 0; i < 4; ++i) { fiaL[i].init ((int) (fial[i] * sr / 48000.0) + 32); fiaR[i].init ((int) (fiar[i] * sr / 48000.0) + 32); }
        bloomLine.init ((int) (0.35 * sr * 2.1));
        for (int i = 0; i < 4; ++i) bAp[i].init ((int) (700 * sr / 48000.0) + 32);
        erL.init ((int) (0.12 * sr));
        erR.init ((int) (0.12 * sr));
        reset();
    }

    void reset()
    {
        for (auto* l : { &pia[0], &pia[1], &pia[2], &pia[3], &mapL, &d1L, &ap2L, &d2L, &mapR, &d1R, &ap2R, &d2R, &preL, &preR,
                         &bloomLine, &erL, &erR })
            l->clear();
        for (auto& l : fl) l.clear();
        for (auto& l : apl) l.clear();
        for (auto& l : fiaL) l.clear();
        for (auto& l : fiaR) l.clear();
        for (auto& l : bAp) l.clear();
        hpZ[0] = hpZ[1] = lpZ[0] = lpZ[1] = 0.0f;
        dampL = dampR = lowL = lowR = outL = outR = 0.0f;
        for (int i = 0; i < kN; ++i) { fLp[i] = fLow[i] = 0.0f; modPrev[i] = modNext[i] = 0.0f; }
        fdnTick = 0;
        lfo1 = lfo2 = 0.0;
        sizeCur = -1.0f;
        gCurL = gCurR = -1.0f;
        inGain = 1.0f;
    }

    // p in real units (see def(Reverb)); mode 0 plate, 1 hall, 2 room, 3 bloom
    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p)
    {
        const float preMs = p[0], rt60 = std::max (0.2f, p[1]), sizeP = p[2], diff = p[3];
        const float hdamp = p[4], ldamp = p[5], lowcut = p[6], hicut = p[7];
        const float mrate = p[8], mdepth = p[9], width = p[10];
        const bool freeze = p[11] > 0.5f;
        const float bloom = p[12];
        const int m = std::max (0, std::min (3, mode));
        if (m != lastMode)
        {
            if (lastMode >= 0)
            {
                for (auto& l : fl) l.clear();
                for (auto& l : apl) l.clear();
                for (auto& l : bAp) l.clear();
                bloomLine.clear();
                for (int i = 0; i < kN; ++i) fLp[i] = fLow[i] = 0.0f;
            }
            lastMode = m;
        }

        const float sizeTgt = 0.5f * std::pow (4.0f, sizeP);               // 0.5 .. 2.0
        if (sizeCur < 0.0f)
            sizeCur = sizeTgt;
        const float kSize = 1.0f - std::exp (-1.0f / (0.25f * (float) sr));
        const float aHp = coefLP (lowcut, sr), aLpIn = coefLP (std::min (hicut, 0.49f * (float) sr), sr);
        const int preS = std::max (0, std::min ((int) (0.5 * sr), (int) (preMs * 0.001 * sr)));
        const float inTarget = freeze ? 0.0f : 1.0f;
        const float kIn = 1.0f - std::exp (-1.0f / (0.03f * (float) sr));
        const float aDamp = freeze ? 1.0f : coefLP (hdamp, sr);
        const float aLowBand = coefLP (260.0f, sr);
        const float lowAmt = freeze ? 0.0f : ldamp * 0.6f;

        for (int i = 0; i < n; ++i)
        {
            // pre-delay and input conditioning (stereo)
            preL.push (inL[i]);
            preR.push (inR[i]);
            float xl = preL.tap (1 + preS), xr = preR.tap (1 + preS);
            inGain += (inTarget - inGain) * kIn;
            xl *= inGain;
            xr *= inGain;
            hpZ[0] += aHp * (xl - hpZ[0]); xl -= hpZ[0];
            hpZ[1] += aHp * (xr - hpZ[1]); xr -= hpZ[1];
            lpZ[0] += aLpIn * (xl - lpZ[0]); xl = lpZ[0];
            lpZ[1] += aLpIn * (xr - lpZ[1]); xr = lpZ[1];
            sizeCur += (sizeTgt - sizeCur) * kSize;

            float oL = 0.0f, oR = 0.0f;
            if (m == 0)
                plateStep (xl, xr, oL, oR, rt60, diff, aDamp, lowAmt, aLowBand, mrate, mdepth, freeze);
            else
                fdnStep (xl, xr, oL, oR, m, rt60, diff, aDamp, lowAmt, aLowBand, mrate, mdepth, freeze, bloom);

            const float mid = 0.5f * (oL + oR), side = 0.5f * (oL - oR) * width;
            wetL[i] = mid + side;
            wetR[i] = mid - side;
        }
    }

private:
    static constexpr int kN = 16;

    static inline float allpass (Line& l, int d, float g, float x)
    {
        const float z = l.tap (d);
        const float wv = x + g * z;
        l.push (wv);
        return z - g * wv;
    }

    // ------------------------------------------------ plate (Dattorro)
    void plateStep (float xl, float xr, float& oL, float& oR, float rt60, float diff, float aDamp, float lowAmt,
                    float aLowBand, float mrate, float mdepth, bool freeze)
    {
        const double base = sr / 29761.0 * (double) sizeCur;
        auto len = [&] (int n29) { return std::max (2.0f, (float) (n29 * base)); };
        const bool moving = std::fabs (sizeCur - lastSizeForRound) > 1.0e-5f;
        lastSizeForRound = sizeCur;
        auto rd = [&] (const Line& l, float d) { return moving ? l.tapLin (d) : l.tap ((int) std::lround (d)); };

        const float x = 0.5f * (xl + xr);
        const float dIn1 = 0.75f * diff, dIn2 = 0.625f * diff, dd1 = 0.7f * diff, dd2 = 0.5f * diff;
        const int lIa[4] = { (int) std::lround (len (142)), (int) std::lround (len (107)), (int) std::lround (len (379)), (int) std::lround (len (277)) };
        float v = x;
        v = allpass (pia[0], lIa[0], dIn1, v);
        v = allpass (pia[1], lIa[1], dIn1, v);
        v = allpass (pia[2], lIa[2], dIn2, v);
        v = allpass (pia[3], lIa[3], dIn2, v);

        const float lMapL = len (672), lD1L = len (4453), lAp2L = len (1800), lD2L = len (3720);
        const float lMapR = len (908), lD1R = len (4217), lAp2R = len (2656), lD2R = len (3163);

        // per-branch gain from rt60 (full loop through both branches loses 60 dB in rt60 seconds)
        const double tL = (double) (lMapL + lD1L + lAp2L + lD2L) / sr, tR = (double) (lMapR + lD1R + lAp2R + lD2R) / sr;
        const float gtL = freeze ? 1.0f : (float) std::pow (10.0, -3.0 * tL / rt60);
        const float gtR = freeze ? 1.0f : (float) std::pow (10.0, -3.0 * tR / rt60);
        if (gCurL < 0.0f) { gCurL = gtL; gCurR = gtR; }
        const float kG = 1.0f - std::exp (-1.0f / (0.1f * (float) sr));
        gCurL += (gtL - gCurL) * kG;
        gCurR += (gtR - gCurR) * kG;

        const float exc = mdepth * 22.0f * (float) (sr / 29761.0) * (freeze ? 0.0f : 1.0f);
        lfo1 += 2.0 * kPi * (double) mrate / sr;
        lfo2 += 2.0 * kPi * (double) mrate * 0.83 / sr;
        const float mod1 = exc * (float) std::sin (lfo1), mod2 = exc * (float) std::sin (lfo2 + 1.7);

        // left branch
        float yl = v + outR;
        {
            const float z = freeze ? mapL.tap (std::max (3, (int) std::lround (lMapL))) : mapL.tapFrac (std::max (3.0f, lMapL + mod1));
            const float wv = yl - dd1 * z;
            mapL.push (wv);
            yl = z + dd1 * wv;
        }
        d1L.push (yl);
        yl = rd (d1L, lD1L);
        dampL += aDamp * (yl - dampL);
        yl = dampL;
        if (lowAmt > 0.0f) { lowL += aLowBand * (yl - lowL); yl -= lowAmt * lowL; }
        {
            const float z = rd (ap2L, lAp2L);
            const float wv = yl + dd2 * z;
            ap2L.push (wv);
            yl = z - dd2 * wv;
        }
        d2L.push (yl);
        const float newL = rd (d2L, lD2L) * gCurL;

        // right branch
        float yr = v + outL;
        {
            const float z = freeze ? mapR.tap (std::max (3, (int) std::lround (lMapR))) : mapR.tapFrac (std::max (3.0f, lMapR + mod2));
            const float wv = yr - dd1 * z;
            mapR.push (wv);
            yr = z + dd1 * wv;
        }
        d1R.push (yr);
        yr = rd (d1R, lD1R);
        dampR += aDamp * (yr - dampR);
        yr = dampR;
        if (lowAmt > 0.0f) { lowR += aLowBand * (yr - lowR); yr -= lowAmt * lowR; }
        {
            const float z = rd (ap2R, lAp2R);
            const float wv = yr + dd2 * z;
            ap2R.push (wv);
            yr = z - dd2 * wv;
        }
        d2R.push (yr);
        const float newR = rd (d2R, lD2R) * gCurR;
        outL = newL;
        outR = newR;

        auto tp = [&] (int n29) { return std::max (1.0f, (float) (n29 * base)); };
        float a = rd (d1R, tp (266)) + rd (d1R, tp (2974)) - rd (ap2R, tp (1913)) + rd (d2R, tp (1996))
                  - rd (d1L, tp (1990)) - rd (ap2L, tp (187)) - rd (d2L, tp (1066));
        float b = rd (d1L, tp (353)) + rd (d1L, tp (3627)) - rd (ap2L, tp (1228)) + rd (d2L, tp (2673))
                  - rd (d1R, tp (2111)) - rd (ap2R, tp (335)) - rd (d2R, tp (121));
        oL = a * 0.42f;
        oR = b * 0.42f;
    }

    // ------------------------------------------------ feedback delay network (hall, room, bloom)
    void fdnStep (float xl, float xr, float& oL, float& oR, int m, float rt60, float diff, float aDamp, float lowAmt,
                  float aLowBand, float mrate, float mdepth, bool freeze, float bloom)
    {
        static const float jit[kN] = { 1.000f, 1.013f, 0.987f, 1.021f, 0.979f, 1.011f, 0.989f, 1.017f,
                                       0.983f, 1.009f, 0.991f, 1.023f, 0.977f, 1.015f, 0.985f, 1.007f };
        const float start = m == 1 ? 34.0f : m == 2 ? 10.0f : 46.0f;
        const float growth = m == 1 ? 1.10f : m == 2 ? 1.14f : 1.09f;
        const float modMul = m == 1 ? 1.0f : m == 2 ? 1.0f : 2.2f;
        const float outGain = m == 1 ? 0.30f : m == 2 ? 0.26f : 0.62f;

        // input diffusion (separate chains per channel for decorrelation)
        const float dc = 0.7f * diff;
        float dl = xl, dr = xr;
        const int fial[4] = { 241, 307, 421, 503 }, fiar[4] = { 263, 331, 397, 541 };
        for (int i = 0; i < 4; ++i)
        {
            const float gcoef = i < 2 ? dc : dc * 0.85f;
            dl = allpass (fiaL[i], std::max (2, (int) std::lround (fial[i] * sr / 48000.0)), gcoef, dl);
            dr = allpass (fiaR[i], std::max (2, (int) std::lround (fiar[i] * sr / 48000.0)), gcoef, dr);
        }

        // bloom: a regenerating diffuser in front of the network makes the tail swell after the onset
        if (m == 3)
        {
            const float bfb = 0.1f + 0.78f * bloom;
            const float tb = std::max (2.0f, 0.062f * (float) sr * sizeCur);
            const float mono = 0.5f * (dl + dr);
            float v = mono + bfb * bloomLine.tapFrac (tb);
            for (int i = 0; i < 4; ++i)
                v = allpass (bAp[i], std::max (2, (int) std::lround ((233 + 97 * i) * sr / 48000.0)), 0.6f, v);
            bloomLine.push (softClip (v));
            dl = 0.65f * dl + 0.35f * v;
            dr = 0.65f * dr + 0.35f * v;
        }

        // early reflections (room only)
        float erOutL = 0.0f, erOutR = 0.0f;
        if (m == 2)
        {
            erL.push (xl);
            erR.push (xr);
            static const float tl[7] = { 3.1f, 7.7f, 12.1f, 17.9f, 24.3f, 31.7f, 41.3f };
            static const float tr[7] = { 4.9f, 9.3f, 14.7f, 20.1f, 27.9f, 35.3f, 44.9f };
            float gk = 0.62f;
            for (int k = 0; k < 7; ++k)
            {
                erOutL += gk * ((k & 1) ? -1.0f : 1.0f) * erR.tap ((int) std::lround (tl[k] * 0.001 * sr * sizeCur) + 1);
                erOutR += gk * ((k & 1) ? 1.0f : -1.0f) * erL.tap ((int) std::lround (tr[k] * 0.001 * sr * sizeCur) + 1);
                gk *= 0.8f;
            }
        }

        // per-line values that change slowly (length, diffuser size, decay gain, modulation) are refreshed every 16 samples
        const float modDepth = mdepth * 0.0025f * (float) sr * modMul;
        const double dLfo = 2.0 * kPi * (double) mrate / sr;
        lfo1 += dLfo;
        if ((fdnTick++ & 15) == 0)
        {
            float lineMs = start;
            for (int i = 0; i < kN; ++i)
            {
                const float ms = lineMs * jit[i];
                lineMs *= growth;
                lenC[i] = std::max (3.0f, ms * 0.001f * (float) sr * sizeCur);
                apC[i] = std::max (2, (int) std::lround ((0.0031f + 0.0009f * (float) i) * (float) sr * (0.6f + 0.4f * sizeCur)));
                gC[i] = freeze ? 1.0f : std::exp (-6.907755f * (lenC[i] + (float) apC[i]) / ((float) sr * rt60));   // -60 dB per rt60
                modPrev[i] = modNext[i];
                modNext[i] = modDepth * (float) std::sin ((lfo1 + 16.0 * dLfo) * (1.0 + 0.0617 * i) + 0.9 * i);
            }
            modFrac = 0.0f;
        }
        modFrac += 1.0f / 16.0f;

        float damped[kN];
        float sum = 0.0f;
        float accL = 0.0f, accR = 0.0f;
        for (int i = 0; i < kN; ++i)
        {
            const float mod = modPrev[i] + (modNext[i] - modPrev[i]) * std::min (1.0f, modFrac);
            const float len = lenC[i];
            const float tapv = freeze ? fl[i].tap (std::max (3, (int) std::lround (len)))
                                      : fl[i].tapFrac (std::max (3.0f, len + mod));
            accL += sgnL[i] * tapv;
            accR += sgnR[i] * tapv;

            float y = tapv;
            fLp[i] += aDamp * (y - fLp[i]);                       // high damping
            y = fLp[i];
            if (lowAmt > 0.0f) { fLow[i] += aLowBand * (y - fLow[i]); y -= lowAmt * fLow[i]; }
            y = allpass (apl[i], apC[i], 0.55f * std::max (0.2f, diff), y);      // diffuses inside the loop
            damped[i] = y * gC[i];
            sum += damped[i];
        }

        // Householder mixing (lossless) and re-injection
        const float mixk = 2.0f / (float) kN * sum;
        for (int i = 0; i < kN; ++i)
        {
            const float in = dl * injL[i] + dr * injR[i];
            fl[i].push (softClip (damped[i] - mixk + in));
        }

        oL = accL * outGain + erOutL * 0.35f;
        oR = accR * outGain + erOutR * 0.35f;
    }

    double sr = 48000.0;
    int lastMode = -1;
    // shared
    Line preL, preR;
    float hpZ[2] = { 0, 0 }, lpZ[2] = { 0, 0 };
    float sizeCur = -1.0f, lastSizeForRound = -1.0f, inGain = 1.0f;
    double lfo1 = 0.0, lfo2 = 0.0;
    // plate
    Line pia[4], mapL, d1L, ap2L, d2L, mapR, d1R, ap2R, d2R;
    float dampL = 0, dampR = 0, lowL = 0, lowR = 0, outL = 0, outR = 0, gCurL = -1.0f, gCurR = -1.0f;
    // fdn
    Line fl[kN], apl[kN], fiaL[4], fiaR[4], bloomLine, bAp[4], erL, erR;
    float fLp[kN] = {}, fLow[kN] = {}, sgnL[kN] = {}, sgnR[kN] = {}, injL[kN] = {}, injR[kN] = {};
    float lenC[kN] = {}, gC[kN] = {}, modPrev[kN] = {}, modNext[kN] = {}, modFrac = 0.0f;
    int apC[kN] = {};
    unsigned fdnTick = 0;
};

// One effect slot's DSP objects. Only the active type runs.
struct Instance
{
    DelayFx delay;
    ReverbFx reverb;
    void prepare (double sr) { delay.prepare (sr); reverb.prepare (sr); }
    void reset() { delay.reset(); reverb.reset(); }
};

} // namespace fx
