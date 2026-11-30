#ifndef SYNTH_H
#define SYNTH_H
#include <stdbool.h>
#include <stdint.h>
// https://github.com/samhocevar/zepto8/blob/master/src/synth.h

typedef enum __attribute__((packed)) {
    WAVE_TRIANGLE   = 0,
    WAVE_TILTED_SAW = 1,
    WAVE_SAW        = 2,
    WAVE_SQUARE     = 3,
    WAVE_PULSE      = 4,
    WAVE_ORGAN      = 5,
    WAVE_NOISE      = 6,
    WAVE_PHASER     = 7,
} Waveform;

typedef enum __attribute__((packed)) {
    FX_NONE     = 0,
    FX_SLIDE    = 1,
    FX_VIBRATO  = 2,
    FX_DROP     = 3,
    FX_FADE_IN  = 4,
    FX_FADE_OUT = 5,
    FX_ARP_FAST = 6,
    FX_ARP_SLOW = 7,
} Effect;

_Static_assert(sizeof(Waveform) == 1 && sizeof(Effect) == 1, "note enums must fit a byte");

// A note decoded from its 16-bit word in sound memory.
typedef struct {
    uint8_t pitch;      // 0..63, 33 is A at 440Hz
    // with `custom`, the waveform's number names sfx 0..7, which is played as the instrument
    Waveform waveform;
    bool custom;
    uint8_t volume;     // 0..7
    Effect effect;
} Note;

// An sfx's filter switches (pico-8 0.2.2), decoded from its first header byte.
typedef struct {
    bool noiz;
    bool buzz;
    uint8_t detune;     // 0..2
    uint8_t reverb;     // 0..2
    uint8_t dampen;     // 0..2
} Filters;

// Oscillator phases are Q8.24 cycles: buzzing saws repeat every 2 cycles.
#define PHASE_FRAC_BITS 24

// Phase steps per sample at SAMPLE_RATE for each pitch: 440 * 2^((pitch - 33) / 12) Hz.
static const uint32_t PITCH_STEP[64] = {
    49766, 52725, 55860, 59182, 62701, 66429, 70380, 74565,
    78998, 83696, 88673, 93945, 99532, 105450, 111721, 118364,
    125402, 132859, 140759, 149129, 157997, 167392, 177345, 187891,
    199063, 210900, 223441, 236728, 250804, 265718, 281518, 298258,
    315993, 334783, 354691, 375782, 398127, 421801, 446882, 473455,
    501608, 531436, 563036, 596516, 631987, 669567, 709381, 751563,
    796254, 843601, 893765, 946911, 1003217, 1062871, 1126073, 1193033,
    1263974, 1339134, 1418763, 1503127, 1592507, 1687203, 1787529, 1893821,
};
// custom instruments play relative to C2: their notes are transposed by the playing note's distance from it
#define INSTRUMENT_BASE_PITCH 24
// 2^32 / PITCH_STEP[INSTRUMENT_BASE_PITCH], so transposing multiplies instead of dividing
#define INSTRUMENT_BASE_STEP_RECIPROCAL 21576u

// Volumes and samples are Q16: 65536 is a note at volume 7, or a full-scale sample.
#define Q16_ONE 65536

// What a channel sounds like at one sample, and the oscillator state it carries on to the next.
typedef struct {
    Waveform waveform;
    Filters filters;
    // the note's pitch, which sets how loud the noise is
    uint8_t key;
    uint32_t step;
    uint32_t volume;
    uint32_t phase;
    // the phaser's second triangle, a little slower than the first
    uint32_t partial_phase;
    // detuning adds a second wave at a multiple of the frequency
    uint32_t detune_phase;
    uint32_t detune_partial_phase;
    int32_t noise_sample;
    uint32_t noise_lfsr;
} Synth;

// One sfx playing, either on a channel or as the instrument of a channel's note.
typedef struct {
    uint8_t sfx;
    uint8_t note_index;
    // the note it stops before, unless it loops back first
    uint8_t end;
    // set by sfx(-2): the sfx plays on past its loop to its end
    bool loop_released;
    Note note;
    Filters filters;
    // the note's own step and volume, before its effect; slides start from the previous note's
    uint32_t step;
    uint32_t volume;
    uint32_t prev_step;
    uint32_t prev_volume;
    // arpeggios cycle through the steps of the note's group of 4, arp_rate being Q32 steps per sample
    uint32_t arp_steps[4];
    uint32_t arp_rate;
    uint32_t note_len;      // samples
    uint32_t note_pos;
    uint32_t progress;      // Q32 fraction of the note played
    uint32_t progress_step;
} Track;

typedef struct {
    uint32_t step;
    uint32_t volume;
} Tone;

#endif
