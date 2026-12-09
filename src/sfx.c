#include <assert.h>
#include <string.h>
#include "backend.h"
#include "synth.c"

// Sound playback: the 4 channels, the music sequencer and the mixer.
//
// The audio output (an I2S task on its own core on the console, SDL's audio thread on the PC) renders with
// fill_buffer while the game changes what plays through sound_apply and pokes sound memory. Both sides hold the
// backend's sound lock while they touch this state, so a command always lands between two rendered samples and
// a note is never decoded from a half-written word.

// this is can fit an SFX of duration 1;
// so filling this buffer $duration times will play an entire SFX
// it could be anywhere from 1x to 32x
// at 1x, this buffers 5.46ms of data
// and at 32x; 174ms
// 4x sounds reasonable; 21.8ms             (1464 bytes)
// 6x is 32.76 ~ 1 frame (33ms)             (2196 bytes)
// 8x is 43.6ms which is fairly noticeable  (2928 bytes)
// --------
// this total should not exceed 4092 bytes; which is the max supported by ESP32
// which means choices are between 4 and 8
#define SAMPLES_PER_BUFFER 6

#define CHANNEL_COUNT 4
#define PATTERN_COUNT 64
#define SFX_COUNT 64
#define PATTERN_SIZE 4
// a pattern's channel byte: the sfx, bit 6 when the channel is silent, bit 7 one of the pattern's flags
#define PATTERN_SFX_MASK 0x3f
#define PATTERN_CHANNEL_DISABLED 0x40
#define PATTERN_FLAG 0x80
// the flags are on the bytes of channels 0, 1 and 2
#define PATTERN_LOOP_START 0
#define PATTERN_LOOP_END 1
#define PATTERN_STOP 2
#define SFX_START 0x100
#define SFX_SIZE 68
#define SFX_HEADER 64

// Playing an instrument starting with the note C-2 and the
// slide effect causes no noticeable pitch variation in PICO-8,
// so I assume this is the default value for “previous key”.
#define SLIDE_DEFAULT_PITCH 24

// Q24, so fades of up to 32s still move every sample
#define MUSIC_VOLUME_ONE (1 << 24)

// sudden changes of a channel's sound are faded over 1/130s, so notes don't click
#define CROSSFADE_STEP 386
// reverb feeds back what the channel played 366 or 732 samples ago
#define REVERB_LEN 732
// a channel is clamped to 0.99 of the range
#define CHANNEL_LIMIT 64881

#define CHANNEL_AUTO -1

// pico-8's memory from SOUND_START, as carts peek and poke it
uint8_t sound_mem[SOUND_SIZE];

typedef enum __attribute__((packed)) {
    VOICE_IDLE = 0,
    VOICE_SFX,
    VOICE_MUSIC,
} VoiceOwner;

// how a track decides where its sfx ends
typedef enum {
    PLAYED_AS_SFX,
    // music sfx play all 32 notes, the pattern decides when they stop
    PLAYED_AS_MUSIC,
} PlayedAs;

typedef struct {
    int32_t x1, x2, y1, y2;
} Biquad;

// Q14 coefficients b0, b1, b2, a1, a2 of the dampen filters: high shelves of -6dB at 2400Hz and -12dB at 1000Hz
static const int32_t DAMPEN_COEFFS[2][5] = {
    {9644, -8911, 3151, -19713, 7213},
    {4735, -6840, 2691, -28104, 12306},
};

typedef struct {
    VoiceOwner owner;
    // notes still to play, from sfx()'s length; 0 plays until the sfx ends
    uint16_t notes_left;
    bool instrument_playing;
    // the last note's waveform and pitch, which a custom instrument restarts on changing
    bool last_note_audible;
    Waveform last_waveform;
    uint8_t last_pitch;
    // the pattern's sfx for this channel while an sfx() holds it; the music picks it up when that ends
    bool music_waiting;
    uint8_t music_sfx;
    uint16_t reverb_index;
    Track track;
    // with a custom instrument note, the instrument's sfx plays inside the note
    Track instrument;
    Synth synth;
    // the sound before the last sudden change, fading out
    Synth fading;
    int32_t fade;
    Biquad dampen[2];
    int16_t reverb[REVERB_LEN];
} Voice;

typedef struct {
    bool playing;
    uint8_t pattern;
    // channels sfx() only plays on when asked for by number
    uint8_t reserved;
    uint32_t pattern_len;   // samples
    uint32_t pattern_pos;
    uint32_t patterns_played;
    int32_t volume;         // MUSIC_VOLUME_ONE is full
    int32_t fade_step;
} Music;

// serial(0x808)'s stream: 8-bit unsigned samples at a quarter of the sample rate, which carts queue ahead of the
// mixer. Each is held for 4 output samples, a full-scale one as loud as the whole output, and pico-8 averages each
// output sample with the one before unless the cart sets FEATURE_PCM_UNFILTERED.
#define PCM_RING_SIZE 0x10000
#define PCM_HOLD 4

typedef struct {
    // PCM_RING_SIZE bytes, allocated by sound_init; the positions wrap with their 16 bits as pico-8's do, so a cart
    // that queues more than the ring holds loses the whole ring as it does there
    uint8_t* ring;
    uint16_t read;
    uint16_t write;
    // output samples the sample at `read` has been played for
    uint8_t held;
    // the stream's last output sample, which the filter averages with; once the queue runs dry it settles to 0
    int32_t previous;
} Pcm;

typedef struct {
    Voice voices[CHANNEL_COUNT];
    Music music;
    Pcm pcm;
} Sound;

// xorshift noise is stuck at 0 forever, so every voice starts from its own nonzero seed
static Sound sound = {
    .voices = {
        {.synth.noise_lfsr = 0x9e3779b9},
        {.synth.noise_lfsr = 0x7f4a7c15},
        {.synth.noise_lfsr = 0x85ebca6b},
        {.synth.noise_lfsr = 0xc2b2ae35},
    },
};

typedef enum {
    SOUND_STOP_CHANNEL,
    SOUND_STOP_ALL_SFX,
    // stops one sfx wherever it plays
    SOUND_STOP_SFX,
    SOUND_RELEASE_CHANNEL,
    SOUND_RELEASE_ALL,
    SOUND_PLAY_MUSIC,
    SOUND_STOP_MUSIC,
} SoundCommandKind;

typedef struct {
    SoundCommandKind kind;
    union {
        uint8_t channel;
        uint8_t sfx;
        struct {
            uint8_t pattern;
            uint16_t fade_ms;
            uint8_t reserved;
        } music;
        uint16_t fade_ms;
    };
} SoundCommand;

typedef struct {
    int8_t sfx[CHANNEL_COUNT];      // -1 on a silent channel
    int8_t note[CHANNEL_COUNT];
    bool music_playing;
    uint8_t pattern;
    uint32_t patterns_played;
    uint32_t pattern_ticks;
} SoundStatus;

// How an sfx plays, from its header in sound memory.
typedef struct {
    uint8_t speed;
    uint32_t note_len;      // samples
    // Looping is turned off when the start index >= end index
    bool loops;
    uint8_t loop_start;
    uint8_t loop_end;
    // since pico-8 0.2, an sfx without a loop end is as long as its loop start says
    uint8_t len;
    Filters filters;
} SfxShape;

typedef enum {
    TRACK_SAME_NOTE,
    TRACK_NEXT_NOTE,
    TRACK_LOOPED,
    TRACK_ENDED,
} TrackStep;

static SfxShape sfx_shape(uint8_t sfx) {
    const uint8_t* header = &sound_mem[SFX_START + sfx * SFX_SIZE + SFX_HEADER];
    const uint8_t filters = header[0], speed = header[1], loop_start = header[2], loop_end = header[3];
    // Speed must be 1—255 otherwise the SFX is invalid; pico-8 plays 0 like 1
    const uint8_t ticks = speed == 0 ? 1 : speed;
    return (SfxShape){
        .speed = speed,
        .note_len = ticks * SAMPLES_PER_DURATION,
        .loops = loop_start < loop_end,
        .loop_start = loop_start,
        .loop_end = loop_end,
        .len = loop_end == 0 && loop_start > 0 ? MIN(loop_start, NOTES_PER_SFX) : NOTES_PER_SFX,
        // bit 0 is the editor's mode; detune, reverb and dampen are base-3 digits from 8 up
        .filters = {
            .noiz = filters & 0x2,
            .buzz = filters & 0x4,
            .detune = (filters / 8) % 3,
            .reverb = (filters / 24) % 3,
            .dampen = (filters / 72) % 3,
        },
    };
}

static Note decode_note(uint8_t sfx, uint8_t index) {
    const uint8_t* bytes = &sound_mem[SFX_START + sfx * SFX_SIZE + index * 2];
    const uint16_t word = bytes[0] | (bytes[1] << 8);
    return (Note){
        .pitch = word & 0x3f,
        .waveform = (Waveform)((word >> 6) & 7),
        .volume = (word >> 9) & 7,
        .effect = (Effect)((word >> 12) & 7),
        .custom = word >> 15,
    };
}

// The note an sfx stops before when it doesn't loop back first.
static uint8_t sfx_end(uint8_t sfx, SfxShape shape, PlayedAs played_as) {
    if (played_as == PLAYED_AS_MUSIC) return NOTES_PER_SFX;
    if (shape.loops) return shape.len;
    // an sfx() that doesn't loop ends with its last audible note, freeing the channel
    uint8_t last_audible = 0;
    for (uint8_t n = 0; n < shape.len; n++) {
        if (decode_note(sfx, n).volume > 0) last_audible = n + 1;
    }
    return last_audible;
}

static void track_load_note(Track* track, SfxShape shape) {
    const Note note = decode_note(track->sfx, track->note_index);
    track->note = note;
    track->filters = shape.filters;
    track->step = PITCH_STEP[note.pitch];
    track->volume = note.volume * Q16_ONE / 7;
    track->note_len = shape.note_len;
    track->note_pos = 0;
    track->progress = 0;
    track->progress_step = UINT32_MAX / shape.note_len;
    if (note.effect != FX_ARP_FAST && note.effect != FX_ARP_SLOW) return;
    // From the documentation:
    // “6 arpeggio fast  //  Iterate over groups of 4 notes at speed of 4
    //  7 arpeggio slow  //  Iterate over groups of 4 notes at speed of 8”
    // “If the SFX speed is <= 8, arpeggio speeds are halved to 2, 4”
    // 7.5 * (8, 4 or 2) steps a second, in Q32 per sample
    static const uint32_t ARP_RATES[3] = {11686986, 5843493, 2921746};
    track->arp_rate = ARP_RATES[(shape.speed <= 8 ? 0 : 1) + (note.effect == FX_ARP_SLOW)];
    const uint8_t group = track->note_index & ~3;
    for (uint8_t i = 0; i < 4; i++) {
        track->arp_steps[i] = PITCH_STEP[decode_note(track->sfx, group + i).pitch];
    }
}

// false when the sfx has nothing to play from `offset` on
static bool track_start(Track* track, uint8_t sfx, uint8_t offset, PlayedAs played_as) {
    const SfxShape shape = sfx_shape(sfx);
    const uint8_t end = sfx_end(sfx, shape, played_as);
    if (offset >= end) return false;
    *track = (Track){
        .sfx = sfx,
        .note_index = offset,
        .end = end,
        .prev_step = PITCH_STEP[SLIDE_DEFAULT_PITCH],
        // There is no default value for “previous volume”.
        .prev_volume = 0,
    };
    track_load_note(track, shape);
    return true;
}

static TrackStep track_advance(Track* track) {
    track->progress += track->progress_step;
    if (++track->note_pos < track->note_len) return TRACK_SAME_NOTE;

    // the header is read again at every note, so carts that poke a playing sfx are heard right away
    const SfxShape shape = sfx_shape(track->sfx);
    uint8_t next = track->note_index + 1;
    const bool looped = shape.loops && !track->loop_released && next >= shape.loop_end;
    if (looped) next = (next - shape.loop_start) % (shape.loop_end - shape.loop_start) + shape.loop_start;
    if (next >= track->end) return TRACK_ENDED;
    track->prev_step = track->step;
    track->prev_volume = track->volume;
    track->note_index = next;
    track_load_note(track, shape);
    return looped ? TRACK_LOOPED : TRACK_NEXT_NOTE;
}

// A custom instrument restarts when the note's instrument or pitch changes, when the sfx loops back, or when it
// had already ended; otherwise it carries on through repeated notes.
static void voice_note_started(Voice* voice, bool looped) {
    const Note note = voice->track.note;
    const bool same = voice->last_note_audible && note.waveform == voice->last_waveform && note.pitch == voice->last_pitch;
    voice->last_note_audible = note.volume > 0;
    voice->last_waveform = note.waveform;
    voice->last_pitch = note.pitch;
    if (!note.custom) {
        voice->instrument_playing = false;
        return;
    }
    if (note.volume == 0) return;
    if (same && !looped && voice->instrument_playing) return;
    voice->instrument_playing = track_start(&voice->instrument, note.waveform, 0, PLAYED_AS_SFX);
}

static void voice_start(Voice* voice, VoiceOwner owner, uint8_t sfx, uint8_t offset, uint16_t length) {
    const PlayedAs played_as = owner == VOICE_MUSIC ? PLAYED_AS_MUSIC : PLAYED_AS_SFX;
    if (!track_start(&voice->track, sfx, offset, played_as)) {
        voice->owner = VOICE_IDLE;
        return;
    }
    voice->owner = owner;
    voice->notes_left = length;
    voice->instrument_playing = false;
    voice->last_note_audible = false;
    voice_note_started(voice, false);
}

// Sets what the voice sounds like for this sample into `next`, then moves its tracks on by a sample. false when
// the voice is silent for this sample.
static bool voice_tone(Voice* voice, Synth* next, int32_t music_volume) {
    const Note note = voice->track.note;
    bool audible = note.volume > 0;
    if (audible) {
        const Tone tone = track_tone(&voice->track);
        if (!note.custom) {
            next->waveform = note.waveform;
            next->filters = voice->track.filters;
            next->key = note.pitch;
            next->step = tone.step;
            next->volume = tone.volume;
        } else if (voice->instrument_playing && voice->instrument.note.volume > 0) {
            // the instrument's own sound, transposed and scaled by the note it plays
            const Note played = voice->instrument.note;
            const Tone instrument = track_tone(&voice->instrument);
            next->waveform = played.waveform;
            next->filters = voice->instrument.filters;
            next->key = played.pitch;
            next->step = ((uint64_t)instrument.step * tone.step * INSTRUMENT_BASE_STEP_RECIPROCAL) >> 32;
            next->volume = ((uint64_t)instrument.volume * tone.volume) >> 16;
        } else {
            audible = false;
        }
        if (voice->owner == VOICE_MUSIC) next->volume = ((uint64_t)next->volume * music_volume) >> 24;
    }

    if (note.volume > 0 && note.custom && voice->instrument_playing && track_advance(&voice->instrument) == TRACK_ENDED) {
        voice->instrument_playing = false;
    }
    const TrackStep step = track_advance(&voice->track);
    if (step == TRACK_SAME_NOTE) return audible;
    if (step == TRACK_ENDED || (voice->notes_left > 0 && --voice->notes_left == 0)) {
        voice->owner = VOICE_IDLE;
        return audible;
    }
    voice_note_started(voice, step == TRACK_LOOPED);
    return audible;
}

static bool sudden_change(const Synth* from, const Synth* to) {
    const uint32_t lower = MIN(from->step, to->step);
    const uint32_t step_change = from->step > to->step ? from->step - to->step : to->step - from->step;
    const int32_t volume_change = (int32_t)from->volume - (int32_t)to->volume;
    return volume_change > Q16_ONE / 10 || volume_change < -Q16_ONE / 10 || step_change > lower / 100
        || from->waveform != to->waveform;
}

static int32_t filter_level(uint8_t setting, uint8_t level) {
    return setting == level ? Q16_ONE : 0;
}

static int32_t lerp_q16(int32_t from, int32_t to, int32_t t16) {
    return from + (int32_t)(((int64_t)(to - from) * t16) >> 16);
}

static int32_t biquad_run(Biquad* f, const int32_t c[5], int32_t x) {
    const int64_t acc = (int64_t)c[0] * x + (int64_t)c[1] * f->x1 + (int64_t)c[2] * f->x2
                      - (int64_t)c[3] * f->y1 - (int64_t)c[4] * f->y2;
    const int32_t y = (int32_t)(acc >> 14);
    f->x2 = f->x1;
    f->x1 = x;
    f->y2 = f->y1;
    f->y1 = y;
    return y;
}

// The voice's next sample in Q16, within +-CHANNEL_LIMIT.
static int32_t voice_render(Voice* voice, int32_t music_volume) {
    // a silent channel keeps its oscillators where they were
    Synth next = voice->synth;
    next.waveform = WAVE_TRIANGLE;
    next.filters = (Filters){0};
    next.key = 0;
    next.step = 0;
    next.volume = 0;
    const bool audible = voice->owner != VOICE_IDLE && voice_tone(voice, &next, music_volume);

    if (sudden_change(&voice->synth, &next)) {
        // a change in the middle of a fade keeps fading out the sound from before the first one
        if (voice->fade <= 0) voice->fading = voice->synth;
        voice->fade = Q16_ONE;
    }
    int32_t value = audible ? synth_sample(&next) : 0;
    voice->synth = next;

    int32_t reverb1 = filter_level(next.filters.reverb, 1);
    int32_t reverb2 = filter_level(next.filters.reverb, 2);
    int32_t dampen1 = filter_level(next.filters.dampen, 1);
    int32_t dampen2 = filter_level(next.filters.dampen, 2);
    if (voice->fade > 0) {
        const int32_t fade = voice->fade;
        value = lerp_q16(value, synth_sample(&voice->fading), fade);
        reverb1 = lerp_q16(reverb1, filter_level(voice->fading.filters.reverb, 1), fade);
        reverb2 = lerp_q16(reverb2, filter_level(voice->fading.filters.reverb, 2), fade);
        dampen1 = lerp_q16(dampen1, filter_level(voice->fading.filters.dampen, 1), fade);
        dampen2 = lerp_q16(dampen2, filter_level(voice->fading.filters.dampen, 2), fade);
        voice->fade -= CROSSFADE_STEP;
    }

    // the ring is Q14, as feedback takes the channel past 1
    int16_t* echo = &voice->reverb[voice->reverb_index];
    const int32_t half_ago = voice->reverb[(voice->reverb_index + REVERB_LEN / 2) % REVERB_LEN] * 4;
    const int32_t full_ago = *echo * 4;
    if (reverb1 > 0) value += (int32_t)(((int64_t)half_ago * reverb1) >> 17);
    if (reverb2 > 0) value += (int32_t)(((int64_t)full_ago * reverb2) >> 17);
    const int32_t stored = value / 4;
    *echo = stored > INT16_MAX ? INT16_MAX : stored < INT16_MIN ? INT16_MIN : stored;
    voice->reverb_index = (voice->reverb_index + 1) % REVERB_LEN;

    if (dampen1 > 0) value = lerp_q16(value, biquad_run(&voice->dampen[0], DAMPEN_COEFFS[0], value), dampen1);
    if (dampen2 > 0) value = lerp_q16(value, biquad_run(&voice->dampen[1], DAMPEN_COEFFS[1], value), dampen2);
    return value > CHANNEL_LIMIT ? CHANNEL_LIMIT : value < -CHANNEL_LIMIT ? -CHANNEL_LIMIT : value;
}

static void music_stop(Sound* s) {
    s->music.playing = false;
    s->music.reserved = 0;
    for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
        Voice* voice = &s->voices[ch];
        voice->music_waiting = false;
        if (voice->owner == VOICE_MUSIC) voice->owner = VOICE_IDLE;
    }
}

static void music_start_pattern(Sound* s, uint8_t pattern) {
    for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
        Voice* voice = &s->voices[ch];
        voice->music_waiting = false;
        if (voice->owner == VOICE_MUSIC) voice->owner = VOICE_IDLE;
    }
    // if there is at least one non-looping channel:
    // length of the first non-looping channel
    // if not (all channels are looping):
    // length of slowest channel (so it stops when all channels have reached at least 32 steps)
    const uint8_t* channels = &sound_mem[pattern * PATTERN_SIZE];
    uint32_t looping_len = 0;
    uint32_t len = 0;
    for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
        if (channels[ch] & PATTERN_CHANNEL_DISABLED) continue;
        const SfxShape shape = sfx_shape(channels[ch] & PATTERN_SFX_MASK);
        if (shape.loops) {
            looping_len = MAX(looping_len, NOTES_PER_SFX * shape.note_len);
            continue;
        }
        len = shape.len * shape.note_len;
        break;
    }
    if (len == 0) len = looping_len;
    // a pattern with every channel off is where the music ends
    if (len == 0) {
        music_stop(s);
        return;
    }
    s->music.pattern = pattern;
    s->music.pattern_len = len;
    s->music.pattern_pos = 0;
    for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
        Voice* voice = &s->voices[ch];
        if (channels[ch] & PATTERN_CHANNEL_DISABLED) continue;
        const uint8_t sfx = channels[ch] & PATTERN_SFX_MASK;
        if (voice->owner == VOICE_IDLE) {
            voice_start(voice, VOICE_MUSIC, sfx, 0, 0);
            continue;
        }
        voice->music_waiting = true;
        voice->music_sfx = sfx;
    }
}

// An sfx() held the channel and has ended: the music comes back in where the pattern has got to.
static void music_resume(Sound* s, Voice* voice) {
    voice->music_waiting = false;
    const uint8_t sfx = voice->music_sfx;
    const SfxShape shape = sfx_shape(sfx);
    uint32_t note = s->music.pattern_pos / shape.note_len;
    const uint32_t into_note = s->music.pattern_pos % shape.note_len;
    if (shape.loops && note >= shape.loop_end) {
        note = (note - shape.loop_start) % (shape.loop_end - shape.loop_start) + shape.loop_start;
    }
    if (note >= NOTES_PER_SFX) return;
    voice_start(voice, VOICE_MUSIC, sfx, note, 0);
    if (voice->owner == VOICE_IDLE) return;
    voice->track.note_pos = into_note;
    voice->track.progress = into_note * voice->track.progress_step;
}

static void music_next_pattern(Sound* s) {
    const uint8_t pattern = s->music.pattern;
    const uint8_t* channels = &sound_mem[pattern * PATTERN_SIZE];
    s->music.patterns_played++;
    if (channels[PATTERN_STOP] & PATTERN_FLAG) {
        music_stop(s);
        return;
    }
    if (channels[PATTERN_LOOP_END] & PATTERN_FLAG) {
        // back to the closest loop start, or to the first pattern when there is none
        uint8_t start = pattern;
        while (start > 0 && !(sound_mem[start * PATTERN_SIZE + PATTERN_LOOP_START] & PATTERN_FLAG)) start--;
        music_start_pattern(s, start);
        return;
    }
    if (pattern + 1 == PATTERN_COUNT) {
        music_stop(s);
        return;
    }
    music_start_pattern(s, pattern + 1);
}

static int32_t fade_step(int32_t distance, uint16_t fade_ms) {
    const uint32_t fade_samples = (uint32_t)fade_ms * SAMPLE_RATE / 1000;
    // rounded away from 0, so that even the longest fades get there
    return distance / (int32_t)fade_samples + (distance > 0 ? 1 : -1);
}

static void music_play(Sound* s, uint8_t pattern, uint16_t fade_ms, uint8_t reserved) {
    s->music.playing = true;
    s->music.reserved = reserved;
    s->music.patterns_played = 0;
    s->music.volume = fade_ms > 0 ? 0 : MUSIC_VOLUME_ONE;
    s->music.fade_step = fade_ms > 0 ? fade_step(MUSIC_VOLUME_ONE, fade_ms) : 0;
    music_start_pattern(s, pattern);
}

static void music_tick(Sound* s) {
    Music* m = &s->music;
    if (m->fade_step != 0) {
        m->volume += m->fade_step;
        if (m->fade_step < 0 && m->volume <= 0) {
            music_stop(s);
            return;
        }
        if (m->fade_step > 0 && m->volume >= MUSIC_VOLUME_ONE) {
            m->volume = MUSIC_VOLUME_ONE;
            m->fade_step = 0;
        }
    }
    if (m->pattern_pos == m->pattern_len) {
        music_next_pattern(s);
        if (!m->playing) return;
    }
    m->pattern_pos++;
}

// The channel sfx(n) picks: a free channel or one already playing n, else one the music plays on, else the one
// playing the fastest sfx (the last of them). Channels the music reserved are never picked; -1 when that leaves
// none.
static int8_t pick_channel(const Sound* s, uint8_t sfx) {
    const uint8_t reserved = s->music.reserved;
    for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
        const Voice* voice = &s->voices[ch];
        if (reserved & (1 << ch)) continue;
        if (voice->owner == VOICE_IDLE || voice->track.sfx == sfx) return ch;
    }
    for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
        if (reserved & (1 << ch)) continue;
        if (s->voices[ch].owner == VOICE_MUSIC) return ch;
    }
    int8_t fastest = -1;
    uint8_t fastest_speed = UINT8_MAX;
    for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
        if (reserved & (1 << ch)) continue;
        const uint8_t speed = sfx_shape(s->voices[ch].track.sfx).speed;
        if (speed > fastest_speed) continue;
        fastest = ch;
        fastest_speed = speed;
    }
    return fastest;
}

static int8_t sfx_play(Sound* s, uint8_t sfx, int8_t channel, uint8_t offset, uint16_t length) {
    const int8_t ch = channel == CHANNEL_AUTO ? pick_channel(s, sfx) : channel;
    if (ch == -1) return -1;
    // an sfx plays on one channel at a time
    for (uint8_t i = 0; i < CHANNEL_COUNT; i++) {
        if (s->voices[i].owner != VOICE_IDLE && s->voices[i].track.sfx == sfx) s->voices[i].owner = VOICE_IDLE;
    }
    Voice* voice = &s->voices[ch];
    if (voice->owner == VOICE_MUSIC) {
        voice->music_waiting = true;
        voice->music_sfx = voice->track.sfx;
    }
    voice_start(voice, VOICE_SFX, sfx, offset, length);
    return ch;
}

// sfx(n, channel, offset, length) for an sfx to play: the channel it plays on, or -1 when every channel it could
// take is the music's to keep. A length of 0 plays the whole sfx.
int8_t sound_play_sfx(uint8_t sfx, int8_t channel, uint8_t offset, uint16_t length) {
    sound_lock();
    int8_t played = sfx_play(&sound, sfx, channel, offset, length);
    sound_unlock();
    return played;
}

void sound_apply(SoundCommand cmd) {
    Sound* s = &sound;
    sound_lock();
    switch (cmd.kind) {
        // stopping and releasing leave the music's channels alone
        case SOUND_STOP_CHANNEL:
            if (s->voices[cmd.channel].owner == VOICE_SFX) s->voices[cmd.channel].owner = VOICE_IDLE;
            break;
        case SOUND_STOP_ALL_SFX:
            for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
                if (s->voices[ch].owner == VOICE_SFX) s->voices[ch].owner = VOICE_IDLE;
            }
            break;
        case SOUND_STOP_SFX:
            for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
                if (s->voices[ch].owner == VOICE_SFX && s->voices[ch].track.sfx == cmd.sfx) s->voices[ch].owner = VOICE_IDLE;
            }
            break;
        case SOUND_RELEASE_CHANNEL:
            if (s->voices[cmd.channel].owner == VOICE_SFX) s->voices[cmd.channel].track.loop_released = true;
            break;
        case SOUND_RELEASE_ALL:
            for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
                if (s->voices[ch].owner == VOICE_SFX) s->voices[ch].track.loop_released = true;
            }
            break;
        case SOUND_PLAY_MUSIC:
            music_play(s, cmd.music.pattern, cmd.music.fade_ms, cmd.music.reserved);
            break;
        case SOUND_STOP_MUSIC:
            if (!s->music.playing) break;
            if (cmd.fade_ms == 0) {
                music_stop(s);
                break;
            }
            s->music.fade_step = fade_step(-s->music.volume, cmd.fade_ms);
            break;
    }
    sound_unlock();
}

SoundStatus sound_status(void) {
    const Sound* s = &sound;
    SoundStatus status;
    sound_lock();
    for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
        const Voice* voice = &s->voices[ch];
        status.sfx[ch] = voice->owner == VOICE_IDLE ? -1 : voice->track.sfx;
        status.note[ch] = voice->owner == VOICE_IDLE ? -1 : voice->track.note_index;
    }
    status.music_playing = s->music.playing;
    status.pattern = s->music.pattern;
    status.patterns_played = s->music.patterns_played;
    status.pattern_ticks = s->music.pattern_pos / SAMPLES_PER_DURATION;
    sound_unlock();
    return status;
}

void sound_init(void) {
    sound.pcm.ring = malloc(PCM_RING_SIZE);
    assert(sound.pcm.ring != NULL);
}

void pcm_queue(const uint8_t* bytes, uint16_t len) {
    Pcm* pcm = &sound.pcm;
    sound_lock();
    for (uint16_t i = 0; i < len; i++) pcm->ring[(uint16_t)(pcm->write + i)] = bytes[i];
    pcm->write += len;
    sound_unlock();
}

// what stat(108) gives: the samples queued that haven't been played to the end, as pico-8's signed 16 bits
int16_t pcm_queued(void) {
    sound_lock();
    const int16_t queued = (int16_t)(uint16_t)(sound.pcm.write - sound.pcm.read);
    sound_unlock();
    return queued;
}

void pcm_clear(void) {
    Pcm* pcm = &sound.pcm;
    sound_lock();
    pcm->read = pcm->write;
    pcm->held = 0;
    pcm->previous = 0;
    sound_unlock();
}

static int32_t pcm_render(Pcm* pcm, bool filtered) {
    int32_t sample = 0;
    if (pcm->read != pcm->write) {
        sample = ((int32_t)pcm->ring[pcm->read] - 128) << 8;
        if (++pcm->held == PCM_HOLD) {
            pcm->held = 0;
            pcm->read++;
        }
    }
    const int32_t out = filtered ? (sample + pcm->previous) >> 1 : sample;
    pcm->previous = sample;
    return out;
}

void sound_read(uint16_t offset, uint8_t* bytes, uint16_t len) {
    assert(offset + len <= SOUND_SIZE);
    sound_lock();
    memcpy(bytes, &sound_mem[offset], len);
    sound_unlock();
}

void sound_write(uint16_t offset, const uint8_t* bytes, uint16_t len) {
    assert(offset + len <= SOUND_SIZE);
    sound_lock();
    memcpy(&sound_mem[offset], bytes, len);
    sound_unlock();
}

// Renders the next samples of all 4 channels. The caller holds the sound lock.
// the console's volume setting, as a gain in 1/256ths; loudness follows the square of the level, so each step
// sounds about as big as the last
static uint16_t master_gain = 256;

void sound_set_volume(uint8_t level) {
    sound_lock();
    master_gain = (uint16_t)(level * level * 256 / (SETTING_LEVEL_MAX * SETTING_LEVEL_MAX));
    sound_unlock();
}

// 0x5f2f: SOUND_HELD keeps every channel and the stream where they are, silent, until it's cleared; while the pause
// menu is open they are held too, unless it's SOUND_PLAYS_WHILE_PAUSED. pico-8 0.2.7 compares the whole byte.
#define SOUND_HOLD_REGISTER 0x5f2f
#define SOUND_HELD 1
#define SOUND_PLAYS_WHILE_PAUSED 2

typedef enum { PAUSE_MENU_CLOSED, PAUSE_MENU_OPEN } PauseMenuState;
static volatile PauseMenuState pause_menu_state = PAUSE_MENU_CLOSED;

void sound_pause_menu_set(PauseMenuState state) {
    pause_menu_state = state;
}

static bool sound_held(void) {
    uint8_t hold = ram[SOUND_HOLD_REGISTER - 0x4300];
    if (hold == SOUND_HELD) return true;
    return pause_menu_state == PAUSE_MENU_OPEN && hold != SOUND_PLAYS_WHILE_PAUSED;
}

void fill_buffer(int16_t* out, uint16_t samples) {
    Sound* s = &sound;
    if (sound_held()) {
        memset(out, 0, samples * sizeof(*out));
        return;
    }
    // most carts never stream, so the stream costs them one test a buffer
    const bool streaming = s->pcm.read != s->pcm.write || s->pcm.previous != 0;
    const bool filtered = !feature_on(FEATURE_PCM_UNFILTERED);
    for (uint16_t i = 0; i < samples; i++) {
        if (s->music.playing) music_tick(s);
        int32_t mix = streaming ? pcm_render(&s->pcm, filtered) : 0;
        for (uint8_t ch = 0; ch < CHANNEL_COUNT; ch++) {
            Voice* voice = &s->voices[ch];
            if (voice->owner == VOICE_IDLE && voice->music_waiting && s->music.playing) music_resume(s, voice);
            // a channel's full scale is half the output's
            mix += voice_render(voice, s->music.volume) >> 1;
        }
        mix = mix > INT16_MAX ? INT16_MAX : mix < INT16_MIN ? INT16_MIN : mix;
        out[i] = (mix * master_gain) >> 8;
    }
}
