/* rtos.h: the firmware's CMSIS-RTOS2 veneers that the resident workers use to start their own thread (Sets timer: sets_timer.c,
   Map alerts: map_app.c). Each veneer is 16 bytes in the main image that jump to ROM; rt_supported checks both before any use.
   Firmware-only (needs ui.h). */
#ifndef FIT3_RTOS_H
#define FIT3_RTOS_H
#define RT_OS_NEW 0x2c2bde08u              /* osThreadNew(func, arg, attr) */
#define RT_OS_DELAY 0x2c2be068u            /* osDelay(units): the unit is firmware dependent, callers calibrate it from lv_tick_get */
static int rt_veneer(u32 a, u32 rom) {
    const volatile u32 *p=(const volatile u32 *)a;
    return p[0]==0x4802b401u && p[1]==0xbc014684u && p[2]==0xbf004760u && p[3]==rom;
}
static int rt_supported(void) { return rt_veneer(RT_OS_NEW,0x002d3931u) && rt_veneer(RT_OS_DELAY,0x002d3cc1u); }
#endif
