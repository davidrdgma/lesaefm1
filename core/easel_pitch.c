/* SPDX-License-Identifier: MPL-2.0 */
#include "easel_pitch.h"

/* hz = C0 * 2^octave * 2^(semitone/12), C0 = 440 * 2^(-69/12). Twelve constants and a power of two: no exp2, no loop
 * over the note, one multiply for the semitone and one for the octave (a float power of two is exact). */
static const float SEMI[12] = {1.0f, 1.05946309f, 1.12246205f, 1.18920712f, 1.25992105f, 1.33483985f,
                               1.41421356f, 1.49830708f, 1.58740105f, 1.68179283f, 1.78179744f, 1.88774863f};

float easel_midi_to_hz(int32_t note)
{
    float hz = 8.17579891564f;           /* MIDI note 0 */
    int32_t oct, i;
    if (note < 0)
        note = 0;
    if (note > 127)
        note = 127;
    oct = note / 12;
    for (i = 0; i < oct; i++)
        hz *= 2.0f;
    return hz * SEMI[note % 12];
}
