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

enum Type { None = 0, Delay = 1, Reverb = 2, Chorus = 3, Distort = 4, Lofi = 5, Tremolo = 6, Slicer = 7, Granular = 8, NumTypes = 9 };


// ---- fast math (accurate to ~1e-5, plenty for waveshaping) ----
inline float fastExp2 (float x)
{
    x = std::max (-120.0f, std::min (120.0f, x));
    int fi = (int) x;                              // floor without a libm call
    if ((float) fi > x) --fi;
    const float fl = (float) fi;
    const float f = x - fl;
    const float p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * (0.00133336f + f * (0.000154035f + f * 0.0000152527f))))));
    union { float f; uint32_t u; } v;
    v.u = (uint32_t) (fi + 127) << 23;
    return p * v.f;
}
inline float fastLog2 (float x)                 // x > 0
{
    union { float f; uint32_t u; } v;
    v.f = x;
    const int e = (int) (v.u >> 23) - 127;
    v.u = (v.u & 0x007fffffu) | 0x3f800000u;     // mantissa in [1, 2)
    const float m = v.f;
    const float s = (m - 1.0f) / (m + 1.0f);
    const float s2 = s * s;
    return (float) e + 2.8853901f * s * (1.0f + s2 * (0.33333333f + s2 * (0.2f + s2 * (0.14285714f + s2 * 0.11111111f))));
}
inline int iround (double x) { return (int) (x + (x >= 0.0 ? 0.5 : -0.5)); }   // lround without the libm call
inline float fastExp (float x) { return fastExp2 (x * 1.44269504f); }
inline float fastTanh (float x)
{
    x = std::max (-9.0f, std::min (9.0f, x));
    return 1.0f - 2.0f / (1.0f + fastExp2 (x * 2.88539008f));
}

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
    static const Def delay { "Delay", "Stereo|Ping-pong|Dual head|Tape|BBD|12-bit", 16, {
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
        { "hold",  "Hold",             0.0f,   1.0f,   0.0f,   false, "",   "Off|Freeze" },
        { "grit",  "Grit (12-bit mode)",   0.0f,   1.0f,   0.35f,  false, "%",   nullptr } } };
    static const Def reverb { "Reverb", "Plate|Hall|Room|Bloom|Non-linear|Primitive|Chorus", 13, {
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
        { "bloom",  "Bloom / gate fade", 0.0f, 1.0f,    0.6f,    false, "%",  nullptr } } };
    static const Def chorus { "Chorus / Flanger", "Chorus|Flanger|Ensemble|Vibrato", 11, {
        { "rate",   "Rate",            0.02f,  12.0f,  0.6f,   true,  "Hz", nullptr },
        { "depth",  "Depth",           0.0f,   1.0f,   0.5f,   false, "%",  nullptr },
        { "delay",  "Delay",           0.1f,   30.0f,  12.0f,  true,  "ms", nullptr },
        { "fb",     "Feedback",       -0.95f,  0.95f,  0.0f,   false, "%",  nullptr },
        { "voices", "Voices",          0.0f,   3.0f,   2.0f,   false, "",   "1 voice|2 voices|3 voices|4 voices" },
        { "spread", "Voice spread",    0.0f,   1.0f,   0.8f,   false, "%",  nullptr },
        { "sph",    "Stereo phase",    0.0f,   1.0f,   0.5f,   false, "%",  nullptr },
        { "shape",  "LFO shape",       0.0f,   2.0f,   0.0f,   false, "",   "Sine|Triangle|Smooth random" },
        { "drift",  "Drift",           0.0f,   1.0f,   0.2f,   false, "%",  nullptr },
        { "tone",   "Tone",            1000.0f, 20000.0f, 9000.0f, true, "Hz", nullptr },
        { "low",    "Low cut",         20.0f,  1000.0f, 60.0f, true,  "Hz", nullptr } } };
    static const Def dist { "Distortion", "Soft|Tube|Fold|Fuzz", 7, {
        { "drive",  "Drive",           0.0f,   48.0f,  12.0f,  false, "dB", nullptr },
        { "char",   "Character",       0.0f,   1.0f,   0.4f,   false, "%",  nullptr },
        { "bias",   "Bias",           -1.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "low",    "Low cut",         20.0f,  1000.0f, 40.0f, true,  "Hz", nullptr },
        { "tone",   "Tone",            500.0f, 20000.0f, 8000.0f, true, "Hz", nullptr },
        { "out",    "Output",         -24.0f,  12.0f,  0.0f,   false, "dB", nullptr },
        { "os",     "Oversampling",    0.0f,   2.0f,   2.0f,   false, "",   "Off|2x|4x" } } };
    static const Def lofi { "Lo-fi", "Digital|Tape|Radio|Vinyl", 12, {
        { "bits",   "Bit depth",       2.0f,   16.0f,  12.0f,  false, "bit", nullptr },
        { "rate",   "Sample rate",     500.0f, 48000.0f, 48000.0f, true, "Hz", nullptr },
        { "alias",  "Aliasing",        0.0f,   1.0f,   0.5f,   false, "%",  nullptr },
        { "drive",  "Saturation",      0.0f,   30.0f,  0.0f,   false, "dB", nullptr },
        { "wow",    "Wow",             0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "wrate",  "Wow rate",        0.05f,  6.0f,   0.6f,   true,  "Hz", nullptr },
        { "flut",   "Flutter",         0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "noise",  "Noise",           0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "tone",   "Tone",            800.0f, 20000.0f, 14000.0f, true, "Hz", nullptr },
        { "low",    "Low cut",         20.0f,  2000.0f, 20.0f, true,  "Hz", nullptr },
        { "drop",   "Dropouts",        0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "jit",    "Clock jitter",    0.0f,   1.0f,   0.0f,   false, "%",  nullptr } } };
    static const Def trem { "Tremolo", "Tremolo|Auto-pan|Harmonic", 8, {
        { "sync",   "Rate sync",       0.0f,   10.0f,  0.0f,   false, "",   "Free|2 bars|1 bar|1/2|1/4|1/4T|1/8|1/8T|1/16|1/16T|1/32" },
        { "rate",   "Rate (free)",     0.1f,   20.0f,  4.0f,   true,  "Hz", nullptr },
        { "depth",  "Depth",           0.0f,   1.0f,   0.6f,   false, "%",  nullptr },
        { "shape",  "Shape",           0.0f,   4.0f,   0.0f,   false, "",   "Sine|Triangle|Square|Saw up|Saw down" },
        { "smooth", "Edge softness",   0.0f,   1.0f,   0.3f,   false, "%",  nullptr },
        { "sph",    "Stereo phase",    0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "split",  "Split (harmonic)", 150.0f, 4000.0f, 800.0f, true, "Hz", nullptr },
        { "phase",  "Phase offset",    0.0f,   1.0f,   0.0f,   false, "%",  nullptr } } };
    static const Def slicer { "Slicer", "Gate|Stutter|Reverse", 8, {
        { "pat",    "Pattern",         0.0f,   11.0f,  4.0f,   false, "",   "Straight|Offbeat|Gallop|Triplet feel|Trance|Syncopated|Quarters|Dotted|Half|Skip first|Random A|Random B" },
        { "div",    "Step length",     0.0f,   3.0f,   2.0f,   false, "",   "1/4|1/8|1/16|1/32" },
        { "gate",   "Gate length",     0.05f,  1.0f,   0.6f,   false, "%",  nullptr },
        { "smooth", "Smoothing",       0.2f,   30.0f,  2.0f,   true,  "ms", nullptr },
        { "swing",  "Swing",           0.0f,   0.5f,   0.0f,   false, "%",  nullptr },
        { "prob",   "Probability",     0.0f,   1.0f,   1.0f,   false, "%",  nullptr },
        { "rep",    "Repeats (stutter)", 0.0f, 5.0f,   1.0f,   false, "",   "1|2|3|4|6|8" },
        { "depth",  "Cut depth",       0.0f,   1.0f,   1.0f,   false, "%",  nullptr } } };
    static const Def gran { "Granular", "Cloud|Glitch|Looper", 16, {
        { "size",   "Grain size",      10.0f,  800.0f, 120.0f, true,  "ms", nullptr },
        { "dens",   "Density",         0.0f,   1.0f,   0.5f,   false, "%",  nullptr },
        { "pos",    "Position",        0.0f,   1.0f,   0.15f,  false, "%",  nullptr },
        { "spray",  "Spray",           0.0f,   1.0f,   0.25f,  false, "%",  nullptr },
        { "pitch",  "Pitch",          -24.0f,  24.0f,  0.0f,   false, "st", nullptr },
        { "pspray", "Pitch spray",     0.0f,   12.0f,  0.0f,   false, "st", nullptr },
        { "shape",  "Texture",         0.0f,   1.0f,   0.5f,   false, "%",  nullptr },
        { "rev",    "Reverse chance",  0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "spread", "Stereo spread",   0.0f,   1.0f,   0.7f,   false, "%",  nullptr },
        { "fb",     "Feedback",        0.0f,   0.9f,   0.0f,   false, "%",  nullptr },
        { "freeze", "Freeze / hold",   0.0f,   1.0f,   0.0f,   false, "",   "Off|On" },
        { "buf",    "Buffer length",   0.25f,  8.0f,   3.0f,   true,  "s",  nullptr },
        { "tone",   "Tone",            1000.0f, 20000.0f, 14000.0f, true, "Hz", nullptr },
        { "space",  "Space (reverb)",  0.0f,   1.0f,   0.0f,   false, "%",  nullptr },
        { "snap",   "Pitch snap",      0.0f,   5.0f,   0.0f,   false, "",   "Off|Octaves|Octave+5th|Major|Minor|Pentatonic" },
        { "step",   "Step length", 0.0f, 4.0f, 2.0f,  false, "",   "1/16|1/8|1/4|1/2|1 bar" } } };
    switch (type)
    {
        case Tremolo: return trem;
        case Slicer: return slicer;
        case Granular: return gran;
        case Chorus: return chorus;
        case Distort: return dist;
        case Lofi:   return lofi;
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
// Modes: 0 stereo, 1 ping-pong, 2 dual head,
//   3 tape : wow + flutter on the delay time, a duller loop that loses highs on every repeat, tape-style saturation, hiss
//   4 BBD  : bucket-brigade line: bandwidth follows the clock, so longer delays are darker (4-pole filtering in and out), input headroom, hiss
//   5 12-bit: BIM-style converter delay: 12-bit words (Grit lowers it towards ~7 bits, adds converter noise and a lower sample rate), fixed memory so the sample rate falls as the delay gets longer (aliasing grit)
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
        for (int c = 0; c < 2; ++c)
        {
            bIn[c].reset();
            bOut[c].reset();
            tpLp[c] = 0.0f;
            holdAcc[c] = 0.0;
            held[c] = 0.0f;
        }
        w1 = w2 = w3 = 0.0;
        tmL = tmR = 0.0f;
        modTick = 0;
    }

    // p: parameters in real units (see def(Delay)). inL/inR are read, wetL/wetR written.
    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p, double bpm)
    {
        static const float beats[13] = { 0.0f, 4.0f, 2.0f, 1.5f, 1.0f, 0.6666667f, 0.75f, 0.5f, 0.3333333f, 0.375f, 0.25f, 0.1666667f, 0.125f };
        static const float ratios[7] = { 1.0f, 0.75f, 0.6666667f, 0.5f, 1.5f, 1.3333333f, 2.0f };

        const int sync = std::max (0, std::min (12, iround (p[0])));
        const float timeMs = p[1];
        const float ratio = ratios[std::max (0, std::min (6, iround (p[2])))];
        const float fb = std::max (0.0f, std::min (1.1f, p[3]));
        const float cross = p[4];
        const float hpHz = p[5], lpHz = p[6];
        const float q = 0.7f + p[7] * 3.8f;
        const float drive = p[8];
        const double rate = (double) p[9];
        const float depth = p[10];
        const int shape = std::max (0, std::min (2, iround (p[11])));
        const float fmod = p[12];
        const float glideMs = p[13];
        const bool hold = p[14] > 0.5f;
        const float grit = std::max (0.0f, std::min (1.0f, p[15]));
        const float lvls = 2048.0f * std::pow (2.0f, -4.5f * grit);       // 12-bit at 0, about 7.5-bit at 1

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

        const bool toneMode = mode >= 3;
        if (mode != 3)
            tmL = tmR = 0.0f;
        const float aTape = 1.0f - std::exp (-2.0f * kPi * 5200.0f / (float) sr);
        const double dWow1 = 0.43 / sr, dWow2 = 0.71 / sr, dFlut = 6.7 / sr;

        for (int i = 0; i < n; ++i)
        {
            curL += (tgtL - curL) * k;
            curR += (tgtR - curR) * k;

            if (toneMode && (modTick++ & 7) == 0)
            {
                if (mode == 3)                                          // tape transport: wow (slow) + flutter (fast), independent per channel
                {
                    w1 += 8.0 * dWow1; w2 += 8.0 * dWow2; w3 += 8.0 * dFlut;
                    w1 -= std::floor (w1); w2 -= std::floor (w2); w3 -= std::floor (w3);
                    const float a = std::sin (2.0f * kPi * (float) w1), b = std::sin (2.0f * kPi * (float) w2), f = std::sin (2.0f * kPi * (float) w3);
                    const float a2 = std::sin (2.0f * kPi * (float) w1 + 1.3f), b2 = std::sin (2.0f * kPi * (float) w2 + 2.1f), f2 = std::sin (2.0f * kPi * (float) w3 + 0.7f);
                    tmL = 0.0016f * (a + 0.6f * b) + 0.00008f * f;
                    tmR = 0.0016f * (a2 + 0.6f * b2) + 0.00008f * f2;
                }
                else
                {
                    const float secs = std::max (0.004f, curL / (float) sr);
                    if (mode == 4)
                        bwHz = std::min (std::max (4096.0f / (2.0f * secs) * 0.34f, 1400.0f), 11000.0f);   // clock = stages / (2 * delay); bandwidth ~ a third of it
                    else
                        bwHz = std::min (0.45f * (float) sr, 0.62f * std::min ((float) sr * (1.0f - 0.75f * grit), 8192.0f / secs));        // loose converter filters: images and aliasing leak through
                    rEff = std::min ((float) sr * (1.0f - 0.75f * grit), 8192.0f / secs);                                                    // fixed 8192-word memory -> sample rate falls from ~170 ms
                    for (int c = 0; c < 2; ++c)
                    {
                        bIn[c].setup (bwHz, 0.707f, sr);
                        bOut[c].setup (bwHz, 0.707f, sr);
                    }
                }
            }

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

            const float dL = std::max (2.0f, curL * (1.0f + tmL) + modSamples * lfoL);
            const float dR = std::max (2.0f, curR * (1.0f + tmR) + modSamples * lfoR);
            float xL = lineL.tapFrac (dL);
            float xR = lineR.tapFrac (dR);
            if (mode >= 4)                                              // reconstruction / output filter of the BBD or converter
            {
                float lo, hi;
                bOut[0].run (xL, lo, hi); xL = lo;
                bOut[1].run (xR, lo, hi); xR = lo;
                if (mode == 4)
                {
                    xL += 0.00022f * rng.next();                        // companding / clock hiss
                    xR += 0.00022f * rng.next();
                }
            }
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
                    const float mod = fastExp2 (fmod * 2.0f * lfoL);
                    const float lpEff = std::min (20000.0f, std::max (200.0f, lpHz * mod));
                    for (int c = 0; c < 2; ++c)
                    {
                        hp[c].setup (hpHz, 0.7f, sr);
                        lp[c].setup (lpEff, q, sr);
                    }
                }
                yL = feedbackFilter (0, yL, g, drive);
                yR = feedbackFilter (1, yR, g, drive);
                if (mode == 3)                                          // each repeat loses highs and is squashed a little by the tape
                {
                    tpLp[0] += aTape * (yL - tpLp[0]); yL = fastTanh (tpLp[0] * 1.5f) * (1.0f / 1.5f);
                    tpLp[1] += aTape * (yR - tpLp[1]); yR = fastTanh (tpLp[1] * 1.5f) * (1.0f / 1.5f);
                }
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
            if (mode == 3)
            {
                pushL += 0.00018f * rng.next();                         // tape hiss
                pushR += 0.00018f * rng.next();
            }
            else if (mode >= 4)
            {
                float lo, hi;
                if (mode == 4)                                          // BBD input: limited headroom, then the anti-alias filter
                {
                    pushL = fastTanh (pushL * 1.2f) * (1.0f / 1.2f);
                    pushR = fastTanh (pushR * 1.2f) * (1.0f / 1.2f);
                }
                bIn[0].run (pushL, lo, hi); pushL = lo;
                bIn[1].run (pushR, lo, hi); pushR = lo;
                if (mode == 5)                                          // 12-bit words at a falling sample rate
                {
                    const double inc = (double) rEff / sr;
                    float* src[2] = { &pushL, &pushR };
                    for (int c = 0; c < 2; ++c)
                    {
                        holdAcc[c] += inc;
                        if (holdAcc[c] >= 1.0)
                        {
                            holdAcc[c] -= 1.0;
                            held[c] = std::floor (std::max (-1.0f, std::min (0.9995f, *src[c] + grit * rng.next() * (1.0f / lvls))) * lvls + 0.5f) * (1.0f / lvls);
                        }
                        *src[c] = held[c];
                    }
                }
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
            v = fastTanh (g * v) / g;                                   // unity gain for small signals
        return v;
    }

    double sr = 48000.0;
    Line lineL, lineR;
    Svf hp[2], lp[2], bIn[2], bOut[2];
    float tpLp[2] = { 0, 0 }, held[2] = { 0, 0 };
    double holdAcc[2] = { 0, 0 }, w1 = 0, w2 = 0, w3 = 0;
    float tmL = 0.0f, tmR = 0.0f, bwHz = 8000.0f, rEff = 48000.0f;
    int modTick = 0;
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
//   4 Non-linear : dense room tail cut off by a gate that opens on each hit. Decay = gate length (about an eighth of it, 50-600 ms), re-triggered on each new hit. Bloom/gate fade = how softly it closes
//   5 Primitive  : late-70s Schroeder reverb (4 combs + 2 all-passes) through 12-bit converters at ~16 kHz: grainy, metallic, dark
//   6 Chorus     : Hall with deep, fast modulation of every delay line, for a thick shimmering tail (BAM-style "chorus" algorithm)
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
        for (int c = 0; c < 4; ++c) { cbL[c].init ((int) (0.12 * sr)); cbR[c].init ((int) (0.12 * sr)); }
        for (int c = 0; c < 2; ++c) { paL[c].init ((int) (0.02 * sr)); paR[c].init ((int) (0.02 * sr)); }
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
        for (int c = 0; c < 4; ++c) { cbL[c].clear(); cbR[c].clear(); cbLp[0][c] = cbLp[1][c] = 0.0f; }
        for (int c = 0; c < 2; ++c) { paL[c].clear(); paR[c].clear(); }
        pAcc = 0.0;
        pHold[0] = pHold[1] = pLpIn[0] = pLpIn[1] = pOut[0] = pOut[1] = 0.0f;
        gateTimer = gateRefr = 0;
        gateGain = fastEnv = slowEnv = 0.0f;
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
        const int um = std::max (0, std::min (6, mode));
        const int m = um == 4 ? 2 : um == 6 ? 1 : um == 5 ? 5 : um;        // engine algorithm behind each user-facing mode
        if (um != lastMode)
        {
            if (lastMode >= 0)
            {
                for (auto& l : fl) l.clear();
                for (auto& l : apl) l.clear();
                for (auto& l : bAp) l.clear();
                bloomLine.clear();
                for (int i = 0; i < kN; ++i) fLp[i] = fLow[i] = 0.0f;
                for (int c = 0; c < 4; ++c) { cbL[c].clear(); cbR[c].clear(); cbLp[0][c] = cbLp[1][c] = 0.0f; }
                for (int c = 0; c < 2; ++c) { paL[c].clear(); paR[c].clear(); }
                gateTimer = 0;
                gateGain = 0.0f;
            }
            lastMode = um;
        }
        float rtE = rt60, mrateE = mrate, mdepthE = mdepth;
        if (um == 4)
            rtE = 1.6f;
        if (um == 6)
        {
            mdepthE = std::min (1.0f, mdepth * 2.4f + 0.4f);
            mrateE = mrate * 1.7f;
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
            else if (m == 5)
                primitiveStep (xl, xr, oL, oR, rt60, aDamp, freeze);
            else
                fdnStep (xl, xr, oL, oR, m, rtE, diff, aDamp, lowAmt, aLowBand, mrateE, mdepthE, freeze, bloom);

            if (um == 4)                                                   // gate: opens on each new hit, holds, then closes
            {
                const float peak = std::max (std::fabs (inL[i]), std::fabs (inR[i]));
                fastEnv = peak > fastEnv ? peak : fastEnv * 0.9948f;
                slowEnv += (peak - slowEnv) * (peak > slowEnv ? 0.0008f : 0.00008f);
                if (gateRefr > 0)
                    --gateRefr;
                if (fastEnv > 0.0015f && fastEnv > 2.0f * slowEnv && gateRefr <= 0)       // onset: much louder than the recent average
                {
                    gateTimer = std::max (2, (int) (std::min (0.6f, std::max (0.05f, rt60 * 0.12f)) * (float) sr));
                    gateRefr = (int) (0.05f * (float) sr);
                }
                if (gateTimer > 0)
                    --gateTimer;
                const float tgt = gateTimer > 0 ? 1.0f : 0.0f;
                const float relS = (0.004f + 0.12f * bloom) * (float) sr;
                const float kG = tgt > gateGain ? 1.0f - std::exp (-1.0f / (0.0008f * (float) sr)) : 1.0f - std::exp (-1.0f / relS);
                gateGain += (tgt - gateGain) * kG;
                oL *= gateGain * 1.5f;
                oR *= gateGain * 1.5f;
            }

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

    // ------------------------------------------------ primitive (Schroeder through crude converters)
    static inline float q12 (float x) { return std::floor (std::max (-1.0f, std::min (0.9995f, x)) * 2048.0f + 0.5f) * (1.0f / 2048.0f); }

    void primitiveStep (float xl, float xr, float& oL, float& oR, float rt60, float aDamp, bool freeze)
    {
        static const float msL[4] = { 29.7f, 37.1f, 41.1f, 43.7f }, msR[4] = { 31.3f, 38.9f, 42.9f, 46.1f };
        pAcc += 16000.0 / sr;
        if (pAcc >= 1.0)
        {
            pAcc -= 1.0;
            pLpIn[0] += 0.45f * (xl - pLpIn[0]);                           // crude anti-alias before the converter
            pLpIn[1] += 0.45f * (xr - pLpIn[1]);
            pHold[0] = q12 (pLpIn[0] * 1.2f);
            pHold[1] = q12 (pLpIn[1] * 1.2f);
        }
        float sumL = 0.0f, sumR = 0.0f;
        for (int c = 0; c < 4; ++c)
        {
            const int dl = std::max (8, iround (msL[c] * 0.001 * sr * sizeCur)), dr = std::max (8, iround (msR[c] * 0.001 * sr * sizeCur));
            const float gl = freeze ? 1.0f : std::exp (-6.907755f * (float) dl / ((float) sr * rt60));
            const float gr = freeze ? 1.0f : std::exp (-6.907755f * (float) dr / ((float) sr * rt60));
            const float yl = cbL[c].tap (dl), yr = cbR[c].tap (dr);
            cbLp[0][c] += aDamp * (yl - cbLp[0][c]);
            cbLp[1][c] += aDamp * (yr - cbLp[1][c]);
            cbL[c].push (softClip (pHold[0] * 0.5f + gl * cbLp[0][c]));
            cbR[c].push (softClip (pHold[1] * 0.5f + gr * cbLp[1][c]));
            sumL += yl;
            sumR += yr;
        }
        float vl = sumL * 0.30f, vr = sumR * 0.30f;
        static const int apMs10[2] = { 50, 17 };                            // all-pass delays in 0.1 ms
        for (int a = 0; a < 2; ++a)
        {
            vl = allpass (paL[a], std::max (4, iround (apMs10[a] * 0.0001 * sr)), 0.7f, vl);
            vr = allpass (paR[a], std::max (4, iround ((apMs10[a] + 4 + 3 * a) * 0.0001 * sr)), 0.7f, vr);
        }
        pOut[0] += 0.5f * (q12 (vl) - pOut[0]);                              // output converter and reconstruction
        pOut[1] += 0.5f * (q12 (vr) - pOut[1]);
        oL = pOut[0];
        oR = pOut[1];
    }

    // ------------------------------------------------ plate (Dattorro)
    void plateStep (float xl, float xr, float& oL, float& oR, float rt60, float diff, float aDamp, float lowAmt,
                    float aLowBand, float mrate, float mdepth, bool freeze)
    {
        const double base = sr / 29761.0 * (double) sizeCur;
        auto len = [&] (int n29) { return std::max (2.0f, (float) (n29 * base)); };
        const bool moving = std::fabs (sizeCur - lastSizeForRound) > 1.0e-5f;
        lastSizeForRound = sizeCur;
        auto rd = [&] (const Line& l, float d) { return moving ? l.tapLin (d) : l.tap (iround (d)); };

        const float x = 0.5f * (xl + xr);
        const float dIn1 = 0.75f * diff, dIn2 = 0.625f * diff, dd1 = 0.7f * diff, dd2 = 0.5f * diff;
        const int lIa[4] = { iround (len (142)), iround (len (107)), iround (len (379)), iround (len (277)) };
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
            const float z = freeze ? mapL.tap (std::max (3, iround (lMapL))) : mapL.tapFrac (std::max (3.0f, lMapL + mod1));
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
            const float z = freeze ? mapR.tap (std::max (3, iround (lMapR))) : mapR.tapFrac (std::max (3.0f, lMapR + mod2));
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
            dl = allpass (fiaL[i], std::max (2, iround (fial[i] * sr / 48000.0)), gcoef, dl);
            dr = allpass (fiaR[i], std::max (2, iround (fiar[i] * sr / 48000.0)), gcoef, dr);
        }

        // bloom: a regenerating diffuser in front of the network makes the tail swell after the onset
        if (m == 3)
        {
            const float bfb = 0.1f + 0.78f * bloom;
            const float tb = std::max (2.0f, 0.062f * (float) sr * sizeCur);
            const float mono = 0.5f * (dl + dr);
            float v = mono + bfb * bloomLine.tapFrac (tb);
            for (int i = 0; i < 4; ++i)
                v = allpass (bAp[i], std::max (2, iround ((233 + 97 * i) * sr / 48000.0)), 0.6f, v);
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
                erOutL += gk * ((k & 1) ? -1.0f : 1.0f) * erR.tap (iround (tl[k] * 0.001 * sr * sizeCur) + 1);
                erOutR += gk * ((k & 1) ? 1.0f : -1.0f) * erL.tap (iround (tr[k] * 0.001 * sr * sizeCur) + 1);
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
                apC[i] = std::max (2, iround ((0.0031f + 0.0009f * (float) i) * (float) sr * (0.6f + 0.4f * sizeCur)));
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
            const float tapv = freeze ? fl[i].tap (std::max (3, iround (len)))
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
    Line cbL[4], cbR[4], paL[2], paR[2];
    float cbLp[2][4] = {}, pHold[2] = { 0, 0 }, pLpIn[2] = { 0, 0 }, pOut[2] = { 0, 0 };
    double pAcc = 0.0;
    int gateTimer = 0, gateRefr = 0;
    float gateGain = 0.0f, fastEnv = 0.0f, slowEnv = 0.0f;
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
// ---------------------------------------------------------------- chorus / flanger / ensemble / vibrato

// Modes: 0 chorus (1-4 voices), 1 flanger (1 voice, exponential sweep, feedback), 2 ensemble (3 voices, slow + fast LFO), 3 vibrato.
class ChorusFx
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        line[0].init ((int) (0.12 * sr));
        line[1].init ((int) (0.12 * sr));
        reset();
    }
    void reset()
    {
        for (int c = 0; c < 2; ++c)
        {
            line[c].clear();
            lp1[c] = lp2[c] = hpS[c] = fbS[c] = 0.0f;
            for (int v = 0; v < 4; ++v)
                dCur[c][v] = -1.0f, rCur[c][v] = rTgt[c][v] = 0.0f;
        }
        ph = 0.0;
        driftCount = 0;
        rng = Rng();
        dSm = -1.0f;
    }

    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p)
    {
        const double rate = std::max (0.01f, std::min (12.0f, p[0]));
        const float depth = std::max (0.0f, std::min (1.0f, p[1]));
        const float delayMs = std::max (0.1f, std::min (30.0f, p[2]));
        const float fb = std::max (-0.95f, std::min (0.95f, p[3]));
        const int voicesSel = std::max (0, std::min (3, iround (p[4]))) + 1;
        const float spread = std::max (0.0f, std::min (1.0f, p[5]));
        const float stereoPh = std::max (0.0f, std::min (1.0f, p[6]));
        const int shape = std::max (0, std::min (2, iround (p[7])));
        const float drift = std::max (0.0f, std::min (1.0f, p[8]));
        const float cTone = coefLP (p[9], sr);
        const float cLow = coefLP (p[10], sr);

        const int V = mode == 1 ? 1 : mode == 2 ? 3 : mode == 3 ? 1 : voicesSel;
        const float vGain = 1.0f / std::sqrt ((float) V);
        const float fbUse = (mode == 3 || mode == 2) ? 0.0f : fb;
        const double dPh = rate / sr;
        const float delayTarget = (float) (delayMs * 0.001 * sr);
        if (dSm < 0.0f)
            dSm = delayTarget;
        const float dCoef = 1.0f - std::exp (-1.0f / (float) (0.03 * sr));
        const float driftCoef = 1.0f - std::exp (-1.0f / (float) (0.35 * sr));
        const int driftEvery = (int) (0.5 * sr);
        const float* in[2] = { inL, inR };
        float* out[2] = { wetL, wetR };
        const int maxD = (int) line[0].mask - 8;

        for (int i = 0; i < n; ++i)
        {
            dSm += (delayTarget - dSm) * dCoef;
            if (++driftCount >= driftEvery)
            {
                driftCount = 0;
                for (int c = 0; c < 2; ++c)
                    for (int v = 0; v < 4; ++v)
                        rTgt[c][v] = rng.next();
            }
            for (int c = 0; c < 2; ++c)
            {
                float sum = 0.0f;
                for (int v = 0; v < V; ++v)
                {
                    rCur[c][v] += (rTgt[c][v] - rCur[c][v]) * driftCoef;
                    double phase = ph + (double) c * 0.5 * (double) stereoPh;
                    if (V > 1)
                        phase += (double) v / (double) V * (double) spread;
                    phase -= std::floor (phase);
                    float l;
                    if (shape == 0)
                        l = (float) std::sin (6.283185307179586 * phase);
                    else if (shape == 1)
                        l = (float) (phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase);
                    else
                    {
                        // smooth random: slow-moving noise-like wander built from three incommensurate sines
                        const double a = 6.283185307179586 * phase;
                        l = (float) (0.55 * std::sin (a) + 0.3 * std::sin (2.31 * a + (double) v * 1.7 + (double) c) + 0.15 * std::sin (3.77 * a + 0.9));
                    }
                    if (mode == 2)    // ensemble: add a faster, shallower LFO
                    {
                        double p2 = ph * 6.3 + (double) v / 3.0 + (double) c * 0.25 * (double) stereoPh;
                        p2 -= std::floor (p2);
                        l = 0.8f * l + 0.2f * (float) std::sin (6.283185307179586 * p2);
                    }
                    l += drift * 0.6f * rCur[c][v];
                    float d;
                    if (mode == 1)      // flanger: exponential sweep, +/- two octaves at full depth
                        d = dSm * std::exp2 (2.0f * depth * l);
                    else
                        d = dSm * (1.0f + 0.8f * depth * l);
                    d = std::max (2.5f, std::min ((float) maxD, d));
                    if (dCur[c][v] < 0.0f)
                        dCur[c][v] = d;
                    dCur[c][v] += (d - dCur[c][v]) * 0.5f;       // tiny slew removes clicks on parameter jumps
                    sum += line[c].tapFrac (dCur[c][v]);
                }
                float w = sum * vGain;
                // tone (12 dB low-pass) and low cut on the wet signal, which also feeds the feedback path
                lp1[c] += (w - lp1[c]) * cTone;
                lp2[c] += (lp1[c] - lp2[c]) * cTone;
                hpS[c] += (lp2[c] - hpS[c]) * cLow;
                w = lp2[c] - hpS[c];
                out[c][i] = w;
                line[c].push (in[c][i] + softClip (fbUse * fbS[c]));
                fbS[c] = w;
            }
            ph += dPh;
            if (ph >= 1.0)
                ph -= 1.0;
        }
    }

private:
    double sr = 48000.0, ph = 0.0;
    Line line[2];
    float lp1[2] {}, lp2[2] {}, hpS[2] {}, fbS[2] {};
    float dCur[2][4] {}, rCur[2][4] {}, rTgt[2][4] {};
    float dSm = -1.0f;
    int driftCount = 0;
    Rng rng;
};

// ---------------------------------------------------------------- oversampled distortion

// 2x half-band stage. Up: one input sample -> two outputs. Down: two inputs -> one output.
struct HalfBand
{
    static constexpr int kMaxK = 21;
    static constexpr int kTaps = 24;     // coefficients padded with zeros to a multiple of 4 (SIMD friendly)
    static constexpr int kRing = 32;     // ring size (power of two, > K + 2)
    int K = 19;                          // odd; filter length 2K+1
    float h[kTaps] {};                   // h[i] = coefficient hh[2i], i = 0..K
    // histories are kept in "doubled" ring buffers so the newest kTaps samples are always contiguous (newest first)
    float xs[2 * kRing] {}, ev[2 * kRing] {}, od[2 * kRing] {};
    int px = 0, pe = 0, po = 0;

    void design (int k, float beta)
    {
        K = k;
        std::fill (std::begin (h), std::end (h), 0.0f);
        auto bessel0 = [] (double x) { double s = 1, t = 1; for (int i = 1; i < 30; ++i) { t *= (x / (2.0 * i)) * (x / (2.0 * i)); s += t; } return s; };
        for (int i = 0; i <= K; ++i)
        {
            const int off = 2 * i - K;                    // offset from the filter centre (odd, never 0)
            const double a = 3.14159265358979 * off / 2.0;
            const double sinc = std::sin (a) / (3.14159265358979 * off);
            const double r = (double) off / (double) K;
            const double w = bessel0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / bessel0 (beta);
            h[i] = (float) (sinc * w);
        }
        reset();
    }
    void reset()
    {
        std::fill (std::begin (xs), std::end (xs), 0.0f);
        std::fill (std::begin (ev), std::end (ev), 0.0f);
        std::fill (std::begin (od), std::end (od), 0.0f);
        px = pe = po = 0;
    }
    static inline void push (float* buf, int& p, float v)
    {
        p = (p - 1) & (kRing - 1);
        buf[p] = v;
        buf[p + kRing] = v;
    }
    inline float dot (const float* x) const
    {
        float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
        for (int i = 0; i < kTaps; i += 4)
        {
            s0 += h[i] * x[i];
            s1 += h[i + 1] * x[i + 1];
            s2 += h[i + 2] * x[i + 2];
            s3 += h[i + 3] * x[i + 3];
        }
        return (s0 + s1) + (s2 + s3);
    }

    inline void up (float x, float& o0, float& o1)
    {
        push (xs, px, x);
        o0 = 2.0f * dot (xs + px);
        o1 = xs[px + (K - 1) / 2];
    }
    inline float down (float a, float b)       // a = even-phase sample, b = odd-phase sample
    {
        push (ev, pe, a);
        push (od, po, b);
        return dot (ev + pe) + 0.5f * od[po + (K + 1) / 2];
    }
};

// Modes: 0 soft, 1 tube, 2 fold, 3 fuzz.
class DistortFx
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        for (int c = 0; c < 2; ++c)
        {
            s1[c].design (19, 7.5f);
            s2[c].design (7, 6.0f);
        }
        reset();
    }
    void reset()
    {
        for (int c = 0; c < 2; ++c)
        {
            s1[c].reset();
            s2[c].reset();
            hp[c] = dc[c] = dcIn[c] = 0.0f;
            tone[c].reset();
            tone2[c].reset();
        }
    }

    static inline float shaper (float x, int mode, float ch, float bias)
    {
        switch (mode)
        {
            case 0:     // soft -> hard clip: generalised algebraic sigmoid
            {
                const float nn = 1.6f + ch * 7.0f;
                const float xb = std::max (-64.0f, std::min (64.0f, x + bias * 0.3f));
                const float a = std::max (1.0e-9f, std::fabs (xb));
                const float t = fastExp2 (nn * fastLog2 (a));                      // a^n
                return xb * fastExp2 (-fastLog2 (1.0f + t) / nn);                  // xb / (1 + a^n)^(1/n)
            }
            case 1:     // tube-ish: asymmetric knees, plenty of even harmonics
            {
                const float v = x + bias * 0.5f;
                const float k = 1.0f + 1.5f * ch;
                return v >= 0.0f ? fastTanh (v) : fastTanh (v * k) / k;
            }
            case 2:     // sine wavefolder
            {
                const float g = 1.0f + ch * 3.0f;
                return std::sin (1.5707963f * (x + bias * 0.4f) * g) / std::sqrt (g) * 1.0f;
            }
            default:    // fuzz: exponential, strongly asymmetric, starved at low levels
            {
                const float v = x + bias * 0.5f;
                const float s = 1.0f - 0.45f * ch;
                const float y = v >= 0.0f ? 1.0f - fastExp (-v) : -(1.0f - fastExp (v * s)) * (1.0f / s) * 0.7f;
                return y * 1.2f;
            }
        }
    }

    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p)
    {
        mode = std::max (0, std::min (3, mode));
        const float drive = std::pow (10.0f, std::max (0.0f, std::min (48.0f, p[0])) / 20.0f);
        const float ch = std::max (0.0f, std::min (1.0f, p[1]));
        const float bias = std::max (-1.0f, std::min (1.0f, p[2]));
        const float cLow = coefLP (p[3], sr);
        const float outG = std::pow (10.0f, std::max (-24.0f, std::min (12.0f, p[5])) / 20.0f);
        const int os = std::max (0, std::min (2, iround (p[6])));
        const float dcCoef = coefLP (8.0f, sr);
        if (mode == 0 && (tabCh != ch || tabBias != bias))
            buildTable (ch, bias);
        auto sh = [&] (float v)
        {
            if (mode != 0)
                return shaper (v, mode, ch, bias);
            float u = (v + kTabRange) * (((float) kTabN - 1.0f) / (2.0f * kTabRange));
            u = std::max (0.0f, std::min ((float) kTabN - 1.001f, u));
            const int i = (int) u;
            const float f = u - (float) i;
            return tab[i] + (tab[i + 1] - tab[i]) * f;
        };
        const float* in[2] = { inL, inR };
        float* out[2] = { wetL, wetR };
        for (int c = 0; c < 2; ++c)
        {
            tone[c].setup (std::min (p[4], (float) (0.45 * sr)), 0.6f, sr);
            tone2[c].setup (std::min (p[4], (float) (0.45 * sr)), 0.9f, sr);
        }
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < n; ++i)
            {
                float x = in[c][i];
                hp[c] += (x - hp[c]) * cLow;                 // low cut before the clipper keeps the low end tight
                x = (x - hp[c]) * drive;
                float y;
                if (os == 0)
                    y = sh (x);
                else if (os == 1)
                {
                    float a, b;
                    s1[c].up (x, a, b);
                    y = s1[c].down (sh (a), sh (b));
                }
                else
                {
                    float a, b;
                    s1[c].up (x, a, b);
                    float a0, a1, b0, b1;
                    s2[c].up (a, a0, a1);
                    s2[c].up (b, b0, b1);
                    const float ya = s2[c].down (sh (a0), sh (a1));
                    const float yb = s2[c].down (sh (b0), sh (b1));
                    y = s1[c].down (ya, yb);
                }
                float l1, h1, l2, h2;
                tone[c].run (y, l1, h1);
                tone2[c].run (l1, l2, h2);
                y = l2;
                dc[c] += (y - dc[c]) * dcCoef;               // remove the DC that asymmetric shapes create
                out[c][i] = (y - dc[c]) * outG;
            }
    }

private:
    // The soft/hard sigmoid is the most expensive shaper, so it is tabulated (rebuilt only when Character / Bias change).
    static constexpr int kTabN = 4097;
    static constexpr float kTabRange = 16.0f;
    std::vector<float> tab = std::vector<float> (kTabN, 0.0f);
    float tabCh = -1.0f, tabBias = -9.0f;
    void buildTable (float ch, float bias)
    {
        for (int i = 0; i < kTabN; ++i)
            tab[(size_t) i] = shaper (-kTabRange + 2.0f * kTabRange * (float) i / (float) (kTabN - 1), 0, ch, bias);
        tabCh = ch;
        tabBias = bias;
    }
    double sr = 48000.0;
    HalfBand s1[2], s2[2];
    Svf tone[2], tone2[2];
    float hp[2] {}, dc[2] {}, dcIn[2] {};
};

// ---------------------------------------------------------------- lo-fi

// Modes: 0 digital (clean hiss), 1 tape (pink hiss, saturation, dropouts), 2 radio (band-limited, static), 3 vinyl (crackle, rumble).
class LofiFx
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        line[0].init ((int) (0.05 * sr));
        line[1].init ((int) (0.05 * sr));
        reset();
    }
    void reset()
    {
        for (int c = 0; c < 2; ++c)
        {
            line[c].clear();
            aa1[c].reset(); aa2[c].reset();
            hold[c] = 0.0f; phase[c] = 1.0;
            lp1[c] = lp2[c] = hpS[c] = hpS2[c] = 0.0f;
            b0[c] = b1[c] = b2[c] = 0.0f;
            crk[c] = 0.0f; rum[c] = 0.0f; dropG[c] = 1.0f; dropT[c] = 0; dropDepth[c] = 0.0f;
            rng[c] = Rng();
            rng[c].s = 22222u + 7919u * (uint32_t) (c + 1);
        }
        wowPh = 0.0; fluPh = 0.0; modMix = 0.0f; fluR = fluT = 0.0f; fluCount = 0;
    }

    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p)
    {
        mode = std::max (0, std::min (3, mode));
        const float bits = std::max (2.0f, std::min (16.0f, p[0]));
        const float rate = std::max (500.0f, std::min (48000.0f, p[1]));
        const float alias = std::max (0.0f, std::min (1.0f, p[2]));
        const float drive = std::pow (10.0f, std::max (0.0f, std::min (30.0f, p[3])) / 20.0f);
        const float wow = std::max (0.0f, std::min (1.0f, p[4]));
        const double wowRate = std::max (0.05f, std::min (6.0f, p[5]));
        const float flutter = std::max (0.0f, std::min (1.0f, p[6]));
        const float noise = std::max (0.0f, std::min (1.0f, p[7]));
        float toneHz = p[8], lowHz = p[9];
        const float dropouts = std::max (0.0f, std::min (1.0f, p[10]));
        const float jitter = std::max (0.0f, std::min (1.0f, p[11]));
        if (mode == 2) { toneHz = std::min (toneHz, 3800.0f); lowHz = std::max (lowHz, 280.0f); }

        const bool srr = (double) rate < 0.98 * sr;
        const double inc = (double) rate / sr;
        const float step = 2.0f / (std::pow (2.0f, bits) - 1.0f);
        const float inv = 1.0f / step;
        const float cTone = coefLP (toneHz, sr);
        const float cLow = coefLP (lowHz, sr);
        const float cLow2 = coefLP (lowHz * 0.7f, sr);
        const bool toneOn = toneHz < 19900.0f;               // slider fully open = filter out of the path
        const float modTarget = (wow > 0.001f || flutter > 0.001f) ? 1.0f : 0.0f;
        const float modCoef = 1.0f - std::exp (-1.0f / (float) (0.03 * sr));
        const float tg = std::tanh (drive);
        const float noiseAmp = 0.12f * noise * noise;
        const float crackleRate = (2.0f + 45.0f * noise) / (float) sr;
        const float dropRate = (0.15f + 2.5f * dropouts) / (float) sr;
        const float* in[2] = { inL, inR };
        float* out[2] = { wetL, wetR };
        if (srr && alias < 0.999f)
            for (int c = 0; c < 2; ++c)
            {
                aa1[c].setup ((float) (0.42 * rate), 0.6f, sr);
                aa2[c].setup ((float) (0.42 * rate), 0.9f, sr);
            }

        for (int i = 0; i < n; ++i)
        {
            modMix += (modTarget - modMix) * modCoef;
            if (++fluCount >= (int) (sr / 24.0))
            {
                fluCount = 0;
                fluT = rng[0].next();
            }
            fluR += (fluT - fluR) * (1.0f - std::exp (-1.0f / (float) (0.02 * sr)));
            const float wowL = (float) std::sin (6.283185307179586 * wowPh);
            const float fluL = 0.6f * (float) std::sin (6.283185307179586 * fluPh) + 0.4f * fluR;
            for (int c = 0; c < 2; ++c)
            {
                float x = in[c][i];
                line[c].push (x);
                if (modMix > 0.0005f)
                {
                    const float phC = c == 0 ? 0.0f : 0.35f;
                    const float w = (float) std::sin (6.283185307179586 * (wowPh + (double) phC)) * 0.8f + 0.2f * wowL * (float) std::sin (0.7 * 6.2831853 * wowPh);
                    const float exc = 0.003f * wow * w + 0.0003f * flutter * (fluL + (c ? 0.3f : 0.0f));
                    const float d = (float) sr * (0.006f + exc);
                    const float del = line[c].tapFrac (std::max (3.0f, d));
                    x = x * (1.0f - modMix) + del * modMix;
                }
                // low cut
                hpS[c] += (x - hpS[c]) * cLow;
                hpS2[c] += (hpS[c] - hpS2[c]) * cLow2;
                x = x - hpS[c];
                (void) hpS2;
                // saturation (hard in radio mode)
                if (drive > 1.01f)
                {
                    if (mode == 2)
                    {
                        const float a = x * drive;
                        x = a / std::pow (1.0f + std::pow (std::fabs (a), 4.0f), 0.25f);
                    }
                    else
                    {
                        const float bias = mode == 1 ? 0.08f : 0.0f;
                        x = (std::tanh ((x + bias) * drive) - std::tanh (bias * drive)) / tg;
                    }
                }
                // sample-rate reduction with optional anti-alias filtering and clock jitter
                if (srr)
                {
                    float s = x;
                    if (alias < 0.999f)
                    {
                        float l1, h1, l2, h2;
                        aa1[c].run (x, l1, h1);
                        aa2[c].run (l1, l2, h2);
                        s = l2 + (x - l2) * alias;
                    }
                    phase[c] += inc * (1.0 + (double) jitter * 0.6 * (double) rng[c].next());
                    if (phase[c] >= 1.0)
                    {
                        phase[c] -= std::floor (phase[c]);
                        hold[c] = s;
                    }
                    x = hold[c];
                }
                // bit depth (mid-tread, continuous bit setting)
                if (bits < 15.99f)
                    x = std::floor (x * inv + 0.5f) * step;
                // tone (12 dB low-pass)
                if (toneOn)
                {
                    lp1[c] += (x - lp1[c]) * cTone;
                    lp2[c] += (lp1[c] - lp2[c]) * cTone;
                    x = lp2[c];
                }
                // dropouts
                if (dropouts > 0.001f || mode == 1)
                {
                    if (dropT[c] <= 0)
                    {
                        if (dropouts > 0.001f && (rng[c].next() * 0.5f + 0.5f) < dropRate)
                        {
                            dropT[c] = (int) (sr * (0.02 + 0.12 * (rng[c].next() * 0.5 + 0.5)));
                            dropDepth[c] = 0.25f + 0.7f * dropouts;
                        }
                    }
                    else
                        --dropT[c];
                    const float tgt = dropT[c] > 0 ? 1.0f - dropDepth[c] : 1.0f;
                    dropG[c] += (tgt - dropG[c]) * (tgt < dropG[c] ? 0.01f : 0.0008f);
                    x *= dropG[c];
                }
                // noise
                if (noise > 0.0005f)
                {
                    const float wn = rng[c].next();
                    float nz = 0.0f;
                    if (mode == 0)
                        nz = wn * noiseAmp * 0.5f;
                    else if (mode == 1)
                    {
                        b0[c] = 0.99765f * b0[c] + wn * 0.0990460f;
                        b1[c] = 0.96300f * b1[c] + wn * 0.2965164f;
                        b2[c] = 0.57000f * b2[c] + wn * 1.0526913f;
                        nz = (b0[c] + b1[c] + b2[c] + wn * 0.1848f) * 0.25f * noiseAmp;
                    }
                    else if (mode == 2)
                    {
                        nz = wn * noiseAmp * (0.6f + 0.4f * wowL);
                        if ((rng[c].next() * 0.5f + 0.5f) < 0.00004f * (1.0f + 6.0f * noise))
                            crk[c] = (rng[c].next()) * 0.6f * noise;
                        nz += crk[c];
                        crk[c] *= 0.97f;
                    }
                    else
                    {
                        const float u = rng[c].next() * 0.5f + 0.5f;
                        if (u < crackleRate)
                        {
                            const float a = rng[c].next();
                            crk[c] = a * std::fabs (a) * (0.25f + 0.75f * noise);
                        }
                        nz = crk[c];
                        crk[c] *= 0.86f;
                        rum[c] += (wn - rum[c]) * coefLP (45.0f, sr);
                        nz += rum[c] * noiseAmp * 14.0f + wn * noiseAmp * 0.25f;
                    }
                    x += nz;
                }
                out[c][i] = x;
            }
            wowPh += wowRate / sr;
            if (wowPh >= 1.0) wowPh -= 1.0;
            fluPh += 9.3 / sr;
            if (fluPh >= 1.0) fluPh -= 1.0;
        }
    }

private:
    double sr = 48000.0, wowPh = 0.0, fluPh = 0.0, phase[2] {};
    Line line[2];
    Svf aa1[2], aa2[2];
    Rng rng[2];
    float hold[2] {}, lp1[2] {}, lp2[2] {}, hpS[2] {}, hpS2[2] {}, b0[2] {}, b1[2] {}, b2[2] {};
    float crk[2] {}, rum[2] {}, dropG[2] { 1.0f, 1.0f }, dropDepth[2] {};
    int dropT[2] {};
    float modMix = 0.0f, fluR = 0.0f, fluT = 0.0f;
    int fluCount = 0;
};

// ---------------------------------------------------------------- tremolo / auto-pan / harmonic tremolo

// Modes: 0 amplitude tremolo, 1 auto-pan, 2 harmonic (low and high bands swing in opposite directions).
class TremoloFx
{
public:
    void prepare (double sampleRate) { sr = sampleRate; reset(); }
    void reset() { sm[0] = sm[1] = 0.0f; lo[0] = lo[1] = 0.0f; ph = 0.0; started = false; }

    static float shapeAt (double ph, int shape)       // returns -1..1
    {
        const float f = (float) (ph - std::floor (ph));
        switch (shape)
        {
            case 0:  return std::sin (6.2831853f * f);
            case 1:  return f < 0.5f ? 4.0f * f - 1.0f : 3.0f - 4.0f * f;
            case 2:  return f < 0.5f ? 1.0f : -1.0f;
            case 3:  return 2.0f * f - 1.0f;
            default: return 1.0f - 2.0f * f;
        }
    }

    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p,
                  double beat0, double bpm)
    {
        static const double beats[11] = { 0.0, 8.0, 4.0, 2.0, 1.0, 0.6666667, 0.5, 0.3333333, 0.25, 0.1666667, 0.125 };
        const int sy = std::max (0, std::min (10, iround (p[0])));
        const float depth = std::max (0.0f, std::min (1.0f, p[2]));
        const int shape = std::max (0, std::min (4, iround (p[3])));
        const float smooth = std::max (0.0f, std::min (1.0f, p[4]));
        const double stPh = (double) std::max (0.0f, std::min (1.0f, p[5])) * 0.5;
        const float cSplit = coefLP (p[6], sr);
        const double off = (double) std::max (0.0f, std::min (1.0f, p[7]));
        const double rateHz = std::max (0.05f, std::min (30.0f, p[1]));
        mode = std::max (0, std::min (2, mode));
        const float smC = 1.0f - std::exp (-1.0f / (float) ((0.0004 + 0.02 * smooth * smooth) * sr));   // edge softening, 0.4 ms .. 20 ms
        const double bpmSec = bpm / 60.0;
        const double inc = sy > 0 ? bpmSec / beats[sy] / sr : rateHz / sr;
        if (sy == 0)
        {
            if (! started) { started = true; }
        }
        for (int i = 0; i < n; ++i)
        {
            double phase = sy > 0 ? (beat0 + (double) i * bpmSec / sr) / beats[sy] : ph;
            phase += off;
            const float m0 = shapeAt (phase, shape), m1 = shapeAt (phase + stPh, shape);
            sm[0] += (m0 - sm[0]) * smC;
            sm[1] += (m1 - sm[1]) * smC;
            const float a = sm[0], b = mode == 1 ? -sm[0] : sm[1];
            float l = inL[i], r = inR[i];
            if (mode == 0)
            {
                l *= 1.0f - depth * 0.5f * (1.0f - a);
                r *= 1.0f - depth * 0.5f * (1.0f - b);
            }
            else if (mode == 1)
            {
                const float pos = depth * a;                       // -1 left .. +1 right
                const float ang = (pos + 1.0f) * 0.78539816f;
                const float gl = std::cos (ang) * 1.41421356f, gr = std::sin (ang) * 1.41421356f;
                const float mono = 0.5f * (l + r), side = 0.5f * (l - r);
                l = mono * gl + side;
                r = mono * gr - side;
            }
            else
            {
                lo[0] += (l - lo[0]) * cSplit;
                lo[1] += (r - lo[1]) * cSplit;
                const float hiL = l - lo[0], hiR = r - lo[1];
                l = lo[0] * (1.0f - depth * 0.5f * (1.0f - a)) + hiL * (1.0f - depth * 0.5f * (1.0f + a));
                r = lo[1] * (1.0f - depth * 0.5f * (1.0f - b)) + hiR * (1.0f - depth * 0.5f * (1.0f + b));
            }
            wetL[i] = l;
            wetR[i] = r;
            if (sy == 0)
            {
                ph += inc;
                if (ph >= 1.0)
                    ph -= 1.0;
            }
        }
    }

private:
    double sr = 48000.0, ph = 0.0;
    float sm[2] {}, lo[2] {};
    bool started = false;
};

// ---------------------------------------------------------------- slicer / gater / stutter

// Modes: 0 gate, 1 stutter (each active step repeats its first slice), 2 reverse (each active step plays the previous step backwards).
class SlicerFx
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        hist[0].init ((int) (6.5 * sr));
        hist[1].init ((int) (6.5 * sr));
        rec[0].assign ((size_t) (3.3 * sr), 0.0f);
        rec[1].assign ((size_t) (3.3 * sr), 0.0f);
        reset();
    }
    void reset()
    {
        hist[0].clear(); hist[1].clear();
        std::fill (rec[0].begin(), rec[0].end(), 0.0f);
        std::fill (rec[1].begin(), rec[1].end(), 0.0f);
        g = 1.0f; lastStep = -1; stepActive = false; tCount = 0;
    }

    static unsigned patternMask (int i)
    {
        static const unsigned m[12] = { 0xFFFF, 0xAAAA, 0xDDDD, 0x9249, 0x5B5B, 0x2D4B, 0x1111, 0x5249, 0x0101, 0xFFFE, 0xB6D3, 0x6AC5 };
        return m[std::max (0, std::min (11, i))];
    }

    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p,
                  double beat0, double bpm)
    {
        static const double stepBeats[4] = { 1.0, 0.5, 0.25, 0.125 };
        static const int reps[6] = { 1, 2, 3, 4, 6, 8 };
        const unsigned mask = patternMask (iround (p[0]));
        const double sb = stepBeats[std::max (0, std::min (3, iround (p[1])))];
        const float gate = std::max (0.05f, std::min (1.0f, p[2]));
        const float smooth = std::max (0.2f, std::min (30.0f, p[3]));
        const float swing = std::max (0.0f, std::min (0.5f, p[4]));
        const float prob = std::max (0.0f, std::min (1.0f, p[5]));
        const int rep = reps[std::max (0, std::min (5, iround (p[6])))];
        const float depth = std::max (0.0f, std::min (1.0f, p[7]));
        mode = std::max (0, std::min (2, mode));
        const double bpmSec = bpm / 60.0;
        const double stepSamples = sb / bpmSec * sr;
        const int recLen = (int) rec[0].size();
        const float gC = 1.0f - std::exp (-1.0f / (float) (smooth * 0.001 * sr));
        const float* in[2] = { inL, inR };
        float* out[2] = { wetL, wetR };

        for (int i = 0; i < n; ++i)
        {
            const double pos = (beat0 + (double) i * bpmSec / sr) / sb;
            const double pair = pos / 2.0;
            const double pf = pair - std::floor (pair);
            const double bnd = (1.0 + (double) swing) / 2.0;
            const long long pidx = (long long) std::floor (pair);
            long long step;
            float f;
            if (pf < bnd) { step = pidx * 2; f = (float) (pf / bnd); }
            else          { step = pidx * 2 + 1; f = (float) ((pf - bnd) / (1.0 - bnd)); }
            if (step != lastStep)
            {
                lastStep = step;
                tCount = 0;
                unsigned h = (unsigned) (step * 2654435761ll) ^ 0x9e3779b9u;
                h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
                const float r = (float) (h & 0xFFFFFFu) / 16777216.0f;
                stepActive = ((mask >> (int) (((step % 16) + 16) % 16)) & 1u) != 0 && r < prob;
            }
            const int tIn = tCount;                                      // samples since the step began (counted, so no index is skipped)
            const double stepLenS = stepSamples;
            for (int c = 0; c < 2; ++c)
            {
                const float x = in[c][i];
                hist[c].push (x);
                float y = x;
                if (mode == 0)
                {
                    const float tg = (stepActive && f < gate) ? 1.0f : 1.0f - depth;
                    if (c == 0)
                        g += (tg - g) * gC;
                    y = x * g;
                }
                else if (mode == 1 && stepActive)
                {
                    const int sl = std::max (64, std::min (recLen - 1, (int) (stepLenS / rep)));
                    const int k = tIn / sl, t = tIn - k * sl;
                    if (k == 0)
                        rec[c][(size_t) std::min (t, recLen - 1)] = x;
                    else
                        y = rec[c][(size_t) std::min (t, recLen - 1)];
                    const int fade = std::min (sl / 4, (int) (0.002 * sr));
                    if (k > 0 && fade > 0)
                    {
                        if (t < fade) y = y * ((float) t / fade) + x * 0.0f;        // fade each repeat in
                        else if (t > sl - fade) y *= (float) (sl - t) / fade;
                    }
                }
                else if (mode == 2)
                {
                    const float tg = stepActive ? 1.0f : 0.0f;
                    if (c == 0)
                        g += (tg - g) * gC;
                    const int d = std::min (2 * tIn + 1, (int) hist[c].mask - 4);
                    const float rv = hist[c].tap (std::max (1, d));
                    y = x * (1.0f - g) + rv * g;
                }
                out[c][i] = y;
            }
            ++tCount;
        }
    }

private:
    int tCount = 0;
    double sr = 48000.0;
    Line hist[2];
    std::vector<float> rec[2];
    float g = 1.0f;
    long long lastStep = -1;
    bool stepActive = false;
};

// ---------------------------------------------------------------- granular (Clouds / Microcosm lineage)

// Modes:
//   0 Cloud  - Clouds-style granular cloud over an 8 s live buffer (position, size, density, texture, pitch, freeze).
//   1 Glitch - Microcosm-style tempo-synced slice repeater: each step may fire a slice (looped 1-8 times) taken from the buffer,
//              optionally reversed / pitched onto a scale.
//   2 Looper - Microcosm-style micro-loop: every step the last slice is captured and looped (optionally reversed, pitched, shortened).
// All modes can add a built-in reverb ("Space"), a feedback path and a tone filter.
class GranularFx
{
public:
    static constexpr int kGrains = 64;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        buf[0].init ((int) (8.2 * sr));
        buf[1].init ((int) (8.2 * sr));
        lb[0].assign ((size_t) (4.2 * sr), 0.0f);
        lb[1].assign ((size_t) (4.2 * sr), 0.0f);
        rv.prepare (sr);
        tmpIn[0].assign (512, 0.0f); tmpIn[1].assign (512, 0.0f);
        tmpOut[0].assign (512, 0.0f); tmpOut[1].assign (512, 0.0f);
        shapeBuilt = -1.0f;
        reset();
    }
    void reset()
    {
        buf[0].clear(); buf[1].clear();
        std::fill (lb[0].begin(), lb[0].end(), 0.0f);
        std::fill (lb[1].begin(), lb[1].end(), 0.0f);
        for (auto& g : gr) g.on = false;
        rng = Rng();
        timer = 0.0;
        fbS[0] = fbS[1] = lp[0] = lp[1] = lp2[0] = lp2[1] = 0.0f;
        hpx[0] = hpx[1] = 0.0f;
        lastStep = -1; stepCount = 0; loopLen = 0; loopPos = 0.0; loopInc = 1.0; loopRev = false; loopOn = false;
        rv.reset();
    }

    // quantise a pitch offset to a scale (0 off, 1 octaves, 2 fifths, 3 major, 4 minor, 5 pentatonic)
    static float snapPitch (float semis, int snap)
    {
        if (snap <= 0)
            return semis;
        static const int sets[5][8] = { { 0, -1, -1, -1, -1, -1, -1, -1 }, { 0, 7, -1, -1, -1, -1, -1, -1 },
                                        { 0, 2, 4, 5, 7, 9, 11, -1 },     { 0, 2, 3, 5, 7, 8, 10, -1 },
                                        { 0, 2, 4, 7, 9, -1, -1, -1 } };
        const int* s = sets[std::min (4, snap - 1)];
        float best = semis, bd = 1.0e9f;
        const int oct = (int) std::floor (semis / 12.0f);
        for (int o = oct - 1; o <= oct + 1; ++o)
            for (int k = 0; k < 8 && s[k] >= 0; ++k)
            {
                const float c = (float) (o * 12 + s[k]);
                if (std::fabs (c - semis) < bd) { bd = std::fabs (c - semis); best = c; }
            }
        return best;
    }

    void process (const float* inL, const float* inR, float* wetL, float* wetR, int n, int mode, const float* p,
                  double beat0, double bpm)
    {
        mode = std::max (0, std::min (2, mode));
        const double sizeN = (double) std::max (10.0f, std::min (800.0f, p[0])) * 0.001 * sr;
        const float dens = std::max (0.0f, std::min (1.0f, p[1]));
        const double bufS = (double) std::max (0.25f, std::min (8.0f, p[11]));
        const double bufN = bufS * sr;
        const double posN = (double) std::max (0.0f, std::min (1.0f, p[2])) * bufN;
        const float spray = std::max (0.0f, std::min (1.0f, p[3]));
        const float pitch = std::max (-24.0f, std::min (24.0f, p[4]));
        const float pSpray = std::max (0.0f, std::min (12.0f, p[5]));
        const float shape = std::max (0.0f, std::min (1.0f, p[6]));
        const float revProb = std::max (0.0f, std::min (1.0f, p[7]));
        const float spread = std::max (0.0f, std::min (1.0f, p[8]));
        const float fb = std::max (0.0f, std::min (0.9f, p[9]));
        const bool freeze = p[10] > 0.5f;
        const float cTone = coefLP (p[12], sr);
        const float space = std::max (0.0f, std::min (1.0f, p[13]));
        const int snap = std::max (0, std::min (5, iround (p[14])));
        static const double stepB[5] = { 0.25, 0.5, 1.0, 2.0, 4.0 };
        const double stepBeats = stepB[std::max (0, std::min (4, iround (p[15])))];
        const double maxD = std::min (bufN, (double) buf[0].mask - 16.0);
        const double bpmSec = bpm / 60.0;
        const double stepSamples = stepBeats / bpmSec * sr;
        buildWindow (shape);

        // Cloud: density 0..1 -> 0.7 .. 90 grains per second; above 0.5 the timing becomes increasingly random (Clouds' "density" behaviour)
        const double rate = 0.7 * std::pow (130.0, (double) dens);
        const double period = sr / rate;
        const double jit = dens < 0.5f ? 0.1 : 0.1 + 1.6 * (double) (dens - 0.5f);
        const double overlap = rate * sizeN / sr;
        const float gNorm = std::pow (std::max (1.0f, (float) overlap * 0.75f), -0.7f);
        const float hpC = coefLP (20.0f, sr);
        const bool haveBeat = bpm > 1.0;

        float* gL = tmpIn[0].data();
        float* gR = tmpIn[1].data();
        for (int i0 = 0; i0 < n; i0 += 512)
        {
            const int m = std::min (512, n - i0);
            for (int i = 0; i < m; ++i)
            {
                const int ii = i0 + i;
                // ---------------- scheduling
                if (mode == 0)
                {
                    timer -= 1.0;
                    if (timer <= 0.0)
                    {
                        timer += period * (1.0 - 0.5 * jit + jit * (double) (rng.next() * 0.5f + 0.5f));
                        spawn (posN, spray, bufN, maxD, sizeN, pitch, pSpray, snap, revProb, spread, 1, false);
                    }
                }
                else if (haveBeat)
                {
                    const double beat = beat0 + (double) ii * bpmSec / sr;
                    const long long step = (long long) std::floor (beat / stepBeats);
                    if (step != lastStep)
                    {
                        lastStep = step;
                        if (mode == 1)
                        {
                            if ((rng.next() * 0.5f + 0.5f) < 0.3f + 0.7f * dens)
                            {
                                const int reps = 1 << (int) ((rng.next() * 0.5f + 0.5f) * (1.0f + 3.0f * dens) * 0.999f);   // 1,2,4,8 - busier when dense
                                const double len = std::max (96.0, stepSamples / (double) reps);
                                spawn (posN, spray, bufN, maxD, len, pitch, pSpray, snap, revProb, spread, reps, true);
                            }
                        }
                        else
                        {
                            // density sets how often the loop is refreshed: every 8 steps (0) .. every step (1)
                            const int every = std::max (1, iround (std::pow (8.0, 1.0 - (double) dens)));
                            if (++stepCount >= every || ! loopOn)
                            {
                                stepCount = 0;
                                captureLoop (posN, stepSamples, spray, pitch, pSpray, snap, revProb, freeze, maxD);
                            }
                        }
                    }
                }
                // ---------------- grains
                float oL = 0.0f, oR = 0.0f;
                for (auto& g : gr)
                {
                    if (! g.on)
                        continue;
                    float t = (float) (g.age / g.len);
                    if (t >= 1.0f)
                    {
                        if (g.loops > 1) { --g.loops; g.age = 0.0; g.d = g.d0; t = 0.0f; }
                        else { g.on = false; continue; }
                    }
                    if (g.d < 3.0 || g.d > maxD) { g.on = false; continue; }
                    float w;
                    if (g.sharp)
                    {
                        const float fade = (float) std::min (0.5, 0.003 * sr / g.len);
                        w = std::min (1.0f, std::min (t, 1.0f - t) / std::max (fade, 1.0e-4f));
                    }
                    else
                    {
                        const float wf = t * (float) (kWin - 1);
                        const int wi = (int) wf;
                        w = win[wi] + (win[std::min (wi + 1, kWin - 1)] - win[wi]) * (wf - (float) wi);
                    }
                    const float d = (float) g.d;
                    oL += buf[0].tapFrac (std::max (3.0f, d)) * w * g.gl;
                    oR += buf[1].tapFrac (std::max (3.0f, d)) * w * g.gr;
                    g.d += g.dd + (freeze ? -1.0 : 0.0);
                    g.age += 1.0;
                }
                const float gn = mode == 0 ? gNorm : 0.8f;
                oL *= gn;
                oR *= gn;
                // ---------------- micro-loop playback
                if (mode == 2 && loopOn && loopLen > 8)
                {
                    const int L = loopLen;
                    double ps = loopPos;
                    const int i0i = (int) ps;
                    const float fr = (float) (ps - (double) i0i);
                    auto at = [&] (int c, int k) { return lb[c][(size_t) (((k % L) + L) % L)]; };
                    float s2[2];
                    for (int c = 0; c < 2; ++c)
                    {
                        const float y0 = at (c, i0i - 1), y1 = at (c, i0i), y2 = at (c, i0i + 1), y3 = at (c, i0i + 2);
                        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                        s2[c] = ((c3 * fr + c2) * fr + c1) * fr + y1;
                    }
                    const float tt = (float) (ps / (double) L);
                    const float fade = (float) std::min (0.5, std::max (0.002 * sr, sizeN * 0.1) / (double) L);
                    const float wl = std::min (1.0f, std::min (tt, 1.0f - tt) / std::max (fade, 1.0e-4f));
                    const float pan = 0.0f;
                    oL += s2[0] * wl * (1.0f - pan);
                    oR += s2[1] * wl * (1.0f + pan);
                    loopPos += loopRev ? -loopInc : loopInc;
                    if (loopPos >= (double) L) loopPos -= (double) L;
                    if (loopPos < 0.0) loopPos += (double) L;
                }
                // ---------------- write the buffer (live input plus feedback)
                if (! freeze)
                {
                    buf[0].push (inL[ii] + softClip (fb * fbS[0]));
                    buf[1].push (inR[ii] + softClip (fb * fbS[1]));
                }
                gL[i] = oL;
                gR[i] = oR;
                fbS[0] = oL;
                fbS[1] = oR;
            }
            // ---------------- built-in reverb, then tone and DC removal
            if (space > 0.001f)
            {
                float rp[16];
                for (int k = 0; k < def (Reverb).numParams; ++k)
                    rp[k] = def (Reverb).p[k].def;
                rp[1] = 3.2f;                  // decay
                rp[4] = 5500.0f;               // damping
                rv.process (gL, gR, tmpOut[0].data(), tmpOut[1].data(), m, 1, rp);
            }
            for (int i = 0; i < m; ++i)
            {
                float yl = gL[i], yr = gR[i];
                if (space > 0.001f)
                {
                    yl += space * 1.3f * tmpOut[0][(size_t) i];
                    yr += space * 1.3f * tmpOut[1][(size_t) i];
                }
                lp[0] += (yl - lp[0]) * cTone; lp2[0] += (lp[0] - lp2[0]) * cTone;
                lp[1] += (yr - lp[1]) * cTone; lp2[1] += (lp[1] - lp2[1]) * cTone;
                hpx[0] += (lp2[0] - hpx[0]) * hpC; hpx[1] += (lp2[1] - hpx[1]) * hpC;
                wetL[i0 + i] = lp2[0] - hpx[0];
                wetR[i0 + i] = lp2[1] - hpx[1];
            }
        }
    }

private:
    static constexpr int kWin = 1024;
    struct Grain { bool on = false, sharp = false; double d = 0, d0 = 0, dd = 1, age = 0, len = 1; int loops = 1; float gl = 1, gr = 1; };

    void buildWindow (float s)
    {
        if (std::fabs (s - shapeBuilt) < 0.002f)
            return;
        shapeBuilt = s;
        for (int i = 0; i < kWin; ++i)
        {
            const float t = (float) i / (kWin - 1);
            const float hann = 0.5f - 0.5f * std::cos (2.0f * kPi * t);
            if (s < 0.5f)
            {
                const float gauss = std::exp (-0.5f * std::pow ((t - 0.5f) / 0.14f, 2.0f));
                win[i] = gauss + (hann - gauss) * (s * 2.0f);
            }
            else
            {
                const float a = 1.0f - (s - 0.5f) * 2.0f * 0.96f;       // tukey fade fraction 1 .. 0.04
                const float e = a * 0.5f;
                win[i] = t < e ? 0.5f - 0.5f * std::cos (kPi * t / e) : t > 1.0f - e ? 0.5f - 0.5f * std::cos (kPi * (1.0f - t) / e) : 1.0f;
            }
        }
    }

    void spawn (double posN, float spray, double bufN, double maxD, double len, float pitch, float pSpray, int snap,
                float revProb, float spread, int loops, bool sharp)
    {
        Grain* g = nullptr;
        for (auto& c : gr) if (! c.on) { g = &c; break; }
        if (g == nullptr)
            return;
        double d0 = std::max (posN, 64.0) + (double) spray * (double) (rng.next() * 0.5f + 0.5f) * 0.5 * bufN;
        const bool rv = (rng.next() * 0.5f + 0.5f) < revProb;
        float semis = pitch + (pSpray > 0.0f ? snapPitch (pSpray * rng.next(), snap) : 0.0f);
        if (pSpray <= 0.0f && snap > 0)
            semis = snapPitch (pitch, snap);
        const double inc = std::pow (2.0, (double) semis / 12.0);
        len = std::max (64.0, len);
        const double travel = rv ? len * (1.0 + inc) : len * (1.0 - inc);
        if (! rv && travel < 0.0)
            d0 = std::max (d0, -travel + 16.0);
        d0 = std::max (16.0, std::min (d0, maxD - std::max (0.0, travel) - 16.0));
        g->on = true;
        g->sharp = sharp;
        g->d = g->d0 = d0;
        g->dd = rv ? 1.0 + inc : 1.0 - inc;
        g->age = 0.0;
        g->len = len;
        g->loops = loops;
        const float pan = spread * rng.next();
        g->gl = std::min (1.0f, 1.0f - pan);
        g->gr = std::min (1.0f, 1.0f + pan);
    }

    void captureLoop (double posN, double stepSamples, float spray, float pitch, float pSpray, int snap, float revProb, bool hold, double maxD)
    {
        if (hold && loopOn)
            return;
        double L = stepSamples;
        const float r = rng.next() * 0.5f + 0.5f;
        if (r < spray * 0.7f)                       // spray shortens the loop to 1/2 or 1/4 of the step (micro-loops)
            L *= ((rng.next() * 0.5f + 0.5f) < 0.5f ? 0.5 : 0.25);
        L = std::min (L, (double) lb[0].size() - 8.0);
        const int Li = std::max (64, (int) L);
        const double off = std::max (0.0, std::min (posN, maxD - (double) Li - 16.0));       // position shifts the captured window back in time
        for (int j = 0; j < Li; ++j)
        {
            const float dd = (float) (off + (double) (Li - j));
            lb[0][(size_t) j] = buf[0].tapFrac (std::max (3.0f, dd));
            lb[1][(size_t) j] = buf[1].tapFrac (std::max (3.0f, dd));
        }
        loopLen = Li;
        loopPos = 0.0;
        const float semis = pitch + (pSpray > 0.0f ? snapPitch (pSpray * rng.next(), snap) : 0.0f);
        loopInc = std::pow (2.0, (double) (pSpray <= 0.0f && snap > 0 ? snapPitch (pitch, snap) : semis) / 12.0);
        loopRev = (rng.next() * 0.5f + 0.5f) < revProb;
        if (loopRev) loopPos = (double) Li - 1.0;
        loopOn = true;
    }

    double sr = 48000.0, timer = 0.0, loopPos = 0.0, loopInc = 1.0;
    long long lastStep = -1;
    int loopLen = 0, stepCount = 0;
    bool loopRev = false, loopOn = false;
    float shapeBuilt = -1.0f;
    Line buf[2];
    std::vector<float> lb[2], tmpIn[2], tmpOut[2];
    Grain gr[kGrains];
    float win[kWin] {};
    float fbS[2] {}, lp[2] {}, lp2[2] {}, hpx[2] {};
    ReverbFx rv;
    Rng rng;
};

// ---------------------------------------------------------------- master section: EQ, compressor, limiter

constexpr int kMasterParams = 25;

enum MasterIdx
{
    mEqOn = 0, mHpf, mLsF, mLsG, mB1F, mB1G, mB1Q, mB2F, mB2G, mB2Q, mHsF, mHsG,
    mCOn, mCThr, mCRatio, mCAtk, mCRel, mCKnee, mCMakeup, mCMix, mCScHp,
    mLOn, mLCeil, mLRel, mLGain
};

inline const ParamDef* masterDefs()
{
    static const ParamDef d[kMasterParams] = {
        { "eqon",  "EQ",              0.0f,   1.0f,   1.0f,   false, "",   "Off|On" },
        { "hpf",   "Low cut",         20.0f,  400.0f, 20.0f,  true,  "Hz", nullptr },
        { "lsf",   "Low shelf freq",  40.0f,  400.0f, 100.0f, true,  "Hz", nullptr },
        { "lsg",   "Low shelf gain", -12.0f,  12.0f,  0.0f,   false, "dB", nullptr },
        { "b1f",   "Bell 1 freq",     100.0f, 2000.0f, 400.0f, true, "Hz", nullptr },
        { "b1g",   "Bell 1 gain",    -12.0f,  12.0f,  0.0f,   false, "dB", nullptr },
        { "b1q",   "Bell 1 width (Q)", 0.3f,  4.0f,   1.0f,   true,  "",   nullptr },
        { "b2f",   "Bell 2 freq",     500.0f, 8000.0f, 2500.0f, true, "Hz", nullptr },
        { "b2g",   "Bell 2 gain",    -12.0f,  12.0f,  0.0f,   false, "dB", nullptr },
        { "b2q",   "Bell 2 width (Q)", 0.3f,  4.0f,   1.0f,   true,  "",   nullptr },
        { "hsf",   "High shelf freq", 2000.0f, 16000.0f, 8000.0f, true, "Hz", nullptr },
        { "hsg",   "High shelf gain", -12.0f, 12.0f,  0.0f,   false, "dB", nullptr },

        { "con",   "Compressor",      0.0f,   1.0f,   0.0f,   false, "",   "Off|On" },
        { "cthr",  "Threshold",      -40.0f,  0.0f,   -14.0f, false, "dB", nullptr },
        { "crat",  "Ratio",           1.0f,   20.0f,  3.0f,   true,  ":1", nullptr },
        { "catk",  "Attack",          0.1f,   100.0f, 10.0f,  true,  "ms", nullptr },
        { "crel",  "Release",         20.0f,  1000.0f, 150.0f, true, "ms", nullptr },
        { "cknee", "Knee",            0.0f,   12.0f,  6.0f,   false, "dB", nullptr },
        { "cmkp",  "Make-up",        -6.0f,   24.0f,  0.0f,   false, "dB", nullptr },
        { "cmix",  "Dry / wet",       0.0f,   1.0f,   1.0f,   false, "%",  nullptr },
        { "cschp", "Sidechain low cut", 20.0f, 500.0f, 90.0f, true,  "Hz", nullptr },

        { "lon",   "Limiter",         0.0f,   1.0f,   1.0f,   false, "",   "Off|On" },
        { "lceil", "Ceiling",        -12.0f,  0.0f,   -0.3f,  false, "dB", nullptr },
        { "lrel",  "Release",         10.0f,  500.0f, 80.0f,  true,  "ms", nullptr },
        { "lgain", "Input gain",      0.0f,   12.0f,  0.0f,   false, "dB", nullptr }
    };
    return d;
}

struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1[2] {}, z2[2] {};
    void reset() { z1[0] = z1[1] = z2[0] = z2[1] = 0.0f; }
    void set (double nb0, double nb1, double nb2, double na0, double na1, double na2)
    {
        b0 = (float) (nb0 / na0); b1 = (float) (nb1 / na0); b2 = (float) (nb2 / na0);
        a1 = (float) (na1 / na0); a2 = (float) (na2 / na0);
    }
    void peak (double f, double gDb, double q, double sr)
    {
        const double A = std::pow (10.0, gDb / 40.0), w = 2.0 * 3.14159265358979 * f / sr, al = std::sin (w) / (2.0 * q), c = std::cos (w);
        set (1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
    void lowShelf (double f, double gDb, double sr)
    {
        const double A = std::pow (10.0, gDb / 40.0), w = 2.0 * 3.14159265358979 * f / sr, c = std::cos (w), s = std::sin (w);
        const double al = s / 2.0 * std::sqrt (2.0), sq = 2.0 * std::sqrt (A) * al;
        set (A * ((A + 1) - (A - 1) * c + sq), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - sq),
             (A + 1) + (A - 1) * c + sq, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sq);
    }
    void highShelf (double f, double gDb, double sr)
    {
        const double A = std::pow (10.0, gDb / 40.0), w = 2.0 * 3.14159265358979 * f / sr, c = std::cos (w), s = std::sin (w);
        const double al = s / 2.0 * std::sqrt (2.0), sq = 2.0 * std::sqrt (A) * al;
        set (A * ((A + 1) + (A - 1) * c + sq), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sq),
             (A + 1) - (A - 1) * c + sq, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sq);
    }
    void highPass (double f, double sr)
    {
        const double w = 2.0 * 3.14159265358979 * f / sr, c = std::cos (w), al = std::sin (w) / (2.0 * 0.70710678);
        set ((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
    inline float run (int ch, float x)
    {
        const float y = b0 * x + z1[ch];
        z1[ch] = b1 * x - a1 * y + z2[ch];
        z2[ch] = b2 * x - a2 * y;
        return y;
    }
};

class MasterChain
{
public:
    static constexpr int kLook = 288;          // limiter look-ahead (6 ms at 48 kHz); also the reported latency

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        look = std::max (16, std::min (kLook, iround (0.006 * sr)));
        reset();
    }
    int latency() const { return look; }
    void reset()
    {
        for (auto& b : eq) b.reset();
        scHp[0].reset(); scHp[1].reset();
        for (int c = 0; c < 2; ++c) std::fill (std::begin (dl[c]), std::end (dl[c]), 0.0f);
        std::fill (std::begin (req), std::end (req), 1.0f);
        std::fill (std::begin (mn), std::end (mn), 1.0f);
        std::fill (std::begin (rel), std::end (rel), 1.0f);
        wp = 0; dqHead = dqTail = 0; tNow = 0; relG = 1.0f; boxSum = (double) look; grS = 0.0f; haveCoef = false;
        for (auto& q : last) q = -1.0e9f;
    }

    // p = kMasterParams values in real units. grComp / grLim return the largest gain reduction in the block (dB, <= 0).
    void process (float* L, float* R, int n, const float* p, float& grComp, float& grLim)
    {
        float* ch[2] = { L, R };
        bool changed = ! haveCoef;
        for (int k = 0; k < kMasterParams; ++k)
            if (p[k] != last[k]) { changed = true; last[k] = p[k]; }
        if (changed)
        {
            haveCoef = true;
            eq[0].highPass (std::min ((double) p[mHpf], 0.45 * sr), sr);
            eq[1].lowShelf (p[mLsF], p[mLsG], sr);
            eq[2].peak (std::min ((double) p[mB1F], 0.45 * sr), p[mB1G], p[mB1Q], sr);
            eq[3].peak (std::min ((double) p[mB2F], 0.45 * sr), p[mB2G], p[mB2Q], sr);
            eq[4].highShelf (std::min ((double) p[mHsF], 0.45 * sr), p[mHsG], sr);
            scHp[0].highPass (std::min ((double) p[mCScHp], 0.45 * sr), sr);
            scHp[1] = scHp[0];
        }
        const bool eqOn = p[mEqOn] > 0.5f, cOn = p[mCOn] > 0.5f, lOn = p[mLOn] > 0.5f;
        const bool hpfOn = p[mHpf] > 20.5f;
        const float thr = p[mCThr], ratio = p[mCRatio], knee = std::max (0.01f, p[mCKnee]);
        const float aC = std::exp (-1.0f / (float) (std::max (0.1f, p[mCAtk]) * 0.001 * sr));
        const float rC = std::exp (-1.0f / (float) (std::max (5.0f, p[mCRel]) * 0.001 * sr));
        const float mk = std::pow (10.0f, p[mCMakeup] / 20.0f), mix = p[mCMix];
        const float ceil = std::pow (10.0f, p[mLCeil] / 20.0f);
        const float inG = std::pow (10.0f, p[mLGain] / 20.0f);
        const float relC = 1.0f - std::exp (-1.0f / (float) (std::max (5.0f, p[mLRel]) * 0.001 * sr));
        float minC = 0.0f, minL = 1.0f;

        for (int i = 0; i < n; ++i)
        {
            float x[2] = { L[i], R[i] };
            if (eqOn)
                for (int c = 0; c < 2; ++c)
                {
                    float v = x[c];
                    if (hpfOn) v = eq[0].run (c, v);
                    v = eq[1].run (c, v);
                    v = eq[2].run (c, v);
                    v = eq[3].run (c, v);
                    v = eq[4].run (c, v);
                    x[c] = v;
                }
            if (cOn)
            {
                const float s0 = scHp[0].run (0, x[0]), s1 = scHp[1].run (1, x[1]);
                const float lvl = 20.0f * std::log10 (std::max (1.0e-6f, std::max (std::fabs (s0), std::fabs (s1))));
                const float over = lvl - thr;
                float gr;
                if (2.0f * over < -knee)      gr = 0.0f;
                else if (2.0f * std::fabs (over) <= knee)
                {
                    const float t = over + knee * 0.5f;
                    gr = (1.0f / ratio - 1.0f) * t * t / (2.0f * knee);
                }
                else                          gr = (1.0f / ratio - 1.0f) * over;
                grS = gr < grS ? aC * grS + (1.0f - aC) * gr : rC * grS + (1.0f - rC) * gr;
                minC = std::min (minC, grS);
                const float g = std::pow (10.0f, grS / 20.0f) * mk;
                for (int c = 0; c < 2; ++c)
                    x[c] = x[c] * (1.0f - mix) + x[c] * g * mix;
            }
            else
                grS = 0.0f;
            // limiter: audio is always delayed by `look` so the latency never changes
            const float pk = std::max (std::fabs (x[0]), std::fabs (x[1])) * (lOn ? inG : 1.0f);
            const float need = lOn && pk > ceil ? ceil / pk : 1.0f;
            req[wp] = need;
            // sliding minimum over the look-ahead window (monotonic wedge)
            while (dqHead != dqTail && req[dq[(dqTail - 1) & (kBuf - 1)] & (kBuf - 1)] >= need)
                --dqTail;
            dq[dqTail & (kBuf - 1)] = tNow;
            ++dqTail;
            while (dq[dqHead & (kBuf - 1)] < tNow - look)
                ++dqHead;
            const float m = req[dq[dqHead & (kBuf - 1)] & (kBuf - 1)];
            ++tNow;
            relG = std::min (m, relG + (1.0f - relG) * relC);
            const float old = rel[(wp - look + kBuf) & (kBuf - 1)];
            rel[wp] = relG;
            boxSum += (double) relG - (double) old;
            const float gLim = (float) (boxSum / (double) look);
            for (int c = 0; c < 2; ++c)
            {
                dl[c][wp] = x[c] * (lOn ? inG : 1.0f);
                const float d = dl[c][(wp - look + kBuf) & (kBuf - 1)];
                float y = d * (lOn ? gLim : 1.0f);
                if (lOn)
                    y = std::max (-ceil, std::min (ceil, y));
                ch[c][i] = y;
            }
            minL = std::min (minL, gLim);
            wp = (wp + 1) & (kBuf - 1);
        }
        grComp = minC;
        grLim = lOn ? 20.0f * std::log10 (std::max (1.0e-4f, minL)) : 0.0f;
    }

private:
    static constexpr int kBuf = 512;
    double sr = 48000.0, boxSum = 0.0;
    int look = kLook, wp = 0;
    bool haveCoef = false;
    Biquad eq[5], scHp[2];
    float dl[2][kBuf] {}, req[kBuf] {}, mn[kBuf] {}, rel[kBuf] {};
    float relG = 1.0f, grS = 0.0f;
    long long dq[kBuf] {}, dqHead = 0, dqTail = 0, tNow = 0;
    float last[kMasterParams] {};
};

struct Instance
{
    DelayFx delay;
    ReverbFx reverb;
    ChorusFx chorus;
    DistortFx dist;
    LofiFx lofi;
    TremoloFx trem;
    SlicerFx slicer;
    GranularFx gran;
    void prepare (double sr) { delay.prepare (sr); reverb.prepare (sr); chorus.prepare (sr); dist.prepare (sr); lofi.prepare (sr);
                               trem.prepare (sr); slicer.prepare (sr); gran.prepare (sr); }
    void reset() { delay.reset(); reverb.reset(); chorus.reset(); dist.reset(); lofi.reset(); trem.reset(); slicer.reset(); gran.reset(); }
};

} // namespace fx
