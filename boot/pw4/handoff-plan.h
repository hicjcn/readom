/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef READOM_PW4_HANDOFF_PLAN_H
#define READOM_PW4_HANDOFF_PLAN_H

#define PW4_RAM_BASE 0x80000000u
#define PW4_RAM_END  0xa0000000u
#define PW4_PGD_BYTES 16384u

struct pw4_range {
    unsigned int start;
    unsigned int end;
};

static inline int pw4_source_page(unsigned int address, const struct pw4_range *regions,
                                  unsigned int count)
{
    unsigned int index;

    if ((address & 4095u) || address < PW4_RAM_BASE || address > PW4_RAM_END - 4096u)
        return 0;
    for (index = 0; index < count; ++index)
        if (address < regions[index].end && address + 4096u > regions[index].start)
            return 0;
    return 1;
}

/* These are ARMv7 short descriptors. A coarse table also might map the same
 * addresses, but this first pass reports only verified 1 MiB sections. */
static inline int pw4_identity_range(const unsigned int *pgd, struct pw4_range range)
{
    unsigned int index, last;

    if ((range.start | range.end) & 4095u || range.start < PW4_RAM_BASE ||
        range.start >= range.end || range.end > PW4_RAM_END)
        return 0;

    last = (range.end - 1u) >> 20;
    for (index = range.start >> 20; index <= last; ++index) {
        const unsigned int desc = pgd[index];

        if (!(desc & 2u) || (desc & (1u << 18)) || (desc & 0xfff00000u) != (index << 20))
            return 0;
    }
    return 1;
}

/* The live control page may use a coarse table even though the temporary
 * table maps its section. Return the physical address of its hardware PTE. */
static inline unsigned int pw4_small_page_entry(unsigned int section, unsigned int address)
{
    unsigned int base = section & 0xfffffc00u;

    if ((section & 3u) != 1u || base < PW4_RAM_BASE || base > PW4_RAM_END - 1024u)
        return 0;
    return base + ((address >> 12) & 0xffu) * sizeof(unsigned int);
}

static inline int pw4_small_page_identity(unsigned int descriptor, unsigned int address)
{
    return (descriptor & 2u) && (descriptor & 0xfffff000u) == (address & 0xfffff000u);
}

#endif
