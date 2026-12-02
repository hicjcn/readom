/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef READOM_PW4_RAM_REHEARSAL_H
#define READOM_PW4_RAM_REHEARSAL_H
#include "copy-plan.h"
#include "transition_abi.h"

static struct page *ram_control, *ram_private_pgd;
static struct pw4_list_page *ram_list;
static unsigned int *ram_addresses;
static unsigned int ram_list_pages, ram_copy_plan_verified, ram_private_table_verified;
static unsigned int ram_snapshot_ready, ram_table_checks, ram_control_mapping;
static unsigned int before_core_usb0_sampled, before_core_usb0_command;
static unsigned int before_core_usb0_ep_status, before_core_usb0_otg_status;
module_param(ram_list_pages, uint, 0444);
module_param(ram_copy_plan_verified, uint, 0444);
module_param(ram_private_table_verified, uint, 0444);
module_param(ram_snapshot_ready, uint, 0444);
module_param(ram_table_checks, uint, 0444);
module_param(ram_control_mapping, uint, 0444);
module_param(before_core_usb0_sampled, uint, 0444);
module_param(before_core_usb0_command, uint, 0444);
module_param(before_core_usb0_ep_status, uint, 0444);
module_param(before_core_usb0_otg_status, uint, 0444);

static void sample_usb_before_core(void)
{
    unsigned long irq_flags;
    unsigned int bank0, bank6;
    void __iomem *reg;

    before_core_usb0_sampled = before_core_usb0_command = 0;
    before_core_usb0_ep_status = before_core_usb0_otg_status = 0;
    if (!ccm)
        return;
    local_irq_save(irq_flags);
    bank0 = readl(ccm + 0x68);
    bank6 = readl(ccm + 0x80);
    if (bank0 != ~0u && bank6 != ~0u) {
        reg = usb_short_registers(0, pw4_gate(bank6, 0), pw4_gate(bank0, 2));
        if (reg && (readl(reg + 0x1a8) & 3u) == 2u) {
            before_core_usb0_command = readl(reg + 0x140);
            before_core_usb0_ep_status = readl(reg + 0x1b8);
            before_core_usb0_otg_status = readl(reg + 0x1a4);
            before_core_usb0_sampled = 1;
        }
    }
    local_irq_restore(irq_flags);
}

static void discard_rehearsal(void)
{
    while (ram_list_pages)
        free_page((unsigned long)ram_list[--ram_list_pages].words);
    if (ram_control)
        __free_page(ram_control);
    if (ram_private_pgd)
        __free_pages(ram_private_pgd, get_order(PW4_PGD_BYTES));
    kfree(ram_addresses);
    kfree(ram_list);
    ram_addresses = NULL;
    ram_list = NULL;
    ram_control = NULL;
    ram_private_pgd = NULL;
}

static void rehearsal_parameters(struct tr_parameters *parameters)
{
    unsigned int index;

    memset(parameters, 0, sizeof(*parameters));
    parameters->list = ram_list[0].physical;
    parameters->entry = ram_destinations[0].start;
    parameters->machine = ~0u;
    parameters->atags = ram_destinations[2].start;
    parameters->ram_start = PW4_RAM_BASE;
    parameters->ram_end = PW4_RAM_END;
    parameters->budget = ram_source_pages + PW4_COPY_SEGMENTS + ram_list_pages;
    parameters->control = page_to_phys(ram_control);
    parameters->nr_segments = PW4_COPY_SEGMENTS;
    for (index = 0; index < PW4_COPY_SEGMENTS; ++index) {
        parameters->segments[index].start = ram_destinations[index].start;
        parameters->segments[index].end = ram_destinations[index].end;
    }
    parameters->expected_pages = ram_source_pages;
}

static int prepare_rehearsal(void)
{
    unsigned int index, stack, lists = pw4_list_pages(ram_source_pages);
    struct tr_parameters parameters;
    void *control;

    BUILD_BUG_ON(RAM_PARAMETER_OFFSET & (sizeof(unsigned int) - 1));
    BUILD_BUG_ON(RAM_PARAMETER_OFFSET + PT_BYTES != sizeof(ram_transition_blob));
    BUILD_BUG_ON(sizeof(ram_transition_blob) > PAGE_SIZE);
    BUILD_BUG_ON(ARRAY_SIZE(ram_destinations) != PW4_COPY_SEGMENTS);

    ram_addresses = kcalloc(ram_source_pages, sizeof(*ram_addresses), GFP_KERNEL | __GFP_NORETRY);
    ram_list = kcalloc(lists, sizeof(*ram_list), GFP_KERNEL | __GFP_NORETRY);
    asm volatile("mov %0, sp" : "=r" (stack));
    ram_control = allocate_ram_pages(0, __GFP_ZERO, stack >> 20);
    ram_private_pgd = allocate_ram_pages(get_order(PW4_PGD_BYTES), __GFP_ZERO, ~0u);
    if (!ram_addresses || !ram_list || !ram_control || !ram_private_pgd)
        return -ENOMEM;
    for (index = 0; index < lists; ++index) {
        struct page *page = allocate_ram_pages(0, __GFP_ZERO, ~0u);

        if (!page)
            return -ENOMEM;
        ram_list[ram_list_pages++] = (struct pw4_list_page){page_to_phys(page), page_address(page)};
    }
    for (index = 0; index < ram_source_pages; ++index)
        ram_addresses[index] = page_to_phys(source_pages[index]);
    if (!pw4_copy_list(ram_list, ram_list_pages, ram_destinations, ram_addresses, ram_source_pages, 0))
        return -EINVAL;
    control = page_address(ram_control);
    rehearsal_parameters(&parameters);
    memcpy(control, ram_transition_blob, RAM_PARAMETER_OFFSET);
    memcpy(control + RAM_PARAMETER_OFFSET, &parameters, sizeof(parameters));
    return 0;
}

static unsigned int rehearsal_control_mapping(const unsigned int *pgd, unsigned int physical)
{
    unsigned int pte_addr = pw4_small_page_entry(pgd[physical >> 20], physical);
    unsigned int descriptor;

    if (pw4_identity_range(pgd, (struct pw4_range){physical, physical + PAGE_SIZE}))
        return 1;
    if (pte_addr && pfn_valid(pte_addr >> PAGE_SHIFT) &&
        !probe_kernel_read(&descriptor, phys_to_virt(pte_addr), sizeof(descriptor)) &&
        pw4_small_page_identity(descriptor, physical))
        return 2;
    return 0;
}

/* Called with IRQs masked after device suspend while all pages are owned.
 * The replacement table stays data throughout the rehearsal. */
static void audit_rehearsal(const unsigned int *live_pgd)
{
    const unsigned int *control = page_address(ram_control);
    unsigned int *private_pgd = page_address(ram_private_pgd);
    unsigned int physical = page_to_phys(ram_control), section = physical >> 20;
    unsigned int caller, stack, offset = section * sizeof(*private_pgd);
    struct tr_parameters expected;

    rehearsal_parameters(&expected);
    if (memcmp(control, ram_transition_blob, RAM_PARAMETER_OFFSET) ||
        memcmp((const u8 *)control + RAM_PARAMETER_OFFSET, &expected, sizeof(expected)) ||
        !pw4_copy_list(ram_list, ram_list_pages, ram_destinations, ram_addresses, ram_source_pages, 1))
        return;
    ram_copy_plan_verified = 1;

    asm volatile("mov %0, pc" : "=r" (caller));
    asm volatile("mov %0, sp" : "=r" (stack));
    ram_control_mapping = rehearsal_control_mapping(live_pgd, physical);
    ram_table_checks = (!!cache_profile << 0) |
        (!(page_to_phys(ram_private_pgd) & (PW4_PGD_BYTES - 1u)) << 1) |
        (((unsigned long)control == physical) << 2) |
        (((caller >> 20) != section && (stack >> 20) != section) << 3) |
        (!!(live_pgd[caller >> 20] & 3u) << 4) |
        (!!(live_pgd[stack >> 20] & 3u) << 5) |
        (!!ram_control_mapping << 6);
    if (ram_table_checks != 0x7fu)
        return;
    memcpy(private_pgd, live_pgd, PW4_PGD_BYTES);
    private_pgd[section] = (physical & 0xfff00000u) | PW3_IDENTITY_SECTION;
    if ((private_pgd[section] & 0xfffffu) != PW3_IDENTITY_SECTION ||
        memcmp(private_pgd, live_pgd, offset) ||
        memcmp(private_pgd + section + 1, live_pgd + section + 1,
               PW4_PGD_BYTES - offset - sizeof(*private_pgd)))
        return;
    ram_private_table_verified = 1;
    ram_table_checks |= 1u << 7;
    ram_snapshot_ready = handoff_devices_quiet && handoff_cache_ready;
}

#endif
