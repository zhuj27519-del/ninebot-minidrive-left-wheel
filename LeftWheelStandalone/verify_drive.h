/* Timings use the 64 MHz DWT counter. Both windows fit within one wrap. */
typedef struct {
    uint32_t ticks, cycles, valid_since;
    uint16_t low, high;
} VerifyWindow;
static VerifyWindow verify_windows[2];

static void verify_reset(void) {
    for (unsigned i=0; i<2; ++i)
        verify_windows[i]=(VerifyWindow){.low=UINT16_MAX};
}

static int verify_sample(uint32_t now, unsigned level, unsigned raw, int driven) {
    int index=-1;
    if (now>=DELAY+4u*CORE_HZ && now<DELAY+8u*CORE_HZ && level==PWM_MAX)
        index=0;
    if (now>=DELAY+14u*CORE_HZ && now<END && level==PWM_BOOST)
        index=1;
    for (int i=0; i<2; ++i) {
        VerifyWindow *w=&verify_windows[i];
        if (!driven || index!=i) {
            w->valid_since=0;
            continue;
        }
        if (!w->valid_since) w->valid_since=now;
        if (raw<w->low) w->low=(uint16_t)raw;
        if (raw>w->high) w->high=(uint16_t)raw;
    }
    return driven ? index : -1;
}

static void verify_period(int index, uint32_t now, uint32_t period) {
    if (index<0 || !period) return;
    VerifyWindow *w=&verify_windows[index];
    if (period<=now-w->valid_since) {
        w->ticks+=period;
        ++w->cycles;
    }
}

static void verify_pack(uint16_t *words, unsigned zero, unsigned chops) {
    words[1]=4;
    words[4]=(uint16_t)zero;
    words[5]=(uint16_t)chops;
    words[14]=0;
    for (unsigned i=0; i<2; ++i) {
        const VerifyWindow *w=&verify_windows[i];
        unsigned offset=6+4*i;
        uint32_t mean=w->cycles ? w->ticks/w->cycles : 0;
        words[offset]=(uint16_t)mean;
        words[offset+1]=(uint16_t)(mean>>16);
        words[offset+2]=w->low;
        words[offset+3]=w->high;
        unsigned count=w->cycles>255 ? 255 : w->cycles;
        words[14]|=(uint16_t)(count<<(8*i));
    }
}
