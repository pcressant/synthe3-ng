/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "dsp.h"
#include "engine.h"
#include "levels.h"
#include "ssml.h"
#include "text.h"
#include <ctype.h>
#include <libxml/parser.h>
#include <math.h>
#include <spd_module_main.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int rate, pitch, pitch_range, volume, punctuation, spelling;
} Settings;
static Settings settings, current;
static int active, stopped, paused, audio_server, closing;
/* Wall-clock budget, independent of pitch, rate and DSP callback frequency.
 * clock_gettime is normally a vDSO read; only actual protocol polls use select.
 * No timer, wake-up or polling when idle: module_loop blocks on the input pipe.
 */
#define INPUT_BUDGET_NS 2000000L
static struct timespec next_input;
static SPDVoice voice = {"Synthé3-ng", "fr", "none"};
static SPDVoice *voices[] = {&voice, NULL};
static int process_input(void) {
    if (!module_process(STDIN_FILENO, 0))
        closing = stopped = 1;
    return stopped;
}
static int poll_input(void) {
    if (stopped)
        return 1;
    struct timespec now = {0};
    if (clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec > next_input.tv_sec ||
        (now.tv_sec == next_input.tv_sec && now.tv_nsec >= next_input.tv_nsec)) {
        process_input();
        next_input = now;
        next_input.tv_nsec += INPUT_BUDGET_NS;
        if (next_input.tv_nsec >= 1000000000L) {
            next_input.tv_sec++;
            next_input.tv_nsec -= 1000000000L;
        }
    }
    return stopped;
}
static void report_mark(const S3Mark *mark) {
    if (stopped)
        return;
    module_report_index_mark((char *)mark->name);
    if (paused && !strncmp((char *)mark->name, "__spd_", 6))
        stopped = 1;
}
static int render(const char *text, const S3Mark *mark, size_t bytes) {
    const int16_t *raw, *pcm;
    size_t n, count;
    if (stopped)
        return 1;
    if (paused) {
        /* After PAUSE libspeechd_module discards all audio: synthesising up to
         * the next __spd_ mark only burns CPU, and delays 704 by the whole text
         * on a loaded machine. Walk this chunk's marks without rendering. */
        for (; mark && mark->offset <= bytes && !stopped; mark = mark->next)
            report_mark(mark);
        return poll_input();
    }
    if (s3_render_modulated(text, s3_rate_level(current.rate), s3_level(current.pitch, S3_PITCH_BASE),
                            current.pitch_range, poll_input, &raw,
                  &n))
        return -1;
    if (poll_input())
        return 1;
    int status = s3_process(raw, n, current.volume, poll_input, &pcm, &count);
    if (status)
        return status;
    if (process_input())
        return 1;
    const uint16_t endian = 1;
    size_t i = 0;
    while (!stopped) {
        size_t boundary = count;
        if (mark && mark->offset <= bytes) {
            boundary = (size_t)nearbyint((double)s3_sample_at(mark->offset) * 22050 / 10000);
            if (boundary > count)
                boundary = count;
            if (boundary <= i) {
                report_mark(mark);
                mark = mark->next;
                continue;
            }
        }
        if (i == count)
            break;
        size_t packet = boundary - i < 1024 ? boundary - i : 1024;
        AudioTrack track = {16, 1, 22050, (int)packet, (short *)(pcm + i)};
        module_tts_output_server(&track,
                                 *(const unsigned char *)&endian ? SPD_AUDIO_LE : SPD_AUDIO_BE);
        i += packet;
    }
    return stopped ? 1 : 0;
}
/* Transport callbacks keep the shared text layer independent of Speech Dispatcher. */
static int emit_text(void *context, const char *value, const S3Mark *marks, size_t bytes) {
    (void)context;
    return render(value, marks, bytes);
}
static int emit_mark(void *context, const S3Mark *mark) {
    (void)context;
    report_mark(mark);
    return stopped ? 1 : 0;
}
static int text_stop(void *context) {
    (void)context;
    return poll_input();
}
static S3Text new_text(void) {
    return (S3Text){.punctuation = current.punctuation, .spelling = current.spelling,
                    .emit = emit_text, .emit_mark = emit_mark, .stop = text_stop};
}
static int text(const char *s) {
    S3Text c = new_text();
    s3_text_append(&c, s);
    s3_text_finish(&c);
    s3_text_clear(&c);
    return c.status;
}
int module_config(const char *file) {
    /* No runtime resources or configurable subprocesses. Reject obsolete options. */
    if (!file)
        return 0;
    FILE *f = fopen(file, "r");
    if (!f)
        return -1;
    char line[1024];
    int result = 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (isspace((unsigned char)*p))
            p++;
        if (*p && *p != '#') {
            result = -1;
            break;
        }
    }
    fclose(f);
    return result;
}
int module_init(char **msg) {
    s3_init();
    s3_dsp_init();
    xmlInitParser();
    module_audio_set_server();
    *msg = strdup("Synthé3-ng C, server audio");
    return 0;
}
SPDVoice **module_list_voices(void) { return voices; }
int module_loop(void) { return module_process(STDIN_FILENO, 1); }
int module_set(const char *var, const char *val) {
    int *dest = NULL;
    if (!strcmp(var, "rate"))
        dest = &settings.rate;
    else if (!strcmp(var, "pitch"))
        dest = &settings.pitch;
    else if (!strcmp(var, "pitch_range"))
        dest = &settings.pitch_range;
    else if (!strcmp(var, "volume"))
        dest = &settings.volume;
    if (dest) {
        char *end;
        long v = strtol(val, &end, 10);
        if (!*val || *end || v < -100 || v > 100)
            return -1;
        *dest = (int)v;
    } else if (!strcmp(var, "punctuation_mode")) {
        if (!strcmp(val, "none"))
            settings.punctuation = 0;
        else if (!strcmp(val, "some"))
            settings.punctuation = 1;
        else if (!strcmp(val, "all") || !strcmp(val, "most"))
            settings.punctuation = 2;
        else
            return -1;
    } else if (!strcmp(var, "spelling_mode")) {
        if (strcmp(val, "on") && strcmp(val, "off"))
            return -1;
        settings.spelling = !strcmp(val, "on");
    }
    return 0;
}
int module_audio_set(const char *var, const char *val) {
    if (!strcmp(var, "audio_output_method")) {
        if (strcmp(val, "server"))
            return -1;
        audio_server = 1;
    }
    return 0;
}
int module_audio_init(char **msg) {
    *msg = strdup("server audio");
    return audio_server ? 0 : -1;
}
int module_loglevel_set(const char *var, const char *val) {
    (void)var;
    (void)val;
    return 0;
}
int module_debug(int enable, const char *file) {
    (void)enable;
    (void)file;
    return 0;
}
int module_stop(void) {
    stopped = 1;
    paused = 0;
    return 0;
}
size_t module_pause(void) {
    /* A late PAUSE must not turn an already accepted STOP into a pause. */
    if (active && !stopped)
        paused = 1;
    return 0;
}
int module_close(void) {
    if (active) {
        /* libspeechd_module may dispatch QUIT inside a synthesis callback.
         * Defer destruction until the engine and DSP have unwound. */
        closing = stopped = 1;
        return 0;
    }
    s3_close();
    s3_dsp_close();
    xmlCleanupParser();
    return 0;
}
void module_speak_sync(const char *data, size_t bytes, SPDMessageType type) {
    if (active || !bytes || bytes > 1024 * 1024 || memchr(data, 0, bytes)) {
        module_speak_error();
        return;
    }
    active = 1;
    stopped = paused = 0;
    next_input = (struct timespec){0};
    current = settings;
    module_speak_ok();
    module_report_event_begin();
    int status = 0;
    if (type == SPD_MSGTYPE_CHAR || type == SPD_MSGTYPE_KEY) {
        static const char *keys[][2] = {{"space", "espace"},
                                        {"Return", "entrée"},
                                        {"Tab", "tabulation"},
                                        {"Escape", "échappement"},
                                        {"BackSpace", "retour arrière"}};
        const char *value = data;
        for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++)
            if (!strcmp(data, keys[i][0]))
                value = keys[i][1];
        const unsigned char *p = (const unsigned char *)value;
        unsigned code = s3_text_decode(&p);
        const char *name = !*p ? s3_punct_name(code) : NULL;
        status = text(name ? name : value);
    } else if (!memchr(data, '<', bytes) && !memchr(data, '&', bytes)) {
        status = text(data);
    } else {
        S3Text chunk = new_text();
        status = s3_ssml_feed(&chunk, data, bytes);
        if (!status)
            status = s3_text_finish(&chunk);
        s3_text_clear(&chunk);
    }
    if (closing) {
        active = 0;
        module_close();
        exit(0); /* QUIT was already acknowledged by the native library. */
    }
    if (stopped && paused)
        module_report_event_pause();
    else if (stopped || status)
        module_report_event_stop();
    else
        module_report_event_end();
    active = 0;
}
