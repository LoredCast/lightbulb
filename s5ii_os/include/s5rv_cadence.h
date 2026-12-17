#ifndef S5RV_CADENCE_H
#define S5RV_CADENCE_H
#include <stdint.h>
#include <stdbool.h>

/* Same streaming estimator for the camera's sidecar and Studio's two scan
 * paths. Quantize each gap to *sensor slots*, then use the whole time span
 * to cancel the roughly 1 ms timestamp jitter. No FPU on the camera. */
static const uint32_t s5rv_rates[] = {24, 25, 30, 48, 50, 60};
enum { S5RV_N_RATES = sizeof(s5rv_rates) / sizeof(s5rv_rates[0]) };
typedef struct {
    uint64_t ticks, slots[S5RV_N_RATES];
    uint32_t singles[S5RV_N_RATES], intervals;
    bool invalid;
} s5rv_cadence_t;

static inline void s5rv_cadence_add(s5rv_cadence_t *c, uint64_t delta, uint32_t hz)
{
    if (!hz || !delta || delta > 2ULL * hz) { c->invalid = true; return; }
    c->ticks += delta;
    ++c->intervals;
    for (unsigned i = 0; i < S5RV_N_RATES; ++i) {
        uint64_t n = (delta * s5rv_rates[i] + hz / 2U) / hz;
        c->slots[i] += n ? n : 1;
        if (n == 1) ++c->singles[i];
    }
}

/* Leave the original rate alone for short, ambiguous or heavily decimated
 * samples. In particular 50p with every other frame missing looks like 25p. */
static inline bool s5rv_cadence_resolve(const s5rv_cadence_t *c, uint32_t hz,
                                        uint32_t *num, uint32_t *den)
{
    if (c->invalid || !hz || c->ticks < hz || c->intervals < 16) return false;
    for (unsigned i = 0; i < S5RV_N_RATES; ++i) {
        uint32_t rate = s5rv_rates[i];
        if (c->singles[i] < 8 || c->singles[i] < c->intervals / 5) continue;
        uint64_t expected = c->ticks * rate, actual = c->slots[i] * hz;
        uint64_t err = expected > actual ? expected - actual : actual - expected;
        if (err > expected / 200) continue;
        if (*den && *num >= (uint64_t)rate * *den * 19 / 10) return false;
        uint32_t n = rate, d = 1;
        if (rate == 24 || rate == 30 || rate == 60) {
            /* Distinguish 1000/1001 from integral only with enough baseline
             * and a margin around the midpoint. Keep a plausible prior. */
            bool same = *den && ((uint64_t)*num == (uint64_t)rate * *den ||
                         (uint64_t)*num * 1001 == (uint64_t)rate * 1000 * *den);
            bool uncertain = c->ticks < 4ULL * hz ||
                             (err > expected / 3000 && err < expected / 1500) ||
                             err > expected / 650;
            if (uncertain && same) return false;
            if (expected > actual && err > expected / 2000) { n *= 1000; d = 1001; }
        }
        *num = n;
        *den = d;
        return true;
    }
    return false;
}
#endif
