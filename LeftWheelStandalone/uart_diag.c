#include "stm32f1xx.h"

/* Run directly after reset using the default 8 MHz HSI and APB prescalers. */
__asm__(".section .vectors,\"a\",%progbits\n"
        ".word 0x2000c000, Reset_Handler\n.rept 74\n.word Fault_Handler\n.endr\n.previous");

void Fault_Handler(void) { for (;;) {} }

typedef struct {
    USART_TypeDef *uart;
    GPIO_TypeDef *tx_port;
    unsigned tx, rx;
    GPIO_TypeDef *rx_port;
    const char *name;
} Port;

static const Port ports[] = {
    {USART3, GPIOB, 10, 11, GPIOB, "PB10/PB11"},
    {UART4,  GPIOC, 10, 11, GPIOC, "PC10/PC11"},
    {UART5,  GPIOC, 12,  2, GPIOD, "PC12/PD2"}
};

/* Inspect over SWD even if the board's transmit wire is disconnected. */
volatile struct {
    uint32_t magic, slots, active, rx_bytes[3], queries[3], errors[3];
} uart_diag;

static void pin(GPIO_TypeDef *gpio, unsigned n, unsigned mode) {
    volatile uint32_t *config=n<8 ? &gpio->CRL : &gpio->CRH;
    unsigned shift=4*(n%8);
    *config=(*config & ~(15u<<shift)) | (mode<<shift);
}

static void send(USART_TypeDef *uart, const char *text) {
    while (*text) {
        while (!(uart->SR & USART_SR_TXE)) {}
        uart->DR=(uint8_t)*text++;
    }
}

void Reset_Handler(void) {
    __disable_irq();
    RCC->APB2ENR |= RCC_APB2ENR_IOPBEN | RCC_APB2ENR_IOPCEN | RCC_APB2ENR_IOPDEN |
                     RCC_APB2ENR_TIM1EN | RCC_APB2ENR_TIM8EN;
    (void)RCC->APB2ENR;
    TIM1->BDTR=0; TIM8->BDTR=0;
    TIM1->CCER=0; TIM8->CCER=0;
    /* Board power controls used by the existing bench firmware. */
    GPIOB->BSRR=GPIOC->BSRR=1u<<9;
    pin(GPIOB,9,2); pin(GPIOC,9,2);
    RCC->APB1ENR |= RCC_APB1ENR_USART3EN | RCC_APB1ENR_UART4EN | RCC_APB1ENR_UART5EN;
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT=0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    uart_diag.slots=0;
    for (unsigned i=0;i<3;++i) {
        uart_diag.rx_bytes[i]=0; uart_diag.queries[i]=0; uart_diag.errors[i]=0;
        pin(ports[i].tx_port,ports[i].tx,4);
        pin(ports[i].rx_port,ports[i].rx,4);
    }
    uart_diag.magic=0x55415254;
    for (unsigned i=0;;i=(i+1)%3) {
        const Port *p=&ports[i];
        USART_TypeDef *u=p->uart;
        u->BRR=69; /* round(8 MHz / 115200) */
        u->CR1=USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
        (void)u->SR; (void)u->DR;
        pin(p->tx_port,p->tx,0xb);
        uart_diag.active=i;
        ++uart_diag.slots;
        uint32_t start=DWT->CYCCNT;
        uint32_t last=start-4000000u;
        while ((uint32_t)(DWT->CYCCNT-start)<16000000u) {
            uint32_t now=DWT->CYCCNT;
            if ((uint32_t)(now-last)>=4000000u) {
                send(u,"STM32 "); send(u,p->name); send(u,"\r\n");
                last=now;
            }
            uint32_t sr=u->SR;
            if (sr & (USART_SR_RXNE|USART_SR_ORE|USART_SR_FE|USART_SR_NE|USART_SR_PE)) {
                unsigned data=u->DR & 255u;
                if (sr & (USART_SR_ORE|USART_SR_FE|USART_SR_NE|USART_SR_PE))
                    ++uart_diag.errors[i];
                else {
                    ++uart_diag.rx_bytes[i];
                    if (data=='?') {
                        ++uart_diag.queries[i];
                        send(u,"ACK "); send(u,p->name); send(u,"\r\n");
                    }
                }
            }
        }
        while (!(u->SR & USART_SR_TC)) {}
        pin(p->tx_port,p->tx,4);
        u->CR1=0;
    }
}
