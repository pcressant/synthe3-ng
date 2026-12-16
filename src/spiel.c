/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Spiel speech provider (org.freedesktop.Speech.Provider) on the session bus.
 * D-Bus runs on the main thread; one worker owns the engine and DSP and
 * renders requests in arrival order. Each request writes the audio/x-spiel
 * stream to the pipe received with Synthesize: a 4-byte "0.01" header, then
 * audio chunks (type 1, uint32 size, PCM) and events (type 2, packed event
 * data, name): word and sentence events carry [start, end) character offsets
 * in the submitted text, SSML tags included; marks carry their name.
 * Closing the read end cancels the request. */
#define _POSIX_C_SOURCE 200809L
#include "dsp.h"
#include "engine.h"
#include "levels.h"
#include "ssml.h"
#include "text.h"
#include <ctype.h>
#include <errno.h>
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <libxml/parser.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BUS_NAME "org.synthe3ng.Speech.Provider"
#define OBJECT_PATH "/org/synthe3ng/Speech/Provider"
#define VOICE_ID BUS_NAME ".Voice.Michel"
#define OUTPUT_RATE 22050
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
#define FORMAT "audio/x-spiel,format=S16LE,channels=1,rate=22050"
#else
#define FORMAT "audio/x-spiel,format=S16BE,channels=1,rate=22050"
#endif
#define FEATURE_EVENTS_WORD 0x1u
#define FEATURE_EVENTS_SENTENCE 0x2u
#define FEATURE_EVENTS_SSML_MARK 0x8u
#define CHUNK_AUDIO 1
#define CHUNK_EVENT 2
#define EVENT_WORD 1
#define EVENT_SENTENCE 2
#define EVENT_MARK 4
#define MAX_TEXT (1024 * 1024)
#define PACKET 4096
/* Same wall-clock polling budget as the Speech Dispatcher module. */
#define POLL_BUDGET_NS 2000000L

static const char introspection[] =
    "<node>"
    " <interface name='org.freedesktop.Speech.Provider'>"
    "  <method name='Synthesize'>"
    "   <arg type='h' name='pipe_fd' direction='in'/>"
    "   <arg type='s' name='text' direction='in'/>"
    "   <arg type='s' name='voice_id' direction='in'/>"
    "   <arg type='d' name='pitch' direction='in'/>"
    "   <arg type='d' name='rate' direction='in'/>"
    "   <arg type='b' name='is_ssml' direction='in'/>"
    "   <arg type='s' name='language' direction='in'/>"
    "  </method>"
    "  <property type='a(ssstas)' name='Voices' access='read'/>"
    "  <property type='s' name='Name' access='read'/>"
    " </interface>"
    "</node>";

typedef struct {
    int fd;
    char *text;
    double pitch, rate;
    gboolean ssml;
} Job;

/* State of the request being rendered; touched only by the worker. */
static struct {
    int fd, failed, rate, pitch;
    struct timespec next_poll;
    size_t prefix;         /* characters skipped before the parsed SSML */
    size_t *ends, nends;   /* sentence ends (exclusive), in characters */
    size_t total;          /* characters in the submitted text */
    size_t sentence_end;   /* end of the sentence being spoken; 0 before */
} current;
static GAsyncQueue *jobs;
static GMainLoop *loop;

/* Spiel multiplier (1.0 = default) to the Speech Dispatcher scale, on a
 * logarithmic axis: 0.5 -> -100, 1 -> 0, 2 -> 100. Invalid values -> 0. */
static int spd_scale(double factor) {
    if (!(factor > 0) || !isfinite(factor))
        return 0;
    double value = 100 * log2(factor);
    return (int)lround(value < -100 ? -100 : value > 100 ? 100 : value);
}
static int write_all(const void *data, size_t n) {
    const char *p = data;
    while (n && !current.failed) {
        ssize_t w = write(current.fd, p, n);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            current.failed = 1; /* EPIPE: the client closed the stream. */
        else {
            p += w;
            n -= (size_t)w;
        }
    }
    return current.failed;
}
static void put_u32(unsigned char *p, uint32_t v) {
    memcpy(p, &v, 4); /* Host order, as libspeechprovider writes it. */
}
static int send_audio(const int16_t *pcm, size_t samples) {
    unsigned char head[5] = {CHUNK_AUDIO};
    put_u32(head + 1, (uint32_t)(samples * 2));
    return write_all(head, sizeof head) || write_all(pcm, samples * 2);
}
static int send_event(int type, size_t start, size_t end, const char *name) {
    size_t len = strlen(name);
    unsigned char head[14] = {CHUNK_EVENT, (unsigned char)type};
    put_u32(head + 2, (uint32_t)start);
    put_u32(head + 6, (uint32_t)end);
    put_u32(head + 10, (uint32_t)len);
    return write_all(head, sizeof head) || write_all(name, len);
}
/* Marks carry no text range: range_start = range_end = 0. */
static int send_mark(const char *name) {
    return send_event(EVENT_MARK, 0, 0, name);
}
static int lead(char ch) {
    return ((unsigned char)ch & 0xc0) != 0x80;
}
static int closing(gunichar c) {
    return c == '.' || c == '!' || c == '?' || c == 0x2026 || c == '"' || c == '\'' ||
           c == ')' || c == ']' || c == 0xbb || c == 0x201d;
}
/* Sentence ends in the submitted text: after . ! ? or an ellipsis, plus any
 * closing punctuation or quotes, when followed by a space, a tag or the end.
 * Tags (SSML only) are skipped. Offsets are exclusive, in characters. */
static void find_sentences(const char *text, gboolean ssml) {
    size_t chars = 0, n = 0, capacity = 16;
    size_t *ends = g_new(size_t, capacity);
    for (const char *p = text; *p;) {
        if (ssml && p[0] == '<' && p[1] == '?') {
            /* Processing instruction: ends at the first ?>, quotes included. */
            const char *end = strstr(p + 2, "?>");
            end = end ? end + 2 : p + strlen(p);
            chars += (size_t)g_utf8_strlen(p, end - p);
            p = end;
            continue;
        }
        if (ssml && *p == '<') {
            char quote = 0;
            for (; *p && (quote || *p != '>'); p++) {
                chars += lead(*p);
                if (quote ? *p == quote : *p == '"' || *p == '\'')
                    quote = quote ? 0 : *p;
            }
            if (*p) {
                chars++;
                p++;
            }
            continue;
        }
        gunichar c = g_utf8_get_char(p);
        p = g_utf8_next_char(p);
        chars++;
        if (c != '.' && c != '!' && c != '?' && c != 0x2026)
            continue;
        while (closing(g_utf8_get_char(p))) {
            p = g_utf8_next_char(p);
            chars++;
        }
        c = g_utf8_get_char(p);
        if (!c || g_unichar_isspace(c) || (ssml && c == '<')) {
            if (n == capacity)
                ends = g_renew(size_t, ends, capacity *= 2);
            ends[n++] = chars;
        }
    }
    current.ends = ends;
    current.nends = n;
    current.total = chars;
}
static int sentence_for(size_t start) {
    if (current.sentence_end && start < current.sentence_end)
        return 0;
    size_t end = current.total;
    for (size_t k = 0; k < current.nends; k++)
        if (current.ends[k] > start) {
            end = current.ends[k];
            break;
        }
    current.sentence_end = end;
    return send_event(EVENT_SENTENCE, start, end, "");
}
/* Same separators as the engine's automatic word markers. */
static int separator(char ch) {
    return ch == ' ' || ch == '\n' || ch == '\r';
}
static int word_char(char ch) {
    unsigned char u = (unsigned char)ch;
    return (u < 128 && isalnum(u)) || (u >= 0xc0 && u != 0xd7 && u != 0xf7);
}
/* Cancelled when a write failed or the reader went away (POLLERR on a pipe
 * whose read end is closed). Checked at most every POLL_BUDGET_NS. */
static int engine_stop(void) {
    if (current.failed)
        return 1;
    struct timespec now = {0};
    if (clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec > current.next_poll.tv_sec ||
        (now.tv_sec == current.next_poll.tv_sec && now.tv_nsec >= current.next_poll.tv_nsec)) {
        struct pollfd p = {current.fd, 0, 0};
        if (poll(&p, 1, 0) > 0 && (p.revents & (POLLERR | POLLHUP | POLLNVAL)))
            current.failed = 1;
        current.next_poll = now;
        current.next_poll.tv_nsec += POLL_BUDGET_NS;
        if (current.next_poll.tv_nsec >= 1000000000L) {
            current.next_poll.tv_sec++;
            current.next_poll.tv_nsec -= 1000000000L;
        }
    }
    return current.failed;
}
static int text_stop(void *context) {
    (void)context;
    return engine_stop();
}
static int emit_mark(void *context, const S3Mark *mark) {
    (void)context;
    return send_mark(mark->name);
}
typedef struct {
    size_t byte, start, end;
} Word;
static size_t sample_of(size_t byte, size_t count) {
    size_t at = (size_t)nearbyint((double)s3_sample_at(byte) * OUTPUT_RATE / 10000);
    return at < count ? at : count;
}
static int emit_text(void *context, const char *text, const S3Mark *mark, size_t bytes) {
    const S3Text *chunk = context;
    const int16_t *raw, *pcm;
    size_t n, count;
    if (s3_render_modulated(text, current.rate, current.pitch, 0, engine_stop, &raw, &n))
        return current.failed ? 1 : -1;
    if (engine_stop())
        return 1;
    int status = s3_process(raw, n, 0, engine_stop, &pcm, &count);
    if (status)
        return status;
    /* Words of this fragment, trimmed of edge punctuation, with their range in
     * the submitted text. text aliases chunk->text, so chunk->source applies. */
    static Word words[241];
    size_t nwords = 0;
    for (size_t b = 0; b < bytes;) {
        while (b < bytes && separator(text[b]))
            b++;
        size_t e = b;
        while (e < bytes && !separator(text[e]))
            e++;
        size_t first = b, last = e;
        while (first < last && !word_char(text[first]))
            first++;
        while (last > first && !word_char(text[last - 1]))
            last--;
        if (first < last)
            words[nwords++] = (Word){b, current.prefix + chunk->source[first],
                                     current.prefix + chunk->source[last - 1] + 1};
        b = e;
    }
    /* Events in text order, each sent just before the audio it precedes. */
    size_t i = 0, w = 0;
    while (!current.failed) {
        size_t mark_at = mark && mark->offset <= bytes ? mark->offset : SIZE_MAX;
        size_t word_at = w < nwords ? words[w].byte : SIZE_MAX;
        size_t boundary = count;
        if (mark_at != SIZE_MAX || word_at != SIZE_MAX) {
            boundary = sample_of(mark_at <= word_at ? mark_at : word_at, count);
            if (boundary <= i) {
                if (mark_at <= word_at) {
                    send_mark(mark->name);
                    mark = mark->next;
                } else {
                    if (!sentence_for(words[w].start))
                        send_event(EVENT_WORD, words[w].start, words[w].end, "");
                    w++;
                }
                continue;
            }
        }
        if (i == count)
            break;
        size_t packet = boundary - i < PACKET ? boundary - i : PACKET;
        send_audio(pcm + i, packet);
        i += packet;
    }
    return current.failed ? 1 : 0;
}
static void speak(Job *job) {
    current.fd = job->fd;
    current.failed = 0;
    current.next_poll = (struct timespec){0};
    current.rate = s3_rate_level(spd_scale(job->rate));
    current.pitch = s3_level(spd_scale(job->pitch), S3_PITCH_BASE);
    current.prefix = 0;
    current.sentence_end = 0;
    find_sentences(job->text, job->ssml);
    if (write_all("0.01", 4)) {
        g_free(current.ends);
        return;
    }
    /* No punctuation names: clients such as screen readers handle symbols. */
    static S3Text chunk;
    chunk = (S3Text){.emit = emit_text, .emit_mark = emit_mark, .stop = text_stop};
    chunk.context = &chunk;
    const char *data = job->text;
    int status;
    if (job->ssml) {
        /* The synthetic root wrapper cannot follow an XML declaration. */
        while (*data == ' ' || *data == '\t' || *data == '\r' || *data == '\n')
            data++;
        if (!strncmp(data, "<?xml", 5) && strstr(data, "?>"))
            data = strstr(data, "?>") + 2;
        current.prefix = (size_t)g_utf8_strlen(job->text, data - job->text);
        status = s3_ssml_feed(&chunk, data, strlen(data));
    } else
        status = s3_text_append(&chunk, data);
    if (!status)
        s3_text_finish(&chunk);
    s3_text_clear(&chunk);
    g_free(current.ends);
}
static gpointer worker(gpointer unused) {
    (void)unused;
    s3_init();
    s3_dsp_init();
    for (;;) {
        Job *job = g_async_queue_pop(jobs);
        speak(job);
        close(job->fd);
        g_free(job->text);
        g_free(job);
    }
    return NULL;
}
static void method_call(GDBusConnection *connection, const gchar *sender, const gchar *path,
                        const gchar *interface, const gchar *method, GVariant *parameters,
                        GDBusMethodInvocation *invocation, gpointer data) {
    (void)connection, (void)sender, (void)path, (void)interface, (void)data;
    if (strcmp(method, "Synthesize")) {
        g_dbus_method_invocation_return_dbus_error(invocation,
            "org.freedesktop.DBus.Error.UnknownMethod", "Unknown method");
        return;
    }
    gint32 index;
    const gchar *text, *voice, *language;
    gdouble pitch, rate;
    gboolean ssml;
    g_variant_get(parameters, "(h&s&sddb&s)", &index, &text, &voice, &pitch, &rate, &ssml,
                  &language);
    if (*voice && strcmp(voice, VOICE_ID)) {
        g_dbus_method_invocation_return_dbus_error(invocation,
            "org.freedesktop.DBus.Error.InvalidArgs", "Unknown voice");
        return;
    }
    if (strlen(text) > MAX_TEXT) {
        g_dbus_method_invocation_return_dbus_error(invocation,
            "org.freedesktop.DBus.Error.LimitsExceeded", "Text too long");
        return;
    }
    GUnixFDList *fds = g_dbus_message_get_unix_fd_list(
        g_dbus_method_invocation_get_message(invocation));
    GError *error = NULL;
    int fd = fds ? g_unix_fd_list_get(fds, index, &error) : -1;
    if (fd < 0) {
        g_dbus_method_invocation_return_dbus_error(invocation,
            "org.freedesktop.DBus.Error.InvalidArgs", error ? error->message : "Missing fd");
        g_clear_error(&error);
        return;
    }
    Job *job = g_new(Job, 1);
    *job = (Job){fd, g_strdup(text), pitch, rate, ssml};
    g_async_queue_push(jobs, job);
    g_dbus_method_invocation_return_value(invocation, NULL);
}
static GVariant *get_property(GDBusConnection *connection, const gchar *sender,
                              const gchar *path, const gchar *interface, const gchar *name,
                              GError **error, gpointer data) {
    (void)connection, (void)sender, (void)path, (void)interface, (void)data;
    if (!strcmp(name, "Name"))
        return g_variant_new_string("Synthé3-ng");
    if (!strcmp(name, "Voices")) {
        const gchar *languages[] = {"fr", "fr-FR", NULL};
        GVariantBuilder voices;
        g_variant_builder_init(&voices, G_VARIANT_TYPE("a(ssstas)"));
        g_variant_builder_add(&voices, "(ssst^as)", "Michel", VOICE_ID, FORMAT,
                              (guint64)(FEATURE_EVENTS_WORD | FEATURE_EVENTS_SENTENCE |
                                         FEATURE_EVENTS_SSML_MARK), languages);
        return g_variant_builder_end(&voices);
    }
    g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "Unknown property");
    return NULL;
}
static const GDBusInterfaceVTable vtable = {method_call, get_property, NULL, {0}};
static void bus_acquired(GDBusConnection *connection, const gchar *name, gpointer data) {
    (void)name;
    GDBusNodeInfo *node = data;
    GError *error = NULL;
    if (!g_dbus_connection_register_object(connection, OBJECT_PATH, node->interfaces[0],
                                           &vtable, NULL, NULL, &error)) {
        g_printerr("synthe3-ng-spiel: %s\n", error->message);
        g_error_free(error);
        g_main_loop_quit(loop);
    }
}
static void name_lost(GDBusConnection *connection, const gchar *name, gpointer data) {
    (void)data;
    /* Silent when the bus itself went away (end of session). */
    if (connection && !g_dbus_connection_is_closed(connection))
        g_printerr("synthe3-ng-spiel: cannot own %s\n", name);
    g_main_loop_quit(loop);
}
int main(void) {
    signal(SIGPIPE, SIG_IGN);
    xmlInitParser();
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(introspection, NULL);
    jobs = g_async_queue_new();
    loop = g_main_loop_new(NULL, FALSE);
    g_thread_unref(g_thread_new("synthesis", worker, NULL));
    /* When activated, register on the bus that started us, not on whatever
     * session address the activating daemon inherited. */
    GBusType bus = g_getenv("DBUS_STARTER_ADDRESS") ? G_BUS_TYPE_STARTER : G_BUS_TYPE_SESSION;
    guint owner = g_bus_own_name(bus, BUS_NAME, G_BUS_NAME_OWNER_FLAGS_NONE,
                                 bus_acquired, NULL, name_lost, node, NULL);
    g_main_loop_run(loop);
    g_bus_unown_name(owner);
    return 1;
}
