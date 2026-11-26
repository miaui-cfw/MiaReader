/**
 * @file events.h
 * @brief Built-in gamebook events: the death and victory pictures every book
 *        gets unless it brings its own (see book_loader.h, "Events"). An outcome
 *        may have several; the reader shows one of them at random.
 */
#ifndef EVENTS_H
#define EVENTS_H

#define EVENT_ART_W 240 /**< Canvas of every built-in event picture. */
#define EVENT_ART_H 160

/**
 * @brief How many built-in pictures an outcome has.
 * @param outcome EVENT_DEATH, EVENT_VICTORY...
 * @return 0 when it has none.
 */
int event_builtin_count(int outcome);

/**
 * @brief One built-in picture of an outcome (vecart.h commands).
 * @param outcome EVENT_DEATH or EVENT_VICTORY.
 * @param pick    Which one, 0 .. event_builtin_count() - 1.
 * @param w, h    Out: its canvas (always EVENT_ART_W x EVENT_ART_H).
 * @return The command string, or NULL when there is no such picture.
 */
const char *event_builtin_art(int outcome, int pick, int *w, int *h);

#endif /* EVENTS_H */
