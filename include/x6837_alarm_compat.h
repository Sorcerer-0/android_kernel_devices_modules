/* SPDX-License-Identifier: GPL-2.0 */
#ifndef X6837_ALARM_COMPAT_H
#define X6837_ALARM_COMPAT_H
#include <linux/alarmtimer.h>
static inline void x6837_alarm_start(struct alarm *alarm, ktime_t expires)
{
	alarm_start_timer(alarm, expires, false);
}
static inline void x6837_alarm_start_relative(struct alarm *alarm, ktime_t expires)
{
	alarm_start_timer(alarm, expires, true);
}
#define alarm_start x6837_alarm_start
#define alarm_start_relative x6837_alarm_start_relative
#endif
