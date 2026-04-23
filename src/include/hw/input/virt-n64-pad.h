/*
 * Virtual Nintendo 64 controller — single-wire open-drain protocol
 *
 * Attaches to one GPIO pin (the "data" line). On real hardware the host
 * sends an 8-bit command, then releases the line; the controller replies
 * with N bytes of pulse-width-coded data (1µs low + 3µs high = bit 1,
 * 3µs low + 1µs high = bit 0).
 *
 * This model skips command decoding: after the host's first falling edge
 * we wait a fixed settle time, then respond to a 0x01 (read-state)
 * command with the current button + stick state as 32 bits.
 *
 * Keyboard maps to the controller via QEMU's input subsystem.
 *
 * Part of licheeEmu. SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_INPUT_VIRT_N64_PAD_H
#define HW_INPUT_VIRT_N64_PAD_H

#include "qom/object.h"
#include "hw/sysbus.h"
#include "qemu/timer.h"
#include "ui/input.h"

#define TYPE_VIRT_N64_PAD "virt-n64-pad"
OBJECT_DECLARE_SIMPLE_TYPE(VirtN64PadState, VIRT_N64_PAD)

typedef enum {
    N64_IDLE,
    N64_RX_WAIT,    /* host is sending command; we wait for it to end */
    N64_TX_LOW,
    N64_TX_HIGH,
    N64_TX_STOP,
} VirtN64State;

struct VirtN64PadState {
    /*< private >*/
    DeviceState parent_obj;
    /*< public >*/

    /* Wired externally to the target PIO's input line for the data pin
     * via qemu_irq. The pad pulls the pin low via qemu_set_irq(line, 0)
     * (since the PIO ORs ext_in, 1=asserted high). To pull low we have
     * to clear the bit; to "release to high" (external pull-up on real
     * HW) we set it high. */
    qemu_irq data_out;

    /* Current button state, bits laid out as in the N64 response:
     *   byte 0: A Z(7..0)  B Z Start DU DD DL DR
     *   byte 1: Rsv Rsv L R Cu Cd Cl Cr
     *   byte 2: stick X (int8)
     *   byte 3: stick Y (int8)
     */
    uint32_t button_bits;
    int8_t   stick_x, stick_y;

    /* Protocol FSM */
    VirtN64State state;
    QEMUTimer   *tmr;
    uint32_t     tx_frame;    /* 32 bits being shifted out */
    int          tx_bit_pos;  /* 31..0 */
    bool         current_bit; /* value of bit currently being transmitted */

    /* For detecting the host's first falling edge. */
    bool prev_host_level;

    QemuInputHandlerState *kbd_handler;
};

#endif /* HW_INPUT_VIRT_N64_PAD_H */
