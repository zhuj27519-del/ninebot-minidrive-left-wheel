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
                  NO_EDGE=12, SPEED_LIMIT, NO_SPEED_REFERENCE };
#ifdef VERIFY_DRIVE
#include "verify_drive.h"
#endif
#ifdef STOP_LOG
#include "stop_log.h"
#else
#define TRACE(field, value) ((void)(value))
#endif
static void halt(enum StopReason reason) __attribute__((noreturn));
static void halt(enum StopReason reason) {
    TIM1->BDTR &= ~TIM_BDTR_MOE;
    __DSB();
#ifdef STOP_LOG
    if (reason != CPU_FAULT) save_stop(reason);
#else
    (void)reason;
#endif
    for (;;) IWDG->KR = 0xaaaa;
}
void Fault_Handler(void) { halt(CPU_FAULT); }

static void pin(GPIO_TypeDef *port, unsigned n, unsigned mode) {
    volatile uint32_t *reg = n < 8 ? &port->CRL : &port->CRH;
    unsigned shift = 4 * (n % 8);
    *reg = (*reg & ~(15u << shift)) | (mode << shift);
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
    TIM1->BDTR = TIM_BDTR_OSSI | TIM_BDTR_OSSR | 48u;
    TIM1->ARR = PWM_PERIOD;
    TIM1->CCR1 = TIM1->CCR2 = TIM1->CCR3 = PWM_PERIOD / 2;
    TIM1->CCMR1 = 0x6868;
    TIM1->CCMR2 = 0x68;
    TIM1->CCER = 0x555;
    TIM1->CR1 = TIM_CR1_CMS_0 | TIM_CR1_ARPE;
    TIM1->EGR = TIM_EGR_UG;
    for (unsigned i=0; i<3; ++i) {
        pin(GPIOA,8+i,11);
        pin(GPIOB,13+i,11);
        pin(GPIOB,6+i,4); /* external Hall circuitry */
    }
    TIM1->CR1 |= TIM_CR1_CEN;
    /* TIM8 and all six right-bridge alternate functions stay disabled. */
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
static void next_frame(void) {
    /* Sample PC4/PC5 in the low-side conduction interval near counter top. */
    uint32_t t = DWT->CYCCNT;
    while (TIM1->CR1 & TIM_CR1_DIR)
        if (DWT->CYCCNT-t > 8000) halt(PWM_TIMEOUT);
    while (!(TIM1->CR1 & TIM_CR1_DIR))
        if (DWT->CYCCNT-t > 8000) halt(PWM_TIMEOUT);
}

static void command(unsigned hall, int level) {
    static const int8_t phase[8][3] = {
        {0,0,0},{-1,0,1},{1,-1,0},{0,-1,1},
        {0,1,-1},{-1,1,0},{1,0,-1},{0,0,0}
    };
    TIM1->CCR1 = PWM_PERIOD/2 + level*phase[hall][0];
    TIM1->CCR2 = PWM_PERIOD/2 + level*phase[hall][1];
    TIM1->CCR3 = PWM_PERIOD/2 + level*phase[hall][2];
}

typedef struct { unsigned low, high, sum; } ZeroWindow;

static void add_zero_sample(ZeroWindow *window, unsigned code) {
    if (code < window->low) window->low=code;
    if (code > window->high) window->high=code;
    window->sum+=code;
}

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
    /* Watchdog/soft resets after a fault must not schedule another run. */
    uint32_t flags = RCC->CSR;
    TRACE(RESET_CAUSE,flags>>24);
    RCC->CSR |= RCC_CSR_RMVF;
    if (flags & (RCC_CSR_IWDGRSTF | RCC_CSR_WWDGRSTF | RCC_CSR_SFTRSTF)) halt(RESET_FAULT);
    /* V1.B updates the DC-link offset on 2000 bridge-off PWM frames. */
    while (DWT->CYCCNT < DELAY - CORE_HZ/4) {}
    unsigned dc_zero=2000;
    for (unsigned i=0; i<DC_ZERO_FRAMES; ++i) {
        next_frame();
        dc_zero=(dc_zero+adc(6))/2;
    }
    TRACE(DC_ZERO,dc_zero);
    while (DWT->CYCCNT < DELAY - CORE_HZ/10) {}
    ZeroWindow pc4={4095,0,0}, pc5={4095,0,0};
    unsigned previous=hall_code();
    TRACE(HALL,previous);
    if (previous==0 || previous==7) halt(HALL_INVALID);
    for (unsigned i=0; i<ZERO_SAMPLES; ++i) {
        next_frame();
        unsigned a=adc(14), b=adc(15);
        unsigned hall=hall_code();
        TRACE(A,a); TRACE(B,b); TRACE(HALL,hall);
        add_zero_sample(&pc4,a);
        add_zero_sample(&pc5,b);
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
    uint32_t last_edge=DELAY, last_step=DELAY;
    unsigned pending_hall=0, level=PWM_START;
#ifdef SPEED_TEST_20S
    const uint32_t base_start=DELAY+4u*CORE_HZ, boost_start=DELAY+8u*CORE_HZ;
    unsigned reference_cycles=0;
#endif
    for (;;) {
        next_frame();
        unsigned dc_raw=adc(6);
        unsigned dc_delta=difference(dc_raw,dc_zero);
        unsigned chop=dc_delta>DC_CHOP_LIMIT;
        if (chop) TIM1->BDTR &= ~TIM_BDTR_MOE;
#ifdef STOP_LOG
        if (dc_delta>trace[DC_PEAK]) trace[DC_PEAK]=(uint16_t)dc_delta;
        if (chop && trace[DC_CHOPS]<UINT16_MAX) ++trace[DC_CHOPS];
#endif
        unsigned a=adc(14), b=adc(15), bus=adc(11), hall=hall_code();
        uint32_t now=DWT->CYCCNT;
        unsigned change=previous^hall;
#ifdef VERIFY_DRIVE
        int window = verify_sample(now, level, dc_raw, !chop && !pending_hall &&
            (TIM1->BDTR & TIM_BDTR_MOE) && hall>=1 && hall<=6 &&
            !(change & (change-1u)));
#endif
        TRACE(A,a); TRACE(B,b); TRACE(BUS,bus); TRACE(HALL,hall);
        if (now>=END) halt(TIME_COMPLETE);
        if (bus<BUS_MIN || bus>BUS_MAX) halt(BUS_RANGE);
        if (hall==0 || hall==7) halt(HALL_INVALID);
        if (pending_hall || (change & (change-1u))) {
#ifdef SPEED_TEST_20S
            speed_break_sequence();
#endif
            /* A skipped sector can be a transient. Keep MOE off until the
               same valid sector is sampled on two consecutive PWM frames. */
            if (pending_hall!=hall) {
                TIM1->BDTR &= ~TIM_BDTR_MOE;
                pending_hall=hall;
                level=PWM_START;
                last_step=now;
                command(hall,(int)level); /* preload while the bridge is off */
                if (now>=DELAY && now-last_edge>=CORE_HZ*2/5) halt(NO_EDGE);
                IWDG->KR=0xaaaa;
                continue;
            }
            pending_hall=0;
        } else if (change && now>=DELAY) {
            last_edge=now; /* only an adjacent transition proves rotor motion */
#ifdef SPEED_TEST_20S
            if (trace[OUTPUT]) {
                uint32_t period=speed_edge(previous,hall,now);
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
        previous=hall;
        if (now>=DELAY) {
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
            command(hall,(int)level);
            TIM1->BDTR |= TIM_BDTR_MOE;
            TRACE(OUTPUT,(TIM1->BDTR & TIM_BDTR_MOE)!=0);
#ifdef SPEED_TEST_20S
            if (level>speed_highest_level) speed_highest_level=level;
#endif
        }
        IWDG->KR=0xaaaa;
    }
}
