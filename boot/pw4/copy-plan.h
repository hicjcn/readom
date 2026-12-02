/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef READOM_PW4_COPY_PLAN_H
#define READOM_PW4_COPY_PLAN_H
#include "handoff-plan.h"

#define PW4_PAGE_BYTES 4096u
#define PW4_COPY_SEGMENTS 3u
#define PW4_LIST_WORDS (PW4_PAGE_BYTES / sizeof(unsigned int))
#define PW4_LIST_DATA_WORDS (PW4_LIST_WORDS - 1u)

struct pw4_list_page {
    unsigned int physical;
    unsigned int *words;
};

static inline unsigned int pw4_list_pages(unsigned int sources)
{
    return (sources + PW4_COPY_SEGMENTS + PW4_LIST_DATA_WORDS) / PW4_LIST_DATA_WORDS;
}

static inline int pw4_list_record(struct pw4_list_page *list, unsigned int offset,
                                  unsigned int word, int verify)
{
    unsigned int *slot = &list[offset / PW4_LIST_DATA_WORDS].words[offset % PW4_LIST_DATA_WORDS];

    if (verify)
        return *slot == word;
    *slot = word;
    return 1;
}

/* The transition consumes physical addresses. This walks the owned list page
 * array in both modes; an untrusted link is never followed during verification. */
static inline int pw4_copy_list(struct pw4_list_page *list, unsigned int list_count,
                                const struct pw4_range destinations[PW4_COPY_SEGMENTS],
                                const unsigned int *sources, unsigned int source_count, int verify)
{
    unsigned int page, segment, position = 0, source = 0, address;

    if (!source_count || source_count > (PW4_RAM_END - PW4_RAM_BASE) / PW4_PAGE_BYTES ||
        list_count != pw4_list_pages(source_count))
        return 0;
    for (page = 0; page < list_count; ++page) {
        unsigned int link = page + 1 < list_count ? list[page + 1].physical | 2u : 0;

        if (!list[page].words || !pw4_source_page(list[page].physical, destinations, PW4_COPY_SEGMENTS))
            return 0;
        if (verify && list[page].words[PW4_LIST_DATA_WORDS] != link)
            return 0;
        if (!verify)
            list[page].words[PW4_LIST_DATA_WORDS] = link;
    }
    for (segment = 0; segment < PW4_COPY_SEGMENTS; ++segment) {
        const struct pw4_range range = destinations[segment];

        if ((range.start | range.end) & (PW4_PAGE_BYTES - 1u) || range.start < PW4_RAM_BASE ||
            range.end > PW4_RAM_END || range.start >= range.end ||
            (segment && range.start < destinations[segment - 1].end))
            return 0;
        if (!pw4_list_record(list, position++, range.start | 1u, verify))
            return 0;
        for (address = range.start; address < range.end; address += PW4_PAGE_BYTES) {
            if (source == source_count || !pw4_source_page(sources[source], destinations, PW4_COPY_SEGMENTS) ||
                !pw4_list_record(list, position++, sources[source] | 8u, verify))
                return 0;
            ++source;
        }
    }
    if (source != source_count || !pw4_list_record(list, position++, 4u, verify))
        return 0;
    for (; position < list_count * PW4_LIST_DATA_WORDS; ++position)
        if (!pw4_list_record(list, position, 0, verify))
            return 0;
    return 1;
}

#endif
