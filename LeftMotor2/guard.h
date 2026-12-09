#ifndef LEFT_MOTOR2_GUARD_H
#define LEFT_MOTOR2_GUARD_H
#include <stdint.h>

static inline uint32_t left_hall_fault(unsigned prev, unsigned now) {
    static const uint8_t sector[8] = {255, 2, 0, 1, 4, 3, 5, 255};
    if (now == 0 || now >= 7) return 1;
    if (prev == 0xff) return 0;
    if (prev == 0 || prev >= 7) return 1;
    unsigned delta = (6u + sector[now] - sector[prev]) % 6u;
    return delta != 0 && delta != 1 && delta != 5;
}

/* Keep the three signed phase commands in proportion around the PWM midpoint.
 * This is a modulation ceiling, not a current rating. */
static inline void left_scale_phases(volatile int16_t *out) {
    int peak = 0;
    for (unsigned i = 0; i < 3; ++i) {
        int v = out[i];
        int magnitude = v < 0 ? -v : v;
        if (magnitude > peak) peak = magnitude;
    }
    if (peak > 16) {
        for (unsigned i = 0; i < 3; ++i) out[i] = (int16_t)(out[i] * 16 / peak);
    }
}

static inline unsigned distance_codes(unsigned a, unsigned b) {
    return a > b ? a - b : b - a;
}

/* |I4|+|I5| also bounds the magnitude of the unsensed third phase. Each
 * limit is the number of ADC codes at the same commissioned current. */
static inline int phase_limit_exceeded(unsigned adc4, unsigned zero4, unsigned lim4,
                                       unsigned adc5, unsigned zero5, unsigned lim5) {
    return distance_codes(adc4, zero4) * lim5 + distance_codes(adc5, zero5) * lim4
        >= lim4 * lim5;
}
#endif
