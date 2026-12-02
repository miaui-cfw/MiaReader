/**
 * @file sound.h
 * @brief Gamebook sounds: NekoChess's procedural sine synthesizer (no sample
 *        files, no SDL_mixer). Built-in effects, plus the note lists authors
 *        give their events ("sound": [[hz, end_hz, ms], ...]).
 */
#ifndef SOUND_H
#define SOUND_H

#include <stdint.h>

/** Built-in effects (1-based: 0 means "nothing requested"). */
typedef enum {
    SFX_NONE = 0,
    SFX_MOVE,    /**< Another choice selected: NekoChess's wooden "pok" of a piece placed. */
    SFX_DEATH,   /**< A death: slow descending glides, ending a tritone down. */
    SFX_WIN,     /**< A victory: NekoChess's winning arpeggio. */
    SFX_COUNT
} SfxId;

/** One note: start pitch, end pitch (0 = steady, else a glide), length. */
typedef struct { uint16_t hz, end_hz, ms; } SndNote;

#define SND_MAX_NOTES 16 /**< Longest author sound kept. */

/**
 * @brief Open the audio device (stereo S16) and start the callback.
 * @return 1 on success, 0 if no audio (the book stays silent).
 */
int SND_init(void);

/** @brief Close the audio device (it is only open while a gamebook is). */
void SND_quit(void);

/** @brief Mute or unmute all effects. */
void SND_setEnabled(int on);

/** @brief Start a built-in effect, replacing the one playing. */
void SND_playSFX(SfxId id);

/**
 * @brief Start an author's sound (an event's note list), replacing the one playing.
 * @param count Notes (at most SND_MAX_NOTES are played).
 */
void SND_playNotes(const SndNote *notes, int count);

#endif /* SOUND_H */
