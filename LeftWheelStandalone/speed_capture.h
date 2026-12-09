/* One electrical revolution is six consecutive adjacent Hall intervals
   in one direction. A reversal or a missed sector starts a fresh interval. */
static uint32_t speed_min_ticks, speed_base_ticks, speed_start;
static unsigned speed_direction, speed_sectors, speed_highest_level;

static void speed_break_sequence(void) {
    speed_direction=0;
    speed_sectors=0;
}

static void speed_reset(void) {
    speed_min_ticks=0;
    speed_base_ticks=0;
    speed_start=0;
    speed_highest_level=0;
    speed_break_sequence();
}

static uint32_t speed_edge(unsigned previous,unsigned hall,uint32_t now) {
    static const uint8_t forward[8]={0,5,3,1,6,4,2,0};
    unsigned direction=forward[previous]==hall ? 1u : 2u;
    if (speed_direction!=direction) {
        speed_direction=direction;
        speed_sectors=0;
        speed_start=now;
        return 0;
    }
    if (++speed_sectors<6) return 0;
    uint32_t period=now-speed_start;
    speed_start=now;
    speed_sectors=0;
    if (!speed_min_ticks || period<speed_min_ticks) speed_min_ticks=period;
    return period;
}
