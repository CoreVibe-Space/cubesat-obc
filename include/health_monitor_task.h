// Health Monitor Task - monitors system health
#ifndef HEALTH_MONITOR_TASK_H
#define HEALTH_MONITOR_TASK_H

void vHealthMonitorTask(void *pvParameters);
void vHealthMonitorTask_Step(void);

/**
 * @brief Force FM_SAFE from task context and log LOG_EVT_SAFE_ENTRY once.
 *
 * Calls fmm_force_safe(); if the mode was not already FM_SAFE, emits the
 * Class-A LOG_EVT_SAFE_ENTRY event (log_event is task-context only).
 */
void vHealthMonitorTask_ForceSafe(void);

#endif  // HEALTH_MONITOR_TASK_H
