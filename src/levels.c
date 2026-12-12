/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "levels.h"
#include <math.h>

int s3_level(int value, int base) {
    return (int)nearbyint(base + value * (value < 0 ? base : 15 - base) / 100.0);
}
int s3_rate_level(int value) {
    if (value <= 0)
        return s3_level(value, 4);
    double calibrated = value <= 54 ? value * 80.0 / 54 : 80 + (value - 54) * 20.0 / 46;
    return (int)nearbyint(4 + calibrated * 11 / 100);
}
