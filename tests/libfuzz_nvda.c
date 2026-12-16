/* SPDX-License-Identifier: GPL-2.0-or-later
 * libFuzzer target: the whole NVDA path through the native API, as the add-on
 * drives it (_worker.py): text stream -> prepared fragments -> s3_api_render
 * with the shared calibration -> s3_api_sample_at for each mark. Also settings
 * changes between fragments, cancellation, close/reopen and invalid calls.
 *
 * Input: rate, pitch (Speech Dispatcher scale, signed), inflection, volume,
 * cancel (fragment number at which the request is cancelled, 0 = never),
 * flags (bit 0 close and reopen first, bit 1 invalid calls), then operations:
 * < 200 append (op % 64 + 1 bytes), < 225 mark, < 240 finish,
 * < 250 settings (finish, then the next byte replaces setting op % 4),
 * otherwise spelling on/off. Rendering is slow: inputs are kept short.
 */
#include "api.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    S3Request *request;
    int8_t settings[4]; /* rate, pitch, inflection, volume */
    uint32_t next_mark, fragments, cancel_at;
    int cancelled;
} Pipeline;

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static int32_t S3_CALL prepared(void *context, const char *text, uint32_t bytes,
                                const S3PreparedMark *marks, uint32_t count) {
    Pipeline *p = context;
    if (bytes > 240 || strlen(text) != bytes || p->cancelled)
        abort();
    for (uint32_t i = 0; i < count; i++)
        if (marks[i].index != p->next_mark++ || marks[i].offset > bytes)
            abort();
    if (!bytes) /* Marks with no text: the add-on reports them without rendering. */
        return count ? S3_OK : (abort(), 0);
    if (++p->fragments == p->cancel_at) {
        s3_api_request_cancel(p->request);
        p->cancelled = 1;
    }
    int32_t rate, pitch;
    int expected = p->settings[0] >= -100 && p->settings[0] <= 100 &&
                   p->settings[1] >= -100 && p->settings[1] <= 100;
    if ((s3_api_levels(p->settings[0], p->settings[1], &rate, &pitch) == S3_OK) != expected)
        abort();
    if (!expected) /* The add-on only sends valid settings: clamp as it would. */
        s3_api_levels(clamp(p->settings[0], -100, 100), clamp(p->settings[1], -100, 100),
                      &rate, &pitch);
    if (rate < 0 || rate > 15 || pitch < 0 || pitch > 15)
        abort();
    const int16_t *pcm;
    uint32_t samples;
    int32_t status = s3_api_render(p->request, text, bytes, rate, pitch,
                                   clamp(p->settings[2], -100, 100),
                                   clamp(p->settings[3], -100, 100), &pcm, &samples);
    if (p->cancelled) {
        uint32_t sample;
        if (status != S3_CANCELLED || pcm || samples ||
            s3_api_sample_at(0, &sample) != S3_INVALID)
            abort();
        return S3_CANCELLED;
    }
    if (status != S3_OK || (samples && !pcm))
        abort();
    volatile int16_t sink = 0;
    for (uint32_t i = 0; i < samples; i++)
        sink ^= pcm[i];
    (void)sink;
    uint32_t previous = 0, sample;
    for (uint32_t i = 0; i < count; i++) {
        if (s3_api_sample_at(marks[i].offset, &sample) != S3_OK || sample > samples)
            abort();
        if (marks[i].offset >= (i ? marks[i - 1].offset : 0) && sample < previous)
            abort();
        previous = sample;
    }
    if (s3_api_sample_at(bytes, &sample) != S3_OK || sample > samples ||
        s3_api_sample_at(bytes + 1, &sample) != S3_INVALID || sample)
        abort();
    return S3_OK;
}

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
    if (s3_api_version() != S3_ABI_VERSION || s3_api_open() != S3_OK)
        abort();
    return 0;
}

static void invalid_calls(S3Request *request) {
    static const char nul[] = "a\0b";
    char longest[241];
    memset(longest, 'a', sizeof longest);
    const int16_t *pcm = (const int16_t *)1;
    uint32_t samples = 1, sample = 1;
    int32_t r, q;
    if (s3_api_render(request, longest, 241, 7, 7, 0, 0, &pcm, &samples) != S3_INVALID ||
        pcm || samples ||
        s3_api_render(request, nul, 3, 7, 7, 0, 0, &pcm, &samples) != S3_INVALID ||
        s3_api_render(request, "a", 1, 16, 7, 0, 0, &pcm, &samples) != S3_INVALID ||
        s3_api_render(request, "a", 1, 7, 7, 0, 101, &pcm, &samples) != S3_INVALID ||
        s3_api_render(NULL, "a", 1, 7, 7, 0, 0, &pcm, &samples) != S3_INVALID ||
        s3_api_sample_at(0, &sample) != S3_INVALID || sample ||
        s3_api_sample_at(0, NULL) != S3_INVALID ||
        s3_api_levels(101, 0, &r, &q) != S3_INVALID ||
        s3_api_levels(0, 0, NULL, &q) != S3_INVALID ||
        s3_api_text_create(NULL, NULL, NULL) || s3_api_text_append(NULL, "", 0) != S3_INVALID)
        abort();
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 6 || size > 1024)
        return 0;
    Pipeline p = {.request = s3_api_request_create(), .cancel_at = data[4]};
    memcpy(p.settings, data, 4);
    if (!p.request)
        abort();
    if (data[5] & 1) {
        const int16_t *pcm;
        uint32_t samples, sample;
        if (s3_api_close() != S3_OK || s3_api_close() != S3_STATE ||
            s3_api_render(p.request, "a", 1, 7, 7, 0, 0, &pcm, &samples) != S3_STATE ||
            s3_api_sample_at(0, &sample) != S3_STATE || s3_api_open() != S3_OK ||
            s3_api_open() != S3_BUSY)
            abort();
    }
    if (data[5] & 2)
        invalid_calls(p.request);
    S3TextStream *stream = s3_api_text_create(p.request, prepared, &p);
    if (!stream)
        abort();
    uint32_t created = 0;
    int32_t status = S3_OK;
    for (size_t i = 6; i < size && !status;) {
        unsigned op = data[i++];
        if (op < 200) {
            char buffer[64];
            uint32_t n = op % 64 + 1, m = 0;
            for (; m < n && i < size; i++)
                if (data[i])
                    buffer[m++] = (char)data[i];
            status = s3_api_text_append(stream, buffer, m);
        } else if (op < 225) {
            status = s3_api_text_mark(stream, created++);
        } else if (op < 240) {
            status = s3_api_text_finish(stream);
        } else if (op < 250) {
            status = s3_api_text_finish(stream);
            if (i < size)
                p.settings[op % 4] = (int8_t)data[i++];
        } else {
            status = s3_api_text_finish(stream);
            if (!status) {
                status = s3_api_text_spelling(stream, op & 1);
                if (status == S3_STATE)
                    abort(); /* Buffer is empty right after finish. */
            }
        }
    }
    if (!status)
        status = s3_api_text_finish(stream);
    if (p.cancelled ? status != S3_CANCELLED : status || p.next_mark != created)
        abort();
    s3_api_text_destroy(stream);
    s3_api_request_destroy(p.request);
    return 0;
}
