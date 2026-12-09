/* Min_Driv V1.B, Motor2 on PB6..PB8. Runs from the reset 8 MHz HSI.
 * Neither motor timer is clocked. The gate pins keep their reset input modes. */
#include "stm32f1xx.h"

__asm__(".section .vectors,\"a\",%progbits\n"
        ".word 0x2000c000, Reset_Handler\n.rept 74\n.word Fault_Handler\n.endr\n.previous");

enum { SAMPLES=15000, CYCLES_PER_MS=8000, EVENTS=51, PAGE_BYTES=2048 };
typedef struct {
    uint16_t magic, version, samples, initial, at9900, final, transitions, multi_bit;
    uint16_t histogram[8], edge_count[3], bus_at9900, stored, reserved[3];
    struct { uint16_t ms, code; } event[EVENTS];
    uint16_t crc, commit;
} Record;
_Static_assert(sizeof(Record)==256,"flash slot size");
static const uintptr_t log_page=0x0803d000u;
volatile unsigned capture_status; /* 1 sampling, 2 saved, 3 page unavailable */

void Fault_Handler(void) { for (;;) {} }

static void setup(void) {
    RCC->APB2ENR |= RCC_APB2ENR_IOPBEN | RCC_APB2ENR_IOPCEN | RCC_APB2ENR_ADC1EN;
    (void)RCC->APB2ENR;
    /* Board-control pins used by the V1.B startup. */
    GPIOB->BSRR = GPIOC->BSRR = 1u<<9;
    GPIOB->CRH = (GPIOB->CRH & ~0xffu) | 0x24u; /* PB8 floating, PB9 output */
    GPIOC->CRH = (GPIOC->CRH & ~0xf0u) | 0x20u;
    GPIOB->CRL = (GPIOB->CRL & 0x00ffffffu) | 0x44000000u; /* PB6, PB7 floating */
    GPIOC->CRL &= ~0xf0u; /* PC1 = bus ADC */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT=0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

/* Raw bus ADC provides context for battery vs logic-only power. A timeout
 * is recorded as 0xffff and does not stop Hall acquisition. */
static uint16_t read_bus(void) {
    uint32_t start=DWT->CYCCNT;
    ADC1->SMPR1=7u<<3;
    ADC1->SQR3=11;
    ADC1->CR2=ADC_CR2_ADON | ADC_CR2_EXTTRIG | ADC_CR2_EXTSEL;
    while (DWT->CYCCNT-start<80u) {}
    ADC1->CR2 |= ADC_CR2_RSTCAL;
    while (ADC1->CR2 & ADC_CR2_RSTCAL)
        if (DWT->CYCCNT-start>=2000u) return 0xffff;
    ADC1->CR2 |= ADC_CR2_CAL;
    while (ADC1->CR2 & ADC_CR2_CAL)
        if (DWT->CYCCNT-start>=4000u) return 0xffff;
    ADC1->CR2 |= ADC_CR2_SWSTART;
    while (!(ADC1->SR & ADC_SR_EOC))
        if (DWT->CYCCNT-start>=7200u) return 0xffff;
    return (uint16_t)ADC1->DR;
}

static void sample(Record *r,unsigned ms,unsigned code) {
    ++r->histogram[code];
    if (!ms) r->initial=(uint16_t)code;
    else if (code!=r->final) {
        unsigned changed=code^r->final;
        for (unsigned pin=0;pin<3;++pin)
            if (changed & (1u<<pin)) ++r->edge_count[pin];
        ++r->transitions;
        if (changed & (changed-1u)) ++r->multi_bit;
        if (r->stored<EVENTS) {
            r->event[r->stored].ms=(uint16_t)ms;
            r->event[r->stored++].code=(uint16_t)code;
        }
    }
    if (ms==9900) r->at9900=(uint16_t)code;
    r->final=(uint16_t)code;
}

static uint16_t crc16(const uint8_t *p,unsigned n) {
    uint16_t crc=0xffff;
    while (n--) {
        crc^=(uint16_t)(*p++ << 8);
        for (unsigned i=0;i<8;++i)
            crc=(uint16_t)((crc<<1)^((crc&0x8000)?0x1021:0));
    }
    return crc;
}

static int save(const Record *r) {
    volatile uint16_t *page=(volatile uint16_t *)log_page;
    unsigned pos=0;
    while (pos<PAGE_BYTES/2 && page[pos]==r->magic) pos+=sizeof(Record)/2;
    if (pos==PAGE_BYTES/2) return 0;
    for (unsigned i=pos;i<PAGE_BYTES/2;++i) if (page[i]!=0xffff) return 0;
    if (FLASH->CR!=FLASH_CR_LOCK || (FLASH->SR & FLASH_SR_BSY)) return 0;
    FLASH->KEYR=0x45670123;
    FLASH->KEYR=0xcdef89ab;
    if (FLASH->CR & FLASH_CR_LOCK) return 0;
    FLASH->SR=FLASH_SR_EOP|FLASH_SR_PGERR|FLASH_SR_WRPRTERR;
    FLASH->CR=FLASH_CR_PG;
    const uint8_t *bytes=(const uint8_t *)r;
    unsigned i=0;
    for (;i<sizeof(Record)/2;++i) {
        uint16_t value=bytes[2*i] | (uint16_t)(bytes[2*i+1]<<8);
        if (value==0xffff) continue;
        page[pos+i]=value;
        while (FLASH->SR & FLASH_SR_BSY) {}
        if ((FLASH->SR & (FLASH_SR_PGERR|FLASH_SR_WRPRTERR)) || page[pos+i]!=value) break;
    }
    FLASH->CR=FLASH_CR_LOCK;
    return i==sizeof(Record)/2;
}

void Reset_Handler(void) {
    Record r;
    setup();
    /* Freestanding startup provides no libc initialization. */
    for (unsigned i=0;i<sizeof(r);++i) ((volatile uint8_t *)&r)[i]=0;
    r.magic=0x484c;
    r.version=1;
    r.samples=SAMPLES;
    capture_status=1;
    uint32_t next=DWT->CYCCNT;
    for (unsigned ms=0;ms<SAMPLES;++ms) {
        while ((int32_t)(DWT->CYCCNT-next)<0) {}
        sample(&r,ms,(GPIOB->IDR>>6)&7u);
        if (ms==9900) r.bus_at9900=read_bus();
        next+=CYCLES_PER_MS;
    }
    r.crc=crc16((const uint8_t *)&r,sizeof(r)-4);
    r.commit=0xa55a;
    capture_status=save(&r)?2:3;
    for (;;) __WFI();
}
