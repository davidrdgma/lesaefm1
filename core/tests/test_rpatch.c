/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: RANDOM PATCH (core/easel_rpatch). Intensity 0: nothing, nothing drawn; the same seed, the same
 * patches; every patch valid (ranges, no pair twice, no negative LPG drive, every destination within its profile's
 * cap) through long chains of every operation; kept cords never touched; the counts within the profile's; the
 * profiles really different (destinations, depths, signs, MUTATE's and EVOLVE's sizes, the intervals); the activity
 * heard (a source standing still rarely chosen); MUTATE keeps part of the patch; RHYTHMIC's pitch in intervals. */
#include <string.h>
#include "test_util.h"
#include "../easel_rpatch.h"

#define NC EASEL_PR_CORDS
static easel_rp_act_t ALL = {{100, 100, 100, 100, 100, 100, 100, 100, 100}};

static void t_zero_and_seed(void)
{
    easel_rp_t r, q;
    easel_pr_cord_t a[NC], b[NC];
    uint32_t prof, k, same = 1;
    memset(a, 0, sizeof a);
    for (prof = 0; prof < EASEL_RP_PROFILES; prof++) {
        easel_rp_seed(&r, 99u);
        easel_rp_generate(&r, a, prof, 60, &ALL);
        memcpy(b, a, sizeof a);
        q = r;
        TU_CHECK(easel_rp_generate(&r, b, prof, 0, &ALL) == 0 && easel_rp_mutate(&r, b, prof, 0, &ALL, 0) == 0 &&
                 easel_rp_evolve(&r, b, prof, 0, &ALL, 0) == 0 && easel_rp_interval(&r, prof, 0) == 0 &&
                 !memcmp(a, b, sizeof a) && !memcmp(&r, &q, sizeof r), "%s: intensity 0 changes nothing, draws nothing",
                 easel_rp_name(prof));
    }
    for (k = 0; k < 2000; k++) {              /* the same seed, the same calls: the same patches */
        easel_pr_cord_t x[NC], y[NC];
        uint32_t i;
        memset(x, 0, sizeof x);
        memset(y, 0, sizeof y);
        easel_rp_seed(&r, 1000u + k);
        easel_rp_seed(&q, 1000u + k);
        prof = k % EASEL_RP_PROFILES;
        easel_rp_generate(&r, x, prof, k % 101u, &ALL);
        easel_rp_generate(&q, y, prof, k % 101u, &ALL);
        for (i = 0; i < 20; i++) {
            easel_rp_evolve(&r, x, prof, 70, &ALL, 0);
            easel_rp_evolve(&q, y, prof, 70, &ALL, 0);
            easel_rp_mutate(&r, x, prof, 40, &ALL, 0);
            easel_rp_mutate(&q, y, prof, 40, &ALL, 0);
        }
        same &= !memcmp(x, y, sizeof x) && !memcmp(&r, &q, sizeof r);
    }
    TU_CHECK(same, "reproducible");
    printf("intensity 0: nothing changed or drawn (5 profiles); 2000 seeds x 41 operations: reproducible\n");
}

static void t_valid_and_capacity(void)
{
    easel_rp_t r;
    easel_pr_cord_t c[NC], was[NC];
    uint32_t k, i, bad = 0, over = 0, kept_touched = 0, maxn[EASEL_RP_PROFILES] = {0};
    easel_rp_seed(&r, 7u);
    for (k = 0; k < 100000; k++) {            /* a profile a chain of 50 (its caps hold); the next chain another */
        uint32_t prof = (k / 50u) % EASEL_RP_PROFILES, inten = (k * 37u) % 101u, keep = (k & 7u) ? 0u : 0x0005u;
        uint32_t op = k % 3u;
        easel_rp_act_t act;
        for (i = 0; i < EASEL_MX_SRC_COUNT; i++)
            act.a[i] = (uint8_t)((k >> i) & 1u ? 100 : 5);
        if (k % 50u == 0)
            easel_rp_generate(&r, c, prof, inten ? inten : 1, &act);
        memcpy(was, c, sizeof c);
        if (op == 0)
            easel_rp_mutate(&r, c, prof, inten, &act, keep);
        else if (op == 1)
            easel_rp_evolve(&r, c, prof, inten, &act, keep);
        else
            easel_rp_evolve(&r, c, prof, 100, &act, keep);
        if (k % 50u == 0)
            continue;
        bad += !easel_rp_valid(c, prof);
        over += easel_rp_count(c) > NC;
        for (i = 0; i < NC; i++)
            if (keep >> i & 1u)
                kept_touched += memcmp(&c[i], &was[i], sizeof c[i]) != 0;
        if (easel_rp_count(c) > maxn[prof])
            maxn[prof] = easel_rp_count(c);
    }
    TU_CHECK(!bad && !over && !kept_touched, "valid: %u bad, %u over, %u kept touched", (unsigned)bad, (unsigned)over,
             (unsigned)kept_touched);
    for (k = 0; k < 50000; k++) {             /* the profile changed at every call, a patch not its own: the matrix's
                                               * rules hold whatever (ranges, no pair twice) */
        uint32_t prof = k % EASEL_RP_PROFILES;
        if (k % 97u == 0)
            easel_rp_generate(&r, c, (k / 97u) % EASEL_RP_PROFILES, 100, &ALL);
        if (k & 1u)
            easel_rp_mutate(&r, c, prof, (k * 13u) % 101u, &ALL, 0);
        else
            easel_rp_evolve(&r, c, prof, 100, &ALL, 0);
        bad += !easel_rp_valid(c, EASEL_RP_PROFILES);
    }
    TU_CHECK(!bad, "mixed profiles: %u invalid", (unsigned)bad);
    TU_CHECK(maxn[EASEL_RP_ORGANIC] <= 6 && maxn[EASEL_RP_DRONE] <= 6 && maxn[EASEL_RP_NOISE] <= 11,
             "counts: organic %u drone %u noise %u", (unsigned)maxn[0], (unsigned)maxn[3], (unsigned)maxn[4]);
    printf("100000 operations (every profile, intensity, activity): every patch valid, kept cords untouched, cords at "
           "most %u %u %u %u %u\n", (unsigned)maxn[0], (unsigned)maxn[1], (unsigned)maxn[2], (unsigned)maxn[3],
           (unsigned)maxn[4]);
}

typedef struct { double n, depth, neg, dst[EASEL_MX_DST_COUNT], src[EASEL_MX_SRC_COUNT], mut, evo, ivl; } stat_t;
static void profile_stats(uint32_t prof, stat_t *s)
{
    easel_rp_t r;
    easel_pr_cord_t c[NC], was[NC];
    uint32_t k, i, cords = 0, j;
    memset(s, 0, sizeof *s);
    easel_rp_seed(&r, 4242u + prof);
    for (k = 0; k < 4000; k++) {
        memset(c, 0, sizeof c);
        easel_rp_generate(&r, c, prof, 100, &ALL);
        s->n += easel_rp_count(c);
        for (i = 0; i < NC; i++)
            if (c[i].state) {
                cords++;
                s->depth += c[i].depth < 0 ? -c[i].depth : c[i].depth;
                s->neg += c[i].depth < 0;
                s->dst[c[i].dst]++;
                s->src[c[i].src]++;
            }
        memcpy(was, c, sizeof c);
        easel_rp_mutate(&r, c, prof, 100, &ALL, 0);
        for (i = 0; i < NC; i++)
            s->mut += c[i].state != was[i].state || c[i].src != was[i].src || c[i].dst != was[i].dst ||
                      c[i].depth != was[i].depth;
        memcpy(was, c, sizeof c);
        for (j = 0; j < 4; j++)
            easel_rp_evolve(&r, c, prof, 100, &ALL, 0);
        for (i = 0; i < NC; i++)
            s->evo += was[i].state ? (c[i].depth > was[i].depth ? c[i].depth - was[i].depth : was[i].depth - c[i].depth)
                                   : 0;
        s->ivl += easel_rp_interval(&r, prof, 4);
    }
    s->depth /= cords;
    s->neg /= cords;
    for (i = 0; i < EASEL_MX_DST_COUNT; i++)
        s->dst[i] /= cords;
    for (i = 0; i < EASEL_MX_SRC_COUNT; i++)
        s->src[i] /= cords;
    s->n /= 4000.0;
    s->mut /= 4000.0;
    s->evo /= 4000.0;
    s->ivl /= 4000.0;
}

static void t_profiles(void)
{
    stat_t s[EASEL_RP_PROFILES];
    uint32_t p;
    for (p = 0; p < EASEL_RP_PROFILES; p++) {
        profile_stats(p, &s[p]);
        printf("  %-9s cords %.1f  |depth| %4.1f  neg %2.0f%%  pitch %2.0f%% timbre %2.0f%% lpg1 %2.0f%% modfreq %2.0f%% "
               "period %2.0f%%  src pulser %2.0f%% seq %2.0f%% modosc %2.0f%%  mutate %.1f  evolve %5.1f  every %4.0f ms\n",
               easel_rp_name(p), s[p].n, s[p].depth, 100 * s[p].neg, 100 * s[p].dst[EASEL_MX_DST_PITCH],
               100 * s[p].dst[EASEL_MX_DST_TIMBRE], 100 * s[p].dst[EASEL_MX_DST_LPG1],
               100 * s[p].dst[EASEL_MX_DST_MODFREQ], 100 * s[p].dst[EASEL_MX_DST_PERIOD],
               100 * s[p].src[EASEL_MX_SRC_PULSER], 100 * s[p].src[EASEL_MX_SRC_SEQ],
               100 * s[p].src[EASEL_MX_SRC_MODOSC], s[p].mut, s[p].evo, s[p].ivl);
    }
    TU_CHECK(s[EASEL_RP_DRONE].dst[EASEL_MX_DST_PITCH] == 0.0, "DRONE: never pitch");
    TU_CHECK(s[EASEL_RP_NOISE].depth > s[EASEL_RP_ORGANIC].depth + 20 && s[EASEL_RP_NOISE].depth > s[EASEL_RP_DRONE].depth + 20,
             "NOISE deepest");
    TU_CHECK(s[EASEL_RP_NOISE].n > s[EASEL_RP_ORGANIC].n + 3 && s[EASEL_RP_CHAOTIC].n > s[EASEL_RP_DRONE].n + 2,
             "NOISE, CHAOTIC: more cords");
    TU_CHECK(s[EASEL_RP_RHYTHMIC].src[EASEL_MX_SRC_PULSER] + s[EASEL_RP_RHYTHMIC].src[EASEL_MX_SRC_SEQ] > 0.45 &&
             s[EASEL_RP_RHYTHMIC].dst[EASEL_MX_DST_LPG1] > 0.15, "RHYTHMIC: pulser and sequencer into the gates");
    TU_CHECK(s[EASEL_RP_CHAOTIC].dst[EASEL_MX_DST_MODFREQ] + s[EASEL_RP_CHAOTIC].dst[EASEL_MX_DST_PERIOD] > 0.3 &&
             s[EASEL_RP_CHAOTIC].neg > 0.3, "CHAOTIC: modfreq and period, either sign");
    TU_CHECK(s[EASEL_RP_DRONE].src[EASEL_MX_SRC_MODOSC] > 0.25 && s[EASEL_RP_DRONE].ivl > 4 * s[EASEL_RP_ORGANIC].ivl / 2 &&
             s[EASEL_RP_DRONE].ivl > 10 * s[EASEL_RP_NOISE].ivl, "DRONE: the modulator, slowest");
    TU_CHECK(s[EASEL_RP_ORGANIC].evo < s[EASEL_RP_CHAOTIC].evo && s[EASEL_RP_DRONE].evo < s[EASEL_RP_NOISE].evo,
             "the walks: ORGANIC, DRONE small; CHAOTIC, NOISE large");
    TU_CHECK(s[EASEL_RP_RHYTHMIC].neg < 0.2 && s[EASEL_RP_ORGANIC].dst[EASEL_MX_DST_TIMBRE] > 0.2,
             "RHYTHMIC mostly positive; ORGANIC timbre");
    printf("profiles: differ in routes, depths, signs, sizes and rates\n");
}

static void t_details(void)
{
    easel_rp_t r;
    easel_pr_cord_t c[NC], was[NC];
    easel_rp_act_t still = ALL;
    uint32_t k, i, pulser = 0, total = 0, kept = 0, cords = 0, pitch_ok = 1, rates = 1, prev = 0xFFFFFFFFu;
    still.a[EASEL_MX_SRC_PULSER] = 0;         /* the pulser switched off: rarely chosen */
    easel_rp_seed(&r, 5u);
    for (k = 0; k < 3000; k++) {
        memset(c, 0, sizeof c);
        easel_rp_generate(&r, c, EASEL_RP_RHYTHMIC, 100, &still);
        for (i = 0; i < NC; i++)
            if (c[i].state) {
                total++;
                pulser += c[i].src == EASEL_MX_SRC_PULSER;
                if (c[i].dst == EASEL_MX_DST_PITCH && c[i].depth != 21 && c[i].depth != 29 && c[i].depth != 50 &&
                    c[i].depth != -21 && c[i].depth != -29 && c[i].depth != -50)
                    pitch_ok = 0;
            }
        memcpy(was, c, sizeof c);             /* MUTATE at 30 %: most of the patch as it was */
        easel_rp_mutate(&r, c, EASEL_RP_RHYTHMIC, 30, &ALL, 0);
        for (i = 0; i < NC; i++)
            if (was[i].state) {
                cords++;
                kept += c[i].state == was[i].state && c[i].src == was[i].src && c[i].dst == was[i].dst;
            }
    }
    TU_CHECK(pulser * 100u < total * 8u, "a pulser standing still: %u of %u cords", (unsigned)pulser, (unsigned)total);
    TU_CHECK(pitch_ok, "RHYTHMIC pitch: a fourth, a fifth, an octave");
    TU_CHECK(kept * 100u > cords * 75u, "MUTATE 30 %%: %u of %u routes kept", (unsigned)kept, (unsigned)cords);
    for (k = 1; k <= EASEL_RP_RATES; k++) {   /* faster with the rate */
        uint32_t m = 0, j;
        for (j = 0; j < 200; j++)
            m += easel_rp_interval(&r, EASEL_RP_ORGANIC, k);
        rates &= m < prev;
        prev = m;
    }
    TU_CHECK(rates, "the rate: each step faster");
    printf("activity heard (a pulser off: %u of %u cords), RHYTHMIC pitch in intervals, MUTATE 30 %%: %u of %u routes "
           "kept, the rates in order\n", (unsigned)pulser, (unsigned)total, (unsigned)kept, (unsigned)cords);
}

/* EVOLVE never stands still where it can move (task 11, the FM-1's validation: DRONE static for a minute at 100 %,
 * rate 8; ORGANIC, RHYTHMIC barely moving below 100 %). A minute (or five) of events at the rate's mean interval. */
static uint32_t ev_run(easel_rp_t *r, easel_pr_cord_t *c, uint32_t prof, uint32_t inten, uint32_t rate, uint32_t ms,
                       uint32_t keep, uint32_t *conn, uint32_t *moved)
{
    easel_pr_cord_t was[NC];
    uint32_t t = 0, n = 0, k;
    *conn = *moved = 0;
    for (;;) {
        uint32_t iv = easel_rp_interval(r, prof, rate);
        t += easel_rp_on_beat(prof) ? iv / 2u : iv;
        if (t > ms)
            return n;
        memcpy(was, c, sizeof was);
        easel_rp_evolve(r, c, prof, inten, &ALL, keep);
        n++;
        for (k = 0; k < NC; k++)
            if (was[k].state != c[k].state || was[k].src != c[k].src || was[k].dst != c[k].dst)
                (*conn)++;
            else if (c[k].state)
                *moved += (uint32_t)(c[k].depth > was[k].depth ? c[k].depth - was[k].depth : was[k].depth - c[k].depth);
    }
}
static void t_evolve_moves(void)
{
    static const uint32_t INT[2] = {50, 100};
    easel_rp_t r;
    easel_pr_cord_t c[NC], s0[NC];
    uint32_t prof, ii, seed, k, e, conn, moved, empty_bad = 0, held_bad = 0, kept_touched = 0, lv_bad = 0, shrunk = 0;
    uint32_t drone_still = 0, drone_mv[2] = {0, 0}, drone_n[2] = {0, 0}, drone_conn = 0, chaos_conn = 0, org_mv[2] = {0, 0}, bad = 0;
    /* (1) an empty patch (INIT's, a CLEAR's): every profile, 50 and 100 %, makes cords and moves them; ORGANIC,
     *     DRONE, RHYTHMIC had no cord to move and nothing to make one with: an event changed nothing, ever */
    for (prof = 0; prof < EASEL_RP_PROFILES; prof++)
        for (ii = 0; ii < 2; ii++)
            for (seed = 1; seed <= 30; seed++) {
                memset(c, 0, sizeof c);
                easel_rp_seed(&r, seed * 131u + prof);
                ev_run(&r, c, prof, INT[ii], 8, 60000u, 0, &conn, &moved);
                bad += !easel_rp_valid(c, prof);
                if (!easel_rp_count(c) || moved + 10u * conn < 20u)   /* (a cord made, and moving: its walk may
                                               * cross 0, the patch still heard changing) */
                    empty_bad++;
            }
    /* (2) every cord held (edited by hand while EVOLVE ran): untouched; EVOLVE makes one of its own to move */
    for (prof = 0; prof < EASEL_RP_PROFILES; prof++)
        for (seed = 1; seed <= 20; seed++) {
            uint32_t keep = 0;
            memset(c, 0, sizeof c);
            easel_rp_seed(&r, seed * 17u);
            easel_rp_generate(&r, c, prof, 100, &ALL);
            for (k = 0; k < NC; k++)
                keep |= (uint32_t)(c[k].state != 0) << k;
            memcpy(s0, c, sizeof c);
            ev_run(&r, c, prof, 100, 8, 60000u, keep, &conn, &moved);
            for (k = 0; k < NC; k++)
                if (keep >> k & 1u)
                    kept_touched += memcmp(&c[k], &s0[k], sizeof c[k]) != 0;
            held_bad += easel_rp_count(c) <= easel_rp_count(s0);
        }
    /* (3) RHYTHMIC: every cord through the accents (16 slots, a pattern of 8: most cords held one level); a preset's
     *     cord (no home) on its own depth's levels, not shrunk level after level to nothing */
    for (seed = 1; seed <= 40; seed++) {
        uint8_t seen[NC][256];
        int32_t least[NC];
        memset(c, 0, sizeof c);
        memset(seen, 0, sizeof seen);
        easel_rp_seed(&r, seed * 7u);
        if (seed & 1u)
            easel_rp_generate(&r, c, EASEL_RP_RHYTHMIC, INT[seed / 2u % 2u], &ALL);
        else {
            c[0] = (easel_pr_cord_t){EASEL_MX_SRC_PULSER, EASEL_MX_DST_LPG1, 2, 40};
            c[1] = (easel_pr_cord_t){EASEL_MX_SRC_SEQ, EASEL_MX_DST_TIMBRE, 2, 30};
            c[2] = (easel_pr_cord_t){EASEL_MX_SRC_ENV, EASEL_MX_DST_PM, 2, -25};
        }
        for (k = 0; k < NC; k++)
            least[k] = 127;
        memcpy(s0, c, sizeof c);
        for (e = 0; e < 120; e++) {           /* (within a bar's route changes: the routes kept, mostly) */
            easel_rp_evolve(&r, c, EASEL_RP_RHYTHMIC, INT[seed / 2u % 2u], &ALL, 0);
            for (k = 0; k < NC; k++)
                if (c[k].state && c[k].src == s0[k].src && c[k].dst == s0[k].dst) {
                    int32_t a = c[k].depth < 0 ? -c[k].depth : c[k].depth;
                    seen[k][(uint8_t)c[k].depth] = 1;
                    least[k] = a < least[k] ? a : least[k];
                }
        }
        for (k = 0; k < NC; k++)
            if (c[k].state && s0[k].state && c[k].src == s0[k].src && c[k].dst == s0[k].dst &&
                c[k].dst != EASEL_MX_DST_PITCH) {
                uint32_t v, n = 0;
                int32_t a0 = s0[k].depth < 0 ? -s0[k].depth : s0[k].depth;
                for (v = 0; v < 256; v++)
                    n += seen[k][v];
                lv_bad += n < 3u && a0 >= 8;
                shrunk += least[k] * 5 < a0;  /* (the shallowest level at 100 %: 25 % of its own) */
            }
    }
    /* (4) DRONE: slow and continuous, never CHAOTIC. Generated at 50 and 100 %: five minutes at rate 4, one at rate 8,
     *     moving every time; its motion and its route changes far below CHAOTIC's */
    for (ii = 0; ii < 2; ii++)
        for (seed = 1; seed <= 40; seed++) {
            uint32_t rate;
            for (rate = 4; rate <= 8; rate += 4) {
                memset(c, 0, sizeof c);
                easel_rp_seed(&r, seed * 911u);
                easel_rp_generate(&r, c, EASEL_RP_DRONE, INT[ii], &ALL);
                memcpy(s0, c, sizeof c);
                ev_run(&r, c, EASEL_RP_DRONE, INT[ii], rate, rate == 4 ? 300000u : 60000u, 0, &conn, &moved);
                drone_still += moved + 10u * conn < 10u * easel_rp_count(s0);   /* (still: under 10 % a cord moved in
                                               * all; a walk may come back near where it began, its motion still heard) */
                bad += !easel_rp_valid(c, EASEL_RP_DRONE);
                for (k = 0; k < NC; k++)
                    bad += c[k].state && c[k].dst == EASEL_MX_DST_PITCH;
                if (rate == 8) {
                    drone_mv[ii] += moved;
                    drone_n[ii] += easel_rp_count(s0);   /* (per cord: fewer cords at 50 %, the intensity's own) */
                    drone_conn += conn;
                }
            }
            memset(c, 0, sizeof c);
            easel_rp_seed(&r, seed * 911u);
            easel_rp_generate(&r, c, EASEL_RP_CHAOTIC, INT[ii], &ALL);
            ev_run(&r, c, EASEL_RP_CHAOTIC, INT[ii], 8, 60000u, 0, &conn, &moved);
            chaos_conn += conn;
            memset(c, 0, sizeof c);           /* ORGANIC: its walk at 50 % not a fraction of its walk at 100 % */
            easel_rp_seed(&r, seed * 911u);
            easel_rp_generate(&r, c, EASEL_RP_ORGANIC, 100, &ALL);
            ev_run(&r, c, EASEL_RP_ORGANIC, INT[ii], 8, 60000u, 0, &conn, &moved);
            org_mv[ii] += moved;
        }
    TU_CHECK(!bad, "EVOLVE: %u invalid", (unsigned)bad);
    TU_CHECK(!empty_bad, "an empty patch: %u of 300 runs did not move", (unsigned)empty_bad);
    TU_CHECK(!kept_touched && !held_bad, "every cord held: %u touched, %u runs made none of their own",
             (unsigned)kept_touched, (unsigned)held_bad);
    TU_CHECK(!lv_bad && !shrunk, "RHYTHMIC: %u cords on fewer than 3 levels, %u shrunk to nothing", (unsigned)lv_bad,
             (unsigned)shrunk);
    TU_CHECK(!drone_still, "DRONE: %u of 160 runs still", (unsigned)drone_still);
    TU_CHECK(drone_mv[0] * drone_n[1] * 10u >= drone_mv[1] * drone_n[0] * 4u && org_mv[0] * 10u >= org_mv[1] * 5u,
             "below 100 %%: DRONE's motion %u in %u cords, %u in %u; ORGANIC's %u of %u", (unsigned)drone_mv[0],
             (unsigned)drone_n[0], (unsigned)drone_mv[1], (unsigned)drone_n[1], (unsigned)org_mv[0], (unsigned)org_mv[1]);
    TU_CHECK(drone_conn * 20u < chaos_conn, "DRONE's route changes %u, CHAOTIC's %u", (unsigned)drone_conn,
             (unsigned)chaos_conn);
    printf("EVOLVE moves: an empty patch, every profile, 50 and 100 %%: cords made and moved (300 runs); every cord held: "
           "untouched, one of its own; RHYTHMIC: every cord through its levels, none shrunk; DRONE: 160 runs never still, "
           "motion at 50 %% %u of %u at 100 %%, route changes %u (CHAOTIC %u); ORGANIC at 50 %% %u of %u\n",
           (unsigned)drone_mv[0], (unsigned)drone_mv[1], (unsigned)drone_conn, (unsigned)chaos_conn, (unsigned)org_mv[0],
           (unsigned)org_mv[1]);
}

/* a patch taken as it is (a preset after a GENERATE: task 12): easel_rp_adopt makes its cords' depths the walks'
 * centres, RHYTHMIC's levels. Without it the walks kept the GENERATE's centres, slot by slot (a cord before it there) */
static void t_adopt(void)
{
    static const int32_t SPAN[EASEL_RP_PROFILES] = {43, 0, 0, 50, 0};   /* dmax - dmin + 10: ORGANIC, DRONE */
    uint32_t k, seed, prof, field_bad = 0, rh_bad = 0, rh_n = 0;
    uint32_t in[EASEL_RP_PROFILES][2], life[EASEL_RP_PROFILES][2];   /* [adopted, not]: events inside its own window */
    easel_rp_t r, r2;
    easel_pr_cord_t g[NC], p[NC];
    memset(in, 0, sizeof in);
    memset(life, 0, sizeof life);
    easel_rp_seed(&r, 5u);
    easel_rp_seed(&r2, 6u);
    memset(g, 0, sizeof g);
    memset(p, 0, sizeof p);
    easel_rp_generate(&r, g, EASEL_RP_NOISE, 100, &ALL);
    easel_rp_generate(&r2, p, EASEL_RP_ORGANIC, 100, &ALL);
    {
        easel_rp_t was = r;
        easel_rp_adopt(&r, p, 0x00FFu);
        for (k = 0; k < NC; k++)
            field_bad += k < 8u ? (r.home[k] != (p[k].state ? p[k].depth : 0) || r.vel[k] != 0)
                                : (r.home[k] != was.home[k] || r.vel[k] != was.vel[k]);
    }
    for (prof = 0; prof < EASEL_RP_PROFILES; prof++) {
        int a;
        if (prof != EASEL_RP_ORGANIC && prof != EASEL_RP_DRONE && prof != EASEL_RP_RHYTHMIC)
            continue;
        for (a = 0; a < 2; a++)
            for (seed = 1; seed <= 200; seed++) {
                int32_t own[NC];
                uint32_t e, alive = 0;
                memset(g, 0, sizeof g);
                memset(p, 0, sizeof p);
                easel_rp_seed(&r, seed);
                easel_rp_generate(&r, g, prof, 100, &ALL);             /* the patch before */
                easel_rp_seed(&r2, seed * 7919u + 13u);
                easel_rp_generate(&r2, p, prof, 100, &ALL);            /* the preset loaded after it */
                if (!a)
                    easel_rp_adopt(&r, p, ~0u);
                for (k = 0; k < NC; k++) {
                    own[k] = p[k].depth;
                    alive |= (uint32_t)(p[k].state != 0) << k;
                }
                for (e = 0; e < 300u; e++) {
                    easel_pr_cord_t was[NC];
                    memcpy(was, p, sizeof p);
                    easel_rp_evolve(&r, p, prof, 100, &ALL, 0);
                    for (k = 0; k < NC; k++) {
                        int32_t d;
                        if (!(alive >> k & 1u))
                            continue;
                        if (!p[k].state || p[k].src != was[k].src || p[k].dst != was[k].dst) {
                            alive &= ~(1u << k);              /* (re-routed, taken out: no longer the preset's) */
                            continue;
                        }
                        d = p[k].depth - own[k];
                        if (prof == EASEL_RP_RHYTHMIC) {      /* its levels: never past its own depth */
                            if (!a) {
                                rh_n++;
                                rh_bad += (own[k] >= 0 ? p[k].depth > own[k] || p[k].depth < 0
                                                       : p[k].depth < own[k] || p[k].depth > 0);
                            }
                            continue;
                        }
                        life[prof][a]++;
                        in[prof][a] += (d < 0 ? -d : d) <= SPAN[prof] / 2;
                    }
                }
            }
    }
    TU_CHECK(!field_bad, "adopt: the cords named taken (their depths, at rest), the others untouched (%u)",
             (unsigned)field_bad);
    TU_CHECK(in[EASEL_RP_ORGANIC][0] * 100u >= life[EASEL_RP_ORGANIC][0] * 99u &&
             in[EASEL_RP_DRONE][0] * 100u >= life[EASEL_RP_DRONE][0] * 99u,
             "a preset's walks round its own depths: ORGANIC %u of %u, DRONE %u of %u events inside",
             (unsigned)in[EASEL_RP_ORGANIC][0], (unsigned)life[EASEL_RP_ORGANIC][0], (unsigned)in[EASEL_RP_DRONE][0],
             (unsigned)life[EASEL_RP_DRONE][0]);
    TU_CHECK(rh_n > 1000u && !rh_bad, "RHYTHMIC: a preset's cords on their own levels (%u of %u past)",
             (unsigned)rh_bad, (unsigned)rh_n);
    printf("adopt: a preset after a GENERATE, its walks round its own depths: ORGANIC %.1f %% of events inside (the "
           "GENERATE's centres kept: %.1f %%), DRONE %.1f %% (%.1f %%); RHYTHMIC %u levels, none past its depth\n",
           100.0 * in[EASEL_RP_ORGANIC][0] / life[EASEL_RP_ORGANIC][0],
           100.0 * in[EASEL_RP_ORGANIC][1] / life[EASEL_RP_ORGANIC][1],
           100.0 * in[EASEL_RP_DRONE][0] / life[EASEL_RP_DRONE][0], 100.0 * in[EASEL_RP_DRONE][1] / life[EASEL_RP_DRONE][1],
           (unsigned)rh_n);
}

/* EVOLVE's pace (task 13), what a player hears at RATE 8: ORGANIC's cords most of their way within 5 s (8 events),
 * DRONE's within 10 s (7), at 100 and 50 % (at 2e8ef3e..02a18fd: 6.6 and 4.7 points, 4.0 and 2.6); a cord on a source
 * standing still (a modulator at audio rate, the pulser, the sequencer off: its depth unheard) given a moving one, its
 * destination and depth kept (ORGANIC, RHYTHMIC, DRONE; never CHAOTIC's, NOISE's way); RHYTHMIC's accents at 50 %
 * still accents; a walk at a full destination back the other way, not pressed against it */
static void t_pace(void)
{
    static const uint32_t PROF[3] = {EASEL_RP_ORGANIC, EASEL_RP_RHYTHMIC, EASEL_RP_DRONE};
    easel_rp_act_t still_act = ALL;
    uint32_t k, seed, pi, ii, still0[3] = {0, 0, 0}, still[3] = {0, 0, 0}, moved = 0, kept = 0, rh = 0, rh_deep = 0;
    uint32_t streaks = 0;
    double pace[2][2];
    still_act.a[EASEL_MX_SRC_MODOSC] = 5;    /* (rp_activity's: the modulator above 80 Hz, the pulser off, the
                                              * sequencer standing) */
    still_act.a[EASEL_MX_SRC_PULSER] = 5;
    still_act.a[EASEL_MX_SRC_SEQ] = 10;
    for (pi = 0; pi < 2; pi++)
        for (ii = 0; ii < 2; ii++) {
            uint32_t prof = pi ? EASEL_RP_DRONE : EASEL_RP_ORGANIC, inten = ii ? 50u : 100u, n = pi ? 7u : 8u, c = 0;
            double d = 0;
            for (seed = 1; seed <= 200; seed++) {
                easel_rp_t r;
                easel_pr_cord_t a[NC], s[NC];
                uint32_t e, alive = 0;
                memset(a, 0, sizeof a);
                easel_rp_seed(&r, seed * 977u);
                easel_rp_generate(&r, a, prof, inten, &ALL);
                memcpy(s, a, sizeof a);
                for (k = 0; k < NC; k++)
                    alive |= (uint32_t)(a[k].state != 0) << k;
                for (e = 0; e < n; e++)
                    easel_rp_evolve(&r, a, prof, inten, &ALL, 0);
                for (k = 0; k < NC; k++)
                    if ((alive >> k & 1u) && a[k].state && a[k].src == s[k].src && a[k].dst == s[k].dst) {
                        d += a[k].depth > s[k].depth ? a[k].depth - s[k].depth : s[k].depth - a[k].depth;
                        c++;
                    }
            }
            pace[pi][ii] = d / c;
        }
    for (pi = 0; pi < 3; pi++)
        for (seed = 1; seed <= 200; seed++) {
            easel_rp_t r;
            easel_pr_cord_t a[NC], w[NC];
            uint32_t e, prof = PROF[pi];
            memset(a, 0, sizeof a);
            easel_rp_seed(&r, seed * 131u);
            easel_rp_generate(&r, a, prof, 100, &ALL);
            for (k = 0; k < NC; k++)              /* (RHYTHMIC's pitch: its intervals held, no accent on them) */
                still0[pi] += a[k].state && still_act.a[a[k].src] < 20u &&
                              !(prof == EASEL_RP_RHYTHMIC && a[k].dst == EASEL_MX_DST_PITCH);
            for (e = 0; e < 20u; e++) {
                memcpy(w, a, sizeof a);
                easel_rp_evolve(&r, a, prof, 100, &still_act, 0);
                for (k = 0; k < NC; k++)
                    if (w[k].state && a[k].state && w[k].dst == a[k].dst && w[k].src != a[k].src &&
                        still_act.a[w[k].src] < 20u) {
                        moved++;
                        kept += a[k].depth == w[k].depth;
                    }
            }
            for (k = 0; k < NC; k++)
                still[pi] += a[k].state && still_act.a[a[k].src] < 20u &&
                             !(prof == EASEL_RP_RHYTHMIC && a[k].dst == EASEL_MX_DST_PITCH);
        }
    for (seed = 1; seed <= 200; seed++) {    /* RHYTHMIC at 50 %: a cord's lowest accent at most half its highest */
        easel_rp_t r;
        easel_pr_cord_t a[NC], s[NC];
        int32_t lo[NC], hi[NC];
        uint32_t e, alive = 0;
        memset(a, 0, sizeof a);
        easel_rp_seed(&r, seed * 37u);
        easel_rp_generate(&r, a, EASEL_RP_RHYTHMIC, 50, &ALL);
        memcpy(s, a, sizeof a);
        for (k = 0; k < NC; k++) {
            lo[k] = 1000;
            hi[k] = 0;
            alive |= (uint32_t)(a[k].state && a[k].dst != EASEL_MX_DST_PITCH) << k;
        }
        for (e = 0; e < 64u; e++) {
            easel_rp_evolve(&r, a, EASEL_RP_RHYTHMIC, 50, &ALL, 0);
            for (k = 0; k < NC; k++) {
                int32_t v = a[k].depth < 0 ? -a[k].depth : a[k].depth;
                if (!(alive >> k & 1u))
                    continue;
                if (!a[k].state || a[k].src != s[k].src || a[k].dst != s[k].dst) {
                    alive &= ~(1u << k);
                    continue;
                }
                lo[k] = v < lo[k] ? v : lo[k];
                hi[k] = v > hi[k] ? v : hi[k];
            }
        }
        for (k = 0; k < NC; k++)
            if (alive >> k & 1u) {
                rh++;
                rh_deep += lo[k] * 2 <= hi[k];
            }
    }
    for (seed = 1; seed <= 200; seed++) {    /* DRONE: a cord still 10 events in a row at a full destination */
        easel_rp_t r;
        easel_pr_cord_t a[NC], w[NC];
        uint32_t e, run[NC];
        memset(a, 0, sizeof a);
        memset(run, 0, sizeof run);
        easel_rp_seed(&r, seed);
        easel_rp_generate(&r, a, EASEL_RP_DRONE, 100, &ALL);
        for (e = 0; e < 200u; e++) {
            memcpy(w, a, sizeof a);
            easel_rp_evolve(&r, a, EASEL_RP_DRONE, 100, &ALL, 0);
            for (k = 0; k < NC; k++) {
                int32_t j, sum = 0;
                if (!a[k].state || w[k].src != a[k].src || w[k].dst != a[k].dst || w[k].depth != a[k].depth) {
                    run[k] = 0;
                    continue;
                }
                if (++run[k] != 10u)
                    continue;
                for (j = 0; j < (int32_t)NC; j++)
                    if (a[j].state && a[j].dst == a[k].dst)
                        sum += a[j].depth < 0 ? -a[j].depth : a[j].depth;
                streaks += sum >= 2 * 40 - 2;     /* (DRONE's cap: 40 % x 2) */
            }
        }
    }
    TU_CHECK(pace[0][0] >= 8.0 && pace[0][1] >= 6.5 && pace[1][0] >= 8.0 && pace[1][1] >= 5.5,
             "RATE 8: ORGANIC's cords %.1f / %.1f points in 5 s (100 / 50 %%), DRONE's %.1f / %.1f in 10 s",
             pace[0][0], pace[0][1], pace[1][0], pace[1][1]);
    TU_CHECK(still[0] * 50u <= still0[0] && still[1] * 50u <= still0[1] && still[2] * 50u <= still0[2] &&
             moved > 500u && kept * 100u >= moved * 99u,
             "still sources: ORGANIC %u -> %u, RHYTHMIC %u -> %u, DRONE %u -> %u cords in 20 events; %u given a moving "
             "source, %u their depth kept", (unsigned)still0[0], (unsigned)still[0], (unsigned)still0[1],
             (unsigned)still[1], (unsigned)still0[2], (unsigned)still[2], (unsigned)moved, (unsigned)kept);
    TU_CHECK(rh > 300u && rh_deep * 10u >= rh * 9u, "RHYTHMIC at 50 %%: %u of %u cords with accents", (unsigned)rh_deep,
             (unsigned)rh);
    TU_CHECK(streaks <= 20u, "DRONE: %u walks pressed against a full destination", (unsigned)streaks);
    printf("EVOLVE's pace at RATE 8: ORGANIC %.1f / %.1f points a cord in 5 s (100 / 50 %%), DRONE %.1f / %.1f in 10 s; "
           "still sources: ORGANIC %u -> %u, RHYTHMIC %u -> %u, DRONE %u -> %u cords in 20 events (depth kept: %u of "
           "%u); RHYTHMIC at 50 %%: %u of %u cords with accents; DRONE at a full destination: %u\n", pace[0][0],
           pace[0][1], pace[1][0], pace[1][1], (unsigned)still0[0], (unsigned)still[0], (unsigned)still0[1],
           (unsigned)still[1], (unsigned)still0[2], (unsigned)still[2], (unsigned)kept, (unsigned)moved,
           (unsigned)rh_deep, (unsigned)rh, (unsigned)streaks);
}

int main(void)
{
    t_zero_and_seed();
    t_valid_and_capacity();
    t_profiles();
    t_details();
    t_evolve_moves();
    t_adopt();
    t_pace();
    if (tu_fail) { printf("rpatch test FAILED\n"); return 1; }
    printf("rpatch test ok\n");
    return 0;
}
