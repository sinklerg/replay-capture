#include <math.h>

// All levels are relative to full-scale PCM. State survives video frames and disk batches.
typedef struct {
    float hp, prev[2], lowCut[2], envelope, gate, gateGain;
    float compressor, duck, bed, limit, limitGain;
} Dynamics;

static float amplitude(UINT db) { return powf(10.0f, -(float)db/20.0f); }

static Dynamics dynamics(const Tuning *t) {
    return (Dynamics){
        .hp = t->highPass ? expf(-6.2831853f * t->highPass / 48000.0f) : 0,
        .gate = t->gateDb ? 32768 * amplitude(t->gateDb) : 0,
        .gateGain = t->gateDb ? 0.0f : 1.0f, .compressor = 1,
        .duck = amplitude(t->duckDb), .bed = 1,
        .limit = t->ceilingDb ? 32767 * amplitude(t->ceilingDb) : 0, .limitGain = 1
    };
}

static short clampPcm(float x) { return (short)max(-32768.0f, min(32767.0f, x)); }

static void renderAudio(Dynamics *d, const Tuning *t, const int *game, const int *mic,
                        short *out, int frames) {
    if (!t->mono && !t->highPass && !t->gateDb && !t->ratio && !t->duckDb && !t->ceilingDb) {
        for (int i = 0; i < frames * 2; ++i) {
            int sample = (game[i] + mic[i]) / 100;
            out[i] = (short)max(-32768, min(32767, sample));
        }
        return;
    }
    for (int i = 0; i < frames; ++i) {
        float v[2];
        for (int ch = 0; ch < 2; ++ch) {
            float x = mic[2*i+ch] * 0.01f;
            if (d->hp) {
                d->lowCut[ch] = d->hp * (d->lowCut[ch] + x - d->prev[ch]);
                d->prev[ch] = x;
                x = d->lowCut[ch];
            }
            v[ch] = x;
        }
        float level = max(fabsf(v[0]), fabsf(v[1]));
        d->envelope = max(level, d->envelope * 0.9998f);
        // Fast opening, gradual closing and recovery to avoid clicks.
        if (d->gate) d->gateGain += d->envelope >= d->gate ?
            (1-d->gateGain)*0.02f : -d->gateGain*0.00055f;
        if (t->ratio) {
            const float threshold = 4125.0f; // -18 dBFS
            float target = d->envelope > threshold ?
                powf(threshold / d->envelope, 1.0f - 1.0f/(float)t->ratio) : 1;
            d->compressor += (target - d->compressor) * (target < d->compressor ? 0.006f : 0.0002f);
        }
        if (t->duckDb) {
            float target = d->envelope >= max(d->gate, 825.0f) ? d->duck : 1;
            d->bed += (target - d->bed) * (target < d->bed ? 0.003f : 0.00012f);
        }
        for (int ch = 0; ch < 2; ++ch)
            v[ch] = game[2*i+ch]*0.01f*d->bed + v[ch]*d->gateGain*d->compressor;
        if (d->limit) {
            float peak = max(fabsf(v[0]), fabsf(v[1]));
            float target = peak > d->limit ? d->limit / peak : 1;
            d->limitGain = min(target, d->limitGain + 0.00025f * (1-d->limitGain));
        }
        if (t->mono) out[i] = clampPcm((v[0]+v[1])*0.5f*d->limitGain);
        else {
            out[2*i] = clampPcm(v[0]*d->limitGain);
            out[2*i+1] = clampPcm(v[1]*d->limitGain);
        }
    }
}
