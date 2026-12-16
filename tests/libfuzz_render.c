/* SPDX-License-Identifier: GPL-2.0-or-later
 * libFuzzer target: engine render (rules, phonemes, contours, word positions).
 * Input: rate, pitch, range, volume bytes, then up to 240 Latin-1 bytes.
 * The DSP only depends on length and amplitude and is slow under
 * instrumentation: short texts also go through it, the others do not.
 * Build and run: make fuzz FUZZ_TIME=600
 */
#include "dsp.h"
#include "engine.h"
#include <stdlib.h>

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
    s3_init();
    s3_dsp_init();
    return 0;
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 4)
        return 0;
    int rate = data[0] % 16, pitch = data[1] % 16;
    int range = (int)(data[2] % 201) - 100, volume = (int)(data[3] % 201) - 100;
    data += 4;
    size -= 4;
    char text[241];
    size_t length = 0;
    for (size_t i = 0; i < size && length < 240; i++)
        if (data[i])
            text[length++] = (char)data[i];
    text[length] = 0;
    const int16_t *pcm;
    size_t samples;
    if (s3_render_modulated(text, rate, pitch, range, NULL, &pcm, &samples))
        abort();
    size_t previous = 0;
    for (size_t offset = 0; offset <= length; offset++) {
        size_t sample = s3_sample_at(offset);
        if (sample > samples || sample < previous)
            abort();
        previous = sample;
    }
    if (length <= 24) {
        const int16_t *out;
        size_t count;
        if (s3_process(pcm, samples, volume, NULL, &out, &count))
            abort();
        volatile int16_t sink = 0;
        for (size_t i = 0; i < count; i++)
            sink ^= out[i];
        (void)sink;
    }
    return 0;
}
