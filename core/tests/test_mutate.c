/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: MUTATE (core/easel_mutate): nothing at 0, the same variations from the same seed, every value in its
 * range and its safe range (never further out), KEEP never, CHOICE only above 50, the size growing with the amount,
 * the matrix's protected destinations never touched or routed to. */
#include <string.h>
#include "test_util.h"
#include "../easel_mutate.h"

#define N 12
static const easel_mut_param_t D[N] = {
    {0, 100, 0, 100, EASEL_MUT_CONT},  {0, 100, 0, 70, EASEL_MUT_CONT},   {0, 18, 0, 18, EASEL_MUT_CONT},
    {-104, 111, -104, 111, EASEL_MUT_CONT}, {0, 3, 0, 3, EASEL_MUT_CHOICE}, {0, 1, 0, 1, EASEL_MUT_CHOICE},
    {0, 100, 0, 100, EASEL_MUT_KEEP},  {0, 24, 0, 24, EASEL_MUT_KEEP},    {3, 5, 3, 5, EASEL_MUT_CONT},
    {2, 98, 2, 98, EASEL_MUT_CONT},    {-32768, 32767, -100, 100, EASEL_MUT_CONT}, {0, 27, 0, 27, EASEL_MUT_CONT}};

static void t_zero_and_seed(void)
{
    int16_t a[N] = {50, 80, 9, 0, 1, 0, 100, 12, 4, 50, 0, 15}, b[N];
    easel_mut_rng_t r, q;
    uint32_t k, same = 1, differ = 0;
    easel_mut_seed(&r, 1234u);
    memcpy(b, a, sizeof a);
    TU_CHECK(easel_mutate_params(b, D, N, 0, &r) == 0 && !memcmp(a, b, sizeof a) && r.s == 1234u, "0: nothing, no draw");
    for (k = 0; k < 1000; k++) {              /* the same seed, the same calls: the same values */
        int16_t x[N], y[N];
        memcpy(x, a, sizeof a);
        memcpy(y, a, sizeof a);
        easel_mut_seed(&r, 77u + k);
        easel_mut_seed(&q, 77u + k);
        easel_mutate_params(x, D, N, k % 101u, &r);
        easel_mutate_params(y, D, N, k % 101u, &q);
        same &= !memcmp(x, y, sizeof x) && r.s == q.s;
        easel_mut_seed(&q, 78u + k);
        memcpy(y, a, sizeof a);
        easel_mutate_params(y, D, N, 100u, &q);
        easel_mut_seed(&r, 77u + k);
        memcpy(x, a, sizeof a);
        easel_mutate_params(x, D, N, 100u, &r);
        differ += !!memcmp(x, y, sizeof x);
    }
    TU_CHECK(same, "reproducible");
    TU_CHECK(differ > 950u, "another seed, another variation (%u of 1000)", (unsigned)differ);
    printf("amount 0: nothing changed, nothing drawn; 1000 seeds: the same variation twice, another seed another (%u)\n",
           (unsigned)differ);
}

static void t_ranges(void)
{
    easel_mut_rng_t r;
    uint32_t k, i, bad = 0, keep = 0, choice_low = 0;
    easel_mut_seed(&r, 99u);
    for (k = 0; k < 200000u; k++) {           /* any start (out of range too), any amount: in range, in the safe one */
        int16_t v[N], w[N];
        uint32_t a = (uint32_t)(tu_rand() % 111u);
        for (i = 0; i < N; i++)
            v[i] = (int16_t)(tu_rand() & 1u ? (int32_t)(tu_rand() % 65536u) - 32768
                                            : D[i].lo + (int32_t)(tu_rand() % (uint32_t)(D[i].hi - D[i].lo + 1)));
        memcpy(w, v, sizeof v);
        easel_mutate_params(w, D, N, a, &r);
        if (!a) {                              /* 0: the values as they came, whatever they are */
            bad += memcmp(w, v, sizeof v) != 0;
            continue;
        }
        for (i = 0; i < N; i++) {
            int32_t in = v[i] < D[i].lo ? D[i].lo : v[i] > D[i].hi ? D[i].hi : v[i];
            if (D[i].kind == EASEL_MUT_KEEP) {
                keep += w[i] != v[i];
                continue;
            }
            if (D[i].kind == EASEL_MUT_CHOICE && a <= 50u)
                choice_low += w[i] != in;     /* (brought into range only) */
            bad += w[i] < D[i].lo || w[i] > D[i].hi;
            if (D[i].kind == EASEL_MUT_CONT && w[i] != in)   /* a step: inside the cap, or not further out than it was */
                bad += (w[i] > D[i].cap_hi && w[i] > in) || (w[i] < D[i].cap_lo && w[i] < in);
        }
    }
    TU_CHECK(!bad && !keep && !choice_low, "out of range %u, KEEP changed %u, CHOICE below 51 %u", (unsigned)bad,
             (unsigned)keep, (unsigned)choice_low);
    printf("200000 mutations from any values (out of range too), amounts 0..110: all in range and in their safe ranges"
           " (never further out), KEEP never, CHOICE never at 50 or less\n");
}

static void t_size(void)
{
    static const uint32_t A[5] = {5, 10, 30, 60, 100};
    double mean[5];
    uint32_t j, k;
    easel_mut_rng_t r;
    easel_mut_param_t d = {0, 1000, 0, 1000, EASEL_MUT_CONT};
    for (j = 0; j < 5; j++) {
        double s = 0;
        easel_mut_seed(&r, 5u);
        for (k = 0; k < 20000u; k++) {
            int16_t v = 500;
            easel_mutate_params(&v, &d, 1, A[j], &r);
            s += fabs((double)v - 500.0);
        }
        mean[j] = s / 20000.0 / 1000.0 * 100.0;  /* % of the range */
    }
    for (j = 1; j < 5; j++)
        TU_CHECK(mean[j] > mean[j - 1] * 1.5, "grows: %.3f %%", mean[j]);
    TU_CHECK(mean[1] < 0.5 && mean[4] > 15.0, "subtle at 10 (%.3f %%), deep at 100 (%.2f %%)", mean[1], mean[4]);
    printf("mean change, %% of the range, at 5 / 10 / 30 / 60 / 100: %.3f %.3f %.2f %.2f %.2f\n", mean[0], mean[1],
           mean[2], mean[3], mean[4]);
}

static void t_cords(void)
{
    easel_mut_rng_t r;
    uint32_t k, i, bad = 0, made_low = 0, made_high = 0;
    const uint32_t protect = 1u << 0 | 1u << 7;        /* PITCH, PERIOD */
    easel_mut_seed(&r, 3u);
    for (k = 0; k < 50000u; k++) {
        easel_pr_cord_t c[EASEL_PR_CORDS], o[EASEL_PR_CORDS];
        uint32_t a = (uint32_t)(tu_rand() % 101u), used0 = 0, used1 = 0;
        for (i = 0; i < EASEL_PR_CORDS; i++) {
            c[i].state = (uint8_t)(tu_rand() % 4u == 0 ? tu_rand() % 3u : 0u);
            c[i].src = (uint8_t)(tu_rand() % EASEL_PR_SRCS);
            c[i].dst = (uint8_t)(tu_rand() % EASEL_PR_DSTS);
            c[i].depth = (int8_t)((int32_t)(tu_rand() % 201u) - 100);
            used0 += c[i].state != 0;
        }
        memcpy(o, c, sizeof c);
        easel_mutate_cords(c, protect, a, &r);
        for (i = 0; i < EASEL_PR_CORDS; i++) {
            used1 += c[i].state != 0;
            bad += c[i].depth < -100 || c[i].depth > 100 || c[i].src >= EASEL_PR_SRCS || c[i].dst >= EASEL_PR_DSTS;
            if (o[i].state && (protect >> o[i].dst & 1u))
                bad += memcmp(&o[i], &c[i], sizeof c[i]) != 0;
            if (!o[i].state && c[i].state)
                bad += (protect >> c[i].dst & 1u) != 0;
            if (o[i].state)
                bad += o[i].src != c[i].src || o[i].dst != c[i].dst || o[i].state != c[i].state;
        }
        if (used1 > used0) {
            bad += used1 != used0 + 1u;
            if (a <= 60u)
                made_low++;
            else
                made_high++;
        }
    }
    TU_CHECK(!bad && !made_low && made_high > 100u, "cords: bad %u, new at <= 60: %u, above: %u", (unsigned)bad,
             (unsigned)made_low, (unsigned)made_high);
    printf("cords: 50000 mutations: depths in range, routes kept, protected destinations untouched and never routed to,"
           " one new cord at most (%u, all above 60 %%)\n", (unsigned)made_high);
}

int main(void)
{
    t_zero_and_seed();
    t_ranges();
    t_size();
    t_cords();
    if (tu_fail) { printf("mutate test FAILED\n"); return 1; }
    printf("mutate test ok\n");
    return 0;
}
