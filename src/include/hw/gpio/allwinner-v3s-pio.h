/*
 * Allwinner V3s Port I/O controller
 *
 * Pure GPIO register file at 0x01C20800. Seven ports (PB..PH in various
 * V3s revs; we expose the full 1KB window). No attached peripherals —
 * virtual gamepads / sensors / whatever plug in as separate devices and
 * drive pin inputs via qemu_irq lines.
 *
 * Part of licheeEmu. SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_GPIO_ALLWINNER_V3S_PIO_H
#define HW_GPIO_ALLWINNER_V3S_PIO_H

#include "qom/object.h"
#include "hw/sysbus.h"

#define TYPE_AW_V3S_PIO "allwinner-v3s-pio"
OBJECT_DECLARE_SIMPLE_TYPE(AwV3sPioState, AW_V3S_PIO)

#define AW_V3S_PIO_IOSIZE       0x400
#define AW_V3S_PIO_NUM_PORTS    7      /* PB..PH */
#define AW_V3S_PIO_PINS_PER_PORT 32

struct AwV3sPioState {
    /*< private >*/
    SysBusDevice parent_obj;
    /*< public >*/

    MemoryRegion iomem;
    uint32_t regs[AW_V3S_PIO_IOSIZE / 4];

    /* Per-pin input state driven by external virtual peripherals.
     * Bits here OR into the pin's DAT register on read. Kept separate
     * from `regs` so guest writes don't clobber externally-driven bits. */
    uint32_t ext_in[AW_V3S_PIO_NUM_PORTS];
};

#endif /* HW_GPIO_ALLWINNER_V3S_PIO_H */
