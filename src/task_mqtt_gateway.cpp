
#include "task_mqtt_gateway.h"

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <stdlib.h>
#include <string.h>

#include "global.h"
#include "task_fan.h"
#include "task_gesture.h"

// ========================================
// MQTT GATEWAY CONFIGURATION
// ========================================

// Thay bằng IPv4 của máy chạy Docker Gateway
const char *MQTT_SERVER = "192.168.45.124";

constexpr uint16_t MQTT_PORT = 1883;

// Tên thiết bị trên CoreIoT
const char *DEVICE_ID = "esp32_02";

// MQTT topics
String telemetryTopic =
    "yolouno/" + String(DEVICE_ID) + "/telemetry";

String statusTopic =
    "yolouno/" + String(DEVICE_ID) + "/status";

String commandTopic =
    "yolouno/" + String(DEVICE_ID) + "/command";

String responseTopicPrefix =
    "yolouno/" + String(DEVICE_ID) + "/response/";

// ========================================
// MQTT CLIENT
// ========================================

WiFiClient espClient;
PubSubClient mqttClient(espClient);

static uint32_t rpcRequestIdFromTopic(const char *topic)
{
    const char *lastSlash = strrchr(topic, '/');
    if (lastSlash == nullptr || lastSlash[1] == '\0')
        return 0;
    char *end = nullptr;
    const unsigned long requestId = strtoul(lastSlash + 1, &end, 10);
    if (*end != '\0' || requestId == 0 || requestId > UINT32_MAX)
        return 0;
    return static_cast<uint32_t>(requestId);
}

static void publishRpcResult(uint32_t requestId, bool success,
                             int requestedPercent, const char *error = nullptr)
{
    if (requestId == 0)
        return;
    StaticJsonDocument<128> response;
    response["success"] = success;
    if (success)
        response["fan_speed_percent"] = requestedPercent;
    else if (error != nullptr)
        response["error"] = error;
    char payload[128];
    serializeJson(response, payload, sizeof(payload));
    const String topic = responseTopicPrefix + String(requestId);
    mqttClient.publish(topic.c_str(), payload);
}

// ========================================
// HANDLE COMMAND FROM GATEWAY
// ========================================

void mqttCallback(char *topic, byte *payload,
                  unsigned int length)
{
    const uint32_t requestId = rpcRequestIdFromTopic(topic);
    Serial.print("[MQTT] Received topic: ");
    Serial.println(topic);

    char message[256];

    if (length >= sizeof(message))
    {
        Serial.println("[MQTT] Message too large!");
        publishRpcResult(requestId, false, 0, "message_too_large");
        return;
    }

    memcpy(message, payload, length);
    message[length] = '\0';

    Serial.print("[MQTT] Payload: ");
    Serial.println(message);

    StaticJsonDocument<256> doc;

    DeserializationError error =
        deserializeJson(doc, message);

    if (error)
    {
        Serial.println("[MQTT] JSON parse failed!");
        publishRpcResult(requestId, false, 0, "invalid_json");
        return;
    }

    const char *method = doc["method"] | "";

    if (strcmp(method, "setFanSpeed") == 0)
    {
        if (!doc["params"].is<int>())
        {
            Serial.println("[MQTT] setFanSpeed expects integer params from 0 to 100");
            publishRpcResult(requestId, false, 0, "params_must_be_integer");
            return;
        }

        const int requestedPercent = doc["params"].as<int>();
        if (requestedPercent < 0 || requestedPercent > 100)
        {
            Serial.println("[MQTT] Fan speed must be between 0 and 100");
            publishRpcResult(requestId, false, 0, "speed_out_of_range");
            return;
        }

        if (fan_set_speed_percent(static_cast<uint8_t>(requestedPercent), requestId))
        {
            Serial.printf("[MQTT] Fan speed command accepted: %d%%\n", requestedPercent);
        }
        else
        {
            Serial.println("[MQTT] Fan command rejected: fan queue is unavailable");
            publishRpcResult(requestId, false, 0, "fan_queue_full");
        }
    }
    else
    {
        Serial.print("[MQTT] Unknown method: ");
        Serial.println(method);
        publishRpcResult(requestId, false, 0, "unknown_method");
    }
}

// ========================================
// MQTT CONNECTION
// ========================================

bool mqttConnect()
{
    if (mqttClient.connected())
        return true;

    if (WiFi.status() != WL_CONNECTED)
        return false;

    String clientId = "YOLO-UNO-";
    clientId += WiFi.macAddress();

    Serial.println("[MQTT] Connecting to Gateway...");

    // Mosquitto hiện tại cho phép anonymous
    if (mqttClient.connect(clientId.c_str()))
    {
        Serial.println("[MQTT] Connected!");

        // Local dashboard uses /command; CoreIoT two-way RPC appends its request ID.
        mqttClient.subscribe(commandTopic.c_str(), 1);
        const String rpcCommandTopic = commandTopic + "/+";
        mqttClient.subscribe(rpcCommandTopic.c_str(), 1);

        Serial.print("[MQTT] Subscribed: ");
        Serial.println(commandTopic);

        // Publish trạng thái online
        mqttClient.publish(
            statusTopic.c_str(),
            "{\"online\":true}",
            true);

        return true;
    }

    Serial.print("[MQTT] Connection failed, state = ");
    Serial.println(mqttClient.state());

    return false;
}

// ========================================
// PUBLISH SENSOR DATA
// ========================================

void publishTelemetry()
{
    float temperature;
    float humidity;

    // Đọc các biến dùng chung an toàn
    portENTER_CRITICAL(&temperatureMux);
    temperature = glob_temperature;
    portEXIT_CRITICAL(&temperatureMux);

    portENTER_CRITICAL(&humidityMux);
    humidity = glob_humidity;
    portEXIT_CRITICAL(&humidityMux);

    StaticJsonDocument<256> doc;
    if (glob_temperature_valid && !glob_sensor_error)
    {
        doc["temperature"] = temperature;
        doc["humidity"] = humidity;
    }

    GestureTelemetry gestureTelemetry;
    gesture_get_telemetry(gestureTelemetry);
    doc["gesture"] = gestureTelemetry.gesture;
    doc["confidence"] = gestureTelemetry.confidence;
    doc["inference_ms"] = gestureTelemetry.inference_ms;
    doc["gesture_count"] = gestureTelemetry.gesture_count;
    doc["fan_speed_percent"] = fan_get_speed_percent();

    char payload[256];

    serializeJson(doc, payload, sizeof(payload));

    bool success = mqttClient.publish(
        telemetryTopic.c_str(),
        payload);

    if (success)
    {
        Serial.print("[MQTT] Published: ");
        Serial.println(payload);
    }
    else
    {
        Serial.println("[MQTT] Publish failed!");
    }
}

// ========================================
// FREERTOS TASK
// ========================================

void mqtt_gateway_task(void *pvParameters)
{
    mqttClient.setServer(MQTT_SERVER, MQTT_PORT);
    mqttClient.setCallback(mqttCallback);

    mqttClient.setBufferSize(512);
    mqttClient.setKeepAlive(30);

    unsigned long lastPublish = 0;
    unsigned long lastReconnect = 0;

    const unsigned long publishInterval = 2000;
    const unsigned long reconnectInterval = 5000;

    while (true)
    {
        // Chỉ kết nối khi ESP32 ở STA mode
        if (WiFi.status() != WL_CONNECTED)
        {
            if (mqttClient.connected())
                mqttClient.disconnect();

            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        // Reconnect MQTT nếu bị mất kết nối
        if (!mqttClient.connected())
        {
            if (millis() - lastReconnect >= reconnectInterval)
            {
                lastReconnect = millis();
                mqttConnect();
            }
        }
        else
        {
            mqttClient.loop();

            uint32_t requestId = 0;
            uint8_t appliedPercent = 0;
            while (fan_take_applied_command(requestId, appliedPercent))
            {
                publishRpcResult(requestId, true, appliedPercent);
            }

            if (millis() - lastPublish >= publishInterval)
            {
                lastPublish = millis();
                publishTelemetry();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
