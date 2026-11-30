#ifndef TASK_FAN_H
#define TASK_FAN_H

#include <stdint.h>

void task_fan_control(void *pvParameters);
bool fan_control_init();
bool fan_set_speed_percent(uint8_t percent, uint32_t requestId = 0);
uint8_t fan_get_speed_percent();
bool fan_take_applied_command(uint32_t &requestId, uint8_t &percent);

#endif
