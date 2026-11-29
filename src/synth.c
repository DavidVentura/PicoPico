#include <stdlib.h>
#include "synth.h"

// Waveforms, filters and effects follow zepto8 (https://github.com/samhocevar/zepto8, src/synth.cpp and
// src/pico8/sfx.cpp), in fixed point.

// vibrato is a 7.5Hz triangle; as a Q32 step per sample
#define VIBRATO_STEP 1460873u
// a semitone up is 1.059463 times the frequency; this is the 0.059463 in Q16
#define SEMITONE_Q16 3897
// the phaser's second triangle runs at 109/110 of the frequency
#define PHASER_PARTIAL_Q16 64940

static int32_t q16_abs(int32_t v) {
    return v < 0 ? -v : v;
}

// A triangle that rises for `a` of the cycle and falls for the rest, between -1 and 1.
static int32_t tilted_triangle(int32_t t, int32_t a, int32_t rise_q16, int32_t fall) {
    if (t < a) return (int32_t)(((int64_t)t * rise_q16) >> 16) - Q16_ONE;
    return (Q16_ONE - t) * fall - Q16_ONE;
}

// One sample of a waveform, in Q16, at the given phase. Noise moves the synth's noise state on.
static int32_t oscillator(Synth* s, Waveform waveform, uint32_t phase, uint32_t partial_phase)
{
    const int32_t t = (phase >> (PHASE_FRAC_BITS - 16)) & 0xFFFF;
    const bool buzz = s->filters.buzz;
    int32_t ret;

    // Multipliers were measured from PICO-8 WAV exports. Waveforms are
    // inferred from those exports by guessing what the original formulas
    // could be.
    switch (waveform)
    {
        case WAVE_TRIANGLE:
            ret = Q16_ONE - q16_abs(4 * t - 2 * Q16_ONE);
            if (buzz) {
                // seems to be averaged with a tilted saw
                const int32_t tilted = tilted_triangle(t, 57344, 149797, 16);
                ret = (ret * 3 + tilted) / 4;
            }
            return ret / 2;
        case WAVE_TILTED_SAW:
            ret = buzz ? tilted_triangle(t, 63898, 134433, 80) : tilted_triangle(t, 57344, 149797, 16);
            return ret / 2;
        case WAVE_SAW:
            ret = t < 32768 ? t : t - Q16_ONE;
            // slight offset looping on 2x period
            if (buzz) {
                const int32_t two_cycles = (phase >> (PHASE_FRAC_BITS - 16)) & 0x1FFFF;
                ret = (ret * 54395 >> 16) - (q16_abs(two_cycles - Q16_ONE) < 32768 ? 5571 : 0);
            }
            return (ret * 42795) >> 16;
        case WAVE_SQUARE:
            return t < (buzz ? 26214 : 32768) ? 16384 : -16384;
        case WAVE_PULSE:
            return t < (buzz ? 16712 : 20709) ? 16384 : -16384;
        case WAVE_ORGAN:
            ret = t < 32768 ? 3 * Q16_ONE - q16_abs(24 * t - 6 * Q16_ONE)
                            : Q16_ONE - q16_abs(16 * t - 12 * Q16_ONE);
            if (buzz) {
                // add a cut on the first of the two triangles
                if (t < 32768) ret = ret * 2 + 3 * Q16_ONE;
                ret = (t < 32768 && ret > -122880) ? ret / 5 - Q16_ONE : ret + Q16_ONE / 2;
            }
            return ret / 9;
        case WAVE_NOISE:
        {
            // white noise through a one-pole low-pass that opens up with the pitch, scale being 8.858923 times
            // the step in cycles (in Q12 here)
            const uint32_t scale = ((uint64_t)s->step * 2268) >> 20;
            const int32_t a = (scale << 16) / (4096 + scale);
            s->noise_lfsr ^= s->noise_lfsr << 13;
            s->noise_lfsr ^= s->noise_lfsr >> 17;
            s->noise_lfsr ^= s->noise_lfsr << 5;
            const int32_t white = (int32_t)(s->noise_lfsr >> 15) - Q16_ONE;
            s->noise_sample += (int32_t)(((int64_t)a * (white - s->noise_sample)) >> 16);
            // low notes lose the most to the filter, so they are made louder: 1.5 * (1 + (1 - key/63)^2)
            const int32_t below = 63 - s->key;
            const int32_t gain = 98304 + 98304 * below * below / 3969;
            ret = ((int64_t)s->noise_sample * gain) >> 16;
            // sound a bit like a saw tooth but not quite
            if (s->filters.noiz) ret = ((int64_t)ret * 2 * (t < 32768 ? t : t - Q16_ONE)) >> 16;
            return ret;
        }
        case WAVE_PHASER:
        {   // sum of two triangle waves with a slightly different frequency
            // the ratio between the frequency seems to be around 110 for c2
            // but it is 97 for c0 and 127 for c5, not sure how to adjust that
            const int32_t u = (partial_phase >> (PHASE_FRAC_BITS - 16)) & 0xFFFF;
            ret = 2 * Q16_ONE - q16_abs(8 * t - 4 * Q16_ONE);
            ret += Q16_ONE - q16_abs(4 * u - 2 * Q16_ONE);
            if (buzz) {
                // original triangle has freq 1, 3, 5, 7, 9 ...
                // add waves at 2, 6, 10, 14
                const int32_t twice = ((phase >> (PHASE_FRAC_BITS - 17)) + 32768) & 0xFFFF;
                ret += Q16_ONE / 4 - q16_abs(twice - Q16_ONE / 2);
                // add waves at 4, 12, 20, 28
                const int32_t four = (phase >> (PHASE_FRAC_BITS - 18)) & 0xFFFF;
                ret += Q16_ONE / 8 - q16_abs(four / 2 - Q16_ONE / 4);
            }
            return ret / 6;
        }
    }
    abort();
}

// Q16 frequency ratio of the second wave detuning adds
static uint32_t detune_factor(Waveform waveform, uint8_t detune) {
    switch (waveform) {
        // triangle detune adds a fourth or a fifth
        case WAVE_TRIANGLE: return detune == 1 ? 49152 : 98304;
        // slight offset, detune 2 at 2 octave above
        case WAVE_ORGAN: return detune == 1 ? 65865 : 263461;
        case WAVE_PHASER: return detune == 1 ? 64225 : 131731;
        // others are slight offset, detune 2 at 1 octave above
        default: return detune == 1 ? 65865 : 131731;
    }
}

// The synth's next sample, in Q16 within +-1; its oscillators move on by a sample.
static int32_t synth_sample(Synth* s) {
    int32_t wave = oscillator(s, s->waveform, s->phase, s->partial_phase);
    s->phase += s->step;
    s->partial_phase += ((uint64_t)s->step * PHASER_PARTIAL_Q16) >> 16;
    if (s->filters.detune != 0 && s->waveform != WAVE_NOISE) {
        // organ second wave seems to be simpler
        const Waveform second = s->filters.detune == 2 && s->waveform == WAVE_ORGAN ? WAVE_TRIANGLE : s->waveform;
        wave += oscillator(s, second, s->detune_phase, s->detune_partial_phase) / 2;
        const uint32_t detune_step = ((uint64_t)s->step * detune_factor(s->waveform, s->filters.detune)) >> 16;
        s->detune_phase += detune_step;
        s->detune_partial_phase += ((uint64_t)detune_step * PHASER_PARTIAL_Q16) >> 16;
    }
    const int32_t value = ((int64_t)wave * s->volume) >> 16;
    return value > Q16_ONE ? Q16_ONE : value < -Q16_ONE ? -Q16_ONE : value;
}

static uint32_t lerp_u32(uint32_t from, uint32_t to, uint32_t t16) {
    return from + (int32_t)(((int64_t)to - from) * t16 >> 16);
}

// The track's step and volume for its current sample, after the note's effect.
static Tone track_tone(const Track* track) {
    const uint32_t t = track->progress >> 16;
    // vibrato and arpeggios run on the position in the sfx, which loops with it
    const uint32_t position = track->note_index * track->note_len + track->note_pos;
    Tone tone = {track->step, track->volume};
    switch (track->note.effect) {
        case FX_NONE:
            return tone;
        case FX_SLIDE:
            // From the documentation: “Slide to the next note and volume”,
            // but it’s actually _from_ the _prev_ note and volume.
            tone.step = lerp_u32(track->prev_step, track->step, t);
            if (track->prev_volume > 0) tone.volume = lerp_u32(track->prev_volume, track->volume, t);
            return tone;
        case FX_VIBRATO:
        {
            // 7.5f and 0.25f were found empirically by matching
            // frequency graphs of PICO-8 instruments.
            const int32_t triangle = q16_abs((int32_t)((position * VIBRATO_STEP) >> 16) - 32768) - 16384;
            // Vibrato half a semi-tone, so multiply by pow(2,1/12)
            const int64_t semitone = ((int64_t)track->step * SEMITONE_Q16) >> 16;
            tone.step = track->step + (int32_t)((semitone * triangle) >> 16);
            return tone;
        }
        case FX_DROP:
            tone.step = ((uint64_t)track->step * (Q16_ONE - t)) >> 16;
            return tone;
        case FX_FADE_IN:
            tone.volume = (track->volume * t) >> 16;
            return tone;
        case FX_FADE_OUT:
            tone.volume = (track->volume * (Q16_ONE - t)) >> 16;
            return tone;
        case FX_ARP_FAST:
        case FX_ARP_SLOW:
            tone.step = track->arp_steps[(((uint64_t)position * track->arp_rate) >> 32) & 3];
            return tone;
    }
    abort();
}
