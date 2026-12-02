/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdio.h>
#include "dma-state.h"

int main(void)
{
    const unsigned int empty[PW4_CCGR_COUNT] = {0};
    const unsigned int partial[PW4_CCGR_COUNT] = {
        0xffffffcfu, 0xfffff3ffu, 0x3cfff03fu, 0xfffcffcfu, ~0u, 0x1234u, 0xabcu,
    };
    unsigned int actual_ccgr[PW4_CCGR_COUNT] = {
        0xffffffcfu, 0xfffff3ffu, 0x3cfff03fu, 0xfffcffcfu, ~0u, 0xfcffff3fu, 0xffffffcfu,
    };
    const unsigned int storage[3] = {PW4_IDLE, PW4_CLOCK_OFF, PW4_IDLE};
    unsigned int usb[2] = {PW4_IDLE, PW4_IDLE};
    assert(pw4_ccgr_usable(empty) == 0);
    assert(pw4_ccgr_usable(partial) == 0x6fu);
    assert(pw4_gate(0x00300803u, 0) == 3);
    assert(pw4_gate(0x00300803u, 10) == 2);
    assert(pw4_gate(0x00300803u, 12) == 0);
    assert(pw4_usb_session(0, 0) == PW4_USB_UNKNOWN);
    assert(pw4_usb_session(1, ~0u) == PW4_USB_UNKNOWN);
    assert(pw4_usb_session(1, 0x8342b20u) == PW4_USB_POWERED);
    assert(pw4_usb_session(1, 0x8341120u) == PW4_USB_DETACHED);

    assert(pw4_usdhc_state(~0u) == PW4_UNKNOWN);
    assert(pw4_usdhc_state(0x20000u) == PW4_IDLE);
    assert(pw4_usdhc_state(4u) == PW4_NOT_IDLE);
    assert(pw4_usdhc_state(0x200u) == PW4_NOT_IDLE);

    assert(pw4_dcp_state(0, 0, 0, 0, 0) == PW4_UNKNOWN);
    assert(pw4_dcp_state(~0u, 0, 0, 0, 0) == PW4_UNKNOWN);
    assert(pw4_dcp_state(0x60000000u, 0, 0, 0, 0) == PW4_CLOCK_OFF);
    assert(pw4_dcp_state(0x20000000u, 0, 0, 0, 0) == PW4_IDLE);
    assert(pw4_dcp_state(0x20000000u, 0, 1, 0, 0) == PW4_NOT_IDLE);
    assert(pw4_dcp_state(0x20000000u, 0, 0, 1, 0) == PW4_NOT_IDLE);
    assert(pw4_dcp_state(0x30c0000fu, 0, 0xff, 0, 0xffff0000u) == PW4_IDLE);
    assert(pw4_dcp_state(0x30c0000fu, 0x10000u, 0xff, 0, 0xffff0000u) == PW4_NOT_IDLE);
    assert(pw4_dcp_state(0x30c0000fu, 0x1000000u, 0xff, 0, 0xffff0000u) == PW4_NOT_IDLE);
    assert(pw4_dcp_state(0x30c0000fu, 0, 0xff, 1, 0xffff0000u) == PW4_NOT_IDLE);
    assert(pw4_dcp_state(0x30c0000fu, 0, 0x1ff, 0, 0xffff0000u) == PW4_NOT_IDLE);
    assert(pw4_dcp_state(0x30e0000fu, 0, 0xff, 0, 0xffff0000u) == PW4_NOT_IDLE);
    assert(pw4_dcp_state(0x30c0000fu, 0, 0xff, 0, 0) == PW4_NOT_IDLE);

    assert(pw4_csi_state(~0u, 0) == PW4_UNKNOWN);
    assert(pw4_csi_state(0, ~0u) == PW4_UNKNOWN);
    assert(pw4_csi_state(0x100u, 0x20u) == PW4_IDLE);
    assert(pw4_csi_state(0x800u, 0) == PW4_NOT_IDLE);
    assert(pw4_csi_state(0x1000u, 0) == PW4_NOT_IDLE);
    assert(pw4_csi_state(0, 0x80000000u) == PW4_NOT_IDLE);

    assert(pw4_lcdif_state(~0u) == PW4_UNKNOWN);
    assert(pw4_lcdif_state(0x40000000u) == PW4_CLOCK_OFF);
    assert(pw4_lcdif_state(0) == PW4_IDLE);
    assert(pw4_lcdif_state(0x20u) == PW4_NOT_IDLE);
    assert(pw4_lcdif_state(0x80000001u) == PW4_NOT_IDLE);

    assert(pw4_usb_state(~0u, ~0u, ~0u, 0) == PW4_UNKNOWN);
    assert(pw4_usb_state(1, 0, 0, 0) == PW4_UNKNOWN);
    assert(pw4_usb_state(2, 0, 0, 0) == PW4_IDLE);
    assert(pw4_usb_state(2, 0, 0, 1) == PW4_NOT_IDLE);
    assert(pw4_usb_state(2, 0, 0, ~0u) == PW4_UNKNOWN);
    assert(pw4_usb_state(2, 1, 0, 0) == PW4_NOT_IDLE);
    assert(pw4_usb_state(3, 0, 0x1000u, 0) == PW4_IDLE);
    assert(pw4_usb_state(3, 0, 0x9000u, 0) == PW4_NOT_IDLE);
    assert(pw4_usb_state(3, 0x10u, 0x1000u, 0) == PW4_NOT_IDLE);

    assert(pw4_handoff_devices_quiet(actual_ccgr, PW4_CLOCK_OFF, PW4_IDLE, PW4_CLOCK_OFF, usb, storage));
    usb[0] = pw4_usb_state(0x500au, 0x10000u, 0x80u, 2u);
    assert(!pw4_handoff_devices_quiet(actual_ccgr, PW4_CLOCK_OFF, PW4_IDLE, PW4_CLOCK_OFF, usb, storage));
    usb[0] = PW4_IDLE;
    assert(!pw4_handoff_devices_quiet(actual_ccgr, PW4_CLOCK_OFF, PW4_IDLE, PW4_UNKNOWN, usb, storage));
    actual_ccgr[5] |= 3u << 6;
    assert(!pw4_handoff_devices_quiet(actual_ccgr, PW4_CLOCK_OFF, PW4_IDLE, PW4_CLOCK_OFF, usb, storage));
    actual_ccgr[5] = ~0u;
    assert(!pw4_handoff_devices_quiet(actual_ccgr, PW4_CLOCK_OFF, PW4_IDLE, PW4_CLOCK_OFF, usb, storage));
    assert(pw4_handoff_cache_ready(1, 0x410000c8u, 1, 15));
    assert(!pw4_handoff_cache_ready(0, 0x410000c8u, 1, 15));
    assert(!pw4_handoff_cache_ready(1, 0x410000c7u, 1, 15));
    assert(!pw4_handoff_cache_ready(1, 0x410000c8u, 0, 15));
    assert(!pw4_handoff_cache_ready(1, 0x410000c8u, 1, 7));

    puts("PW4 DMA gate, invalid read and idle-state checks passed");
    return 0;
}
