/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL FM1 — FACTORY COLLECTION 01: the 32 factory presets (app.c, in its presets' part: PRM_T's numbers, the enums
 * of the modules it names). Each preset: what it changes from INIT (a parameter's number and value; the rest INIT's),
 * its main wave, its stages' pulses, its patch cords, its four macros (up to four targets each, a bipolar depth), their
 * positions, its random seed. Values are the tables' indices where a parameter is one (TIME_MS, PERIOD_MS, GLIDE_MS,
 * RVB_MS, MOD_RATIO_X1000): the comments give the real value. Stored +1 (a zero is "none": an entry not written). */
#ifndef EASEL_FACTORY_H
#define EASEL_FACTORY_H

/* PRM_T's numbers (a number never changes meaning) */
enum { Q_RATIO, Q_PM, Q_FOLD, Q_AM, Q_MWAVE, Q_MMODE, Q_MNOTE, Q_MFINE, Q_PITMOD, Q_TIMMOD, Q_PW, Q_ATK, Q_SUS, Q_DEC,
       Q_LPG1, Q_ENVM, Q_LEV1, Q_LEV2, Q_LPG2, Q_SRC2, Q_PULSE, Q_PER, Q_EXT, Q_ETRIG, Q_RTRIG, Q_RPIT, Q_RTIM, Q_SRC1,
       Q_SADV, Q_SLEN, Q_SPIT, Q_STIM, Q_SV1, Q_SV2, Q_SV3, Q_SV4, Q_SV5, Q_RVB, Q_RDEC, Q_DAMP, Q_CHAR, Q_PORTA,
       Q_GLIDE, Q_PRESS, Q_SCONT, Q_ARP, Q_SYNC, Q_DIV, Q_COUNT };

typedef struct { uint8_t q; int16_t v; } fc_p_t;           /* q: number + 1 */
typedef struct { uint8_t s; uint8_t d; int8_t depth; } fc_c_t;   /* s: source + 1 */
typedef struct { uint8_t q; int8_t depth; } fc_m_t;          /* q: number + 1 */
typedef struct {
    char name[13];
    uint8_t wave, pulses;
    uint32_t seed;
    fc_p_t p[26];
    fc_c_t c[8];
    fc_m_t m[4][4];                                          /* TIMBRE, MOTION, RANDOM, SPACE */
    uint8_t pos[4];
} fc_t;

#define P(q, v) {(uint8_t)((q) + 1), (int16_t)(v)}
#define C(s, d, depth) {(uint8_t)((s) + 1), (uint8_t)(d), (int8_t)(depth)}
#define M(q, depth) {(uint8_t)((q) + 1), (int8_t)(depth)}
/* the sources, destinations (easel_matrix) */
#define S_MOD EASEL_MX_SRC_MODOSC
#define S_ENV EASEL_MX_SRC_ENV
#define S_PUL EASEL_MX_SRC_PULSER
#define S_R1 EASEL_MX_SRC_RND1
#define S_R2 EASEL_MX_SRC_RND2
#define S_R3 EASEL_MX_SRC_RND3
#define S_R4 EASEL_MX_SRC_RND4
#define S_SEQ EASEL_MX_SRC_SEQ
#define S_PRS EASEL_MX_SRC_PRESSURE
#define D_PIT EASEL_MX_DST_PITCH
#define D_PM EASEL_MX_DST_PM
#define D_TIM EASEL_MX_DST_TIMBRE
#define D_AM EASEL_MX_DST_AM
#define D_MF EASEL_MX_DST_MODFREQ
#define D_L1 EASEL_MX_DST_LPG1
#define D_L2 EASEL_MX_DST_LPG2
#define D_PER EASEL_MX_DST_PERIOD
/* the waves: 0 sine, 1 triangle, 2 saw, 3 pulse. Indices: RATIO 0.125 .25 .5 .75 1 1.25 1.5 2 2.5 3 3.5 4 5 6 7 8 12 16;
 * TIME (ms) 1 2 3 5 7 10 15 20 30 50 70 100 150 200 300 500 700 1k 1.5k 2k 3k 5k 7k 10k 15k 20k 30k 60k (SUSTAIN: +1);
 * PERIOD (ms) 10 20 30 50 70 100 150 200 250 300 400 500 700 1k 1.5k 2k 3k 5k 10k; RVB (ms) 200 300 500 700 1k 1.5k
 * 2k 3k 4k 5k 6k 8k 10k; GLIDE (ms) 10 20 30 50 70 100 150 200 300 500 700 1k 1.5k 2k 3k. MOD NOTE n: 440 x
 * 2^((n - 69) / 12) Hz (-55: 0.34 Hz, -70: 0.14 Hz, 0: 8.2 Hz). LPG 0 OFF 1 VCA 2 LPF 3 BOTH; LPG 2 0 VCA 1 LPF 2 BOTH;
 * sources 0 ENV 1 OPEN 2 PULSE 3 SEQ; pulser 0 OFF 1 TRIG 2 CYCLE; triggers 0 KEYS 1 PULSE 2 BOTH 3 SEQ; advance 0 OFF
 * 1 MANUAL 2 PULSE 3 KEYS 4 P+K; envelope 0 SUSTAINED 1 TRANSIENT; porta 0 OFF 1 ON 2 LEGATO */

static const fc_t FC[32] = {
/* ---------------------------------------------------------------- WEST COAST CLASSICS --- */
{"ELECTRICWOOD", 1, 0x1F, 0xE1EC0001u,      /* woody strike: LPG BOTH, 200 ms, the PM's brightness with the strike */
 {P(Q_RATIO, 6), P(Q_PM, 14), P(Q_FOLD, 12), P(Q_ATK, 0), P(Q_DEC, 13), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_RTRIG, 0),
  P(Q_RVB, 18), P(Q_RDEC, 3), P(Q_DAMP, 70), P(Q_LEV1, 100)},
 {C(S_ENV, D_PM, 30)},
 {{M(Q_FOLD, 45), M(Q_PM, 25)}, {M(Q_DEC, 35)}, {M(Q_RTIM, 45)}, {M(Q_RVB, 55), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"SILVER PLUCK", 0, 0x1F, 0xE1EC0002u,      /* bright metal: ratio 3.5, PM on the strike, pressure into the timbre */
 {P(Q_RATIO, 10), P(Q_PM, 16), P(Q_FOLD, 8), P(Q_ATK, 0), P(Q_DEC, 15), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_RTRIG, 0),
  P(Q_RVB, 25), P(Q_RDEC, 5), P(Q_DAMP, 30)},
 {C(S_ENV, D_PM, 35), C(S_PRS, D_TIM, 30)},
 {{M(Q_PM, 35), M(Q_RATIO, 15)}, {M(Q_DEC, 35)}, {M(Q_RTIM, 35)}, {M(Q_RVB, 50), M(Q_DAMP, -35)}},
 {0, 0, 0, 0}},
{"VOLTAGE DNA", 1, 0x1F, 0xE1EC0003u,        /* the Easel: folds, the modulator into the fold, channel 2 under it */
 {P(Q_RATIO, 7), P(Q_PM, 10), P(Q_FOLD, 30), P(Q_TIMMOD, 20), P(Q_ATK, 2), P(Q_DEC, 16), P(Q_LPG1, 3),
  P(Q_LEV1, 90), P(Q_LEV2, 20), P(Q_LPG2, 2), P(Q_RTRIG, 0), P(Q_RVB, 20), P(Q_RDEC, 4)},
 {C(S_ENV, D_TIM, 35)},
 {{M(Q_FOLD, 50), M(Q_TIMMOD, 30)}, {M(Q_ATK, 25), M(Q_DEC, 30)}, {M(Q_RTIM, 35)}, {M(Q_RVB, 50), M(Q_LEV2, 30)}},
 {0, 0, 0, 0}},
{"VOLT RITUAL", 1, 0x17, 0xE1EC0004u,       /* five stages on the pulser (300 ms), stage 4 silent: plays at once */
 {P(Q_RATIO, 6), P(Q_PM, 8), P(Q_FOLD, 18), P(Q_ATK, 1), P(Q_DEC, 13), P(Q_LPG1, 3), P(Q_ENVM, 1),
  P(Q_PULSE, 2), P(Q_PER, 9), P(Q_ETRIG, 2), P(Q_RTRIG, 1), P(Q_RTIM, 15), P(Q_SADV, 2), P(Q_SLEN, 5),
  P(Q_SPIT, 12), P(Q_STIM, 25), P(Q_SV1, 0), P(Q_SV2, 25), P(Q_SV3, 58), P(Q_SV4, 42), P(Q_SV5, 100),
  P(Q_RVB, 25), P(Q_RDEC, 5)},
 {C(S_SEQ, D_PM, 25)},
 {{M(Q_FOLD, 45), M(Q_STIM, 30)}, {M(Q_PER, -45), M(Q_DEC, 25)}, {M(Q_RTIM, 45), M(Q_RPIT, 8)},
  {M(Q_RVB, 50), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
/* ---------------------------------------------------------------- BELLS & METALLICS --- */
{"BROKENBRONZE", 0, 0x1F, 0xE1EC0005u,      /* bells: ratio 3.5 (inharmonic), a random flaw in the PM each strike */
 {P(Q_RATIO, 10), P(Q_PM, 28), P(Q_ATK, 0), P(Q_DEC, 19), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_LEV1, 90),
  P(Q_LEV2, 15), P(Q_LPG2, 2), P(Q_RTRIG, 0), P(Q_RVB, 30), P(Q_RDEC, 7), P(Q_DAMP, 60)},
 {C(S_ENV, D_PM, 35), C(S_R1, D_PM, 12)},
 {{M(Q_PM, 30), M(Q_FOLD, 25)}, {M(Q_DEC, 20)}, {M(Q_RTIM, 30), M(Q_RPIT, 5)}, {M(Q_RVB, 50), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"GLASS TEMPLE", 0, 0x1F, 0xE1EC0006u,      /* glass: ratio 4, a 5 s ring, a wide bright spring */
 {P(Q_RATIO, 11), P(Q_PM, 10), P(Q_ATK, 1), P(Q_DEC, 21), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_LEV1, 85),
  P(Q_LEV2, 22), P(Q_LPG2, 2), P(Q_RTRIG, 0), P(Q_RVB, 55), P(Q_RDEC, 10), P(Q_DAMP, 20), P(Q_CHAR, 70)},
 {C(S_ENV, D_PM, 20)},
 {{M(Q_PM, 30), M(Q_RATIO, 12)}, {M(Q_ATK, 30), M(Q_DEC, 15)}, {M(Q_RTIM, 30)}, {M(Q_RVB, 40), M(Q_RDEC, 20)}},
 {0, 0, 0, 0}},
{"COLD ALLOY", 2, 0x1F, 0xE1EC0007u,        /* industrial metal: a free modulator at 117 Hz, PM and AM, held */
 {P(Q_MMODE, 1), P(Q_MNOTE, 46), P(Q_PM, 18), P(Q_AM, 35), P(Q_FOLD, 20), P(Q_ATK, 1), P(Q_DEC, 15),
  P(Q_LPG1, 3), P(Q_RTRIG, 0), P(Q_RVB, 20), P(Q_DAMP, 35), P(Q_CHAR, 80), P(Q_LEV1, 85)},
 {C(S_ENV, D_PM, 30), C(S_PRS, D_AM, 30)},
 {{M(Q_FOLD, 40), M(Q_AM, 30)}, {M(Q_DEC, 35), M(Q_TIMMOD, 35)}, {M(Q_RTIM, 40)}, {M(Q_RVB, 45), M(Q_DAMP, -30)}},
 {0, 0, 0, 0}},
{"FRACT BELLS", 0, 0x1F, 0xE1EC0008u,       /* bells the pulser strikes (500 ms), random pitch, timing and PM */
 {P(Q_RATIO, 10), P(Q_PM, 24), P(Q_ATK, 0), P(Q_DEC, 18), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_PULSE, 2),
  P(Q_PER, 11), P(Q_ETRIG, 2), P(Q_RTRIG, 1), P(Q_RPIT, 7), P(Q_RVB, 35), P(Q_RDEC, 8), P(Q_LEV1, 90)},
 {C(S_R2, D_PM, 25), C(S_R3, D_PER, 30)},
 {{M(Q_PM, 35), M(Q_FOLD, 20)}, {M(Q_PER, -40)}, {M(Q_RPIT, 25), M(Q_RTIM, 30)}, {M(Q_RVB, 45), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
/* ---------------------------------------------------------------- DARK AMBIENT --- */
{"BLACK MONO", 2, 0x1F, 0xE1EC0009u,        /* a drone a sub under it; the envelope's 15 s attack folds it */
 {P(Q_RATIO, 2), P(Q_PM, 8), P(Q_FOLD, 5), P(Q_ATK, 24), P(Q_DEC, 22), P(Q_LPG1, 2), P(Q_LEV1, 80), P(Q_LEV2, 30),
  P(Q_LPG2, 1), P(Q_PULSE, 2), P(Q_PER, 18), P(Q_RTRIG, 1), P(Q_RVB, 30), P(Q_RDEC, 9), P(Q_DAMP, 80)},
 {C(S_ENV, D_TIM, 55), C(S_PUL, D_PM, 15)},
 {{M(Q_FOLD, 50), M(Q_PM, 25)}, {M(Q_ATK, -40), M(Q_PER, -30)}, {M(Q_RTIM, 40)}, {M(Q_RVB, 45), M(Q_DAMP, 15)}},
 {0, 0, 0, 0}},
{"SUBTERRANEAN", 1, 0x1F, 0xE1EC000Au,      /* deep and shut: a 0.14 Hz modulator closing the LPF */
 {P(Q_MMODE, 1), P(Q_MWAVE, 1), P(Q_MNOTE, -70), P(Q_ATK, 19), P(Q_DEC, 21), P(Q_LPG1, 2), P(Q_RTRIG, 0),
  P(Q_RVB, 40), P(Q_RDEC, 10), P(Q_DAMP, 85), P(Q_CHAR, 30)},
 {C(S_MOD, D_L1, -35), C(S_MOD, D_TIM, 15)},
 {{M(Q_FOLD, 35), M(Q_TIMMOD, 25)}, {M(Q_ATK, -30), M(Q_DEC, 20)}, {M(Q_RTIM, 35)}, {M(Q_RVB, 45), M(Q_RDEC, 15)}},
 {0, 0, 0, 0}},
{"DEAD SIGNAL", 3, 0x1F, 0xE1EC000Bu,       /* a broken radio: 8 Hz square AM, random drops and pitch every 100 ms */
 {P(Q_PW, 30), P(Q_MMODE, 1), P(Q_MWAVE, 3), P(Q_MNOTE, 0), P(Q_AM, 40), P(Q_ATK, 3), P(Q_DEC, 15), P(Q_LPG1, 1),
  P(Q_PULSE, 2), P(Q_PER, 5), P(Q_RTRIG, 1), P(Q_RVB, 20), P(Q_DAMP, 60), P(Q_LEV1, 90)},
 {C(S_R1, D_AM, 35), C(S_R2, D_PIT, 4), C(S_R3, D_L1, -40)},
 {{M(Q_FOLD, 40), M(Q_PW, 30)}, {M(Q_PER, -25), M(Q_AM, 30)}, {M(Q_RPIT, 20), M(Q_RTIM, 40)},
  {M(Q_RVB, 50), M(Q_DAMP, 30)}},
 {0, 0, 0, 0}},
{"EVENTHORIZON", 2, 0x1F, 0xE1EC000Cu,      /* the abyss: a 7 s swell, stages every 5 s on the timbre, 10 s springs */
 {P(Q_RATIO, 1), P(Q_PM, 14), P(Q_FOLD, 18), P(Q_TIMMOD, 25), P(Q_ATK, 22), P(Q_DEC, 25), P(Q_LPG1, 3),
  P(Q_LEV1, 80), P(Q_LEV2, 35), P(Q_LPG2, 1), P(Q_SRC2, 3), P(Q_PULSE, 2), P(Q_PER, 17), P(Q_RTRIG, 1),
  P(Q_SADV, 2), P(Q_STIM, 30), P(Q_SV1, 10), P(Q_SV2, 60), P(Q_SV3, 30), P(Q_SV4, 90), P(Q_SV5, 45),
  P(Q_RVB, 60), P(Q_RDEC, 12), P(Q_DAMP, 70), P(Q_CHAR, 40)},
 {C(S_ENV, D_PM, 30), C(S_SEQ, D_MF, 20), C(S_R1, D_TIM, 20)},
 {{M(Q_PM, 35), M(Q_FOLD, 35)}, {M(Q_PER, -35), M(Q_ATK, -30)}, {M(Q_RTIM, 40), M(Q_RPIT, 6)},
  {M(Q_RVB, 35), M(Q_DAMP, -30)}},
 {0, 0, 0, 0}},
/* ---------------------------------------------------------------- ORGANIC DRONES --- */
{"BREATHING", 1, 0x1F, 0xE1EC000Du,         /* a 0.34 Hz breath through LPG BOTH and the fold */
 {P(Q_MMODE, 1), P(Q_MNOTE, -55), P(Q_FOLD, 15), P(Q_ATK, 17), P(Q_DEC, 19), P(Q_LPG1, 3), P(Q_RTRIG, 0),
  P(Q_RVB, 30), P(Q_RDEC, 8), P(Q_DAMP, 60)},
 {C(S_MOD, D_L1, -50), C(S_MOD, D_TIM, 20)},
 {{M(Q_FOLD, 40), M(Q_TIMMOD, 30)}, {M(Q_ATK, 30), M(Q_DEC, 30)}, {M(Q_RTIM, 35)}, {M(Q_RVB, 45), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"MYCELIUM", 1, 0x1F, 0xE1EC000Eu,          /* each second the four random values pull at the PM, the gate, the time */
 {P(Q_RATIO, 5), P(Q_PM, 8), P(Q_ATK, 17), P(Q_DEC, 19), P(Q_LPG1, 3), P(Q_LEV1, 85), P(Q_LEV2, 25), P(Q_LPG2, 1),
  P(Q_SRC2, 2), P(Q_PULSE, 2), P(Q_PER, 13), P(Q_RTRIG, 1), P(Q_RTIM, 25), P(Q_RVB, 40), P(Q_RDEC, 9),
  P(Q_DAMP, 55)},
 {C(S_R1, D_PM, 20), C(S_R2, D_L1, -25), C(S_R3, D_PER, 40), C(S_R4, D_MF, 10), C(S_ENV, D_TIM, 15)},
 {{M(Q_FOLD, 35), M(Q_PM, 20)}, {M(Q_PER, -40)}, {M(Q_RTIM, 40), M(Q_RPIT, 6)}, {M(Q_RVB, 40), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"LIVING CIRC", 3, 0x1F, 0xE1EC000Fu,       /* plays itself: the pulser strikes, random bends its time and gates */
 {P(Q_PW, 40), P(Q_RATIO, 7), P(Q_ATK, 1), P(Q_DEC, 12), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_LEV1, 85),
  P(Q_LEV2, 35), P(Q_LPG2, 0), P(Q_SRC2, 2), P(Q_PULSE, 2), P(Q_PER, 10), P(Q_ETRIG, 2), P(Q_RTRIG, 1),
  P(Q_RVB, 25)},
 {C(S_R1, D_PER, 45), C(S_R2, D_L2, 30), C(S_R3, D_TIM, 30), C(S_PUL, D_PM, 25)},
 {{M(Q_FOLD, 40), M(Q_PW, 25)}, {M(Q_PER, -40), M(Q_DEC, 30)}, {M(Q_RTIM, 40), M(Q_RPIT, 12)},
  {M(Q_RVB, 45), M(Q_RDEC, 25)}},
 {0, 0, 0, 0}},
{"TECTONIC", 2, 0x1F, 0xE1EC0010u,          /* slow masses: 3 s glide, stages every 5 s (continuous), the pulse sinks */
 {P(Q_RATIO, 2), P(Q_PM, 10), P(Q_FOLD, 12), P(Q_ATK, 20), P(Q_DEC, 22), P(Q_LPG1, 2), P(Q_LEV1, 80),
  P(Q_LEV2, 30), P(Q_LPG2, 1), P(Q_PULSE, 2), P(Q_PER, 17), P(Q_RTRIG, 1), P(Q_SADV, 2), P(Q_SPIT, 7),
  P(Q_SCONT, 1), P(Q_SV1, 0), P(Q_SV2, 40), P(Q_SV3, 100), P(Q_SV4, 60), P(Q_SV5, 20), P(Q_PORTA, 1),
  P(Q_GLIDE, 14), P(Q_RVB, 40), P(Q_RDEC, 10), P(Q_DAMP, 75)},
 {C(S_SEQ, D_TIM, 25), C(S_PUL, D_PIT, -4)},
 {{M(Q_FOLD, 40), M(Q_PM, 25)}, {M(Q_PER, -35), M(Q_GLIDE, -30)}, {M(Q_RTIM, 30), M(Q_RPIT, 6)},
  {M(Q_RVB, 40), M(Q_RDEC, 20)}},
 {0, 0, 0, 0}},
/* ---------------------------------------------------------------- EXPERIMENTAL IDM --- */
{"MICROFRACT", 0, 0x1F, 0xE1EC0011u,        /* 50 ms pulses, 30 ms strikes, random time, PM and timbre */
 {P(Q_RATIO, 13), P(Q_PM, 18), P(Q_ATK, 0), P(Q_DEC, 8), P(Q_LEV2, 35), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_PULSE, 2), P(Q_PER, 3),
  P(Q_ETRIG, 2), P(Q_RTRIG, 1), P(Q_RTIM, 50), P(Q_RVB, 15), P(Q_RDEC, 2), P(Q_DAMP, 30)},
 {C(S_R1, D_PER, 35), C(S_R2, D_PM, 40)},
 {{M(Q_PM, 35), M(Q_FOLD, 40)}, {M(Q_PER, 40), M(Q_DEC, 25)}, {M(Q_RPIT, 15), M(Q_RTIM, 30)},
  {M(Q_RVB, 45), M(Q_RDEC, 25)}},
 {0, 0, 0, 0}},
{"BROKEN LOGIC", 3, 0x0D, 0xE1EC0012u,      /* five stages, three heard; each stage's value bends the next pulse's time */
 {P(Q_PW, 25), P(Q_RATIO, 7), P(Q_PM, 10), P(Q_ATK, 0), P(Q_DEC, 10), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_PULSE, 2),
  P(Q_PER, 6), P(Q_ETRIG, 3), P(Q_RTRIG, 3), P(Q_SADV, 2), P(Q_SLEN, 5), P(Q_SPIT, 12), P(Q_SV1, 0),
  P(Q_SV2, 58), P(Q_SV3, 25), P(Q_SV4, 100), P(Q_SV5, 42), P(Q_RVB, 20), P(Q_LEV1, 90)},
 {C(S_SEQ, D_PER, 40), C(S_R1, D_TIM, 30)},
 {{M(Q_FOLD, 40), M(Q_PW, 30)}, {M(Q_PER, -35), M(Q_DEC, 30)}, {M(Q_RTIM, 40), M(Q_RPIT, 8)},
  {M(Q_RVB, 45), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"SYNTH INSECT", 0, 0x1F, 0xE1EC0013u,      /* chirps: 70 ms pulses, each a falling pitch; ratio 8, fast PM */
 {P(Q_RATIO, 15), P(Q_PM, 22), P(Q_ATK, 0), P(Q_DEC, 9), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_PULSE, 2), P(Q_PER, 4),
  P(Q_ETRIG, 2), P(Q_RTRIG, 1), P(Q_RVB, 15), P(Q_LEV1, 90), P(Q_LEV2, 30)},
 {C(S_PUL, D_PIT, 25), C(S_ENV, D_PM, 40), C(S_R1, D_PIT, 6)},
 {{M(Q_PM, 30), M(Q_RATIO, 15)}, {M(Q_PER, 35), M(Q_DEC, 25)}, {M(Q_RPIT, 20), M(Q_RTIM, 30)},
  {M(Q_RVB, 45), M(Q_DAMP, -30)}},
 {0, 0, 0, 0}},
{"ASYMMETRIC", 1, 0x05, 0xE1EC0014u,        /* three stages, two heard, each its own length (the stage bends the time) */
 {P(Q_RATIO, 6), P(Q_PM, 12), P(Q_FOLD, 22), P(Q_ATK, 0), P(Q_DEC, 12), P(Q_LPG1, 3), P(Q_ENVM, 1),
  P(Q_LEV1, 85), P(Q_LEV2, 20), P(Q_LPG2, 0), P(Q_SRC2, 3), P(Q_PULSE, 2), P(Q_PER, 7), P(Q_ETRIG, 3),
  P(Q_RTRIG, 3), P(Q_SADV, 2), P(Q_SLEN, 3), P(Q_SPIT, 7), P(Q_SV1, 0), P(Q_SV2, 100), P(Q_SV3, 57), P(Q_RVB, 20)},
 {C(S_SEQ, D_PER, 30)},
 {{M(Q_FOLD, 40), M(Q_STIM, 35)}, {M(Q_PER, -35), M(Q_DEC, 35)}, {M(Q_RTIM, 40), M(Q_RPIT, 8)},
  {M(Q_RVB, 45), M(Q_RDEC, 25)}},
 {0, 0, 0, 0}},
/* ---------------------------------------------------------------- GENERATIVE SYSTEMS --- */
{"AUTONOMOUS", 1, 0x1F, 0xE1EC0015u,        /* pulser, five stages (minor: 0 5 7 10 12), random on the stages */
 {P(Q_RATIO, 7), P(Q_PM, 8), P(Q_FOLD, 10), P(Q_ATK, 1), P(Q_DEC, 14), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_PULSE, 2),
  P(Q_PER, 9), P(Q_ETRIG, 2), P(Q_RTRIG, 3), P(Q_SADV, 2), P(Q_SPIT, 12), P(Q_SV1, 0), P(Q_SV2, 42),
  P(Q_SV3, 58), P(Q_SV4, 83), P(Q_SV5, 100), P(Q_RVB, 30), P(Q_RDEC, 6)},
 {C(S_R1, D_PER, 30), C(S_R2, D_TIM, 25), C(S_SEQ, D_PM, 20)},
 {{M(Q_FOLD, 40), M(Q_PM, 25)}, {M(Q_PER, -35), M(Q_DEC, 30)}, {M(Q_RTIM, 40), M(Q_RPIT, 6)},
  {M(Q_RVB, 45), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"ATTRACTOR", 2, 0x1F, 0xE1EC0016u,         /* cross-patched: the pulser, the stages and random feed one another's */
 {P(Q_RATIO, 5), P(Q_PM, 12), P(Q_FOLD, 18), P(Q_ATK, 1), P(Q_DEC, 13), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_LEV1, 80),
  P(Q_LEV2, 30), P(Q_LPG2, 2), P(Q_SRC2, 3), P(Q_PULSE, 2), P(Q_PER, 8), P(Q_ETRIG, 2), P(Q_RTRIG, 1),
  P(Q_SADV, 2), P(Q_SV1, 20), P(Q_SV2, 80), P(Q_SV3, 50), P(Q_SV4, 100), P(Q_SV5, 0), P(Q_RVB, 30)},
 {C(S_PUL, D_PM, 30), C(S_R1, D_PER, 50), C(S_SEQ, D_L2, 40), C(S_R2, D_TIM, 35), C(S_ENV, D_MF, 20)},
 {{M(Q_FOLD, 40), M(Q_PM, 30)}, {M(Q_PER, -35), M(Q_DEC, 30)}, {M(Q_RTIM, 40), M(Q_RPIT, 10)},
  {M(Q_RVB, 45), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"EMERGENT", 1, 0x1F, 0xE1EC0017u,          /* a pentatonic line (0 2 4 7 9) on the stages, random only in the time */
 {P(Q_RATIO, 7), P(Q_PM, 6), P(Q_ATK, 1), P(Q_DEC, 14), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_PULSE, 2), P(Q_PER, 7),
  P(Q_ETRIG, 2), P(Q_RTRIG, 1), P(Q_RTIM, 15), P(Q_SADV, 2), P(Q_SPIT, 12), P(Q_SV1, 0), P(Q_SV2, 17),
  P(Q_SV3, 33), P(Q_SV4, 58), P(Q_SV5, 75), P(Q_RVB, 35), P(Q_RDEC, 7)},
 {C(S_R1, D_PER, 20)},
 {{M(Q_FOLD, 40), M(Q_PM, 25)}, {M(Q_PER, -30), M(Q_DEC, 30)}, {M(Q_RTIM, 35), M(Q_RPIT, 5)},
  {M(Q_RVB, 45), M(Q_RDEC, 25)}},
 {0, 0, 0, 0}},
{"NEVERREPEAT", 1, 0x1F, 0xE1EC0018u,       /* three clocks: a 0.1 Hz modulator, four stages, random time */
 {P(Q_MMODE, 1), P(Q_MNOTE, -75), P(Q_ATK, 1), P(Q_DEC, 15), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_PULSE, 2),
  P(Q_PER, 10), P(Q_ETRIG, 2), P(Q_RTRIG, 2), P(Q_RTIM, 25), P(Q_SADV, 2), P(Q_SLEN, 4), P(Q_SPIT, 7),
  P(Q_SV1, 0), P(Q_SV2, 57), P(Q_SV3, 29), P(Q_SV4, 100), P(Q_RVB, 40), P(Q_RDEC, 9)},
 {C(S_MOD, D_TIM, 30), C(S_R1, D_PER, 35), C(S_SEQ, D_TIM, 25), C(S_R2, D_L1, -20)},
 {{M(Q_FOLD, 40), M(Q_TIMMOD, 25)}, {M(Q_PER, -35), M(Q_DEC, 30)}, {M(Q_RTIM, 40), M(Q_RPIT, 6)},
  {M(Q_RVB, 40), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
/* ---------------------------------------------------------------- NOISE & EXPERIMENTAL --- */
{"POWER STRUCT", 2, 0x1F, 0xE1EC0019u,      /* power electronics: folded, PM, AM, channel 2 at half; TIMBRE to the edge */
 {P(Q_RATIO, 3), P(Q_PM, 24), P(Q_FOLD, 40), P(Q_AM, 10), P(Q_ATK, 0), P(Q_DEC, 14), P(Q_LPG1, 1), P(Q_LEV1, 75),
  P(Q_LEV2, 45), P(Q_LPG2, 0), P(Q_RTRIG, 0), P(Q_RVB, 15), P(Q_RDEC, 3), P(Q_DAMP, 30)},
 {C(S_ENV, D_PM, 30), C(S_PRS, D_TIM, 30)},
 {{M(Q_FOLD, 55), M(Q_PM, 35), M(Q_AM, 30)}, {M(Q_DEC, 40), M(Q_TIMMOD, 45)}, {M(Q_RTIM, 40), M(Q_RPIT, 15)},
  {M(Q_RVB, 40), M(Q_DAMP, 30)}},
 {0, 0, 0, 0}},
{"INDUST DECAY", 3, 0x1F, 0xE1EC001Au,      /* narrow pulse, ratio 5, heavy AM; random gnaws at it every 700 ms */
 {P(Q_PW, 15), P(Q_RATIO, 12), P(Q_AM, 60), P(Q_PM, 16), P(Q_FOLD, 25), P(Q_ATK, 2), P(Q_DEC, 17), P(Q_LPG1, 3),
  P(Q_PULSE, 2), P(Q_PER, 12), P(Q_RTRIG, 1), P(Q_RVB, 35), P(Q_DAMP, 25), P(Q_CHAR, 85), P(Q_LEV1, 85)},
 {C(S_R1, D_AM, 30), C(S_R2, D_PM, 25), C(S_PUL, D_TIM, 20)},
 {{M(Q_FOLD, 40), M(Q_AM, 30)}, {M(Q_PER, -40), M(Q_DEC, 30)}, {M(Q_RTIM, 40), M(Q_RPIT, 10)},
  {M(Q_RVB, 45), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"VOLT ABUSE", 2, 0x1F, 0xE1EC001Bu,        /* everything into everything: ratio 12, PM 2.5 turns, sweeps every 150 ms */
 {P(Q_RATIO, 16), P(Q_PM, 46), P(Q_FOLD, 40), P(Q_TIMMOD, 45), P(Q_ATK, 1), P(Q_DEC, 15), P(Q_LPG1, 3),
  P(Q_PULSE, 2), P(Q_PER, 6), P(Q_RTRIG, 1), P(Q_RVB, 20), P(Q_LEV1, 80)},
 {C(S_ENV, D_PM, 50), C(S_PUL, D_PIT, 30), C(S_R1, D_MF, 40), C(S_R2, D_TIM, 40), C(S_PRS, D_PM, 40)},
 {{M(Q_FOLD, 40), M(Q_PM, 30)}, {M(Q_PER, -40), M(Q_TIMMOD, 40)}, {M(Q_RPIT, 25), M(Q_RTIM, 40)},
  {M(Q_RVB, 45), M(Q_DAMP, -30)}},
 {0, 0, 0, 0}},
{"COLLAPSE", 1, 0x1F, 0xE1EC001Cu,          /* calm at rest; the four macros take it apart, each its own way */
 {P(Q_RATIO, 7), P(Q_PM, 2), P(Q_FOLD, 0), P(Q_ATK, 3), P(Q_DEC, 16), P(Q_LPG1, 3), P(Q_PULSE, 2), P(Q_PER, 15),
  P(Q_RTRIG, 1), P(Q_SADV, 2), P(Q_SV1, 0), P(Q_SV2, 70), P(Q_SV3, 20), P(Q_SV4, 100), P(Q_SV5, 45), P(Q_RVB, 15),
  P(Q_LPG2, 2), P(Q_SRC2, 2)},
 {C(S_R1, D_PM, 30), C(S_PUL, D_TIM, 20), C(S_SEQ, D_MF, 15)},
 {{M(Q_FOLD, 90), M(Q_PM, 70), M(Q_TIMMOD, 60), M(Q_AM, 40)}, {M(Q_PER, -80), M(Q_STIM, 60), M(Q_DEC, -30)},
  {M(Q_RPIT, 40), M(Q_RTIM, 60)}, {M(Q_RVB, 60), M(Q_RDEC, 50), M(Q_DAMP, -40), M(Q_LEV2, 50)}},
 {0, 0, 0, 0}},
/* ---------------------------------------------------------------- MINIMAL STRUCTURES --- */
{"PARTICLE", 0, 0x1F, 0xE1EC001Du,          /* 50 ms pings, ratio 4, at sparse random times */
 {P(Q_RATIO, 11), P(Q_PM, 10), P(Q_ATK, 0), P(Q_DEC, 9), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_PULSE, 2), P(Q_PER, 11),
  P(Q_ETRIG, 2), P(Q_RTRIG, 1), P(Q_RPIT, 5), P(Q_RVB, 45), P(Q_RDEC, 8), P(Q_DAMP, 40)},
 {C(S_R1, D_PER, 60)},
 {{M(Q_PM, 35), M(Q_FOLD, 25)}, {M(Q_PER, -30), M(Q_DEC, 35)}, {M(Q_RPIT, 20), M(Q_RTIM, 35)},
  {M(Q_RVB, 40), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"EMPTY SPACE", 1, 0x0F, 0xE1EC001Eu,       /* one event in three seconds (or more), 8 s springs */
 {P(Q_RATIO, 9), P(Q_PM, 8), P(Q_ATK, 2), P(Q_DEC, 17), P(Q_LPG1, 3), P(Q_ENVM, 1), P(Q_PULSE, 2), P(Q_PER, 16),
  P(Q_ETRIG, 2), P(Q_RTRIG, 1), P(Q_SADV, 2), P(Q_SLEN, 4), P(Q_SPIT, 12), P(Q_SV1, 0), P(Q_SV2, 58), P(Q_SV3, 33),
  P(Q_SV4, 83), P(Q_RVB, 65), P(Q_RDEC, 11), P(Q_DAMP, 50)},
 {C(S_R1, D_PER, 40)},
 {{M(Q_PM, 30), M(Q_FOLD, 25)}, {M(Q_PER, -35), M(Q_DEC, 30)}, {M(Q_RTIM, 35), M(Q_RPIT, 5)},
  {M(Q_RVB, 30), M(Q_RDEC, 10)}},
 {0, 0, 0, 0}},
{"SINE RITUAL", 0, 0x1F, 0xE1EC001Fu,       /* a sine, a slow vibrato (0.26 Hz) and tremolo, nothing else */
 {P(Q_MMODE, 1), P(Q_MNOTE, -60), P(Q_PITMOD, 3), P(Q_AM, 8), P(Q_ATK, 14), P(Q_DEC, 18), P(Q_LPG1, 1),
  P(Q_RTRIG, 0), P(Q_RVB, 35), P(Q_RDEC, 8), P(Q_DAMP, 60)},
 {{0, 0, 0}},
 {{M(Q_FOLD, 30), M(Q_TIMMOD, 20)}, {M(Q_PITMOD, 10), M(Q_AM, 25)}, {M(Q_RTIM, 25), M(Q_RPIT, 3)},
  {M(Q_RVB, 50), M(Q_RDEC, 30)}},
 {0, 0, 0, 0}},
{"LESS IS MORE", 1, 0x1F, 0xE1EC0020u,      /* one voice, the hands' pressure opening it; the macros the rest */
 {P(Q_ATK, 5), P(Q_DEC, 17), P(Q_LPG1, 2), P(Q_RTRIG, 0), P(Q_RVB, 25), P(Q_RDEC, 6)},
 {C(S_PRS, D_L1, 40), C(S_PRS, D_TIM, 20)},
 {{M(Q_FOLD, 60)}, {M(Q_ATK, 40), M(Q_DEC, 40)}, {M(Q_RTIM, 30), M(Q_RPIT, 4)}, {M(Q_RVB, 55), M(Q_RDEC, 35)}},
 {0, 0, 0, 0}},
};
#undef P
#undef C
#undef M
#endif
