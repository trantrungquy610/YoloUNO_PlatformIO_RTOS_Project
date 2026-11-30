#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "task_fan.h"

#define FAN_PIN 6

static QueueHandle_t fanCommandQueue = nullptr;
static QueueHandle_t fanAppliedQueue = nullptr;
static volatile uint8_t fanSpeedPercent = 0;

struct FanCommand
{
    uint8_t percent;
    uint32_t requestId;
};

struct FanAppliedCommand
{
    uint8_t percent;
    uint32_t requestId;
};

bool fan_control_init()
{
    if (fanCommandQueue != nullptr && fanAppliedQueue != nullptr)
        return true;

    fanCommandQueue = xQueueCreate(8, sizeof(FanCommand));
    fanAppliedQueue = xQueueCreate(8, sizeof(FanAppliedCommand));
    if (fanCommandQueue == nullptr || fanAppliedQueue == nullptr)
    {
        Serial.println("[FAN] Cannot create command queue");
        return false;
    }

    return true;
}

bool fan_set_speed_percent(uint8_t percent, uint32_t requestId)
{
    if (fanCommandQueue == nullptr)
        return false;

    if (percent > 100)
        percent = 100;

    const FanCommand command = {percent, requestId};
    if (xQueueSend(fanCommandQueue, &command, 0) != pdPASS)
        return false;

    return true;
}

uint8_t fan_get_speed_percent()
{
    return fanSpeedPercent;
}

bool fan_take_applied_command(uint32_t &requestId, uint8_t &percent)
{
    if (fanAppliedQueue == nullptr)
        return false;
    FanAppliedCommand applied;
    if (xQueueReceive(fanAppliedQueue, &applied, 0) != pdPASS)
        return false;
    requestId = applied.requestId;
    percent = applied.percent;
    return true;
}

void task_fan_control(void *pvParameters)
{
    (void)pvParameters;
    pinMode(FAN_PIN, OUTPUT);
    analogWrite(FAN_PIN, 0);

    Serial.println("[FAN] Remote fan control ready (initially OFF)");

    while (true)
    {
        FanCommand command{};
        if (xQueueReceive(fanCommandQueue, &command, portMAX_DELAY) == pdPASS)
        {
            const uint8_t requestedPercent = command.percent;
            const uint8_t pwmValue = (requestedPercent * 255U + 50U) / 100U;
            analogWrite(FAN_PIN, pwmValue);
            fanSpeedPercent = requestedPercent;
            Serial.printf("[FAN] Speed %u%% (PWM %u/255)\n",
                          requestedPercent, pwmValue);
            if (command.requestId != 0)
            {
                const FanAppliedCommand applied = {requestedPercent, command.requestId};
                (void)xQueueSend(fanAppliedQueue, &applied, 0);
            }
        }
    }
}
