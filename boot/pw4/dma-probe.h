/* SPDX-License-Identifier: GPL-2.0-only */
/* PW4 i.MX6SLL, using the live DT's fixed resources and the vendor driver's
 * CCGR table. Only CCM/PL310 are read unconditionally. For controller MMIO,
 * both its AIPS bridge and its own CCGR gate must be fully enabled. */
#ifndef READOM_PW4_DMA_PROBE_H
#define READOM_PW4_DMA_PROBE_H
#include <linux/io.h>
#include <linux/kallsyms.h>
#include <linux/of_address.h>
#include <asm/outercache.h>
#include "dma-state.h"
#include "identity-attrs.h"

static void __iomem *ccm, *l2, *dcp, *csi, *lcdif, *usb[2], *usdhc[3];
static unsigned int ccgr[PW4_CCGR_COUNT], usb_state[2], usdhc_state[3];
static unsigned int usb_mode[2], usb_command[2], usb_status[2], usb_pending[2], usdhc_present[3];
static unsigned int usb_prime[2], usb_flush[2], usb_ep_status[2];
static unsigned int usb_otg_status[2];
static unsigned int hardware_sampled, ccgr_usable, dcp_state, l2_id, l2_control;
static unsigned int outer_ops, outer_known_ops, cache_profile;
static unsigned int handoff_devices_quiet, handoff_cache_ready;
static unsigned int dcp_control, dcp_activity, dcp_channels, dcp_semaphores;
static unsigned int dcp_context;
static unsigned int csi_state, csi_cr3, csi_cr18, lcdif_state, lcdif_control;
static struct {
    unsigned long flush_all, flush_erratum, disable, sync, resume;
} l2_symbols;
module_param_array(ccgr, uint, NULL, 0444);
module_param_array(usb_state, uint, NULL, 0444);
module_param_array(usdhc_state, uint, NULL, 0444);
module_param_array(usb_mode, uint, NULL, 0444);
module_param_array(usb_command, uint, NULL, 0444);
module_param_array(usb_status, uint, NULL, 0444);
module_param_array(usb_pending, uint, NULL, 0444);
module_param_array(usb_prime, uint, NULL, 0444);
module_param_array(usb_flush, uint, NULL, 0444);
module_param_array(usb_ep_status, uint, NULL, 0444);
module_param_array(usb_otg_status, uint, NULL, 0444);
module_param_array(usdhc_present, uint, NULL, 0444);
module_param(hardware_sampled, uint, 0444);
module_param(ccgr_usable, uint, 0444);
module_param(dcp_state, uint, 0444);
module_param(dcp_control, uint, 0444);
module_param(dcp_activity, uint, 0444);
module_param(dcp_channels, uint, 0444);
module_param(dcp_semaphores, uint, 0444);
module_param(dcp_context, uint, 0444);
module_param(csi_state, uint, 0444);
module_param(csi_cr3, uint, 0444);
module_param(csi_cr18, uint, 0444);
module_param(lcdif_state, uint, 0444);
module_param(lcdif_control, uint, 0444);
module_param(l2_id, uint, 0444);
module_param(l2_control, uint, 0444);
module_param(outer_ops, uint, 0444);
module_param(outer_known_ops, uint, 0444);
module_param(cache_profile, uint, 0444);
module_param(handoff_devices_quiet, uint, 0444);
module_param(handoff_cache_ready, uint, 0444);

static void __iomem *map_dt_resource(const char *compatible, unsigned long base, size_t bytes)
{
    struct device_node *node;
    struct resource resource;
    void __iomem *reg = NULL;

    /* Include disabled DT nodes: their gates can still be left on by firmware. */
    for_each_compatible_node(node, NULL, compatible) {
        if (of_address_to_resource(node, 0, &resource) || resource.start != base ||
            resource_size(&resource) < bytes)
            continue;
        reg = of_iomap(node, 0);
        of_node_put(node);
        break;
    }
    return reg;
}

static void map_dma_probe(void)
{
    ccm = map_dt_resource("fsl,imx6sll-ccm", 0x020c4000, 0x84);
    l2 = map_dt_resource("arm,pl310-cache", 0x00a02000, 0x104);
    dcp = map_dt_resource("fsl,imx6sl-dcp", 0x020fc000, 0x304);
    csi = map_dt_resource("fsl,imx6sll-csi", 0x020e8000, 0x4c);
    lcdif = map_dt_resource("fsl,imx6sll-lcdif", 0x020f8000, 0x4);
    usb[0] = map_dt_resource("fsl,imx6sll-usb", 0x02184000, 0x200);
    usb[1] = map_dt_resource("fsl,imx6sll-usb", 0x02184200, 0x200);
    usdhc[0] = map_dt_resource("fsl,imx6sll-usdhc", 0x02190000, 0x28);
    usdhc[1] = map_dt_resource("falcon_blk", 0x02194000, 0x28);
    usdhc[2] = map_dt_resource("fsl,imx6sll-usdhc", 0x02198000, 0x28);
    l2_symbols.flush_all = kallsyms_lookup_name("l2c210_flush_all");
    l2_symbols.flush_erratum = kallsyms_lookup_name("l2c310_flush_all_erratum");
    l2_symbols.disable = kallsyms_lookup_name("l2c310_disable");
    l2_symbols.sync = kallsyms_lookup_name("l2c210_sync");
    l2_symbols.resume = kallsyms_lookup_name("l2c310_resume");
}

static void unmap_dma_probe(void)
{
    unsigned int i;

    if (ccm) iounmap(ccm);
    if (l2) iounmap(l2);
    if (dcp) iounmap(dcp);
    if (csi) iounmap(csi);
    if (lcdif) iounmap(lcdif);
    for (i = 0; i < ARRAY_SIZE(usb); ++i)
        if (usb[i]) iounmap(usb[i]);
    for (i = 0; i < ARRAY_SIZE(usdhc); ++i)
        if (usdhc[i]) iounmap(usdhc[i]);
}

static enum pw4_dma_state read_dcp(unsigned int gate, unsigned int bridge)
{
    unsigned int i, pass, channels, csc;

    dcp_control = dcp_activity = dcp_channels = dcp_semaphores = dcp_context = 0;
    if (gate == 0)
        return PW4_CLOCK_OFF;
    if (!dcp || gate != 3 || bridge != 3)
        return PW4_UNKNOWN;
    dcp_control = readl(dcp);
    if ((dcp_control & 0xc0000000u) || !(dcp_control & 0x20000000u) || (dcp_control & 0x0f1ffe00u))
        return pw4_dcp_state(dcp_control, 0, 0, 0, 0);
    channels = readl(dcp + 0x20);
    csc = readl(dcp + 0x300);
    if (channels == ~0u || csc == ~0u)
        return PW4_UNKNOWN;
    dcp_channels = (channels & 0xffu) | ((csc & 1u) << 8);
    dcp_context = readl(dcp + 0x50);
    dcp_activity = readl(dcp + 0x10) & 0x0fff0000u;
    for (pass = 0; pass < 2; ++pass) {
        for (i = 0; i < 4; ++i)
            dcp_semaphores |= (readl(dcp + 0x110 + i * 0x40) & 0xff0000u) >> 16;
        dcp_activity |= readl(dcp + 0x10) & 0x0fff0000u;
    }
    if (readl(dcp) != dcp_control || readl(dcp + 0x20) != channels || readl(dcp + 0x300) != csc)
        return PW4_UNKNOWN;
    return pw4_dcp_state(dcp_control, dcp_activity, dcp_channels, dcp_semaphores, dcp_context);
}

static void __iomem *usb_short_registers(unsigned int index, unsigned int gate, unsigned int bridge)
{
    void __iomem *reg = usb[index];
    unsigned int capabilities;

    if (!reg || gate != 3 || bridge != 3)
        return NULL;
    capabilities = readl(reg + 0x124);
    /* Only the short layout with a 0x40-byte capability area fits these
     * register offsets within the mapped 0x200-byte controller. */
    if ((readl(reg + 0x100) & 0xffu) != 0x40u || (readl(reg + 0x108) & (1u << 17)) ||
        capabilities == ~0u || !(capabilities & 0x180u))
        return NULL;
    return reg;
}

static enum pw4_dma_state read_usb(unsigned int index, unsigned int gate, unsigned int bridge)
{
    void __iomem *reg;

    if (gate == 0)
        return PW4_CLOCK_OFF;
    reg = usb_short_registers(index, gate, bridge);
    if (!reg)
        return PW4_UNKNOWN;
    usb_mode[index] = readl(reg + 0x1a8);
    usb_command[index] = readl(reg + 0x140);
    usb_status[index] = readl(reg + 0x144);
    usb_otg_status[index] = readl(reg + 0x1a4);
    if ((usb_mode[index] & 3u) != 3u) {
        usb_prime[index] = readl(reg + 0x1b0);
        usb_flush[index] = readl(reg + 0x1b4);
        usb_ep_status[index] = readl(reg + 0x1b8);
        usb_pending[index] = usb_prime[index] | usb_flush[index] | usb_ep_status[index];
    }
    return pw4_usb_state(usb_mode[index], usb_command[index], usb_status[index], usb_pending[index]);
}

static int matches_callback(void (*callback)(void), unsigned long address)
{
    return callback && (unsigned long)callback == address;
}

static void sample_dma_and_cache(const struct table_sample *core_sample)
{
    unsigned int bridge1, bridge2, gate, i;

    if (l2) {
        l2_id = readl(l2);
        l2_control = readl(l2 + 0x100);
    }
    outer_ops = (outer_cache.flush_all ? 1u : 0u) | (outer_cache.disable ? 2u : 0u) |
                (outer_cache.sync ? 4u : 0u) | (outer_cache.resume ? 8u : 0u);
    outer_known_ops = ((matches_callback(outer_cache.flush_all, l2_symbols.flush_all) ||
                        matches_callback(outer_cache.flush_all, l2_symbols.flush_erratum)) ? 1u : 0u) |
        (matches_callback(outer_cache.disable, l2_symbols.disable) ? 2u : 0u) |
        (matches_callback(outer_cache.sync, l2_symbols.sync) ? 4u : 0u) |
        (matches_callback(outer_cache.resume, l2_symbols.resume) ? 8u : 0u);
    cache_profile = !core_sample->ttbcr && core_sample->ttbr_flags == 0x59u &&
        (core_sample->sctlr & 0x1005u) == 0x1005u && !(core_sample->sctlr & 0x22000000u) &&
        (core_sample->dacr & 3u) == 1u &&
        pw3_identity_profile(core_sample->sctlr, core_sample->prrr, core_sample->nmrr);
    handoff_cache_ready = pw4_handoff_cache_ready(cache_profile, l2_id, l2_control, outer_known_ops);
    if (!ccm)
        return;
    for (i = 0; i < ARRAY_SIZE(ccgr); ++i)
        ccgr[i] = readl(ccm + 0x68 + i * 4);
    /* A bank can read as all ones, as CCGR4 did on this PW4. Preserve it in
     * the report, finish sampling the other banks, and skip only MMIO reads
     * whose clock/bridge checks depend on an ambiguous bank. */
    ccgr_usable = pw4_ccgr_usable(ccgr);
    hardware_sampled = !!ccgr_usable;
    if (!(ccgr_usable & 1u))
        return;

    bridge1 = pw4_gate(ccgr[0], 0);
    dcp_state = read_dcp(pw4_gate(ccgr[0], 10), bridge1);
    if (ccgr_usable & (1u << 2)) {
        gate = pw4_gate(ccgr[2], 2);
        if (!gate)
            csi_state = PW4_CLOCK_OFF;
        else if (csi && gate == 3 && bridge1 == 3) {
            csi_cr3 = readl(csi + 0x8);
            csi_cr18 = readl(csi + 0x48);
            csi_state = pw4_csi_state(csi_cr3, csi_cr18);
        }

        gate = pw4_gate(ccgr[2], 28);
        if (!gate)
            lcdif_state = PW4_CLOCK_OFF;
        else if (lcdif && gate == 3 && bridge1 == 3 && (ccgr_usable & (1u << 3)) &&
                 pw4_gate(ccgr[3], 10) == 3) {
            lcdif_control = readl(lcdif);
            lcdif_state = pw4_lcdif_state(lcdif_control);
        }
    }
    if (!(ccgr_usable & (1u << 6)))
        return;
    bridge2 = pw4_gate(ccgr[0], 2);
    for (i = 0; i < ARRAY_SIZE(usb); ++i)
        usb_state[i] = read_usb(i, pw4_gate(ccgr[6], 0), bridge2);
    for (i = 0; i < ARRAY_SIZE(usdhc); ++i) {
        gate = pw4_gate(ccgr[6], 2 + i * 2);
        if (!gate)
            usdhc_state[i] = PW4_CLOCK_OFF;
        else if (usdhc[i] && gate == 3 && bridge2 == 3) {
            usdhc_present[i] = readl(usdhc[i] + 0x24);
            usdhc_state[i] = pw4_usdhc_state(usdhc_present[i]);
        }
    }
    handoff_devices_quiet = pw4_handoff_devices_quiet(ccgr, dcp_state, csi_state, lcdif_state, usb_state, usdhc_state);
}

#endif
