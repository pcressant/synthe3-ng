/* SPDX-License-Identifier: GPL-2.0-or-later
 * libFuzzer target: the Spiel provider without D-Bus. spiel.c is included
 * unchanged and speak() is called directly, as the worker does for each
 * Synthesize request; the audio/x-spiel stream it writes is then checked:
 * header, audio chunks, word and sentence ranges inside the submitted text,
 * marks only for SSML. The engine is a fast fake unless the input asks for the
 * real one (short inputs only, as in libfuzz_module.c).
 *
 * Input: flags (bit 0 SSML, bit 1 real engine, bit 2 reader already closed),
 * rate, pitch (an index into odd Spiel factors, or a factor in 1/64), then the
 * text (D-Bus strings are valid UTF-8 without NUL: other inputs are skipped).
 */
#define main spiel_main
#define s3_render_modulated fake_render_modulated
#define s3_process fake_process
#define s3_sample_at fake_sample_at
#include "../src/spiel.c"
#undef main
#undef s3_render_modulated
#undef s3_process
#undef s3_sample_at
#include <stdlib.h>

int s3_render_modulated(const char *, int, int, int, int (*)(void), const int16_t **, size_t *);
int s3_process(const int16_t *, size_t, int, int (*)(void), const int16_t **, size_t *);
size_t s3_sample_at(size_t);
int memfd_create(const char *, unsigned);

static int real_engine;
static size_t render_length;
static int16_t fake_pcm[240 * 50], fake_out[240 * 111];

int fake_render_modulated(const char *text, int rate, int pitch, int range, int (*stop)(void),
                          const int16_t **pcm, size_t *count) {
    size_t n = strlen(text);
    if (n > 240 || rate < 0 || rate > 15 || pitch < 0 || pitch > 15 || range)
        abort();
    if (real_engine)
        return s3_render_modulated(text, rate, pitch, range, stop, pcm, count);
    if (stop && stop()) {
        *pcm = fake_pcm;
        *count = 0;
        return 0;
    }
    for (size_t i = 0; i < n * 50; i++)
        fake_pcm[i] = (int16_t)(text[i / 50] * 64);
    render_length = n;
    *pcm = fake_pcm;
    *count = n * 50;
    return 0;
}
size_t fake_sample_at(size_t offset) {
    if (real_engine)
        return s3_sample_at(offset);
    return (offset > render_length ? render_length : offset) * 50;
}
int fake_process(const int16_t *pcm, size_t n, int volume, int (*stop)(void),
                 const int16_t **out, size_t *count) {
    if (volume)
        abort();
    if (real_engine)
        return s3_process(pcm, n, volume, stop, out, count);
    if (stop && stop())
        return 1;
    size_t m = (size_t)nearbyint((double)n * 22050 / 10000);
    for (size_t i = 0; i < m; i++)
        fake_out[i] = pcm[i * 10000 / 22050];
    *out = fake_out;
    *count = m;
    return 0;
}

static int out_fd;
static unsigned char *stream_data;
static size_t stream_capacity;

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
    signal(SIGPIPE, SIG_IGN);
    xmlInitParser();
    s3_init();
    s3_dsp_init();
    out_fd = memfd_create("spiel", 0);
    if (out_fd < 0)
        abort();
    return 0;
}

static uint32_t get_u32(const unsigned char *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

/* Walks the audio/x-spiel stream written by speak(). */
static void check_stream(const unsigned char *s, size_t n, size_t total, int ssml) {
    if (n < 4 || memcmp(s, "0.01", 4))
        abort();
    size_t last_word = 0;
    for (size_t i = 4; i < n;) {
        if (s[i] == CHUNK_AUDIO) {
            if (n - i < 5)
                abort();
            uint32_t bytes = get_u32(s + i + 1);
            if (!bytes || bytes % 2 || bytes > PACKET * 2 || bytes > n - i - 5)
                abort();
            i += 5 + bytes;
        } else if (s[i] == CHUNK_EVENT) {
            if (n - i < 14)
                abort();
            int type = s[i + 1];
            uint32_t start = get_u32(s + i + 2), end = get_u32(s + i + 6), len = get_u32(s + i + 10);
            if (len > n - i - 14)
                abort();
            const unsigned char *name = s + i + 14;
            if (type == EVENT_WORD) {
                if (len || start >= end || end > total || start < last_word)
                    abort();
                last_word = start;
            } else if (type == EVENT_SENTENCE) {
                if (len || start >= end || end > total)
                    abort();
            } else if (type == EVENT_MARK) {
                if (!ssml || start || end || !len || memchr(name, 0, len) ||
                    memchr(name, '\n', len) || memchr(name, '\r', len))
                    abort();
            } else
                abort();
            i += 14 + len;
        } else
            abort();
    }
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static const double factors[] = {1, 0.5, 2, 0, -1, NAN, INFINITY, -INFINITY, 1e-300,
                                     1e300, 0.75, 1.5, 3, 0.25, 0.999, 1.001};
    if (size < 3 || size > 65536)
        return 0;
    const char *text = (const char *)data + 3;
    size_t bytes = size - 3;
    if (memchr(text, 0, bytes) || !g_utf8_validate(text, (gssize)bytes, NULL))
        return 0;
    Job job = {.text = g_strndup(text, bytes), .ssml = data[0] & 1};
    job.rate = data[1] < 16 ? factors[data[1]] : data[1] / 64.0;
    job.pitch = data[2] < 16 ? factors[data[2]] : data[2] / 64.0;
    real_engine = (data[0] & 2) && bytes <= 48;
    int closed = data[0] & 4, pipe_fds[2];
    if (closed) {
        if (pipe(pipe_fds))
            abort();
        close(pipe_fds[0]);
        job.fd = pipe_fds[1];
    } else {
        if (ftruncate(out_fd, 0) || lseek(out_fd, 0, SEEK_SET))
            abort();
        job.fd = out_fd;
    }
    speak(&job);
    if (closed)
        close(job.fd);
    else {
        off_t n = lseek(out_fd, 0, SEEK_CUR);
        if (n < 0)
            abort();
        if ((size_t)n > stream_capacity) {
            stream_capacity = (size_t)n;
            stream_data = realloc(stream_data, stream_capacity);
            if (!stream_data)
                abort();
        }
        if (pread(out_fd, stream_data, (size_t)n, 0) != n)
            abort();
        check_stream(stream_data, (size_t)n, (size_t)g_utf8_strlen(job.text, -1), job.ssml);
    }
    g_free(job.text);
    return 0;
}
