/* SPDX-License-Identifier: GPL-2.0-or-later
 * libFuzzer target: text preparation alone (UTF-8 decoding, punctuation,
 * spelling, 240-byte splitting, marks). Each input is a list of operations.
 */
#include "text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    size_t next_mark; /* marks are named by their creation order */
    int cancel;
} Sink;

static void check_marks(Sink *s, const S3Mark *m, size_t limit) {
    size_t previous = 0;
    for (; m && m->offset <= limit; m = m->next) {
        size_t index = strtoul(m->name, NULL, 10);
        if (index != s->next_mark++ || m->offset < previous)
            abort();
        previous = m->offset;
    }
}
static int emit(void *context, const char *text, const S3Mark *marks, size_t n) {
    if (!n || n > 240 || strlen(text) != n)
        abort();
    check_marks(context, marks, n);
    return 0;
}
static int emit_mark(void *context, const S3Mark *mark) {
    Sink *s = context;
    if (strtoul(mark->name, NULL, 10) != s->next_mark++)
        abort();
    return 0;
}
static int stop(void *context) { return ((Sink *)context)->cancel; }

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (!size)
        return 0;
    Sink sink = {0};
    S3Text text = {.context = &sink, .emit = emit, .emit_mark = emit_mark, .stop = stop};
    text.punctuation = data[0] % 3;
    text.spelling = data[0] / 3 % 2;
    size_t i = 1, created = 0;
    char buffer[257], name[24];
    while (i < size && !text.status) {
        unsigned op = data[i++];
        if (op < 200) {
            size_t n = op % 64 + 1, m = 0;
            for (; m < n && i < size; i++)
                if (data[i])
                    buffer[m++] = (char)data[i];
            buffer[m] = 0;
            s3_text_append(&text, buffer);
        } else if (op < 230) {
            snprintf(name, sizeof(name), "%zu", created++);
            s3_text_mark(&text, name);
        } else if (op < 250) {
            s3_text_finish(&text);
        } else if (op < 255) {
            if (!text.n && !text.marks)
                text.spelling = !text.spelling;
        } else
            sink.cancel = 1;
    }
    int status = s3_text_finish(&text);
    if (status < -1 || status > 1 || (!status && sink.next_mark != created))
        abort();
    s3_text_clear(&text);
    return 0;
}
