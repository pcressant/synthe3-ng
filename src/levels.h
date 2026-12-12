/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef S3_LEVELS_H
#define S3_LEVELS_H
/* Speech Dispatcher scale (-100..100) to engine levels 0..15: the one
 * calibration shared by the Speech Dispatcher module, the Spiel provider and
 * NVDA (through s3_api_levels). No dependencies. */
#ifndef S3_PITCH_BASE
#define S3_PITCH_BASE 5
#endif
int s3_level(int value, int base);
int s3_rate_level(int value);
#endif
