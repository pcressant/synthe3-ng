/* SPDX-License-Identifier: GPL-2.0-or-later
 * libFuzzer target: the NVDA text path through the native API (UTF-8 stream,
 * marks, spelling, finish). Fragments are checked, not rendered: rendering is
 * covered by libfuzz_render.c and would cost two orders of magnitude here.
 */
#include "api.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t next_mark;
} Pipeline;

static int32_t S3_CALL prepared(void *context, const char *text, uint32_t bytes,
                                const S3PreparedMark *marks, uint32_t count) {
    Pipeline *p = context;
    if (bytes > 240 || strlen(text) != bytes)
        abort();
    for (uint32_t i = 0; i < count; i++) {
        if (marks[i].index != p->next_mark++ || marks[i].offset > bytes)
            abort();
    }
    return S3_OK;
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size > 4096)
        return 0;
    Pipeline p = {0};
    S3Request *request = s3_api_request_create();
    S3TextStream *stream = request ? s3_api_text_create(request, prepared, &p) : NULL;
    if (!stream)
        abort();
    uint32_t created = 0;
    int32_t status = S3_OK;
    for (size_t i = 0; i < size && !status;) {
        unsigned op = data[i++];
        if (op < 200) {
            char buffer[64];
            uint32_t n = op % 64 + 1, m = 0;
            for (; m < n && i < size; i++)
                if (data[i])
                    buffer[m++] = (char)data[i];
            status = s3_api_text_append(stream, buffer, m);
        } else if (op < 230) {
            status = s3_api_text_mark(stream, created++);
        } else if (op < 250) {
            status = s3_api_text_finish(stream);
        } else {
            status = s3_api_text_spelling(stream, op & 1);
            if (status == S3_STATE)
                status = S3_OK;
        }
    }
    if (status || s3_api_text_finish(stream) || p.next_mark != created)
        abort();
    s3_api_text_destroy(stream);
    s3_api_request_destroy(request);
    return 0;
}
