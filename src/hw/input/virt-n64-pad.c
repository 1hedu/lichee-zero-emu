/*
 * Virtual Nintendo 64 controller
 *
 * Plugs into two GPIO-adjacent lines:
 *   data_in  (qemu_irq, board wires to PIO ext_in for the data pin) —
 *            we drive this: 1 when not asserting, 0 when pulling low.
 *   host-observation input (gpio-in on this device) — fires whenever
 *            the guest rewrites that pin's PIO DAT bit. We only care
 *            about falling edges for "command start" detection.
 *
 * Protocol shortcut: the guest issues an 8-bit command (0x01 for read
 * state, 0x00 for ident). We don't decode the pulse widths — after the
 * first host falling edge we wait a fixed settle time, assume the
 * command was 0x01, and transmit 32 bits of current button + stick
 * state back on data_in.
 *
 * Pulse-width coding for response bits:
 *   '1' = 1 µs low + 3 µs high
 *   '0' = 3 µs low + 1 µs high
 * Followed by a 1 µs low stop bit.
 *
 * Part of licheeEmu. SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/qdev-core.h"
#include "hw/qdev-properties.h"
#include "hw/irq.h"
#include "sysemu/reset.h"
#include "ui/input.h"
#include "ui/console.h"
#include "qapi/qapi-types-ui.h"
#include "hw/input/virt-n64-pad.h"

/* Button bit positions (as they appear in the 32-bit TX frame, MSB-first
 * corresponding to byte 0 bit 7 on the wire). */
#define N64_BIT_A           31
#define N64_BIT_B           30
#define N64_BIT_Z           29
#define N64_BIT_START       28
#define N64_BIT_UP          27
#define N64_BIT_DOWN        26
#define N64_BIT_LEFT        25
#define N64_BIT_RIGHT       24
#define N64_BIT_L           21
#define N64_BIT_R           20
#define N64_BIT_C_UP        19
#define N64_BIT_C_DOWN      18
#define N64_BIT_C_LEFT      17
#define N64_BIT_C_RIGHT     16

#define N64_RX_SETTLE_NS    50000     /* wait after first host falling edge */
#define N64_BIT_LOW_ONE_NS   1000
#define N64_BIT_HIGH_ONE_NS  3000
#define N64_BIT_LOW_ZERO_NS  3000
#define N64_BIT_HIGH_ZERO_NS 1000
#define N64_STOP_LOW_NS      1000

/* ------------------------------------------------------------------ */
/* Keyboard mapping                                                     */
/* ------------------------------------------------------------------ */

static const struct {
    QKeyCode qcode;
    int      n64_bit;
} n64_keymap[] = {
    { Q_KEY_CODE_UP,      N64_BIT_UP      },
    { Q_KEY_CODE_DOWN,    N64_BIT_DOWN    },
    { Q_KEY_CODE_LEFT,    N64_BIT_LEFT    },
    { Q_KEY_CODE_RIGHT,   N64_BIT_RIGHT   },
    { Q_KEY_CODE_Z,       N64_BIT_A       },
    { Q_KEY_CODE_X,       N64_BIT_B       },
    { Q_KEY_CODE_SHIFT,   N64_BIT_Z       },
    { Q_KEY_CODE_RET,     N64_BIT_START   },
    { Q_KEY_CODE_Q,       N64_BIT_L       },
    { Q_KEY_CODE_W,       N64_BIT_R       },
    { Q_KEY_CODE_I,       N64_BIT_C_UP    },
    { Q_KEY_CODE_K,       N64_BIT_C_DOWN  },
    { Q_KEY_CODE_J,       N64_BIT_C_LEFT  },
    { Q_KEY_CODE_L,       N64_BIT_C_RIGHT },
};

static void n64_kbd_event(DeviceState *dev, QemuConsole *src, InputEvent *evt)
{
    VirtN64PadState *s = VIRT_N64_PAD(dev);

    if (evt->type != INPUT_EVENT_KIND_KEY) {
        return;
    }
    InputKeyEvent *key = evt->u.key.data;
    if (key->key->type != KEY_VALUE_KIND_QCODE) {
        return;
    }
    QKeyCode qc = key->key->u.qcode.data;
    bool down = key->down;

    for (size_t i = 0; i < ARRAY_SIZE(n64_keymap); i++) {
        if (n64_keymap[i].qcode == qc) {
            uint32_t mask = 1u << n64_keymap[i].n64_bit;
            if (down) {
                s->button_bits |= mask;
            } else {
                s->button_bits &= ~mask;
            }
            return;
        }
    }
}

static const QemuInputHandler n64_input_handler = {
    .name  = "Virtual N64 pad",
    .mask  = INPUT_EVENT_MASK_KEY,
    .event = n64_kbd_event,
};

/* ------------------------------------------------------------------ */
/* Protocol FSM                                                         */
/* ------------------------------------------------------------------ */

static void pad_drive(VirtN64PadState *s, int level)
{
    qemu_set_irq(s->data_out, level);
}

static uint32_t build_response(VirtN64PadState *s)
{
    /* Upper 16 bits: buttons at their N64 wire-format positions.
     * Lower 16 bits: stick_x in byte 2, stick_y in byte 3. */
    return s->button_bits
         | ((uint32_t)(uint8_t)s->stick_x << 8)
         |  (uint32_t)(uint8_t)s->stick_y;
}

static void schedule_ns(VirtN64PadState *s, uint64_t ns)
{
    timer_mod(s->tmr,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + (int64_t)ns);
}

static void begin_tx(VirtN64PadState *s)
{
    s->tx_frame   = build_response(s);
    s->tx_bit_pos = 31;
    s->current_bit = (s->tx_frame >> 31) & 1;
    s->state = N64_TX_LOW;
    pad_drive(s, 0);
    schedule_ns(s, s->current_bit ? N64_BIT_LOW_ONE_NS
                                  : N64_BIT_LOW_ZERO_NS);
}

static void pad_tick(void *opaque)
{
    VirtN64PadState *s = opaque;

    switch (s->state) {
    case N64_RX_WAIT:
        /* Command-phase settle elapsed; start the 32-bit response. */
        begin_tx(s);
        return;

    case N64_TX_LOW:
        /* Finished low portion of current bit — go high. */
        pad_drive(s, 1);
        s->state = N64_TX_HIGH;
        schedule_ns(s, s->current_bit ? N64_BIT_HIGH_ONE_NS
                                      : N64_BIT_HIGH_ZERO_NS);
        return;

    case N64_TX_HIGH:
        /* Move to next bit, or stop bit. */
        if (s->tx_bit_pos == 0) {
            /* Stop bit: 1 µs low, then idle. */
            pad_drive(s, 0);
            s->state = N64_TX_STOP;
            schedule_ns(s, N64_STOP_LOW_NS);
            return;
        }
        s->tx_bit_pos--;
        s->current_bit = (s->tx_frame >> s->tx_bit_pos) & 1;
        pad_drive(s, 0);
        s->state = N64_TX_LOW;
        schedule_ns(s, s->current_bit ? N64_BIT_LOW_ONE_NS
                                      : N64_BIT_LOW_ZERO_NS);
        return;

    case N64_TX_STOP:
        pad_drive(s, 1);     /* release line high */
        s->state = N64_IDLE;
        return;

    case N64_IDLE:
        return;
    }
}

/* Called on every guest write that changes the observed host pin. */
static void pad_host_level(void *opaque, int line, int level)
{
    VirtN64PadState *s = opaque;
    bool prev = s->prev_host_level;
    s->prev_host_level = level;

    /* Only detect falling edge from idle. */
    if (s->state == N64_IDLE && prev && !level) {
        s->state = N64_RX_WAIT;
        schedule_ns(s, N64_RX_SETTLE_NS);
    }
}

/* ------------------------------------------------------------------ */
/* QOM                                                                  */
/* ------------------------------------------------------------------ */

static void virt_n64_pad_reset(void *opaque)
{
    VirtN64PadState *s = opaque;
    s->button_bits = 0;
    s->stick_x = s->stick_y = 0;
    s->state = N64_IDLE;
    s->prev_host_level = true;
    if (s->tmr) {
        timer_del(s->tmr);
    }
    pad_drive(s, 1);
}

static void virt_n64_pad_realize(DeviceState *dev, Error **errp)
{
    VirtN64PadState *s = VIRT_N64_PAD(dev);

    s->tmr = timer_new_ns(QEMU_CLOCK_VIRTUAL, pad_tick, s);

    /* One gpio-in line for host-pin-observation. */
    qdev_init_gpio_in(dev, pad_host_level, 1);
    /* One gpio-out line that drives the PIO's ext_in for the data pin. */
    qdev_init_gpio_out(dev, &s->data_out, 1);

    s->kbd_handler = qemu_input_handler_register(dev, &n64_input_handler);
    qemu_input_handler_activate(s->kbd_handler);

    /*
     * Plain TYPE_DEVICE instances aren't walked by QEMU's bus-scoped
     * reset tree — device_class_set_legacy_reset never fires. Register
     * the reset hook directly with the machine so it runs at system
     * reset, after board-level gpio connections are wired.
     */
    qemu_register_reset(virt_n64_pad_reset, s);
}

static void virt_n64_pad_unrealize(DeviceState *dev)
{
    VirtN64PadState *s = VIRT_N64_PAD(dev);
    qemu_unregister_reset(virt_n64_pad_reset, s);
    if (s->kbd_handler) {
        qemu_input_handler_unregister(s->kbd_handler);
    }
    if (s->tmr) {
        timer_free(s->tmr);
    }
}

static void virt_n64_pad_class_init(ObjectClass *oc, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    dc->realize   = virt_n64_pad_realize;
    dc->unrealize = virt_n64_pad_unrealize;
    dc->desc = "Virtual N64 controller (single-wire pad)";
}

static const TypeInfo virt_n64_pad_type_info = {
    .name          = TYPE_VIRT_N64_PAD,
    .parent        = TYPE_DEVICE,
    .instance_size = sizeof(VirtN64PadState),
    .class_init    = virt_n64_pad_class_init,
};

static void virt_n64_pad_register_types(void)
{
    type_register_static(&virt_n64_pad_type_info);
}

type_init(virt_n64_pad_register_types)
