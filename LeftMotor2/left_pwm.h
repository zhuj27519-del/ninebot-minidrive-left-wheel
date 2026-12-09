#ifndef LEFT_MOTOR2_PWM_H
#define LEFT_MOTOR2_PWM_H
#include <stdint.h>

/* Index is PB8:PB7:PB6. Columns go directly to TIM1 CCR1/2/3. The
 * vectors come from the four-mode image's six-step branch and Hall packing.
 * The zero component means midpoint PWM. The bridge enable is separate. */
static const int8_t left_vector[8][3] = {
    {0,0,0}, {-1,0,1}, {1,-1,0}, {0,-1,1},
    {0,1,-1}, {-1,1,0}, {1,0,-1}, {0,0,0}
};

/* Project the controller's voltage request onto the present Hall sector.
 * Opposite requests reverse the vector; the two active phases stay balanced.
 * The caller disables MOE for invalid Hall or a missing permit. */
static inline void left_phase_command(unsigned hall, int amplitude, volatile int16_t *phase) {
    const int8_t *v=left_vector[hall<8 ? hall : 0];
    if (amplitude>16) amplitude=16;
    if (amplitude< -16) amplitude= -16;
    for (unsigned i=0; i<3; ++i) phase[i]=(int16_t)(amplitude*v[i]);
}

static inline void left_pwm_step(unsigned hall, volatile int16_t *phase) {
    const int8_t *v=left_vector[hall<8 ? hall : 0];
    int demand=(v[0]*phase[0]+v[1]*phase[1]+v[2]*phase[2])/2;
    left_phase_command(hall,demand,phase);
}
#endif
