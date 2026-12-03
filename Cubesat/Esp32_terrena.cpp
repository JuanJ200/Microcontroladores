#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <SPI.h>
#include <TFT_eSPI.h>

// Pines de periféricos de la Estación Terrena
#define LED_RX_PIN    25  // LED verde indicador de recepción (330 ohmios a GND)
#define BTN_DEPLOY    26  // Pulsador 'D' (Desplegar servo) conectado a GND
#define BTN_RETRACT   27  // Pulsador 'R' (Replegar servo) conectado a GND

// Dirección MAC Broadcast (compatibilidad directa con la Estación Espacial)
uint8_t spaceStationMAC[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Estructura exacta de telemetría (idéntica a la Estación Espacial)
typedef struct __attribute__((packed)) {
    uint32_t packet_id;
    float temp_c;
    uint32_t press_pa;
    float altitude_m;
    float battery_v;
    float accel_x;
    float accel_y;
    float accel_z;
    float gyro_x;
    float gyro_y;
    float gyro_z;
    float mag_x;
    float mag_y;
    float mag_z;
    uint8_t deploy_status; // 0 = Asegurado, 1 = Desplegado
} TelemetryPacket;

// Estructura de comando hacia la Estación Espacial
typedef struct __attribute__((packed)) {
    char command; // 'D' = Desplegar, 'R' = Replegar
} CommandPacket;

TFT_eSPI tft = TFT_eSPI();

TelemetryPacket rxData;
volatile bool newPacketAvailable = false;
unsigned long lastRxMillis = 0;

// Control no bloqueante del LED verde de recepción
unsigned long ledRxTimer = 0;
bool ledRxActive = false;

// Antirrebote para pulsadores
unsigned long lastBtnTime = 0;
const unsigned long DEBOUNCE_MS = 250;
String lastCommandSent = "NINGUNO";

// Colores personalizados para la interfaz
#define BG_COLOR      0x0841  // Azul oscuro espacial
#define CARD_COLOR    0x10A2  // Gris azulado oscuro
#define HEADER_COLOR  0x03EF  // Cian técnico
#define TEXT_DIM      0xBDF7  // Gris claro

// Callback de recepción ESP-NOW compatible con Arduino-ESP32 v2.x y v3.x
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void OnDataRecv(const esp_now_recv_info *recv_info, const uint8_t *incomingData, int len) {
#else
void OnDataRecv(const uint8_t *mac_addr, const uint8_t *incomingData, int len) {
#endif
    if (len == sizeof(TelemetryPacket)) {
        memcpy((void *)&rxData, incomingData, sizeof(TelemetryPacket));
        newPacketAvailable = true;
        lastRxMillis = millis();
    }
}

void drawStaticUI() {
    tft.fillScreen(BG_COLOR);

    // Barra superior de título
    tft.fillRect(0, 0, 480, 34, HEADER_COLOR);
    tft.setTextColor(TFT_BLACK, HEADER_COLOR);
    tft.setTextDatum(ML_DATUM);
    tft.drawString("ESTACION TERRENA CUBESAT - TELEMETRIA EN VIVO", 10, 17, 2);

    // Tarjeta 1: Ambiente y Energía (Izquierda Superior)
    tft.fillRoundRect(8, 42, 228, 125, 6, CARD_COLOR);
    tft.drawRoundRect(8, 42, 228, 125, 6, TFT_CYAN);
    tft.setTextColor(TFT_CYAN, CARD_COLOR);
    tft.drawString("AMBIENTE Y ENERGIA", 16, 54, 2);
    tft.setTextColor(TEXT_DIM, CARD_COLOR);
    tft.drawString("Temp:", 16, 78, 2);
    tft.drawString("Pres:", 16, 100, 2);
    tft.drawString("Alt :", 16, 122, 2);
    tft.drawString("Bat :", 16, 144, 2);

    // Tarjeta 2: Estado de Misión y Enlace (Derecha Superior)
    tft.fillRoundRect(244, 42, 228, 125, 6, CARD_COLOR);
    tft.drawRoundRect(244, 42, 228, 125, 6, TFT_GREEN);
    tft.setTextColor(TFT_GREEN, CARD_COLOR);
    tft.drawString("ESTADO Y ENLACE RF", 252, 54, 2);
    tft.setTextColor(TEXT_DIM, CARD_COLOR);
    tft.drawString("Paquete:", 252, 78, 2);
    tft.drawString("Servo  :", 252, 100, 2);
    tft.drawString("Ultimo :", 252, 122, 2);
    tft.drawString("Enlace :", 252, 144, 2);

    // Tarjeta 3: Unidad Inercial IMU y Magnetómetro (Inferior Ancho Completo)
    tft.fillRoundRect(8, 175, 464, 115, 6, CARD_COLOR);
    tft.drawRoundRect(8, 175, 464, 115, 6, TFT_YELLOW);
    tft.setTextColor(TFT_YELLOW, CARD_COLOR);
    tft.drawString("ORIENTACION Y DINAMICA (MPU-6050 / QMC5883L)", 16, 187, 2);

    tft.setTextColor(TEXT_DIM, CARD_COLOR);
    tft.drawString("Acel (m/s2):", 16, 214, 2);
    tft.drawString("Giro (deg/s):", 16, 240, 2);
    tft.drawString("Mag  (mG)  :", 16, 266, 2);

    // Barra inferior de ayuda de controles
    tft.fillRect(0, 296, 480, 24, 0x18E3);
    tft.setTextColor(TFT_WHITE, 0x18E3);
    tft.drawString("[BTN D26] Desplegar (D)   |   [BTN D27] Replegar (R)", 14, 308, 2);
}

void updateTelemetryUI() {
    char buf[48];
    tft.setTextDatum(ML_DATUM);

    // --- Actualizar Ambiente y Energía ---
    tft.setTextColor(TFT_WHITE, CARD_COLOR);
    tft.setTextPadding(145);

    snprintf(buf, sizeof(buf), "%.2f C", rxData.temp_c);
    tft.drawString(buf, 75, 78, 2);

    snprintf(buf, sizeof(buf), "%lu Pa", (unsigned long)rxData.press_pa);
    tft.drawString(buf, 75, 100, 2);

    snprintf(buf, sizeof(buf), "%.2f m", rxData.altitude_m);
    tft.drawString(buf, 75, 122, 2);

    // Alerta visual en rojo si la batería baja de 3.10 V
    tft.setTextColor(rxData.battery_v < 3.10f ? TFT_RED : TFT_GREENYELLOW, CARD_COLOR);
    snprintf(buf, sizeof(buf), "%.2f V", rxData.battery_v);
    tft.drawString(buf, 75, 144, 2);

    // --- Actualizar Estado y Enlace ---
    tft.setTextColor(TFT_WHITE, CARD_COLOR);
    tft.setTextPadding(135);

    snprintf(buf, sizeof(buf), "#%lu", (unsigned long)rxData.packet_id);
    tft.drawString(buf, 328, 78, 2);

    if (rxData.deploy_status == 1) {
        tft.setTextColor(TFT_GREEN, CARD_COLOR);
        tft.drawString("DESPLEGADO", 328, 100, 2);
    } else {
        tft.setTextColor(TFT_ORANGE, CARD_COLOR);
        tft.drawString("ASEGURADO", 328, 100, 2);
    }

    tft.setTextColor(TFT_CYAN, CARD_COLOR);
    tft.drawString(lastCommandSent.c_str(), 328, 122, 2);

    // --- Actualizar IMU y Magnetómetro ---
    tft.setTextColor(TFT_WHITE, CARD_COLOR);
    tft.setTextPadding(330);

    snprintf(buf, sizeof(buf), "X:%6.2f  Y:%6.2f  Z:%6.2f", rxData.accel_x, rxData.accel_y, rxData.accel_z);
    tft.drawString(buf, 128, 214, 2);

    snprintf(buf, sizeof(buf), "X:%6.1f  Y:%6.1f  Z:%6.1f", rxData.gyro_x, rxData.gyro_y, rxData.gyro_z);
    tft.drawString(buf, 128, 240, 2);

    snprintf(buf, sizeof(buf), "X:%6.0f  Y:%6.0f  Z:%6.0f", rxData.mag_x, rxData.mag_y, rxData.mag_z);
    tft.drawString(buf, 128, 266, 2);

    tft.setTextPadding(0);
}

void updateLinkStatus() {
    tft.setTextDatum(ML_DATUM);
    tft.setTextPadding(135);
    if (lastRxMillis > 0 && (millis() - lastRxMillis) < 3000) {
        tft.setTextColor(TFT_GREEN, CARD_COLOR);
        tft.drawString("ACTIVO (OK)", 328, 144, 2);
    } else {
        tft.setTextColor(TFT_RED, CARD_COLOR);
        tft.drawString("ESPERANDO...", 328, 144, 2);
    }
    tft.setTextPadding(0);
}

void sendCommandToCubeSat(char cmdChar) {
    CommandPacket cmd;
    cmd.command = cmdChar;
    esp_err_t res = esp_now_send(spaceStationMAC, (uint8_t *)&cmd, sizeof(cmd));

    if (res == ESP_OK) {
        lastCommandSent = (cmdChar == 'D') ? "DESPLEGAR (D)" : "REPLEGAR (R)";
        Serial.printf(">> Comando enviado al CubeSat: %c\n", cmdChar);
        updateTelemetryUI();
    } else {
        Serial.println("!! Error enviando comando por ESP-NOW");
    }
}

void setup() {
    Serial.begin(115200);

    pinMode(LED_RX_PIN, OUTPUT);
    digitalWrite(LED_RX_PIN, LOW);

    pinMode(BTN_DEPLOY, INPUT_PULLUP);
    pinMode(BTN_RETRACT, INPUT_PULLUP);

    // Inicializar pantalla 3.5" TFT SPI en orientación horizontal (480x320)
    tft.init();
    tft.setRotation(1);
    drawStaticUI();
    updateLinkStatus();

    // Configurar WiFi en modo estación para ESP-NOW
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();

    Serial.print("MAC de esta ESP32 (Estacion Terrena): ");
    Serial.println(WiFi.macAddress());

    if (esp_now_init() != ESP_OK) {
        Serial.println("Error iniciando ESP-NOW");
        return;
    }

    esp_now_register_recv_cb(OnDataRecv);

    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, spaceStationMAC, 6);
    peerInfo.channel = 0;
    peerInfo.encrypt = false;

    if (esp_now_add_peer(&peerInfo) != ESP_OK) {
        Serial.println("Error registrando peer ESP-NOW");
    }
}

void loop() {
    // 1. Procesar paquete recibido desde el CubeSat
    if (newPacketAvailable) {
        newPacketAvailable = false;

        // Encender LED verde de recepción
        digitalWrite(LED_RX_PIN, HIGH);
        ledRxTimer = millis();
        ledRxActive = true;

        updateTelemetryUI();

        Serial.printf("[RX #%lu] T:%.2fC | P:%luPa | Alt:%.2fm | Bat:%.2fV | Dep:%u\n",
                      (unsigned long)rxData.packet_id, rxData.temp_c, (unsigned long)rxData.press_pa,
                      rxData.altitude_m, rxData.battery_v, rxData.deploy_status);
    }

    // 2. Apagar LED verde después de 60 ms sin bloquear
    if (ledRxActive && (millis() - ledRxTimer >= 60)) {
        digitalWrite(LED_RX_PIN, LOW);
        ledRxActive = false;
    }

    // 3. Lectura de pulsadores físicos (lógica activa en LOW por INPUT_PULLUP)
    if (millis() - lastBtnTime > DEBOUNCE_MS) {
        if (digitalRead(BTN_DEPLOY) == LOW) {
            lastBtnTime = millis();
            sendCommandToCubeSat('D');
        } else if (digitalRead(BTN_RETRACT) == LOW) {
            lastBtnTime = millis();
            sendCommandToCubeSat('R');
        }
    }

    // 4. Opción extra: enviar 'D' o 'R' desde el Monitor Serial de VS Code
    if (Serial.available()) {
        char c = (char)Serial.read();
        if (c == 'D' || c == 'd') sendCommandToCubeSat('D');
        if (c == 'R' || c == 'r') sendCommandToCubeSat('R');
    }

    // 5. Actualizar estado de enlace cada 500 ms
    static unsigned long lastStatusCheck = 0;
    if (millis() - lastStatusCheck >= 500) {
        lastStatusCheck = millis();
        updateLinkStatus();
    }
}   