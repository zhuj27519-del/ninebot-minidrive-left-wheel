#ifndef LEFT_MOTOR2_CAPTURE_H
#define LEFT_MOTOR2_CAPTURE_H

#include <stdint.h>

/* Little-endian halfwords: start, magic, slot, version, flags(32), samples(32),
 * mean[6], low[6], high[6], CRC-CCITT, commit. No erase path. */
#define LC_BASE   0x08021000u
#define LC_WORDS  28u
#define LC_PAGE   ((const volatile uint16_t *)(uintptr_t)LC_BASE)
#define LC_SLOTS  (1024u / LC_WORDS)
#define LC_START  0x7fffu
#define LC_MAGIC  0x324cu
#define LC_COMMIT 0xa55au
#define LC_REG(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define LC_CR     LC_REG(0x40022010u)
#define LC_SR     LC_REG(0x4002200cu)
#define LC_KEY    LC_REG(0x40022004u)
#define LC_RCC_CR   LC_REG(0x40021000u)
#define LC_RCC_CFGR LC_REG(0x40021004u)
#define LC_HSION    LC_REG(0x42420000u) /* peripheral bit-band, RCC_CR bit 0 */

static uint16_t lc_crc(const volatile uint16_t *words) {
    uint16_t crc = 0xffffu;
    for (unsigned i = 0; i < 26; ++i) {
        uint16_t word = words[i];
        for (unsigned byte = 0; byte < 2; ++byte, word >>= 8) {
            crc ^= (uint16_t)((word & 0xffu) << 8);
            for (unsigned bit = 0; bit < 8; ++bit)
                crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000u) ? 0x1021u : 0u));
        }
    }
    return crc;
}

static int lc_blank(const volatile uint16_t *words, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        if (words[i] != 0xffffu) return 0;
    return 1;
}

static int lc_owned(const volatile uint16_t *p, unsigned slot) {
    const uint16_t header[] = {LC_START, LC_MAGIC, (uint16_t)slot, 1u};
    for (unsigned i = 0; i < 4; ++i) {
        if (p[i] != header[i]) {
            /* After power loss the interrupted halfword may retain erased bits.
             * The single-bit start marker makes an interrupted first write
             * either blank or recognizable. All later halfwords must be blank. */
            return i > 0 && (p[i] & header[i]) == header[i] &&
                   lc_blank(p + i + 1, LC_WORDS - i - 1);
        }
    }
    if (p[27] == 0xffffu) return 1; /* Never overwrite an incomplete slot. */
    return (p[27] & LC_COMMIT) == LC_COMMIT && lc_crc(p) == p[26];
}

static unsigned lc_next(void) {
    unsigned slot = 0;
    while (slot < LC_SLOTS) {
        const volatile uint16_t *p = LC_PAGE + slot * LC_WORDS;
        if (lc_blank(p, LC_WORDS)) break;
        if (!lc_owned(p, slot)) return LC_SLOTS;
        ++slot;
    }
    /* Includes the unused tail. Foreign data in any later slot vetoes a write. */
    unsigned used = slot * LC_WORDS;
    return lc_blank(LC_PAGE + used, 1024u - used) ? slot : LC_SLOTS;
}

/* Called with outputs disabled. Success means readback of the committed CRC.
 * A caller may retry a failed operation with fresh qualified measurements. */
static int save_left_capture(const uint16_t mean[6], const uint16_t low[6],
                             const uint16_t high[6], uint32_t flags, uint32_t samples) {
    uint16_t data[LC_WORDS] = {LC_START, LC_MAGIC, 0, 1, (uint16_t)flags,
        (uint16_t)(flags >> 16), (uint16_t)samples, (uint16_t)(samples >> 16)};
    if (!samples) return 0;
    for (unsigned i = 0; i < 6; ++i) {
        if (low[i] > mean[i] || mean[i] > high[i] || high[i] > (i == 5 ? 7u : 4095u))
            return 0;
        data[8 + i] = mean[i];
        data[14 + i] = low[i];
        data[20 + i] = high[i];
    }
    const uint16_t flash_kib = *(volatile const uint16_t *)(uintptr_t)0x1ffff7e0u;
    if (flash_kib < 134u || flash_kib == 0xffffu) return 0;
    uint32_t primask;
    __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(primask) :: "memory");
    int ok = 0;
    int started_hsi = 0;
    if (LC_CR != 0x80u || (LC_SR & 0x15u)) goto done;
    unsigned slot = lc_next();
    if (slot == LC_SLOTS) goto done;
    volatile uint16_t *out = (volatile uint16_t *)(uintptr_t)LC_BASE + slot * LC_WORDS;
    data[2] = (uint16_t)slot;
    data[26] = lc_crc(data);
    data[27] = LC_COMMIT;
    /* HSI is required for Flash programming even when SYSCLK uses the HSE PLL. */
    if (!(LC_RCC_CR & 1u)) {
        started_hsi = 1;
        LC_HSION = 1u;
    }
    unsigned polls = 16384u;
    while (!(LC_RCC_CR & 2u) && --polls) {}
    if (!polls) goto done;
    LC_KEY = 0x45670123u;
    LC_KEY = 0xcdef89abu;
    if (LC_CR & 0x80u) goto done;
    LC_CR = 1u;
    ok = 1;
    for (unsigned i = 0; i < LC_WORDS; ++i) {
        if (data[i] == 0xffffu) continue;
        LC_SR = 0x20u; /* Clear any prior EOP. */
        out[i] = data[i];
        while (LC_SR & 1u) {}
        if ((LC_SR & 0x14u) || out[i] != data[i]) {
            ok = 0;
            break;
        }
    }
    LC_SR = 0x34u; /* Acknowledge only events from this transaction. */
    LC_CR = 0x80u;
    ok = ok && (LC_CR & 0x80u) && out[27] == LC_COMMIT && lc_crc(out) == out[26];
done:
    if (started_hsi) {
        uint32_t cfg = LC_RCC_CFGR;
        unsigned sw = cfg & 3u, sws = (cfg >> 2) & 3u;
        /* Retain HSI if a clock transition is pending or the running PLL
         * depends on HSI/2. Never alter SYSCLK or the PLL configuration. */
        if (sw == sws && (sw == 1u || sw == 2u) &&
            (!(LC_RCC_CR & (1u << 24)) || (cfg & (1u << 16))))
            LC_HSION = 0u;
    }
    __asm__ volatile("msr primask, %0" :: "r"(primask) : "memory");
    return ok;
}

#endif
