/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef READOM_PW4_DMA_STATE_H
#define READOM_PW4_DMA_STATE_H

enum pw4_dma_state { PW4_UNKNOWN, PW4_CLOCK_OFF, PW4_IDLE, PW4_NOT_IDLE };
enum pw4_usb_session { PW4_USB_UNKNOWN, PW4_USB_DETACHED, PW4_USB_POWERED };

#define PW4_USB_B_SESSION_VALID (1u << 11)

static inline enum pw4_usb_session pw4_usb_session(unsigned int sampled, unsigned int otg_status)
{
    if (!sampled || otg_status == ~0u)
        return PW4_USB_UNKNOWN;
    return otg_status & PW4_USB_B_SESSION_VALID ? PW4_USB_POWERED : PW4_USB_DETACHED;
}

static inline unsigned int pw4_gate(unsigned int ccgr, unsigned int shift)
{
    return (ccgr >> shift) & 3u;
}

#define PW4_CCGR_COUNT 7u

static inline unsigned int pw4_ccgr_usable(const unsigned int ccgr[PW4_CCGR_COUNT])
{
    unsigned int i, mask = 0, observed = 0;

    for (i = 0; i < PW4_CCGR_COUNT; ++i) {
        if (ccgr[i] == ~0u)
            continue;
        mask |= 1u << i;
        observed |= ccgr[i];
    }
    return observed ? mask : 0;
}

static inline enum pw4_dma_state pw4_usdhc_state(unsigned int present)
{
    /* SDHCI present state: command/data inhibit, data active, TX/RX active. */
    if (present == ~0u)
        return PW4_UNKNOWN;
    return present & 0x307u ? PW4_NOT_IDLE : PW4_IDLE;
}

static inline enum pw4_dma_state pw4_dcp_state(unsigned int control, unsigned int activity,
                                               unsigned int channels, unsigned int semaphores,
                                               unsigned int context)
{
    if (!(control & 0x20000000u) || (control & 0x0f1ffe00u))
        return PW4_UNKNOWN;
    if (control & 0xc0000000u)
        return PW4_CLOCK_OFF;
    if (activity || semaphores || (channels & ~0xffu))
        return PW4_NOT_IDLE;
    /* The stock driver enables all its channels during probe, but submits
     * work separately by incrementing a semaphore. Only accept enabled
     * channels for that exact driver configuration with context switching off. */
    return !channels || (control == 0x30c0000fu && channels == 0xffu && context == 0xffff0000u) ?
        PW4_IDLE : PW4_NOT_IDLE;
}

static inline enum pw4_dma_state pw4_csi_state(unsigned int cr3, unsigned int cr18)
{
    if (cr3 == ~0u || cr18 == ~0u)
        return PW4_UNKNOWN;
    /* CR3 enables DMA requests for the receive and statistics FIFOs. */
    return (cr3 & 0x1800u) || (cr18 & 0x80000000u) ? PW4_NOT_IDLE : PW4_IDLE;
}

static inline enum pw4_dma_state pw4_lcdif_state(unsigned int control)
{
    if (control == ~0u)
        return PW4_UNKNOWN;
    if (control & 0x21u) /* RUN or bus MASTER */
        return PW4_NOT_IDLE;
    return control & 0xc0000000u ? PW4_CLOCK_OFF : PW4_IDLE;
}

static inline enum pw4_dma_state pw4_usb_state(unsigned int mode, unsigned int command,
                                               unsigned int status, unsigned int pending)
{
    if (mode == ~0u || command == ~0u || status == ~0u)
        return PW4_UNKNOWN;
    if (command & 3u)
        return PW4_NOT_IDLE;
    switch (mode & 3u) {
    case 0: /* Idle role */
    case 2: /* Peripheral role */
        if (pending == ~0u)
            return PW4_UNKNOWN;
        return pending ? PW4_NOT_IDLE : PW4_IDLE;
    case 3: /* Host role: require halted, with both schedules disabled and inactive. */
        return !(command & 0x30u) && (status & 0xd000u) == 0x1000u ? PW4_IDLE : PW4_NOT_IDLE;
    default:
        return PW4_UNKNOWN;
    }
}

static inline int pw4_controller_idle(enum pw4_dma_state state)
{
    return state == PW4_CLOCK_OFF || state == PW4_IDLE;
}

static inline int pw4_handoff_cache_ready(unsigned int profile, unsigned int l2_id,
                                          unsigned int l2_control, unsigned int known_ops)
{
    return profile == 1 && l2_id == 0x410000c8u && l2_control == 1 && known_ops == 15;
}

/* A snapshot immediately before the handoff must pass. USB endpoint status
 * can be nonzero even with RUN clear and PRIME/FLUSH zero. */
static inline int pw4_handoff_devices_quiet(const unsigned int ccgr[PW4_CCGR_COUNT],
                                           enum pw4_dma_state dcp, enum pw4_dma_state csi,
                                           enum pw4_dma_state lcdif, const unsigned int usb[2],
                                           const unsigned int usdhc[3])
{
    const unsigned int required_banks = (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 6);

    return (pw4_ccgr_usable(ccgr) & required_banks) == required_banks &&
        !pw4_gate(ccgr[2], 30) && !pw4_gate(ccgr[3], 4) && !pw4_gate(ccgr[5], 6) &&
        pw4_controller_idle(dcp) && pw4_controller_idle(csi) && pw4_controller_idle(lcdif) &&
        pw4_controller_idle(usb[0]) && pw4_controller_idle(usb[1]) &&
        pw4_controller_idle(usdhc[0]) && usdhc[1] == PW4_CLOCK_OFF && pw4_controller_idle(usdhc[2]);
}

#endif
