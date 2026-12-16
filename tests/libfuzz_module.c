/* SPDX-License-Identifier: GPL-2.0-or-later
 * libFuzzer target: the Speech Dispatcher module (message types, SSML parsing,
 * malformed-markup fallback, settings, marks, audio packets, STOP/PAUSE).
 * module.c is included unchanged; libspeechd_module is replaced by checking
 * stubs. The engine is a fast fake unless the input asks for the real one
 * (short inputs only: the real engine is ~100x slower under instrumentation).
 *
 * Input: type, punctuation, spelling, rate, pitch, pitch_range, volume,
 * event (bits 0-1 kind, bits 2-7 poll number, 0 = none), flags, then message.
 */
#define s3_render_modulated fake_render_modulated
#define s3_process fake_process
#define s3_sample_at fake_sample_at
#include "../src/module.c"
#undef s3_render_modulated
#undef s3_process
#undef s3_sample_at

int s3_render_modulated(const char *, int, int, int, int (*)(void), const int16_t **, size_t *);
int s3_process(const int16_t *, size_t, int, int (*)(void), const int16_t **, size_t *);
size_t s3_sample_at(size_t);

static int real_engine;
static unsigned polls, event_at, event_kind;
static int spoke_ok, spoke_error, begins, ends;
static size_t render_length;
static int16_t fake_pcm[240 * 50], fake_out[240 * 111];

int fake_render_modulated(const char *text, int rate, int pitch, int range, int (*stop)(void),
                          const int16_t **pcm, size_t *count) {
    size_t n = strlen(text);
    if (n > 240 || rate < 0 || rate > 15 || pitch < 0 || pitch > 15 || range < -100 ||
        range > 100)
        abort();
    if (real_engine)
        return s3_render_modulated(text, rate, pitch, range, stop, pcm, count);
    for (size_t i = 0; i < n; i++)
        if (!(i & 15) && stop && stop()) {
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
    if (volume < -100 || volume > 100)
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

/* libspeechd_module stubs. */
int module_process(int fd, int block) {
    (void)fd;
    if (block)
        abort();
    if (event_at && ++polls == event_at) {
        if (event_kind == 1)
            module_pause();
        else if (event_kind == 2) {
            module_pause();
            event_at += 3; /* a STOP shortly after the PAUSE */
            event_kind = 0;
        } else
            module_stop();
    }
    return 1;
}
void module_audio_set_server(void) {}
void module_speak_ok(void) { spoke_ok++; }
void module_speak_error(void) { spoke_error++; }
void module_report_event_begin(void) {
    if (!spoke_ok || begins++)
        abort();
}
static void end_event(void) {
    if (!begins || ends++)
        abort();
}
void module_report_event_end(void) { end_event(); }
void module_report_event_stop(void) { end_event(); }
void module_report_event_pause(void) { end_event(); }
void module_report_icon(const char *icon) { (void)icon; }
void module_report_index_mark(const char *mark) {
    if (!mark || !*mark || strpbrk(mark, "\r\n") || ends)
        abort();
}
void module_tts_output_server(const AudioTrack *track, AudioFormat format) {
    (void)format;
    if (track->bits != 16 || track->num_channels != 1 || track->sample_rate != 22050 ||
        track->num_samples <= 0 || track->num_samples > 1024 || ends)
        abort();
    volatile short sink = 0;
    for (int i = 0; i < track->num_samples; i++)
        sink ^= track->samples[i];
    (void)sink;
}

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
    char *msg = NULL;
    if (module_init(&msg))
        abort();
    free(msg);
    if (module_audio_set("audio_output_method", "server") || module_audio_init(&msg))
        abort();
    free(msg);
    return 0;
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static const SPDMessageType types[] = {SPD_MSGTYPE_TEXT, SPD_MSGTYPE_SOUND_ICON,
                                           SPD_MSGTYPE_CHAR, SPD_MSGTYPE_KEY, SPD_MSGTYPE_SPELL};
    static const char *punctuation[] = {"none", "some", "most", "all", "bad"};
    static const char *spelling[] = {"off", "on", "bad"};
    if (size < 9 || size > 65536)
        return 0;
    /* Settings start from defaults: a rejected value must not depend on history. */
    const char *names[] = {"rate", "pitch", "pitch_range", "volume"};
    char value[8];
    for (int i = 0; i < 4; i++) {
        module_set(names[i], "0");
        snprintf(value, sizeof(value), "%d", (signed char)data[3 + i]);
        int expected = (signed char)data[3 + i] >= -100 && (signed char)data[3 + i] <= 100 ? 0 : -1;
        if (module_set(names[i], value) != expected)
            abort();
    }
    module_set("punctuation_mode", "none");
    module_set("spelling_mode", "off");
    if ((module_set("punctuation_mode", punctuation[data[1] % 5]) != 0) != (data[1] % 5 == 4))
        abort();
    if ((module_set("spelling_mode", spelling[data[2] % 3]) != 0) != (data[2] % 3 == 2))
        abort();
    event_kind = data[7] & 3;
    event_at = data[7] >> 2;
    polls = 0;
    real_engine = (data[8] & 1) && size <= 9 + 48;
    spoke_ok = spoke_error = begins = ends = 0;
    /* libspeechd_module hands over a NUL-terminated copy. */
    char *message = malloc(size - 9 + 1);
    if (!message)
        abort();
    memcpy(message, data + 9, size - 9);
    message[size - 9] = 0;
    module_speak_sync(message, size - 9, types[data[0] % 5]);
    free(message);
    if (spoke_ok + spoke_error != 1 || (spoke_ok && (begins != 1 || ends != 1)) ||
        (spoke_error && begins))
        abort();
    return 0;
}
