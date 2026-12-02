/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdio.h>
#include "handoff-plan.h"
#include "copy-plan.h"

static void test_copy_list(void)
{
    static unsigned int words[2][PW4_LIST_WORDS], sources[1025];
    struct pw4_list_page list[] = {{0x91000000u, words[0]}, {0x91030000u, words[1]}};
    const struct pw4_range ranges[] = {{0x80008000u, 0x80407000u}, {0x84000000u, 0x84001000u},
                                      {0x88000000u, 0x88001000u}};
    unsigned int i;

    for (i = 0; i < 1025; ++i)
        sources[i] = 0x92000000u + i * PW4_PAGE_BYTES;
    assert(pw4_list_pages(1019) == 1);
    assert(pw4_list_pages(1020) == 2);
    assert(pw4_copy_list(list, 2, ranges, sources, 1025, 0));
    assert(words[0][0] == 0x80008001u && words[0][1] == 0x92000008u);
    assert(words[0][1023] == 0x91030002u && words[1][0] == (sources[1022] | 8u));
    assert(words[1][5] == 4u && words[1][6] == 0u);
    assert(pw4_copy_list(list, 2, ranges, sources, 1025, 1));
    words[0][1023] ^= PW4_PAGE_BYTES;
    assert(!pw4_copy_list(list, 2, ranges, sources, 1025, 1));
    assert(!pw4_copy_list(list, 1, ranges, sources, 1025, 0));
    sources[10] = ranges[0].start;
    assert(!pw4_copy_list(list, 2, ranges, sources, 1025, 0));
}

int main(void)
{
    static unsigned int table[PW4_PGD_BYTES / sizeof(unsigned int)];
    const struct pw4_range crosses_boundary = {0x800ff000u, 0x80101000u};

    table[0x800] = 0x80000402u;
    table[0x801] = 0x80100402u;
    table[0x9ff] = 0x9ff00403u;
    assert(pw4_identity_range(table, crosses_boundary));
    assert(pw4_identity_range(table, (struct pw4_range){0x9ffff000u, PW4_RAM_END}));
    assert(!pw4_identity_range(table, (struct pw4_range){PW4_RAM_BASE - 4096u, PW4_RAM_BASE}));
    assert(!pw4_identity_range(table, (struct pw4_range){PW4_RAM_BASE, PW4_RAM_BASE}));
    assert(!pw4_identity_range(table, (struct pw4_range){PW4_RAM_BASE, PW4_RAM_BASE + 1u}));
    assert(!pw4_identity_range(table, (struct pw4_range){PW4_RAM_END - 4096u, PW4_RAM_END + 4096u}));
    assert(pw4_source_page(0x800fe000u, &crosses_boundary, 1));
    assert(!pw4_source_page(0x800ff000u, &crosses_boundary, 1));
    assert(!pw4_source_page(0x80100000u, &crosses_boundary, 1));
    assert(pw4_source_page(0x80101000u, &crosses_boundary, 1));
    assert(!pw4_source_page(0x80101001u, &crosses_boundary, 1));
    assert(!pw4_source_page(PW4_RAM_END, &crosses_boundary, 1));

    table[0x801] = 0x90100402u;
    assert(!pw4_identity_range(table, crosses_boundary));
    table[0x801] = 0x80140402u;
    assert(!pw4_identity_range(table, crosses_boundary));
    table[0x801] = 0x80100401u;
    assert(!pw4_identity_range(table, crosses_boundary));
    table[0x801] = 0;
    assert(!pw4_identity_range(table, crosses_boundary));
    assert(pw4_small_page_entry(0x90818401u, 0x800ff000u) == 0x908187fcu);
    assert(pw4_small_page_entry(0x90818402u, 0x800ff000u) == 0);
    assert(pw4_small_page_entry(PW4_RAM_END | 1u, 0x800ff000u) == 0);
    assert(pw4_small_page_identity(0x800ff003u, 0x800ff000u));
    assert(!pw4_small_page_identity(0x80100002u, 0x800ff000u));
    assert(!pw4_small_page_identity(0x800ff001u, 0x800ff000u));
    test_copy_list();

    puts("PW4 section identity, alignment and boundary checks passed");
    return 0;
}
