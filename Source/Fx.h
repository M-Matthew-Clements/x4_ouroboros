#pragma once
// Effects framework for the send buses.
//  - fx::def(type) describes an effect (name, modes, parameters with real-unit ranges)
//  - fx::DelayFx / fx::ReverbFx are the DSP objects
// Everything here is plain C++ (no JUCE) so it can be tested on its own.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace fx
{
constexpr int kMaxParams = 12;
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
    static const Def delay { "Delay", "Stereo|Ping-pong|Tape|Dub", 10, {
        { "time",   "Time",          10.0f,   1500.0f, 350.0f,  true,  "ms", nullptr },
        { "sync",   "Sync",          0.0f,    6.0f,    0.0f,    false, "",   "Free|1/4|1/8 dotted|1/8|1/8 triplet|1/16|1/32" },
        { "fb",     "Feedback",      0.0f,    1.0f,    0.4f,    false, "%",  nullptr },
        { "hold",   "Hold",          0.0f,    1.0f,    0.0f,    false, "",   "Off|Hold (freeze)" },
        { "hpf",    "High-pass",     20.0f,   2000.0f, 80.0f,   true,  "Hz", nullptr },
        { "lpf",    "Low-pass",      400.0f,  20000.0f, 9000.0f, true, "Hz", nullptr },
        { "drive",  "Overload",      0.0f,    1.0f,    0.0f,    false, "%",  nullptr },
        { "ceil",   "Ceiling",       -24.0f,  0.0f,    -6.0f,   false, "dB", nullptr },
        { "spread", "Stereo offset", 0.0f,    1.0f,    0.25f,   false, "%",  nullptr },
        { "wobble", "Wobble",        0.0f,    1.0f,    0.0f,    false, "%",  nullptr } } };
    static const Def reverb { "Reverb", "Room|Hall|Plate|Bloom", 7, {
        { "pre",    "Pre-delay",     0.0f,    250.0f,  20.0f,   false, "ms", nullptr },
        { "decay",  "Decay",         0.3f,    12.0f,   2.4f,    true,  "s",  nullptr },
        { "damp",   "Damping",       1000.0f, 20000.0f, 8000.0f, true, "Hz", nullptr },
        { "lowcut", "Low cut",       20.0f,   1000.0f, 120.0f,  true,  "Hz", nullptr },
        { "shelfF", "Shelf freq",    500.0f,  12000.0f, 3500.0f, true, "Hz", nullptr },
        { "shelfG", "Shelf gain",    -18.0f,  12.0f,   0.0f,    false, "dB", nullptr },
        { "width",  "Width",         0.0f,    1.5f,    1.0f,    false, "%",  nullptr } } };
    switch (type)
    {
        case Delay:  return delay;
        case Reverb: return reverb;
        default:     return none;
    }
}

// Tempo-sync divisions for the delay, in beats (quarter note = 1).
inline float syncBeats (int idx)
{
    static const float b[7] = { 0.0f, 1.0f, 0.75f, 0.5f, 0.3333333f, 0.25f, 0.125f };
    return b[std::max (0, std::min (6, idx))];
}

// ---------------------------------------------------------------- helpers

inline float coefLP (float fc, double sr)
{
    fc = std::max (5.0f, std::min (fc, (float) (0.49 * sr)));
    return 1.0f - std::exp (-2.0f * kPi * fc / (float) sr);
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

    // fractional read, 4-point Hermite (d >= 2)
    inline float tapFrac (float d) const
    {
        const int i0 = (int) d;
        const float f = d - (float) i0;
        const float a = tap (i0 - 1), bb = tap (i0), c = tap (i0 + 1), e = tap (i0 + 2);
        const float c1 = 0.5f * (c - a), c2 = a - 2.5f * bb + 2.0f * c - 0.5f * e, c3 = 0.5f * (e - a) + 1.5f * (bb - c);
        return ((c3 * f + c2) * f + c1) * f + bb;
    }
    inline float tapLin (float d) const
    {
        const int i0 = (int) d;
        const float f = d - (float) i0;
        return tap (i0) * (1.0f - f) + tap (i0 + 1) * f;
    }
};

// ---------------------------------------------------------------- delay

class DelayFx
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        const int size = (int) (3.4 * sr) + 32;
        lineL.init (size);
        lineR.init (size);
        reset();
    }

    void reset()
    {
        lineL.clear();
        lineR.clear();
        for (int c = 0; c < 2; ++c)
            hpZ[c] = lp1[c] = lp2[c] = 0.0f;
        curL = curR = -1.0f;
        ph1 = ph2 = 0.0;
    }

    // p: parameters in real units (see def(Delay)); mode 0 stereo, 1 ping-pong, 2 tape, 3 dub
    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p, double bpm)
    {
        const float timeMs = p[0];
        const int sync = (int) std::lround (p[1]);
        const float fb = p[2];
        const bool hold = p[3] > 0.5f;
        const float hpf = p[4], lpf = p[5];
        const float driveP = p[6], ceilDb = p[7], spread = p[8], wob = p[9];

        double baseSec = sync > 0 ? (double) syncBeats (sync) * 60.0 / std::max (20.0, bpm) : (double) timeMs * 0.001;
        baseSec = std::max (0.012, std::min (1.6, baseSec));
        const float tgtL = (float) (baseSec * sr);
        const float tgtR = mode == 1 ? tgtL : tgtL * (1.0f + spread * 0.5f);

        const float tau = mode >= 2 ? 0.09f : 0.02f;               // tape / dub glide when the time changes
        const float k = 1.0f - std::exp (-1.0f / (tau * (float) sr));

        const float hpHz = mode == 3 ? std::max (hpf, 160.0f) : hpf;
        const float lpHz = mode == 2 ? lpf * 0.8f : mode == 3 ? lpf * 0.5f : lpf;
        const float aHp = coefLP (hpHz, sr), aLp = coefLP (lpHz, sr);
        const float drive = std::max (driveP, mode == 2 ? 0.2f : mode == 3 ? 0.35f : 0.0f);
        const float g = 1.0f + drive * 4.0f;
        const float ceilAmp = std::pow (10.0f, ceilDb / 20.0f);
        const float fbg = hold ? 1.0f : std::min (fb, 0.98f);
        const float inGain = hold ? 0.0f : 1.0f;
        const float wobDepth = (wob * 0.004f + (mode == 2 ? 0.0005f : 0.0f)) * (float) sr;
        const double w1 = 2.0 * kPi * 0.55 / sr, w2 = 2.0 * kPi * 1.37 / sr;

        if (curL < 0.0f)
        {
            curL = tgtL;
            curR = tgtR;
        }

        for (int i = 0; i < n; ++i)
        {
            curL += (tgtL - curL) * k;
            curR += (tgtR - curR) * k;
            float mL = 0.0f, mR = 0.0f;
            if (wobDepth > 0.0f)
            {
                ph1 += w1;
                ph2 += w2;
                mL = wobDepth * (0.7f * (float) std::sin (ph1) + 0.3f * (float) std::sin (ph2));
                mR = wobDepth * (0.7f * (float) std::sin (ph1 * 1.07 + 1.3) + 0.3f * (float) std::sin (ph2 * 0.93 + 0.4));
            }
            const float xL = lineL.tapFrac (std::max (2.0f, curL + mL));
            const float xR = lineR.tapFrac (std::max (2.0f, curR + mR));
            wetL[i] = xL;
            wetR[i] = xR;

            float yL = xL, yR = xR;
            if (! hold)
            {
                yL = feedback (0, yL, aHp, aLp, mode == 3, g, ceilAmp, drive);
                yR = feedback (1, yR, aHp, aLp, mode == 3, g, ceilAmp, drive);
            }

            if (mode == 1)                                          // ping-pong: bounces left <-> right
            {
                const float mono = 0.5f * (inL[i] + inR[i]) * inGain;
                lineL.push (mono + yR * fbg);
                lineR.push (yL * fbg);
            }
            else
            {
                lineL.push (inL[i] * inGain + yL * fbg);
                lineR.push (inR[i] * inGain + yR * fbg);
            }
        }
    }

private:
    inline float feedback (int c, float v, float aHp, float aLp, bool dub, float g, float ceilAmp, float drive)
    {
        hpZ[c] += aHp * (v - hpZ[c]);
        v -= hpZ[c];                                                // high-pass
        lp1[c] += aLp * (v - lp1[c]);
        v = lp1[c];                                                 // low-pass
        if (dub)
        {
            lp2[c] += aLp * (v - lp2[c]);
            v = lp2[c];                                             // second pole for a darker dub
        }
        if (drive > 0.0f)
        {
            const float s = ceilAmp * std::tanh (g * v / ceilAmp) / g;   // unity gain for small signals
            v = v + (s - v) * std::min (1.0f, drive * 2.0f);
        }
        return v;
    }

    double sr = 48000.0;
    Line lineL, lineR;
    float hpZ[2] = { 0, 0 }, lp1[2] = { 0, 0 }, lp2[2] = { 0, 0 };
    float curL = -1.0f, curR = -1.0f;
    double ph1 = 0.0, ph2 = 0.0;
};

// ---------------------------------------------------------------- reverb (Dattorro plate topology)

class ReverbFx
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        const double base = sr / 29761.0, maxS = 1.35;
        auto L = [&] (int n) { return (int) (n * base * maxS) + 80; };
        pre.init ((int) (0.26 * sr));
        const int ial[4] = { 142, 107, 379, 277 };
        for (int i = 0; i < 4; ++i) ia[i].init (L (ial[i]));
        mapL.init (L (672)); d1L.init (L (4453)); ap2L.init (L (1800)); d2L.init (L (3720));
        mapR.init (L (908)); d1R.init (L (4217)); ap2R.init (L (2656)); d2R.init (L (3163));
        reset();
    }

    void reset()
    {
        for (auto* l : { &pre, &ia[0], &ia[1], &ia[2], &ia[3], &mapL, &d1L, &ap2L, &d2L, &mapR, &d1R, &ap2R, &d2R })
            l->clear();
        hpZ = dampL = dampR = 0.0f;
        outL = outR = 0.0f;
        for (auto& z : sh) z = 0.0f;
        lfo1 = lfo2 = 0.0;
        lastShelfF = lastShelfG = -999.0f;
    }

    // p in real units (see def(Reverb)); mode 0 room, 1 hall, 2 plate, 3 bloom
    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p)
    {
        static const float size[4] = { 0.5f, 1.0f, 0.78f, 1.3f };
        static const float diffIn[4] = { 0.70f, 0.75f, 0.78f, 0.82f };
        static const float modDepth[4] = { 1.5f, 6.0f, 9.0f, 20.0f };

        const float preMs = p[0], rt60 = std::max (0.2f, p[1]), damp = p[2], lowcut = p[3];
        const float shelfF = p[4], shelfG = p[5], width = p[6];
        const int m = std::max (0, std::min (3, mode));
        const double base = sr / 29761.0 * size[m];

        auto len = [&] (int n29) { return std::max (2, (int) std::lround (n29 * base)); };
        const int lIa[4] = { len (142), len (107), len (379), len (277) };
        const int lMapL = len (672), lD1L = len (4453), lAp2L = len (1800), lD2L = len (3720);
        const int lMapR = len (908), lD1R = len (4217), lAp2R = len (2656), lD2R = len (3163);

        // per-branch gain so that a full trip around both branches loses 60 dB in rt60 seconds
        const double tL = (double) (lMapL + lD1L + lAp2L + lD2L) / sr, tR = (double) (lMapR + lD1R + lAp2R + lD2R) / sr;
        const float gL = (float) std::pow (10.0, -3.0 * tL / rt60), gR = (float) std::pow (10.0, -3.0 * tR / rt60);

        const float aDamp = coefLP (damp, sr), aHp = coefLP (lowcut, sr);
        const int preS = std::max (0, std::min ((int) (0.25 * sr), (int) (preMs * 0.001 * sr)));
        const float dIn1 = diffIn[m], dIn2 = std::max (0.5f, diffIn[m] - 0.125f);
        const float exc = modDepth[m] * (float) (sr / 29761.0);
        const double w1 = 2.0 * kPi * 0.8 / sr, w2 = 2.0 * kPi * 0.63 / sr;
        if (shelfF != lastShelfF || shelfG != lastShelfG)
            setShelf (shelfF, shelfG);

        // output taps (positions from the original design, scaled to this sample rate and room size)
        auto tp = [&] (int n29) { return std::max (1, (int) std::lround (n29 * base)); };
        const int tD1R_a = tp (266), tD1R_b = tp (2974), tAp2R = tp (1913), tD2R = tp (1996);
        const int tD1L_a = tp (1990), tAp2L = tp (187), tD2L_a = tp (1066);
        const int uD1L_a = tp (353), uD1L_b = tp (3627), uAp2L = tp (1228), uD2L = tp (2673);
        const int uD1R_a = tp (2111), uAp2R = tp (335), uD2R_a = tp (121);

        for (int i = 0; i < n; ++i)
        {
            float x = 0.5f * (inL[i] + inR[i]);
            pre.push (x);
            x = pre.tap (1 + preS);
            hpZ += aHp * (x - hpZ);
            x -= hpZ;

            x = allpass (ia[0], lIa[0], dIn1, x);
            x = allpass (ia[1], lIa[1], dIn1, x);
            x = allpass (ia[2], lIa[2], dIn2, x);
            x = allpass (ia[3], lIa[3], dIn2, x);

            lfo1 += w1;
            lfo2 += w2;
            const float mod1 = exc * (float) std::sin (lfo1), mod2 = exc * (float) std::sin (lfo2);

            // left branch
            float yl = x + outR;
            {
                const float dl = (float) lMapL + mod1;
                const float z = mapL.tapLin (dl);
                const float wv = yl - 0.7f * z;
                mapL.push (wv);
                yl = z + 0.7f * wv;
            }
            d1L.push (yl);
            yl = d1L.tap (lD1L);
            dampL += aDamp * (yl - dampL);
            yl = allpass (ap2L, lAp2L, 0.5f, dampL);
            d2L.push (yl);
            const float newL = d2L.tap (lD2L) * gL;

            // right branch
            float yr = x + outL;
            {
                const float dr = (float) lMapR + mod2;
                const float z = mapR.tapLin (dr);
                const float wv = yr - 0.7f * z;
                mapR.push (wv);
                yr = z + 0.7f * wv;
            }
            d1R.push (yr);
            yr = d1R.tap (lD1R);
            dampR += aDamp * (yr - dampR);
            yr = allpass (ap2R, lAp2R, 0.5f, dampR);
            d2R.push (yr);
            const float newR = d2R.tap (lD2R) * gR;

            outL = newL;
            outR = newR;

            float oL = d1R.tap (tD1R_a) + d1R.tap (tD1R_b) - ap2R.tap (tAp2R) + d2R.tap (tD2R)
                       - d1L.tap (tD1L_a) - ap2L.tap (tAp2L) - d2L.tap (tD2L_a);
            float oR = d1L.tap (uD1L_a) + d1L.tap (uD1L_b) - ap2L.tap (uAp2L) + d2L.tap (uD2L)
                       - d1R.tap (uD1R_a) - ap2R.tap (uAp2R) - d2R.tap (uD2R_a);
            oL *= 0.42f;                                            // 0.6 in the original, trimmed to sit with dry material
            oR *= 0.42f;

            // stereo width (mid/side), then the high shelf
            const float mid = 0.5f * (oL + oR), side = 0.5f * (oL - oR) * width;
            oL = shelf (0, mid + side);
            oR = shelf (1, mid - side);
            wetL[i] = oL;
            wetR[i] = oR;
        }
    }

private:
    static inline float allpass (Line& l, int d, float g, float x)
    {
        const float z = l.tap (d);
        const float wv = x + g * z;
        l.push (wv);
        return z - g * wv;
    }

    // RBJ high shelf
    void setShelf (float f, float gDb)
    {
        lastShelfF = f;
        lastShelfG = gDb;
        const float A = std::pow (10.0f, gDb / 40.0f);
        const float w0 = 2.0f * kPi * std::min (f, (float) (0.45 * sr)) / (float) sr;
        const float cw = std::cos (w0), sw = std::sin (w0);
        const float alpha = sw * 0.5f * std::sqrt (2.0f);           // S = 1
        const float sqA = 2.0f * std::sqrt (A) * alpha;
        const float b0 = A * ((A + 1.0f) + (A - 1.0f) * cw + sqA);
        const float b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw);
        const float b2 = A * ((A + 1.0f) + (A - 1.0f) * cw - sqA);
        const float a0 = (A + 1.0f) - (A - 1.0f) * cw + sqA;
        const float a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cw);
        const float a2 = (A + 1.0f) - (A - 1.0f) * cw - sqA;
        sb0 = b0 / a0; sb1 = b1 / a0; sb2 = b2 / a0; sa1 = a1 / a0; sa2 = a2 / a0;
    }

    inline float shelf (int c, float x)
    {
        float* z = &sh[c * 2];
        const float y = sb0 * x + z[0];
        z[0] = sb1 * x - sa1 * y + z[1];
        z[1] = sb2 * x - sa2 * y;
        return y;
    }

    double sr = 48000.0;
    Line pre, ia[4], mapL, d1L, ap2L, d2L, mapR, d1R, ap2R, d2R;
    float hpZ = 0.0f, dampL = 0.0f, dampR = 0.0f, outL = 0.0f, outR = 0.0f;
    double lfo1 = 0.0, lfo2 = 0.0;
    float sh[4] = { 0, 0, 0, 0 };
    float sb0 = 1, sb1 = 0, sb2 = 0, sa1 = 0, sa2 = 0, lastShelfF = -999.0f, lastShelfG = -999.0f;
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
