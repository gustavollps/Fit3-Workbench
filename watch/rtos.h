/* rtos.h: the firmware's CMSIS-RTOS2 veneers that the resident workers use to start their own thread (Sets timer: sets_timer.c,
   Map alerts: map_app.c, Music: music_app.c). Each veneer is 16 bytes in the main image that jump to ROM; rt_supported checks both before any use.
   Firmware-only (needs ui.h). */
#ifndef FIT3_RTOS_H
#define FIT3_RTOS_H
#define RT_OS_NEW 0x2c2bde08u              /* osThreadNew(func, arg, attr) */
#define RT_OS_DELAY 0x2c2be068u            /* osDelay(units): the unit is firmware dependent, callers calibrate it from lv_tick_get */
static inline int rt_veneer(u32 a, u32 rom) {
    const volatile u32 *p=(const volatile u32 *)a;
    return p[0]==0x4802b401u && p[1]==0xbc014684u && p[2]==0xbf004760u && p[3]==rom;
}
static inline int rt_supported(void) { return rt_veneer(RT_OS_NEW,0x002d3931u) && rt_veneer(RT_OS_DELAY,0x002d3cc1u); }
/* Binary semaphores (AZA3 stock callers: 2c26a1b8 creates (1,0), 2c099b98 acquires with a finite timeout, 2c099c70 releases). A resident worker parks
   on one with RT_WAIT_FOREVER (CMSIS osWaitForever) and its app gives it after publishing a change (docs/resident-services.md "Park the workers"). */
#define RT_SEM_NEW 0x2c2bd588u             /* osSemaphoreNew(max, initial, attr) */
#define RT_SEM_TAKE 0x2c2bd648u            /* osSemaphoreAcquire(sem, timeout): 0 taken, -2 timeout */
#define RT_SEM_GIVE 0x2c2bd848u            /* osSemaphoreRelease(sem) */
#define RT_WAIT_FOREVER 0xffffffffu
static inline int rt_sem_supported(void) { return rt_veneer(RT_SEM_NEW,0x002d41a9u) && rt_veneer(RT_SEM_TAKE,0x002d4235u) && rt_veneer(RT_SEM_GIVE,0x002d42c5u); }
#endif
