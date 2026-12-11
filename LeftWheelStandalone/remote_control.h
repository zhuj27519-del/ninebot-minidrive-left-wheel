/* UART4 commands: A7, opcode, sequence, CRC-8/ATM over the first 3 bytes.
 * Replies: 5A, sequence, state, StopReason (or zero), CRC over the first 4.
 * Boot code does not zero BSS. remote_init explicitly initializes all state. */
typedef struct {
    uint8_t state, reason, seq, rx[4], tx[5], rx_len, tx_pos;
    unsigned hall_pair;
    uint32_t last_command, start, last_motion, last_byte;
    unsigned boot_ready, stationary, hold_forward;
} Remote;
static Remote remote;

static uint8_t remote_crc(const uint8_t *p, unsigned len) {
    uint8_t crc=0;
    while (len--) {
        crc ^= *p++;
        for (unsigned bit=0; bit<8; ++bit)
            crc=(uint8_t)((crc<<1) ^ ((crc & 0x80u) ? 0x07u : 0u));
    }
    return crc;
}

static int remote_running(void) {
    return remote.state=='F' || remote.state=='B';
}

static void remote_idle(uint32_t now) {
    bridges_off();
    remote.hold_forward=0;
    remote.state='I';
    remote.last_motion=now;
    remote.stationary=0;
}

static void remote_tick(uint32_t now, unsigned halls) {
    if (!remote.boot_ready && now>=3u*CORE_HZ) remote.boot_ready=1;
    if (halls!=remote.hall_pair) {
        remote.hall_pair=halls;
        remote.last_motion=now;
        remote.stationary=0;
    } else if (now-remote.last_motion>=CORE_HZ*2/5) {
        remote.stationary=1;
    }
    if ((remote_running() || remote.state=='A') &&
        (now-remote.last_command>=CORE_HZ/4 ||
         (remote_running() && !remote.hold_forward && now-remote.start>=DRIVE_SECONDS*CORE_HZ))) {
        remote_idle(now);
    }
}

static void remote_request(uint8_t op, uint8_t seq, uint32_t now) {
    if (op=='S' && remote.state!='X') {
        remote_idle(now);
    } else if (op=='A' && remote.state=='I' && remote.boot_ready && remote.stationary) {
        remote.state='A';
        remote.seq=seq;
        remote.last_command=now;
    } else if (seq==(uint8_t)(remote.seq+1u)) {
        if ((op=='F' || op=='B' || op=='H') && remote.state=='A' && remote.stationary) {
            remote.hold_forward=(op=='H');
            remote.state=remote.hold_forward ? 'F' : op;
            remote.seq=seq;
            remote.start=remote.last_command=now;
        } else if (op==(remote.hold_forward ? 'h' : 'K') && remote_running()) {
            remote.seq=seq;
            remote.last_command=now;
        }
    }
    if (remote.tx_pos==sizeof(remote.tx)) {
        remote.tx[0]=0x5a;
        remote.tx[1]=seq;
        remote.tx[2]=(remote.state=='I' && (!remote.boot_ready || !remote.stationary)) ? 'W' : remote.state;
        remote.tx[3]=remote.reason;
        remote.tx[4]=remote_crc(remote.tx,4);
        remote.tx_pos=0;
    }
}

static void remote_byte(uint8_t byte, uint32_t now) {
    if (now-remote.last_byte>CORE_HZ/50) remote.rx_len=0;
    remote.last_byte=now;
    if (!remote.rx_len && byte!=0xa7) return;
    remote.rx[remote.rx_len++]=byte;
    if (remote.rx_len==sizeof(remote.rx)) {
        remote.rx_len=0;
        if (remote_crc(remote.rx,3)==byte)
            remote_request(remote.rx[1],remote.rx[2],now);
    }
}

static void remote_poll(void) {
    uint32_t now=DWT->CYCCNT;
    unsigned halls=(((GPIOB->IDR>>6)&7u)<<3) | (GPIOA->IDR&7u);
    remote_tick(now,halls);
    uint32_t sr=UART4->SR;
    if (sr & (USART_SR_RXNE|USART_SR_FE|USART_SR_NE|USART_SR_ORE|USART_SR_PE)) {
        uint8_t b=(uint8_t)UART4->DR;
        if (sr & (USART_SR_FE|USART_SR_NE|USART_SR_ORE|USART_SR_PE)) remote.rx_len=0;
        else remote_byte(b,now);
    }
    if ((sr & USART_SR_TXE) && remote.tx_pos<sizeof(remote.tx))
        UART4->DR=remote.tx[remote.tx_pos++];
}

static void remote_init(void) {
    for (unsigned i=0; i<sizeof(remote); ++i)
        ((volatile uint8_t *)&remote)[i]=0;
    remote.state='I';
    remote.tx_pos=sizeof(remote.tx);
    RCC->APB1ENR |= RCC_APB1ENR_UART4EN;
    (void)RCC->APB1ENR;
    pin(GPIOC,10,11);
    pin(GPIOC,11,4);
    UART4->BRR=278u; /* Motor firmware APB1 is 32 MHz. */
    UART4->CR1=USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
}
