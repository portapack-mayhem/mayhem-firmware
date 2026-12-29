/*
 * Copyright (C) 2026 PortaPack Mayhem Contributors
 * Based on ChibiOS/RT LPC43xx M4 vector table.
 *
 * Reserved ARM Cortex-M4 vector slots 0x1C..0x28 carry the standalone baseband
 * ABI metadata so the M0 loader can validate the binary and pass the control
 * bridge pointer before releasing M4 reset:
 *   0x1C: STANDALONE_BASEBAND_MAGIC (0x50504242, "PPBB")
 *   0x20: Patched at load time with standalone_baseband_bridge_t*
 *   0x24: Required M4 RAM size (__ram_size__ from linker script)
 *   0x28: STANDALONE_BASEBAND_ABI_VERSION (1)
 */

#include "ch.h"
#include <stdint.h>

typedef void (*irq_vector_t)(void);

typedef struct {
    uint32_t* init_stack;
    irq_vector_t reset_vector;
    irq_vector_t nmi_vector;
    irq_vector_t hardfault_vector;
    irq_vector_t memmanage_vector;
    irq_vector_t busfault_vector;
    irq_vector_t usagefault_vector;
    uint32_t standalone_magic;
    uint32_t standalone_bridge_ptr;
    const void* standalone_ram_size;
    uint32_t standalone_abi_version;
    irq_vector_t svcall_vector;
    irq_vector_t debugmonitor_vector;
    irq_vector_t vector34;
    irq_vector_t pendsv_vector;
    irq_vector_t systick_vector;
    irq_vector_t vectors[53];
} standalone_vectors_t;

extern uint32_t __main_stack_end__;
extern char __ram_size__[];

extern void ResetHandler(void);
extern void NMIVector(void);
extern void HardFaultVector(void);
extern void MemManageVector(void);
extern void BusFaultVector(void);
extern void UsageFaultVector(void);
extern void SVCallVector(void);
extern void DebugMonitorVector(void);
extern void Vector34(void);
extern void PendSVVector(void);
extern void SysTickVector(void);
extern void Vector40(void);
extern void Vector44(void);
extern void Vector48(void);
extern void Vector4C(void);
extern void Vector50(void);
extern void Vector54(void);
extern void Vector58(void);
extern void Vector5C(void);
extern void Vector60(void);
extern void Vector64(void);
extern void Vector68(void);
extern void Vector6C(void);
extern void Vector70(void);
extern void Vector74(void);
extern void Vector78(void);
extern void Vector7C(void);
extern void Vector80(void);
extern void Vector84(void);
extern void Vector88(void);
extern void Vector8C(void);
extern void Vector90(void);
extern void Vector94(void);
extern void Vector98(void);
extern void Vector9C(void);
extern void VectorA0(void);
extern void VectorA4(void);
extern void VectorA8(void);
extern void VectorAC(void);
extern void VectorB0(void);
extern void VectorB4(void);
extern void VectorB8(void);
extern void VectorBC(void);
extern void VectorC0(void);
extern void VectorC4(void);
extern void VectorC8(void);
extern void VectorCC(void);
extern void VectorD0(void);
extern void VectorD4(void);
extern void VectorD8(void);
extern void VectorDC(void);
extern void VectorE0(void);
extern void VectorE4(void);
extern void VectorE8(void);
extern void VectorEC(void);
extern void VectorF0(void);
extern void VectorF4(void);
extern void VectorF8(void);
extern void VectorFC(void);
extern void Vector100(void);
extern void Vector104(void);
extern void Vector108(void);
extern void Vector10C(void);
extern void Vector110(void);

__attribute__((section("vectors"), used))
const standalone_vectors_t _vectors = {
    &__main_stack_end__,
    ResetHandler,
    NMIVector,
    HardFaultVector,
    MemManageVector,
    BusFaultVector,
    UsageFaultVector,
    0x50504242U,  // STANDALONE_BASEBAND_MAGIC ("PPBB")
    0U,           // Patched with standalone_baseband_bridge_t* by M0 loader
    __ram_size__, // Required M4 RAM window in Local SRAM Bank 1
    1U,           // STANDALONE_BASEBAND_ABI_VERSION
    SVCallVector,
    DebugMonitorVector,
    Vector34,
    PendSVVector,
    SysTickVector,
    {
        Vector40,  Vector44,  Vector48,  Vector4C,
        Vector50,  Vector54,  Vector58,  Vector5C,
        Vector60,  Vector64,  Vector68,  Vector6C,
        Vector70,  Vector74,  Vector78,  Vector7C,
        Vector80,  Vector84,  Vector88,  Vector8C,
        Vector90,  Vector94,  Vector98,  Vector9C,
        VectorA0,  VectorA4,  VectorA8,  VectorAC,
        VectorB0,  VectorB4,  VectorB8,  VectorBC,
        VectorC0,  VectorC4,  VectorC8,  VectorCC,
        VectorD0,  VectorD4,  VectorD8,  VectorDC,
        VectorE0,  VectorE4,  VectorE8,  VectorEC,
        VectorF0,  VectorF4,  VectorF8,  VectorFC,
        Vector100, Vector104, Vector108, Vector10C,
        Vector110,
    },
};

__attribute__((naked))
void _unhandled_exception(void) {
#if CH_DBG_ENABLED
    chDbgPanic("Unhandled");
#else
    while (TRUE) {
    }
#endif
}

void NMIVector(void) __attribute__((weak, alias("_unhandled_exception")));
void HardFaultVector(void) __attribute__((weak, alias("_unhandled_exception")));
void MemManageVector(void) __attribute__((weak, alias("_unhandled_exception")));
void BusFaultVector(void) __attribute__((weak, alias("_unhandled_exception")));
void UsageFaultVector(void) __attribute__((weak, alias("_unhandled_exception")));
void SVCallVector(void) __attribute__((weak, alias("_unhandled_exception")));
void DebugMonitorVector(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector34(void) __attribute__((weak, alias("_unhandled_exception")));
void PendSVVector(void) __attribute__((weak, alias("_unhandled_exception")));
void SysTickVector(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector40(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector44(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector48(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector4C(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector50(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector54(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector58(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector5C(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector60(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector64(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector68(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector6C(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector70(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector74(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector78(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector7C(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector80(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector84(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector88(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector8C(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector90(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector94(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector98(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector9C(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorA0(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorA4(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorA8(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorAC(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorB0(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorB4(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorB8(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorBC(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorC0(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorC4(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorC8(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorCC(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorD0(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorD4(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorD8(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorDC(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorE0(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorE4(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorE8(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorEC(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorF0(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorF4(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorF8(void) __attribute__((weak, alias("_unhandled_exception")));
void VectorFC(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector100(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector104(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector108(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector10C(void) __attribute__((weak, alias("_unhandled_exception")));
void Vector110(void) __attribute__((weak, alias("_unhandled_exception")));
