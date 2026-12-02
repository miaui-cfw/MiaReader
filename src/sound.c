/**
 * @file sound.c
 * @brief Gamebook sounds (see sound.h): NekoChess's synthesizer.
 *
 * One voice plays a sequence of notes. Each note is a sine from a 256-entry
 * table driven by a 32-bit phase accumulator, so pitch and timing are right at
 * whatever rate SDL negotiates. Notes start on a zero crossing with a short
 * linear attack, then decay linearly to silence, so they never click. A note
 * may glide from hz to end_hz; percussive notes add an octave harmonic so a
 * 165 Hz thud still carries on a small speaker.
 *
 * Threads: requests are an id stored with SDL_AtomicSet; the audio callback
 * swaps it out and owns all voice state. An author's notes are copied into one
 * of two request slots first (alternating), and from there into the voice.
 */
#include "sound.h"

#include <SDL.h>
#include <string.h>

#define LUT_BITS   8
#define LUT_SIZE   (1 << LUT_BITS)
#define ENV_ONE    (1 << 24) /* envelope accumulates in Q24... */
#define ENV_SHIFT  9         /* ...and is applied in Q15, so the multiply can't overflow */

/** One cycle, full scale. */
static const int16_t sine[LUT_SIZE] = {
         0,    804,   1608,   2410,   3212,   4011,   4808,   5602,
      6393,   7179,   7962,   8739,   9512,  10278,  11039,  11793,
     12539,  13279,  14010,  14732,  15446,  16151,  16846,  17530,
     18204,  18868,  19519,  20159,  20787,  21403,  22005,  22594,
     23170,  23731,  24279,  24811,  25329,  25832,  26319,  26790,
     27245,  27683,  28105,  28510,  28898,  29268,  29621,  29956,
     30273,  30571,  30852,  31113,  31356,  31580,  31785,  31971,
     32137,  32285,  32412,  32521,  32609,  32678,  32728,  32757,
     32767,  32757,  32728,  32678,  32609,  32521,  32412,  32285,
     32137,  31971,  31785,  31580,  31356,  31113,  30852,  30571,
     30273,  29956,  29621,  29268,  28898,  28510,  28105,  27683,
     27245,  26790,  26319,  25832,  25329,  24811,  24279,  23731,
     23170,  22594,  22005,  21403,  20787,  20159,  19519,  18868,
     18204,  17530,  16846,  16151,  15446,  14732,  14010,  13279,
     12539,  11793,  11039,  10278,   9512,   8739,   7962,   7179,
      6393,   5602,   4808,   4011,   3212,   2410,   1608,    804,
         0,   -804,  -1608,  -2410,  -3212,  -4011,  -4808,  -5602,
     -6393,  -7179,  -7962,  -8739,  -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530,
    -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790,
    -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971,
    -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285,
    -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
    -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683,
    -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868,
    -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278,  -9512,  -8739,  -7962,  -7179,
     -6393,  -5602,  -4808,  -4011,  -3212,  -2410,  -1608,   -804,
};

/** One effect: its notes, attack, volume (0..256) and the percussive octave flag. */
typedef struct {
    const SndNote *notes;
    uint8_t        count;
    uint8_t        attack_ms;
    uint16_t       volume;
    uint8_t        harmonic;
} Sfx;

static const SndNote n_move[]  = { { 330, 165, 45 } };
static const SndNote n_death[] = { { 330, 311, 260 }, { 262, 247, 300 }, { 185, 165, 700 } };
static const SndNote n_win[]   = { { 880, 0, 90 }, { 1046, 0, 90 }, { 1397, 0, 90 }, { 1568, 0, 380 } };

#define NOTES(a) a, (uint8_t)(sizeof(a) / sizeof(a[0]))
static const Sfx sfx_table[SFX_COUNT] = {
    [SFX_MOVE]  = { NOTES(n_move),  2, 96, 1 },
    [SFX_DEATH] = { NOTES(n_death), 40, 72, 0 },
    [SFX_WIN]   = { NOTES(n_win),   8, 64, 0 },
};

#define REQ_CUSTOM 100 /**< Request ids REQ_CUSTOM + slot: an author's notes. */

static SndNote custom_slot[2][SND_MAX_NOTES]; /**< Written by the caller, read once by the callback. */
static int     custom_count[2];
static int     custom_next;
static SndNote custom_notes[SND_MAX_NOTES];   /**< The voice's copy (audio thread). */
static Sfx     custom_sfx = { custom_notes, 0, 8, 64, 0 };

/** Voice state: touched only by the audio thread. */
static struct {
    const Sfx *sfx;      /**< NULL when silent. */
    int        note;
    uint32_t   phase;
    uint32_t   phase_inc;
    int32_t    inc_step; /**< Per-sample change of phase_inc (glides). */
    int32_t    env;      /**< Q24. */
    int32_t    env_rise;
    int32_t    env_fall;
    uint32_t   attack;   /**< Samples of attack left. */
    uint32_t   remain;   /**< Samples left in this note. */
} voice;

static SDL_atomic_t      sfx_request;
static SDL_AudioDeviceID device;
static uint32_t          rate = 44100;
static int               enabled = 1;

/** @brief Phase increment for a frequency at the output rate. */
static uint32_t inc_for(uint32_t hz) {
    return (uint32_t)(((uint64_t)hz << 32) / rate);
}

/** @brief Start note n of the current effect. */
static void note_start(int n) {
    const SndNote *nt = &voice.sfx->notes[n];
    uint32_t total = (uint32_t)((uint64_t)nt->ms * rate / 1000);
    uint32_t attack = (uint32_t)((uint64_t)voice.sfx->attack_ms * rate / 1000);
    if (total < 2) total = 2;
    if (attack < 1) attack = 1;
    if (attack > total / 2) attack = total / 2;

    voice.note      = n;
    voice.phase     = 0; /* zero crossing: the note cannot click in */
    voice.phase_inc = inc_for(nt->hz);
    voice.inc_step  = nt->end_hz ? (int32_t)(((int64_t)inc_for(nt->end_hz) - (int64_t)voice.phase_inc) / (int64_t)total) : 0;
    voice.env       = 0;
    voice.env_rise  = ENV_ONE / (int32_t)attack;
    voice.env_fall  = ENV_ONE / (int32_t)(total - attack);
    voice.attack    = attack;
    voice.remain    = total;
}

/** @brief Next sample of the voice (0 once it has finished). Advances it. */
static inline int32_t voice_sample(void) {
    int32_t env = voice.env >> ENV_SHIFT; /* Q24 -> Q15 */
    int32_t s = sine[voice.phase >> (32 - LUT_BITS)];
    /* 5/8 fundamental + 3/8 octave: a shift, not a divide (the A9 has no integer divide) */
    if (voice.sfx->harmonic) s = (s * 5 + sine[(voice.phase << 1) >> (32 - LUT_BITS)] * 3) >> 3;
    s = (s * env) >> 15;

    voice.phase += voice.phase_inc;
    voice.phase_inc = (uint32_t)((int32_t)voice.phase_inc + voice.inc_step);

    if (voice.attack) {
        voice.attack--;
        voice.env += voice.env_rise;
        if (voice.env > ENV_ONE) voice.env = ENV_ONE;
    } else {
        voice.env -= voice.env_fall;
        if (voice.env < 0) voice.env = 0;
    }

    int32_t out = (s * voice.sfx->volume) >> 8;
    if (--voice.remain == 0) {
        if (voice.note + 1 < voice.sfx->count) note_start(voice.note + 1);
        else voice.sfx = NULL;
    }
    return out;
}

/** @brief SDL audio callback: pick up a new request, then render stereo frames. */
static void audio_callback(void *userdata, Uint8 *stream, int len) {
    (void)userdata;
    int16_t *out = (int16_t *)stream;
    int frames = len / (int)(2 * sizeof(int16_t));

    int req = SDL_AtomicSet(&sfx_request, SFX_NONE);
    if (req > SFX_NONE && req < SFX_COUNT) {
        voice.sfx = &sfx_table[req];
        note_start(0);
    } else if (req == REQ_CUSTOM || req == REQ_CUSTOM + 1) {
        int slot = req - REQ_CUSTOM;
        memcpy(custom_notes, custom_slot[slot], sizeof(custom_notes));
        custom_sfx.count = (uint8_t)custom_count[slot];
        voice.sfx = &custom_sfx;
        note_start(0);
    }
    if (!voice.sfx) {
        memset(stream, 0, (size_t)len);
        return;
    }
    for (int i = 0; i < frames; i++) {
        int16_t s = voice.sfx ? (int16_t)voice_sample() : 0;
        out[2 * i] = s;     /* always stereo: the RG35XX plays mono at 2x speed */
        out[2 * i + 1] = s;
    }
}

int SND_init(void) {
    if (device) return 1;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        SDL_Log("sound: %s", SDL_GetError());
        return 0;
    }
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    want.callback = audio_callback;
    device = SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (!device) {
        SDL_Log("sound: %s", SDL_GetError());
        return 0;
    }
    rate = have.freq > 0 ? (uint32_t)have.freq : 44100;
    SDL_PauseAudioDevice(device, 0);
    return 1;
}

void SND_quit(void) {
    if (device) SDL_CloseAudioDevice(device);
    device = 0;
    voice.sfx = NULL;
}

void SND_setEnabled(int on) { enabled = on; }

void SND_playSFX(SfxId id) {
    if (enabled && device && id > SFX_NONE && id < SFX_COUNT) SDL_AtomicSet(&sfx_request, (int)id);
}

void SND_playNotes(const SndNote *notes, int count) {
    if (!enabled || !device || count < 1) return;
    if (count > SND_MAX_NOTES) count = SND_MAX_NOTES;
    int slot = custom_next;
    custom_next ^= 1;
    memset(custom_slot[slot], 0, sizeof(custom_slot[slot]));
    memcpy(custom_slot[slot], notes, (size_t)count * sizeof(SndNote));
    custom_count[slot] = count;
    SDL_AtomicSet(&sfx_request, REQ_CUSTOM + slot);
}
