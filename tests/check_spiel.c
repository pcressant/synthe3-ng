/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Minimal Spiel client: calls Synthesize on the session bus and decodes the
 * audio/x-spiel stream. Prints "word START END SAMPLE",
 * "sentence START END SAMPLE" and "mark NAME SAMPLE" per event, then
 * "samples N" and "crc HEX" (FNV-1a over the PCM bytes).
 * Usage: check_spiel [-s] [-r RATE] [-p PITCH] [-v VOICE] [-c] TEXT
 * -s: SSML, -c: close the stream right after the header (cancellation). */
#define _POSIX_C_SOURCE 200809L
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int read_all(int fd, void *buf, size_t n) {
    char *p = buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r <= 0)
            return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}
static int fail(const char *what) {
    fprintf(stderr, "check_spiel: %s\n", what);
    return 1;
}
int main(int argc, char **argv) {
    gboolean ssml = FALSE, cancel = FALSE;
    double rate = 1, pitch = 1;
    const char *voice = "org.synthe3ng.Speech.Provider.Voice.Michel";
    int opt;
    while ((opt = getopt(argc, argv, "sr:p:v:c")) != -1) {
        if (opt == 's')
            ssml = TRUE;
        else if (opt == 'r')
            rate = atof(optarg);
        else if (opt == 'p')
            pitch = atof(optarg);
        else if (opt == 'v')
            voice = optarg;
        else if (opt == 'c')
            cancel = TRUE;
        else
            return 2;
    }
    if (optind + 1 != argc)
        return 2;
    GError *error = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    if (!bus)
        return fail(error->message);
    int pipefd[2];
    if (pipe(pipefd))
        return fail("pipe");
    GUnixFDList *fds = g_unix_fd_list_new_from_array(&pipefd[1], 1);
    GVariant *reply = g_dbus_connection_call_with_unix_fd_list_sync(
        bus, "org.synthe3ng.Speech.Provider", "/org/synthe3ng/Speech/Provider",
        "org.freedesktop.Speech.Provider", "Synthesize",
        g_variant_new("(hssddbs)", 0, argv[optind], voice, pitch, rate, ssml, "fr"), NULL,
        G_DBUS_CALL_FLAGS_NONE, 10000, fds, NULL, NULL, &error);
    g_object_unref(fds); /* Closes our copy of the write end. */
    if (!reply) {
        printf("error %s\n", g_dbus_error_get_remote_error(error));
        return 0;
    }
    g_variant_unref(reply);
    char header[4];
    if (read_all(pipefd[0], header, 4) || memcmp(header, "0.01", 4))
        return fail("bad header");
    if (cancel) {
        close(pipefd[0]);
        printf("cancelled\n");
        return 0;
    }
    uint64_t samples = 0;
    uint32_t crc = 2166136261u;
    unsigned char type;
    for (;;) {
        ssize_t r = read(pipefd[0], &type, 1);
        if (r == 0)
            break;
        if (r < 0)
            return fail("read");
        if (type == 1) {
            uint32_t size;
            if (read_all(pipefd[0], &size, 4) || size % 2 || size > 1 << 24)
                return fail("bad audio chunk");
            unsigned char *buf = malloc(size ? size : 1);
            if (!buf || read_all(pipefd[0], buf, size))
                return fail("short audio chunk");
            for (uint32_t i = 0; i < size; i++)
                crc = (crc ^ buf[i]) * 16777619u;
            samples += size / 2;
            free(buf);
        } else if (type == 2) {
            unsigned char event[13];
            uint32_t len;
            if (read_all(pipefd[0], event, 13))
                return fail("short event");
            uint32_t start, end;
            memcpy(&start, event + 1, 4);
            memcpy(&end, event + 5, 4);
            memcpy(&len, event + 9, 4);
            if (event[0] < 1 || event[0] > 4 || len > 4096)
                return fail("unexpected event");
            if (event[0] == 1 || event[0] == 2) {
                if (len || start >= end)
                    return fail("bad range");
                printf("%s %u %u %llu\n", event[0] == 1 ? "word" : "sentence", start, end,
                       (unsigned long long)samples);
                continue;
            }
            char name[4097];
            if (read_all(pipefd[0], name, len))
                return fail("short mark name");
            name[len] = 0;
            printf("mark %s %llu\n", name, (unsigned long long)samples);
        } else
            return fail("unknown chunk");
    }
    printf("samples %llu\ncrc %08x\n", (unsigned long long)samples, crc);
    return 0;
}
