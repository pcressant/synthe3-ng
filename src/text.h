/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef S3_TEXT_H
#define S3_TEXT_H
#include <stddef.h>
/* Marks own their copied names; offsets count normalized Latin-1 bytes.
 * Emit callbacks borrow text/marks only for their duration. The list may also
 * contain marks beyond the emitted length: process only offsets <= that length.
 * Whitespace-only fragments use emit_mark instead of emit. Callbacks must return
 * 0 on success, 1 on cancellation, or -1 on error. Ordered marks do not split
 * a fragment. No audio, XML or platform dependencies are required. */
typedef struct S3Mark {
    char *name;
    size_t offset;
    struct S3Mark *next;
} S3Mark;
typedef struct {
    char text[241];
    size_t n;
    int status;
    S3Mark *marks, *last_mark;
    int punctuation, spelling, spelling_started;
    /* Set when the client already turned the symbols it wants spoken into
     * words (NVDA). A hyphen it leaves glued before a digit ("toto-2.4") is
     * then a joiner, never a minus sign: it becomes a space instead of the
     * engine's "moins". Speech Dispatcher and Spiel leave this at 0. */
    int client_symbols;
    void *context;
    int (*emit)(void *, const char *, const S3Mark *, size_t);
    int (*emit_mark)(void *, const S3Mark *);
    int (*stop)(void *);
    /* Source tracking (optional to read): source[i] is the index of the input
     * character that produced text[i]. Input characters are counted across
     * appends from source_next (one per decoded UTF-8 sequence); a non-NULL
     * source_map translates that count to another index space (e.g. raw SSML
     * characters). The map is only read during append. */
    size_t source[241];
    size_t source_next, source_cursor;
    const size_t *source_map;
    size_t source_map_len;
} S3Text;
/* Zero-initialize, then set emit/emit_mark and optional stop/context/settings.
 * Append NUL-terminated UTF-8. finish flushes the last fragment; clear releases
 * remaining marks after success, error or cancellation. Objects are independent;
 * callbacks must not recursively modify the same object. */
int s3_text_append(S3Text *, const char *);
int s3_text_mark(S3Text *, const char *);
int s3_text_finish(S3Text *);
void s3_text_clear(S3Text *);
/* Legacy decoder and character names shared with the Linux CHAR/KEY adapter. */
unsigned s3_text_decode(const unsigned char **);
const char *s3_punct_name(unsigned);
#endif
