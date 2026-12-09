/* One 32-byte record per completed attempt. Page 0x0803e000 was blank in
   the pre-flash backup. Append to erased slots only; no erase operation. */
enum TraceField { A, B, BUS, HALL, ZERO_A, ZERO_B, OUTPUT, RESET_CAUSE,
                  DC_ZERO, DC_PEAK, DC_CHOPS, FIELDS };
static volatile uint16_t trace[FIELDS];
#define TRACE(field,value) (trace[field]=(uint16_t)(value))
static void save_stop(unsigned reason) {
    volatile uint16_t *page=(volatile uint16_t *)0x0803e000u;
    uint16_t words[16];
    words[0]=0x574c;
    words[1]=2;
    words[2]=(uint16_t)reason;
    words[3]=(uint16_t)(DWT->CYCCNT/64000u);
    for (unsigned i=0;i<FIELDS;++i) words[4+i]=trace[i];
#ifdef SPEED_TEST_20S
    /* V3 uses the four phase-current snapshot words for two full-cycle times. */
    words[1]=3;
    words[4]=(uint16_t)speed_min_ticks;
    words[5]=(uint16_t)(speed_min_ticks>>16);
    words[8]=(uint16_t)speed_base_ticks;
    words[9]=(uint16_t)(speed_base_ticks>>16);
    words[11]|=(uint16_t)(speed_highest_level<<8);
#endif
#ifdef VERIFY_DRIVE
    verify_pack(words,trace[DC_ZERO],trace[DC_CHOPS]);
#endif
    words[15]=0xa55a;
    unsigned offset=0;
    while (offset<1024 && page[offset]==words[0]) offset+=16;
    if (offset==1024) return;
    for (unsigned i=offset;i<1024;++i)
        if (page[i]!=0xffff) return;
    if (FLASH->CR!=FLASH_CR_LOCK || FLASH->SR & FLASH_SR_BSY) return;
    IWDG->KR=0xaaaa;
    FLASH->KEYR=0x45670123;
    FLASH->KEYR=0xcdef89ab;
    if (FLASH->CR & FLASH_CR_LOCK) return;
    FLASH->SR=FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR;
    FLASH->CR=FLASH_CR_PG;
    for (unsigned i=0;i<16;++i) {
        page[offset+i]=words[i];
        while (FLASH->SR & FLASH_SR_BSY) {}
        if ((FLASH->SR & (FLASH_SR_PGERR|FLASH_SR_WRPRTERR)) ||
            page[offset+i]!=words[i]) break;
        IWDG->KR=0xaaaa;
    }
    FLASH->CR=FLASH_CR_LOCK;
}
