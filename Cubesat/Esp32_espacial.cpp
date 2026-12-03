#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <math.h>

// Pines UART2 conectados al PIC16F887
#define PIC_RX_PIN 16  // Conectado al Pin 25 (RC6/TX) del PIC
#define PIC_TX_PIN 17  // Conectado al Pin 26 (RC7/RX) del PIC

// LED amarillo indicador de transmisión de datos (con resistencia de 330 ohmios a GND)
#define LED_TX_PIN 25

// Calibración de misión: Popayán, Cauca (m s. n. m.) y compensación térmica BME280
const float POPAYAN_REF_ALT_M   = 1760.0f;
const float TEMP_CALIB_OFFSET_C = -2.0f;

// Dirección MAC Broadcast (envía directo a la Estación Terrena sin emparejamiento manual)
uint8_t groundStationMAC[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Estructura exacta de telemetría (compartida con la Estación Terrena)
typedef struct __attribute__((packed)) {
    uint32_t packet_id;
    float temp_c;        // °C (Resolución 0.01 °C)
    uint32_t press_pa;   // Pa (Resolución 1 Pa)
    float altitude_m;    // m  (Resolución 0.01 m)
    float battery_v;     // V  (Resolución 0.01 V)
    float accel_x;       // m/s² (Resolución 0.001 m/s²)
    float accel_y;
    float accel_z;
    float gyro_x;        // °/s (Resolución 0.1 °/s)
    float gyro_y;
    float gyro_z;
    float mag_x;         // mG (Resolución 1 mG)
    float mag_y;
    float mag_z;
    uint8_t deploy_status; // 0 = Asegurado, 1 = Desplegado
} TelemetryPacket;

// Estructura de comando recibido desde la Estación Terrena
typedef struct __attribute__((packed)) {
    char command;        // 'D' = Desplegar servo, 'R' = Replegar servo
} CommandPacket;

TelemetryPacket telemetry;
float p_sea_level_pa = 0.0f;     // Presión equivalente al nivel del mar calibrada con Popayán
float temp_filtered  = 0.0f;
float alt_filtered   = 0.0f;
bool filters_initialized = false;

uint32_t packet_counter = 0;
String uart_line = "";

// Control no bloqueante del pulso del LED amarillo de transmisión
unsigned long led_tx_timer = 0;
bool led_tx_active = false;

// Callback cuando se envía telemetría por ESP-NOW (Arduino-ESP32 v3.x)
void OnDataSent(const wifi_tx_info_t *tx_info, esp_now_send_status_t status) {
    // Opcional: descomentar para depurar entregas RF
    // Serial.println(status == ESP_NOW_SEND_SUCCESS ? "ESP-NOW OK" : "ESP-NOW Fallo");
}

// Callback cuando llega un comando desde la Estación Terrena por ESP-NOW (Arduino-ESP32 v3.x)
void OnDataRecv(const esp_now_recv_info *recv_info, const uint8_t *incomingData, int len) {
    if (len == sizeof(CommandPacket)) {
        CommandPacket cmd;
        memcpy(&cmd, incomingData, sizeof(cmd));
        if (cmd.command == 'D' || cmd.command == 'R') {
            Serial2.write(cmd.command); // Reenvía el comando al PIC16F887
            Serial.printf(">> Comando recibido de Tierra y enviado al PIC: %c\n", cmd.command);
        }
    }
}

void setup() {
    Serial.begin(115200);
    Serial2.begin(38400, SERIAL_8N1, PIC_RX_PIN, PIC_TX_PIN);

    // Configurar LED amarillo de transmisión
    pinMode(LED_TX_PIN, OUTPUT);
    digitalWrite(LED_TX_PIN, LOW);

    WiFi.mode(WIFI_STA);
    WiFi.disconnect();

    Serial.print("MAC de esta ESP32 (Estacion Espacial): ");
    Serial.println(WiFi.macAddress());

    if (esp_now_init() != ESP_OK) {
        Serial.println("Error iniciando ESP-NOW");
        return;
    }

    esp_now_register_send_cb(OnDataSent);
    esp_now_register_recv_cb(OnDataRecv);

    // Registrar Estación Terrena como peer ESP-NOW
    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, groundStationMAC, 6);
    peerInfo.channel = 0;
    peerInfo.encrypt = false;

    if (esp_now_add_peer(&peerInfo) != ESP_OK) {
        Serial.println("Error registrando peer ESP-NOW");
    }
}

void processAndSendTelemetry(const String &line) {
    long temp_c100;
    unsigned long press_pa;
    unsigned int adc_bat, dep_stat;
    int ax, ay, az, gx, gy, gz, mx, my, mz;

    // Validar que la trama comience con '$' y contenga los 13 campos completos
    if (!line.startsWith("$")) return;

    int parsed = sscanf(line.c_str() + 1, "%ld,%lu,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u",
                        &temp_c100, &press_pa, &adc_bat,
                        &ax, &ay, &az, &gx, &gy, &gz, &mx, &my, &mz, &dep_stat);

    if (parsed == 13 && press_pa > 0) {
        // Calibrar presión equivalente al nivel del mar usando Popayán (1760.0 m) como base
        if (p_sea_level_pa == 0.0f) {
            p_sea_level_pa = (float)press_pa / powf(1.0f - (POPAYAN_REF_ALT_M / 44330.0f), 5.255f);
        }

        float raw_temp = (temp_c100 / 100.0f) + TEMP_CALIB_OFFSET_C;
        float raw_alt  = 44330.0f * (1.0f - powf((float)press_pa / p_sea_level_pa, 0.1903f));

        // Suavizado exponencial (EMA) para estabilizar temperatura y altitud
        if (!filters_initialized) {
            temp_filtered = raw_temp;
            alt_filtered  = raw_alt;
            filters_initialized = true;
        } else {
            temp_filtered = (0.15f * raw_temp) + (0.85f * temp_filtered);
            alt_filtered  = (0.25f * raw_alt)  + (0.75f * alt_filtered);
        }

        telemetry.packet_id  = ++packet_counter;
        telemetry.temp_c     = temp_filtered;
        telemetry.press_pa   = (uint32_t)press_pa;
        telemetry.altitude_m = alt_filtered;
        telemetry.battery_v  = (adc_bat * 3.30f) / 1023.0f;

        // MPU-6050: ±2g (16384 LSB/g) y ±250°/s (131 LSB/°/s)
        telemetry.accel_x = (ax * 9.80665f) / 16384.0f;
        telemetry.accel_y = (ay * 9.80665f) / 16384.0f;
        telemetry.accel_z = (az * 9.80665f) / 16384.0f;
        telemetry.gyro_x  = gx / 131.0f;
        telemetry.gyro_y  = gy / 131.0f;
        telemetry.gyro_z  = gz / 131.0f;

        // GY-271 (QMC5883L): ±2G (12 LSB/mG)
        telemetry.mag_x = mx / 12.0f;
        telemetry.mag_y = my / 12.0f;
        telemetry.mag_z = mz / 12.0f;

        telemetry.deploy_status = (uint8_t)dep_stat;

        // Transmitir paquete por ESP-NOW a la Estación Terrena
        esp_err_t result = esp_now_send(groundStationMAC, (uint8_t *)&telemetry, sizeof(telemetry));
        if (result == ESP_OK) {
            digitalWrite(LED_TX_PIN, HIGH);
            led_tx_timer = millis();
            led_tx_active = true;
        }

        // Monitor serial para verificación en banco
        Serial.printf("[#%lu] T:%.2fC | P:%luPa | Alt:%.2fm | Bat:%.2fV | Dep:%u\n",
                      telemetry.packet_id, telemetry.temp_c, telemetry.press_pa,
                      telemetry.altitude_m, telemetry.battery_v, telemetry.deploy_status);
    }
}

void loop() {
    // Leer caracteres provenientes del PIC16F887 por UART2
    while (Serial2.available()) {
        char c = (char)Serial2.read();
        if (c == '\n') {
            uart_line.trim();
            processAndSendTelemetry(uart_line);
            uart_line = "";
        } else {
            uart_line += c;
            if (uart_line.length() > 120) uart_line = ""; // Protección contra ruido
        }
    }

    // Apagar el LED amarillo de transmisión después de 60 ms sin bloquear el loop
    if (led_tx_active && (millis() - led_tx_timer >= 60)) {
        digitalWrite(LED_TX_PIN, LOW);
        led_tx_active = false;
    }

    // Prueba local opcional: escribir 'D' o 'R' en el monitor serial de VS Code
    if (Serial.available()) {
        char test_cmd = (char)Serial.read();
        if (test_cmd == 'D' || test_cmd == 'R') {
            Serial2.write(test_cmd);
        }
    }
}