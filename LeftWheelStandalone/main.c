#include "stm32f1xx.h"

#ifdef SPEED_TEST_20S
#include "speed_capture.h"
enum { DRIVE_SECONDS = 20 };
#else
enum { DRIVE_SECONDS = 3 };
#endif
#ifndef SPEED_CEILING
#define SPEED_CEILING 80
#endif
enum { PWM_BOOST = SPEED_CEILING, PWM_MAX = PWM_BOOST - 16 };
enum { CORE_HZ = 64000000, DELAY = 10 * CORE_HZ, END = DELAY + DRIVE_SECONDS * CORE_HZ,
       PWM_PERIOD = 2000, PWM_START = 8, RAMP_STEP = CORE_HZ/500,
       DC_CHOP_LIMIT = 1000, DC_ZERO_FRAMES = 2000,
       BUS_MIN = 2600, BUS_MAX = 3010, ZERO_SAMPLES = 256 };

__asm__(".section .vectors,\"a\",%progbits\n"
        ".word 0x2000c000, Reset_Handler\n.rept 74\n.word Fault_Handler\n.endr\n.previous");

enum StopReason { CPU_FAULT=1, ADC_TIMEOUT, PWM_TIMEOUT, RESET_FAULT, HALL_INVALID,
                  ZERO_RANGE, HALL_MOVED, TIME_COMPLETE, BUS_RANGE,
                  NO_EDGE=12, SPEED_LIMIT, NO_SPEED_REFERENCE,
                  RIGHT_HALL_INVALID, RIGHT_NO_EDGE };
#ifdef VERIFY_DRIVE
#include "verify_drive.h"
#endif
#ifdef STOP_LOG
#include "stop_log.h"
#else
#define TRACE(field, value) ((void)(value))
#endif
static void halt(enum StopReason reason) __attribute__((noreturn));
#ifdef REMOTE_CONTROL
static void remote_fault(enum StopReason reason) __attribute__((noreturn));
#endif
static void bridges_off(void) {
    TIM1->BDTR &= ~TIM_BDTR_MOE;
#ifdef DUAL_BENCH
    TIM8->BDTR &= ~TIM_BDTR_MOE;
#endif
}
static void halt(enum StopReason reason) {
    bridges_off();
    __DSB();
#ifdef STOP_LOG
    if (reason != CPU_FAULT) save_stop(reason);
#else
    (void)reason;
#endif
#ifdef REMOTE_CONTROL
    if (reason!=CPU_FAULT) remote_fault(reason);
#endif
    for (;;) IWDG->KR = 0xaaaa;
}
void Fault_Handler(void) { halt(CPU_FAULT); }

static void pin(GPIO_TypeDef *port, unsigned n, unsigned mode) {
    volatile uint32_t *reg = n < 8 ? &port->CRL : &port->CRH;
    unsigned shift = 4 * (n % 8);
    *reg = (*reg & ~(15u << shift)) | (mode << shift);
}

#ifdef REMOTE_CONTROL
#include "remote_control.h"
static void remote_fault(enum StopReason reason) {
    remote.state='X';
    remote.reason=(uint8_t)reason;
    for (;;) {
        remote_poll();
        IWDG->KR=0xaaaa;
    }
}
#endif

static void configure_bridge(TIM_TypeDef *timer) {
    timer->BDTR = TIM_BDTR_OSSI | TIM_BDTR_OSSR | 48u;
    timer->ARR = PWM_PERIOD;
    timer->CCR1 = timer->CCR2 = timer->CCR3 = PWM_PERIOD / 2;
    timer->CCMR1 = 0x6868;
    timer->CCMR2 = 0x68;
    timer->CCER = 0x555;
    timer->CR1 = TIM_CR1_CMS_0 | TIM_CR1_ARPE;
    timer->EGR = TIM_EGR_UG;
}
static void setup(void) {
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPBEN | RCC_APB2ENR_IOPCEN |
                    RCC_APB2ENR_TIM1EN | RCC_APB2ENR_ADC1EN;
    (void)RCC->APB2ENR;
    /* The V1.B image sets both board control outputs high during startup. */
    GPIOB->BSRR = GPIOC->BSRR = 1u << 9;
    pin(GPIOB,9,2);
    pin(GPIOC,9,2);
    FLASH->ACR = FLASH_ACR_PRFTBE | FLASH_ACR_LATENCY_2;
    RCC->CFGR = RCC_CFGR_PLLMULL16 | RCC_CFGR_PPRE1_DIV2 | RCC_CFGR_ADCPRE_DIV6;
    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY)) {}
    RCC->CFGR |= RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {}
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    /* Match the reference's PWM1, active-high complementary outputs and
       48-clock dead time. MOE stays clear throughout initialization. */
    configure_bridge(TIM1);
    for (unsigned i=0; i<3; ++i) {
        pin(GPIOA,8+i,11);
        pin(GPIOB,13+i,11);
        pin(GPIOB,6+i,4); /* external Hall circuitry */
    }
#ifdef DUAL_BENCH
    RCC->APB2ENR |= RCC_APB2ENR_TIM8EN;
    (void)RCC->APB2ENR;
    configure_bridge(TIM8);
    for (unsigned i=0; i<3; ++i) {
        pin(GPIOC,6+i,11);
        pin(GPIOA,i,4);
    }
    pin(GPIOA,7,11);
    pin(GPIOB,0,11);
    pin(GPIOB,1,11);
    TIM8->CR1 |= TIM_CR1_CEN;
#endif
    TIM1->CR1 |= TIM_CR1_CEN;
    pin(GPIOA,6,0); /* PA6 = ADC1_IN6, TIM1 DC-link sample in V1.B. */
    pin(GPIOC,1,0);
    pin(GPIOC,4,0);
    pin(GPIOC,5,0);
    /* Longer acquisition on the battery divider; current channels stay fast. */
    ADC1->SMPR1 = (6u<<3) | (2u<<12) | (2u<<15);
    ADC1->CR2 = ADC_CR2_ADON | ADC_CR2_EXTTRIG | ADC_CR2_EXTSEL;
    uint32_t t = DWT->CYCCNT;
    while (DWT->CYCCNT-t < 640) {}
    ADC1->CR2 |= ADC_CR2_RSTCAL;
    while (ADC1->CR2 & ADC_CR2_RSTCAL) {}
    ADC1->CR2 |= ADC_CR2_CAL;
    while (ADC1->CR2 & ADC_CR2_CAL) {}
}

static unsigned adc(unsigned channel) {
    ADC1->SQR3 = channel;
    ADC1->CR2 |= ADC_CR2_SWSTART;
    uint32_t t = DWT->CYCCNT;
    while (!(ADC1->SR & ADC_SR_EOC))
        if (DWT->CYCCNT-t > 2000) halt(ADC_TIMEOUT);
    return ADC1->DR;
}
static unsigned difference(unsigned a, unsigned b) {
    return a>b ? a-b : b-a;
}
static unsigned hall_code(void) { return (GPIOB->IDR >> 6) & 7; }

/* A multi-bit jump needs two identical valid samples before driving again.
   Only a subsequent adjacent transition counts as rotor motion. */
enum HallUpdate { HALL_STEADY, HALL_EDGE, HALL_WAIT, HALL_RESYNC };
static enum HallUpdate update_hall(unsigned hall, unsigned *previous, unsigned *pending) {
    unsigned change=*previous ^ hall;
    if (*pending || (change & (change-1u))) {
        if (*pending!=hall) {
            *pending=hall;
            return HALL_WAIT;
        }
        *pending=0;
        *previous=hall;
        return HALL_RESYNC;
    }
    *previous=hall;
    return change ? HALL_EDGE : HALL_STEADY;
}
static void next_frame(void) {
    /* Sample PC4/PC5 in the low-side conduction interval near counter top. */
    uint32_t t = DWT->CYCCNT;
    while (TIM1->CR1 & TIM_CR1_DIR)
        if (DWT->CYCCNT-t > 8000) halt(PWM_TIMEOUT);
    while (!(TIM1->CR1 & TIM_CR1_DIR))
        if (DWT->CYCCNT-t > 8000) halt(PWM_TIMEOUT);
}

static void command(TIM_TypeDef *timer, unsigned hall, int level) {
    static const int8_t phase[8][3] = {
        {0,0,0},{-1,0,1},{1,-1,0},{0,-1,1},
        {0,1,-1},{-1,1,0},{1,0,-1},{0,0,0}
    };
    timer->CCR1 = PWM_PERIOD/2 + level*phase[hall][0];
    timer->CCR2 = PWM_PERIOD/2 + level*phase[hall][1];
    timer->CCR3 = PWM_PERIOD/2 + level*phase[hall][2];
}

typedef struct { unsigned low, high, sum; } ZeroWindow;

static void add_zero_sample(ZeroWindow *window, unsigned code) {
    if (code < window->low) window->low=code;
    if (code > window->high) window->high=code;
    window->sum+=code;
}

#ifdef REMOTE_CONTROL
static void drive_once(int direction);
#endif

void Reset_Handler(void) {
#ifdef VERIFY_DRIVE
    verify_reset();
#endif
#ifdef SPEED_TEST_20S
    speed_reset();
#endif
#ifdef STOP_LOG
    for (unsigned i=0; i<sizeof(trace)/sizeof(trace[0]); ++i) trace[i]=0;
#endif
    setup();
#ifdef REMOTE_CONTROL
    remote_init();
#endif
    /* Watchdog/soft resets after a fault must not schedule another run. */
    uint32_t flags = RCC->CSR;
    TRACE(RESET_CAUSE,flags>>24);
    RCC->CSR |= RCC_CSR_RMVF;
    if (flags & (RCC_CSR_IWDGRSTF | RCC_CSR_WWDGRSTF | RCC_CSR_SFTRSTF)) halt(RESET_FAULT);
#ifdef REMOTE_CONTROL
    for (;;) {
        remote_poll();
        IWDG->KR=0xaaaa;
        if (remote_running()) {
            drive_once(remote.state=='F' ? 1 : -1);
            bridges_off();
        }
    }
}

static void drive_once(int direction) {
#else
    enum { direction=1 };
#endif
    /* V1.B updates the DC-link offset on 2000 bridge-off PWM frames. */
#ifndef REMOTE_CONTROL
    while (DWT->CYCCNT < DELAY - CORE_HZ/4) {}
#endif
    unsigned dc_zero=2000;
    for (unsigned i=0; i<DC_ZERO_FRAMES; ++i) {
        next_frame();
#ifdef REMOTE_CONTROL
        remote_poll();
        if (!remote_running()) return;
        IWDG->KR=0xaaaa;
#endif
        dc_zero=(dc_zero+adc(6))/2;
    }
    TRACE(DC_ZERO,dc_zero);
#ifndef REMOTE_CONTROL
    while (DWT->CYCCNT < DELAY - CORE_HZ/10) {}
#endif
    ZeroWindow pc4={4095,0,0}, pc5={4095,0,0};
#ifdef DUAL_BENCH
    unsigned right_previous=GPIOA->IDR & 7u;
    if (!right_previous || right_previous==7) halt(RIGHT_HALL_INVALID);
    unsigned right_pending=0;
    uint32_t right_last_edge=DELAY;
#endif
    unsigned previous=hall_code();
    TRACE(HALL,previous);
    if (previous==0 || previous==7) halt(HALL_INVALID);
    for (unsigned i=0; i<ZERO_SAMPLES; ++i) {
        next_frame();
#ifdef REMOTE_CONTROL
        remote_poll();
        if (!remote_running()) return;
        IWDG->KR=0xaaaa;
#endif
        unsigned a=adc(14), b=adc(15);
        unsigned hall=hall_code();
        TRACE(A,a); TRACE(B,b); TRACE(HALL,hall);
        add_zero_sample(&pc4,a);
        add_zero_sample(&pc5,b);
#ifdef DUAL_BENCH
        if ((GPIOA->IDR & 7u)!=right_previous) halt(RIGHT_HALL_INVALID);
#endif
        if (hall!=previous) halt(HALL_MOVED);
    }
    unsigned zero4=pc4.sum/ZERO_SAMPLES, zero5=pc5.sum/ZERO_SAMPLES;
    TRACE(ZERO_A,zero4); TRACE(ZERO_B,zero5);
    /* Board readings with bridge off span 2393..2467 and 2416..2490.
       Check absolute plausibility separately from this boot's stability. */
    if (zero4<2393-32 || zero4>2467+32 || zero5<2416-32 || zero5>2490+32 ||
        pc4.high-pc4.low>32 || pc5.high-pc5.low>32) halt(ZERO_RANGE);
    /* An independent hardware timeout covers loss of core execution during drive. */
    IWDG->KR=0xcccc;
    IWDG->KR=0x5555;
    IWDG->PR=0;
    IWDG->RLR=96;
    while (IWDG->SR) {}
    IWDG->KR=0xaaaa;
#ifdef REMOTE_CONTROL
    uint32_t last_edge=DWT->CYCCNT, last_step=last_edge;
    right_last_edge=last_edge;
#else
    uint32_t last_edge=DELAY, last_step=DELAY;
#endif
    unsigned pending_hall=0, level=PWM_START;
#ifdef SPEED_TEST_20S
    const uint32_t base_start=DELAY+4u*CORE_HZ, boost_start=DELAY+8u*CORE_HZ;
    unsigned reference_cycles=0;
#endif
    for (;;) {
        next_frame();
#ifdef REMOTE_CONTROL
        remote_poll();
        if (!remote_running()) return;
#endif
        unsigned dc_raw=adc(6);
        unsigned dc_delta=difference(dc_raw,dc_zero);
        unsigned chop=dc_delta>DC_CHOP_LIMIT;
        if (chop) bridges_off();
#ifdef STOP_LOG
        if (dc_delta>trace[DC_PEAK]) trace[DC_PEAK]=(uint16_t)dc_delta;
        if (chop && trace[DC_CHOPS]<UINT16_MAX) ++trace[DC_CHOPS];
#endif
        unsigned a=adc(14), b=adc(15), bus=adc(11), hall=hall_code();
        uint32_t now=DWT->CYCCNT;
#ifdef REMOTE_CONTROL
        /* drive_once starts after arm and calibration. Use unsigned differences
           for edge/ramp timing across any number of counter rollovers. */
        const unsigned drive_enabled=1;
#else
        unsigned drive_enabled=(now>=DELAY);
#endif
#ifdef VERIFY_DRIVE
        unsigned change=previous^hall;
        int window = verify_sample(now, level, dc_raw, !chop && !pending_hall &&
            (TIM1->BDTR & TIM_BDTR_MOE) && hall>=1 && hall<=6 &&
            !(change & (change-1u)));
#endif
        TRACE(A,a); TRACE(B,b); TRACE(BUS,bus); TRACE(HALL,hall);
#ifndef REMOTE_CONTROL
        if (now>=END) halt(TIME_COMPLETE);
#endif
        if (bus<BUS_MIN || bus>BUS_MAX) halt(BUS_RANGE);
        if (hall==0 || hall==7) halt(HALL_INVALID);
#ifdef SPEED_TEST_20S
        unsigned last_hall=previous;
#endif
        enum HallUpdate left_update=update_hall(hall,&previous,&pending_hall);
        unsigned wait_for_hall=left_update==HALL_WAIT;
#ifdef DUAL_BENCH
        unsigned right_hall=GPIOA->IDR & 7u;
        if (!right_hall || right_hall==7) halt(RIGHT_HALL_INVALID);
        enum HallUpdate right_update=update_hall(right_hall,&right_previous,&right_pending);
        if (right_update==HALL_EDGE && drive_enabled) right_last_edge=now;
        if (drive_enabled && now-right_last_edge>=CORE_HZ*2/5) halt(RIGHT_NO_EDGE);
        wait_for_hall |= right_update==HALL_WAIT;
#endif
#ifdef SPEED_TEST_20S
        if (left_update==HALL_WAIT || left_update==HALL_RESYNC) speed_break_sequence();
#endif
        if (left_update==HALL_EDGE && drive_enabled) {
            last_edge=now; /* only an adjacent transition proves rotor motion */
#ifdef SPEED_TEST_20S
            if (trace[OUTPUT]) {
                uint32_t period=speed_edge(last_hall,hall,now);
#ifdef VERIFY_DRIVE
                verify_period(window, now, period);
#endif
                if (period && now<boost_start && now-period>=base_start && level==PWM_MAX) {
                    ++reference_cycles;
                    if (!speed_base_ticks || period<speed_base_ticks) speed_base_ticks=period;
                }
                if (period && now>=boost_start && speed_base_ticks &&
                    period<(speed_base_ticks*4u)/5u) halt(SPEED_LIMIT);
            }
#endif
        }
        if (wait_for_hall) {
            bridges_off();
            level=PWM_START;
            last_step=now;
            command(TIM1,hall,direction*(int)level);
#ifdef DUAL_BENCH
            command(TIM8,right_hall,-direction*(int)level);
#endif
            if (drive_enabled && now-last_edge>=CORE_HZ*2/5) halt(NO_EDGE);
            IWDG->KR=0xaaaa;
            continue;
        }
        if (drive_enabled) {
            if (now-last_edge>=CORE_HZ*2/5) halt(NO_EDGE);
            if (chop) {
                IWDG->KR=0xaaaa;
                continue;
            }
            unsigned limit=PWM_MAX;
            uint32_t step=RAMP_STEP;
#ifdef SPEED_TEST_20S
            if (now>=boost_start) {
                if (reference_cycles<3) halt(NO_SPEED_REFERENCE);
                limit=PWM_BOOST;
                /* Add one count every 250 ms once the reference level is reached. */
                if (level>=PWM_MAX) step=CORE_HZ/4;
            }
#endif
            if (now-last_step>=step && level<limit) {
                ++level;
                last_step=now;
            }
            command(TIM1,hall,direction*(int)level);
#ifdef DUAL_BENCH
            /* Forward hand-rotation traces have opposite Hall order. */
            command(TIM8,right_hall,-direction*(int)level);
            TIM8->BDTR |= TIM_BDTR_MOE;
#endif
            TIM1->BDTR |= TIM_BDTR_MOE;
            TRACE(OUTPUT,(TIM1->BDTR & TIM_BDTR_MOE)!=0);
#ifdef SPEED_TEST_20S
            if (level>speed_highest_level) speed_highest_level=level;
#endif
        }
        IWDG->KR=0xaaaa;
    }
}
