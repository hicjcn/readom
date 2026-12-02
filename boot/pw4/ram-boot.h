/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef READOM_PW4_RAM_BOOT_H
#define READOM_PW4_RAM_BOOT_H
#include <linux/delay.h>

extern void sim_flush_cache_all(void);
extern void pw3_cache_finish_and_enter(unsigned int control, unsigned int private_pgd) __noreturn;

static unsigned int ram_boot_requested, ram_boot_refusal;
static unsigned int ram_usb_wait_ms, ram_usb_session_before_core;
module_param(ram_boot_refusal, uint, 0444);
module_param(ram_usb_wait_ms, uint, 0444);
module_param(ram_usb_session_before_core, uint, 0444);

static int await_usb_session_end(void)
{
    /* This runs before pm_suspend, while the stock charger and gadget
     * drivers can process a recent physical disconnect. */
    for (;;) {
        ram_usb_session_before_core = pw4_usb_session(before_core_usb0_sampled, before_core_usb0_otg_status);
        if (ram_usb_session_before_core != PW4_USB_POWERED)
            return 0;
        if (ram_usb_wait_ms == 12000) {
            ram_boot_refusal = 7;
            return -EAGAIN;
        }
        msleep(1000);
        ram_usb_wait_ms += 1000;
        sample_usb_before_core();
    }
}

/* The rehearsal owns all inputs and has sampled the live state after device
 * suspend. Recheck USB at the cache boundary where failure can still return. */
static void boot_rehearsed_ram(void)
{
    unsigned int cpsr, bank0, bank6, otg;
    void __iomem *reg;

    ram_boot_refusal = 1;
    /* The earlier USB snapshot precedes the stock driver's suspend callback.
     * Only the post-suspend state can prove quiescence at the handoff. */
    if (!ram_snapshot_ready)
        return;
    ram_boot_refusal = 2;
    asm volatile("mrs %0, cpsr" : "=r" (cpsr));
    if ((cpsr & 0xbfu) != 0x93u)
        return;
    local_fiq_disable();

    ram_boot_refusal = 3;
    bank0 = readl(ccm + 0x68);
    bank6 = readl(ccm + 0x80);
    if (bank0 == ~0u || bank6 == ~0u)
        goto restore_fiq;
    reg = usb_short_registers(0, pw4_gate(bank6, 0), pw4_gate(bank0, 2));
    if (!reg)
        goto restore_fiq;
    otg = readl(reg + 0x1a4);
    if (pw4_usb_session(1, otg) != PW4_USB_DETACHED || (readl(reg + 0x1a8) & 3u) != 2u ||
        (readl(reg + 0x140) & 3u) || readl(reg + 0x1b0) || readl(reg + 0x1b4) || readl(reg + 0x1b8))
        goto restore_fiq;
    ram_boot_refusal = 5;
    dcp_state = read_dcp(pw4_gate(bank0, 10), pw4_gate(bank0, 0));
    if (!pw4_controller_idle(dcp_state)) {
        handoff_devices_quiet = 0;
        ram_snapshot_ready = 0;
        goto restore_fiq;
    }

    /* ARM 4.1's PL310 disable callback cleans and synchronizes L2 itself.
     * The assembly tail then cleans the last L1 lines and stops using the stack. */
    ram_boot_refusal = 4;
    sim_flush_cache_all();
    outer_cache.disable();
    if (!readl(l2 + 0x100))
        pw3_cache_finish_and_enter(page_to_phys(ram_control), page_to_phys(ram_private_pgd));
    outer_cache.resume();

restore_fiq:
    if (!(cpsr & 0x40u))
        local_fiq_enable();
}

#endif
