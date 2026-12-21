// Vocal Front End (VST3): input gain -> lookahead limiter -> high-pass
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "public.sdk/source/vst/vsteditcontroller.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/base/ibstream.h"
#include "base/source/fstreamer.h"
#include <algorithm>
#include <cmath>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

enum ParamIds : ParamID { kGain = 0, kCeiling, kRelease, kHpf, kSlope, kBypass, kNumParams };

// normalized <-> plain
inline double gainDb(double n)    { return -12.0 + 24.0 * n; }
inline double ceilingDb(double n) { return -24.0 + 24.0 * n; }
inline double releaseMs(double n) { return 10.0 + 490.0 * n; }
inline double hpfHz(double n)     { return 20.0 + 280.0 * n; }

const double kDefaults[kNumParams] = {
    0.5,                      // gain 0 dB
    18.0 / 24.0,              // ceiling -6 dB
    (80.0 - 10.0) / 490.0,    // release 80 ms
    (80.0 - 20.0) / 280.0,    // hpf 80 Hz
    0.0,                      // 12 dB/oct
    0.0                       // bypass off
};

const FUID kProcessorUID(0x5A1D0C11, 0x7B3E4F20, 0x9C6A1D55, 0x0E2F7A81);
const FUID kControllerUID(0x5A1D0C12, 0x7B3E4F20, 0x9C6A1D55, 0x0E2F7A82);

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    void setHighpass(double f, double q, double fs) {
        double w = 2.0 * 3.14159265358979 * f / fs, c = std::cos(w), s = std::sin(w);
        double al = s / (2.0 * q), a0 = 1.0 + al;
        b0 = (1.0 + c) * 0.5 / a0; b1 = -(1.0 + c) / a0; b2 = b0;
        a1 = -2.0 * c / a0; a2 = (1.0 - al) / a0;
    }
    void reset() { x1 = x2 = y1 = y2 = 0; }
    inline double run(double x) {
        double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
};

// ------------------------------------------------------------------ processor
class VFEProcessor : public AudioEffect {
public:
    VFEProcessor() { setControllerClass(kControllerUID); for (int i = 0; i < kNumParams; i++) p[i] = kDefaults[i]; }
    static FUnknown* createInstance(void*) { return (IAudioProcessor*)new VFEProcessor(); }

    tresult PLUGIN_API initialize(FUnknown* ctx) SMTG_OVERRIDE {
        tresult r = AudioEffect::initialize(ctx);
        if (r != kResultOk) return r;
        addAudioInput(STR16("Stereo In"), SpeakerArr::kStereo);
        addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
        return kResultOk;
    }
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* in, int32 nIn, SpeakerArrangement* out, int32 nOut) SMTG_OVERRIDE {
        if (nIn == 1 && nOut == 1 && in[0] == SpeakerArr::kStereo && out[0] == SpeakerArr::kStereo)
            return AudioEffect::setBusArrangements(in, nIn, out, nOut);
        return kResultFalse;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 s) SMTG_OVERRIDE { return s == kSample32 ? kResultTrue : kResultFalse; }

    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) SMTG_OVERRIDE {
        sr = setup.sampleRate;
        N = std::max(2, std::min(1000, (int)std::floor(0.001 * sr)));
        D = N - 1;
        clearState();
        dirty = true;
        return AudioEffect::setupProcessing(setup);
    }
    tresult PLUGIN_API setActive(TBool state) SMTG_OVERRIDE {
        if (state) clearState();
        return AudioEffect::setActive(state);
    }
    uint32 PLUGIN_API getLatencySamples() SMTG_OVERRIDE { return (uint32)D; }

    tresult PLUGIN_API setState(IBStream* st) SMTG_OVERRIDE {
        IBStreamer s(st, kLittleEndian);
        for (int i = 0; i < kNumParams; i++) { double v; if (!s.readDouble(v)) return kResultFalse; p[i] = std::min(1.0, std::max(0.0, v)); }
        dirty = true;
        return kResultOk;
    }
    tresult PLUGIN_API getState(IBStream* st) SMTG_OVERRIDE {
        IBStreamer s(st, kLittleEndian);
        for (int i = 0; i < kNumParams; i++) s.writeDouble(p[i]);
        return kResultOk;
    }

    tresult PLUGIN_API process(ProcessData& data) SMTG_OVERRIDE {
        if (data.inputParameterChanges) {
            int32 n = data.inputParameterChanges->getParameterCount();
            for (int32 i = 0; i < n; i++) {
                IParamValueQueue* q = data.inputParameterChanges->getParameterData(i);
                if (!q) continue;
                int32 pts = q->getPointCount();
                if (pts <= 0) continue;
                int32 off; ParamValue v;
                if (q->getPoint(pts - 1, off, v) == kResultTrue && q->getParameterId() < kNumParams) {
                    p[q->getParameterId()] = v; dirty = true;
                }
            }
        }
        if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples == 0) return kResultOk;
        if (data.inputs[0].numChannels < 2 || data.outputs[0].numChannels < 2) return kResultOk;

        float** in = data.inputs[0].channelBuffers32;
        float** out = data.outputs[0].channelBuffers32;
        const int32 ns = data.numSamples;

        if (dirty) updateCoeffs();

        if (p[kBypass] > 0.5) {
            for (int c = 0; c < 2; c++) if (out[c] != in[c]) std::copy(in[c], in[c] + ns, out[c]);
            return kResultOk;
        }

        for (int32 i = 0; i < ns; i++) {
            double l = in[0][i] * ingain, r = in[1][i] * ingain;

            // ---- limiter (lookahead) ----
            bufl[wp] = (float)l; bufr[wp] = (float)r;
            double pk = std::max(std::fabs(l), std::fabs(r));
            gq[wp] = (float)(pk > ceil_lin ? ceil_lin / pk : 1.0);
            double mn = 1.0; int idx = wp;
            for (int k = 0; k < N; k++) { mn = std::min(mn, (double)gq[idx]); if (--idx < 0) idx += SIZE; }
            limg = mn < limg ? mn : mn + (limg - mn) * lrel;

            int oidx = wp - N; if (oidx < 0) oidx += SIZE;
            avsum += limg - av[oidx];
            av[wp] = (float)limg;
            double lgain = std::min(1.0, avsum / N);

            int ridx = wp - D; if (ridx < 0) ridx += SIZE;
            l = std::max(-ceil_lin, std::min(ceil_lin, bufl[ridx] * lgain));
            r = std::max(-ceil_lin, std::min(ceil_lin, bufr[ridx] * lgain));
            if (++wp >= SIZE) wp = 0;

            // ---- high-pass ----
            l = hp1[0].run(l); r = hp1[1].run(r);
            if (two) { l = hp2[0].run(l); r = hp2[1].run(r); }

            out[0][i] = (float)l; out[1][i] = (float)r;
        }
        return kResultOk;
    }

private:
    static constexpr int SIZE = 2048;
    double p[kNumParams];
    double sr = 48000.0;
    int N = 48, D = 47, wp = 0;
    bool dirty = true, two = false;
    double ingain = 1, ceil_lin = 0.5, lrel = 0.99, avsum = 0, limg = 1;
    float bufl[SIZE], bufr[SIZE], gq[SIZE], av[SIZE];
    Biquad hp1[2], hp2[2];

    void clearState() {
        std::fill(bufl, bufl + SIZE, 0.f); std::fill(bufr, bufr + SIZE, 0.f);
        std::fill(gq, gq + SIZE, 1.f);    std::fill(av, av + SIZE, 1.f);
        wp = 0; avsum = N; limg = 1;
        for (int c = 0; c < 2; c++) { hp1[c].reset(); hp2[c].reset(); }
    }
    void updateCoeffs() {
        ingain = std::pow(10.0, gainDb(p[kGain]) / 20.0);
        ceil_lin = std::pow(10.0, ceilingDb(p[kCeiling]) / 20.0);
        lrel = std::exp(-1.0 / (releaseMs(p[kRelease]) * 0.001 * sr));
        two = p[kSlope] > 0.5;
        double f = hpfHz(p[kHpf]), q1 = two ? 0.5412 : 0.7071;
        for (int c = 0; c < 2; c++) { hp1[c].setHighpass(f, q1, sr); hp2[c].setHighpass(f, 1.3066, sr); }
        dirty = false;
    }
};

// ------------------------------------------------------------------ controller
class VFEController : public EditController {
public:
    static FUnknown* createInstance(void*) { return (IEditController*)new VFEController(); }

    tresult PLUGIN_API initialize(FUnknown* ctx) SMTG_OVERRIDE {
        tresult r = EditController::initialize(ctx);
        if (r != kResultOk) return r;
        parameters.addParameter(new RangeParameter(STR16("Input Gain"), kGain, STR16("dB"), -12, 12, 0, 0, ParameterInfo::kCanAutomate));
        parameters.addParameter(new RangeParameter(STR16("Limiter Ceiling"), kCeiling, STR16("dB"), -24, 0, -6, 0, ParameterInfo::kCanAutomate));
        parameters.addParameter(new RangeParameter(STR16("Limiter Release"), kRelease, STR16("ms"), 10, 500, 80, 0, ParameterInfo::kCanAutomate));
        parameters.addParameter(new RangeParameter(STR16("High-Pass Freq"), kHpf, STR16("Hz"), 20, 300, 80, 0, ParameterInfo::kCanAutomate));
        auto* slope = new StringListParameter(STR16("High-Pass Slope"), kSlope);
        slope->appendString(STR16("12 dB/oct"));
        slope->appendString(STR16("24 dB/oct"));
        parameters.addParameter(slope);
        parameters.addParameter(STR16("Bypass"), nullptr, 1, 0, ParameterInfo::kCanAutomate | ParameterInfo::kIsBypass, kBypass);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentState(IBStream* st) SMTG_OVERRIDE {
        if (!st) return kResultFalse;
        IBStreamer s(st, kLittleEndian);
        for (int i = 0; i < kNumParams; i++) { double v; if (!s.readDouble(v)) return kResultFalse; setParamNormalized(i, v); }
        return kResultOk;
    }
};

} // namespace

BEGIN_FACTORY_DEF("Drippy Signal", "", "")
    DEF_CLASS2(INLINE_UID_FROM_FUID(kProcessorUID), PClassInfo::kManyInstances, kVstAudioEffectClass,
               "Vocal Front End", Vst::kDistributable, Vst::PlugType::kFx, "1.0.0", kVstVersionString,
               VFEProcessor::createInstance)
    DEF_CLASS2(INLINE_UID_FROM_FUID(kControllerUID), PClassInfo::kManyInstances, kVstComponentControllerClass,
               "Vocal Front End Controller", 0, "", "1.0.0", kVstVersionString,
               VFEController::createInstance)
END_FACTORY
