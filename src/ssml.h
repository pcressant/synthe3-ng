/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef S3_SSML_H
#define S3_SSML_H
#include "text.h"
#include <stddef.h>
/* Feed SSML (wrapped in a synthetic root) to chunk: text nodes are appended,
 * <mark name> becomes a text mark, other elements are walked. Malformed or DTD
 * input falls back to tag stripping. Cancellation polls chunk->stop. Does not
 * finish or clear chunk. Returns 0, 1 (cancelled) or -1. Call xmlInitParser()
 * once beforehand. */
int s3_ssml_feed(S3Text *chunk, const char *data, size_t bytes);
#endif
