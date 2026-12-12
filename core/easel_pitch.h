/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: MIDI note -> frequency, equal temperament, A4 (note 69) = 440 Hz. Pure C99, no libm, no 64-bit maths. */
#ifndef EASEL_PITCH_H
#define EASEL_PITCH_H
#include <stdint.h>
float easel_midi_to_hz(int32_t note);     /* note clamped to 0..127 (8.176 Hz .. 12 543.9 Hz) */
#endif
