//autores: Juan Jose Yacumal - Juan Carlos Ruales
#include <xc.h>
#include <stdint.h>
#include <stdio.h>

#define _XTAL_FREQ 8000000

// ============================================================
// 1. CONFIGURACION DEL BUZZER
// ============================================================

// 0 = Buzzer activo en nivel alto
// 1 = Buzzer activo en nivel bajo

#define BUZZER_ACTIVE_LOW 0

#if BUZZER_ACTIVE_LOW
    #define BUZZER_ON  0x00
    #define BUZZER_OFF 0x01
#else
    #define BUZZER_ON  0x01
    #define BUZZER_OFF 0x00
#endif

// ============================================================
// 2. CONFIGURACION DEL PIC16F887
// ============================================================

#pragma config FOSC = INTRC_NOCLKOUT
#pragma config WDTE = OFF
#pragma config PWRTE = ON
#pragma config MCLRE = ON
#pragma config CP = OFF, CPD = OFF
#pragma config BOREN = ON
#pragma config BOR4V = BOR21V
#pragma config IESO = OFF, FCMEN = OFF
#pragma config LVP = OFF

// ============================================================
// 3. DIRECCIONES I2C DE LOS SENSORES
// ============================================================

#define BME280_ADDR   0x76
#define MPU6050_ADDR  0x68
#define QMC5883L_ADDR 0x0D

// ============================================================
// 4. VARIABLES GLOBALES
// ============================================================

volatile uint8_t cmd_flag = 0;
uint8_t deploy_status = 0;

// Coeficientes de calibracion del BME280

uint16_t dig_T1, dig_P1;

int16_t dig_T2, dig_T3;
int16_t dig_P2, dig_P3, dig_P4, dig_P5;
int16_t dig_P6, dig_P7, dig_P8, dig_P9;

int32_t t_fine;

// ============================================================
// 5. INTERRUPCION UART RX
// ============================================================

void __interrupt() ISR(void) {

    if (PIR1bits.RCIF) {

        if (RCSTAbits.OERR) {
            RCSTAbits.CREN = 0;
            RCSTAbits.CREN = 1;
        }

        char rx = RCREG;

        if (rx == 'D' || rx == 'R') {
            cmd_flag = rx;
        }
    }
}

// ============================================================
// 6. FUNCIONES DE COMUNICACION I2C
// ============================================================

void I2C_Wait(void) {

    uint16_t timeout = 1500;

    while (((SSPCON2 & 0x1F) ||
            (SSPSTAT & 0x04)) && --timeout);
}

void I2C_Start(void) {

    I2C_Wait();
    SSPCON2bits.SEN = 1;
}

void I2C_RepStart(void) {

    I2C_Wait();
    SSPCON2bits.RSEN = 1;
}

void I2C_Stop(void) {

    I2C_Wait();
    SSPCON2bits.PEN = 1;
}

void I2C_Write(uint8_t data) {

    I2C_Wait();
    SSPBUF = data;
}

uint8_t I2C_Read(uint8_t ack) {

    uint8_t data;

    I2C_Wait();
    SSPCON2bits.RCEN = 1;

    I2C_Wait();
    data = SSPBUF;

    I2C_Wait();
    SSPCON2bits.ACKDT = (ack) ? 0 : 1;
    SSPCON2bits.ACKEN = 1;

    return data;
}

void I2C_WriteReg(uint8_t addr,
                  uint8_t reg,
                  uint8_t val) {

    I2C_Start();
    I2C_Write((uint8_t)(addr << 1));
    I2C_Write(reg);
    I2C_Write(val);
    I2C_Stop();
}

void I2C_ReadMulti(uint8_t addr,
                   uint8_t reg,
                   uint8_t *buf,
                   uint8_t len) {

    I2C_Start();
    I2C_Write((uint8_t)(addr << 1));
    I2C_Write(reg);

    I2C_RepStart();
    I2C_Write((uint8_t)((addr << 1) | 1));

    for (uint8_t i = 0; i < len; i++) {

        buf[i] = I2C_Read(i < (len - 1));
    }

    I2C_Stop();
}

// ============================================================
// 7. CONTROL DEL BUZZER - REQUISITO C7
// ============================================================

void Buzzer_Startup(void) {

    // Encender buzzer conectado a RD0
    PORTD = BUZZER_ON;

    // Mantener encendido durante 1 segundo
    __delay_ms(1000);

    // Apagar buzzer completamente
    PORTD = BUZZER_OFF;
}

// ============================================================
// 8. INICIALIZACION DEL SISTEMA
// ============================================================

void System_Init(void) {

    // Oscilador interno a 8 MHz
    OSCCON = 0x70;

    while (!OSCCONbits.HTS);

    // Configuracion analogica y digital
    ANSEL = 0x01;
    ANSELH = 0x00;

    // RA0 como entrada analogica
    TRISA = 0x01;


    // RD0 = Buzzer, pin 19
    // RD1 = Servomotor, pin 20

    PORTD = BUZZER_OFF;
    TRISD = 0x00;

    // Activar buzzer una sola vez al arrancar
    Buzzer_Startup();

    // Garantizar que permanezca apagado
    PORTD = BUZZER_OFF;

    // --------------------------------------------------------
    // Configuracion ADC
    // --------------------------------------------------------

    ADCON1 = 0x80;
    ADCON0 = 0x81;

    // --------------------------------------------------------
    // Configuracion I2C a 100 kHz
    // --------------------------------------------------------

    TRISCbits.TRISC3 = 1;
    TRISCbits.TRISC4 = 1;

    SSPCON = 0x28;
    SSPSTAT = 0x80;
    SSPADD = 19;

    // --------------------------------------------------------
    // Configuracion UART a 38400 bps
    // --------------------------------------------------------

    TRISCbits.TRISC6 = 0;
    TRISCbits.TRISC7 = 1;

    TXSTAbits.BRGH = 1;
    BAUDCTLbits.BRG16 = 1;

    SPBRG = 51;
    SPBRGH = 0;

    TXSTAbits.SYNC = 0;
    RCSTAbits.SPEN = 1;
    TXSTAbits.TXEN = 1;
    RCSTAbits.CREN = 1;

    // Habilitar interrupciones UART
    PIE1bits.RCIE = 1;
    INTCONbits.PEIE = 1;
    INTCONbits.GIE = 1;
}

// ============================================================
// 9. TRANSMISION UART HACIA EL ESP32
// ============================================================

void UART_Print(const char *str) {

    while (*str) {

        while (!TXSTAbits.TRMT);

        TXREG = *str++;
    }
}

// ============================================================
// 10. LECTURA DEL VOLTAJE DE BATERIA
// ============================================================

uint16_t ADC_Read_Battery(void) {

    __delay_us(20);

    ADCON0bits.GO = 1;

    while (ADCON0bits.GO);

    return ((uint16_t)ADRESH << 8) | ADRESL;
}

// ============================================================
// 11. CONTROL DEL SERVOMOTOR FS90R
// ============================================================

void Servo_FS90R_Action(uint8_t direction) {

    // direction = 1: Despliegue
    // direction = 0: Repliegue

    for (uint8_t i = 0; i < 75; i++) {

        // Activar RD1 sin modificar el estado del buzzer
        PORTD = BUZZER_OFF | 0x02;

        if (direction) {

            __delay_us(2000);

        } else {

            __delay_us(1000);
        }

        // Desactivar RD1 y mantener buzzer apagado
        PORTD = BUZZER_OFF;

        __delay_ms(18);
    }

    // Mantener ambas salidas desactivadas
    PORTD = BUZZER_OFF;
}

// ============================================================
// 12. INICIALIZACION DE LOS SENSORES
// ============================================================

void Sensors_Init(void) {

    uint8_t cal[24];

    __delay_ms(50);

    // --------------------------------------------------------
    // BME280: Temperatura y presion atmosferica
    // --------------------------------------------------------

    I2C_ReadMulti(BME280_ADDR, 0x88, cal, 24);

    dig_T1 = (uint16_t)(((uint16_t)cal[1] << 8) | cal[0]);
    dig_T2 = (int16_t)(((uint16_t)cal[3] << 8) | cal[2]);
    dig_T3 = (int16_t)(((uint16_t)cal[5] << 8) | cal[4]);

    dig_P1 = (uint16_t)(((uint16_t)cal[7] << 8) | cal[6]);
    dig_P2 = (int16_t)(((uint16_t)cal[9] << 8) | cal[8]);
    dig_P3 = (int16_t)(((uint16_t)cal[11] << 8) | cal[10]);
    dig_P4 = (int16_t)(((uint16_t)cal[13] << 8) | cal[12]);
    dig_P5 = (int16_t)(((uint16_t)cal[15] << 8) | cal[14]);
    dig_P6 = (int16_t)(((uint16_t)cal[17] << 8) | cal[16]);
    dig_P7 = (int16_t)(((uint16_t)cal[19] << 8) | cal[18]);
    dig_P8 = (int16_t)(((uint16_t)cal[21] << 8) | cal[20]);
    dig_P9 = (int16_t)(((uint16_t)cal[23] << 8) | cal[22]);

    // Standby de 125 ms
    I2C_WriteReg(BME280_ADDR, 0xF5, 0x40);

    // Temperatura x1, presion x1, modo normal
    I2C_WriteReg(BME280_ADDR, 0xF4, 0x27);

    // --------------------------------------------------------
    // MPU6050: Acelerometro y giroscopio
    // --------------------------------------------------------

    I2C_WriteReg(MPU6050_ADDR, 0x6B, 0x00);
    I2C_WriteReg(MPU6050_ADDR, 0x1B, 0x00);
    I2C_WriteReg(MPU6050_ADDR, 0x1C, 0x00);

    // --------------------------------------------------------
    // QMC5883L: Magnetometro
    // --------------------------------------------------------

    I2C_WriteReg(QMC5883L_ADDR, 0x0B, 0x01);
    I2C_WriteReg(QMC5883L_ADDR, 0x09, 0x05);
}

// ============================================================
// 13. LECTURA DEL BME280
// ============================================================

void BME280_Read(int32_t *temp_c100,
                 uint32_t *press_pa) {

    uint8_t raw[6];

    I2C_ReadMulti(BME280_ADDR, 0xF7, raw, 6);

    int32_t adc_P =
        ((int32_t)raw[0] << 12) |
        ((int32_t)raw[1] << 4) |
        ((int32_t)raw[2] >> 4);

    int32_t adc_T =
        ((int32_t)raw[3] << 12) |
        ((int32_t)raw[4] << 4) |
        ((int32_t)raw[5] >> 4);

    // Compensacion de temperatura

    int32_t var1 =
        ((((adc_T >> 3) -
        ((int32_t)dig_T1 << 1))) *
        ((int32_t)dig_T2)) >> 11;

    int32_t var2 =
        (((((adc_T >> 4) - ((int32_t)dig_T1)) *
        ((adc_T >> 4) - ((int32_t)dig_T1))) >> 12) *
        ((int32_t)dig_T3)) >> 14;

    t_fine = var1 + var2;

    *temp_c100 = (t_fine * 5 + 128) >> 8;

    // Compensacion de presion atmosferica

    uint32_t p;

    var1 = (((int32_t)t_fine) >> 1) -
           (int32_t)64000;

    var2 = (((var1 >> 2) *
           (var1 >> 2)) >> 11) *
           ((int32_t)dig_P6);

    var2 = var2 +
           ((var1 * ((int32_t)dig_P5)) << 1);

    var2 = (var2 >> 2) +
           (((int32_t)dig_P4) << 16);

    var1 = (((dig_P3 *
           (((var1 >> 2) *
           (var1 >> 2)) >> 13)) >> 3) +
           ((((int32_t)dig_P2) * var1) >> 1)) >> 18;

    var1 = ((((32768 + var1)) *
           ((int32_t)dig_P1)) >> 15);

    if (var1 == 0) {

        *press_pa = 0;
        return;
    }

    p = (uint32_t)(1048576L - adc_P - (var2 >> 12)) * 3125UL;

    if (p < 0x80000000UL) {

        p = (p << 1) / ((uint32_t)var1);

    } else {

        p = (p / (uint32_t)var1) * 2;
    }

    var1 = (((int32_t)dig_P9) *
           ((int32_t)(((p >> 3) *
           (p >> 3)) >> 13))) >> 12;

    var2 = (((int32_t)(p >> 2)) *
           ((int32_t)dig_P8)) >> 13;

    *press_pa = (uint32_t)((int32_t)p +
                ((var1 + var2 + dig_P7) >> 4));
}

// ============================================================
// 14. LECTURA DEL MPU6050
// ============================================================

void MPU6050_Read(int16_t *ax,
                  int16_t *ay,
                  int16_t *az,
                  int16_t *gx,
                  int16_t *gy,
                  int16_t *gz) {

    uint8_t raw[14];

    I2C_ReadMulti(MPU6050_ADDR, 0x3B, raw, 14);

    // Acelerometro

    *ax = (int16_t)(((uint16_t)raw[0] << 8) | raw[1]);
    *ay = (int16_t)(((uint16_t)raw[2] << 8) | raw[3]);
    *az = (int16_t)(((uint16_t)raw[4] << 8) | raw[5]);

    // Giroscopio

    *gx = (int16_t)(((uint16_t)raw[8] << 8) | raw[9]);
    *gy = (int16_t)(((uint16_t)raw[10] << 8) | raw[11]);
    *gz = (int16_t)(((uint16_t)raw[12] << 8) | raw[13]);
}

// ============================================================
// 15. LECTURA DEL MAGNETOMETRO QMC5883L
// ============================================================

void QMC5883L_Read(int16_t *mx,
                   int16_t *my,
                   int16_t *mz) {

    uint8_t raw[6];

    I2C_ReadMulti(QMC5883L_ADDR, 0x00, raw, 6);

    *mx = (int16_t)(((uint16_t)raw[1] << 8) | raw[0]);
    *my = (int16_t)(((uint16_t)raw[3] << 8) | raw[2]);
    *mz = (int16_t)(((uint16_t)raw[5] << 8) | raw[4]);
}

// ============================================================
// 16. PROGRAMA PRINCIPAL DEL CUBESAT
// ============================================================

void main(void) {

    char tx_buffer[96];

    int32_t temp_c100;
    uint32_t press_pa;
    uint16_t adc_bat;

    int16_t ax, ay, az;
    int16_t gx, gy, gz;
    int16_t mx, my, mz;

    // Inicializar sistema
    // El buzzer suena una sola vez durante 1 segundo

    System_Init();

    // Inicializar sensores

    Sensors_Init();

    // Mantener buzzer apagado

    PORTD = BUZZER_OFF;

    while (1) {

        // ----------------------------------------------------
        // 1. GARANTIZAR BUZZER APAGADO
        // ----------------------------------------------------

        PORTD = BUZZER_OFF;

        // ----------------------------------------------------
        // 2. RECEPCION DE COMANDOS DE LA ESTACION TERRENA
        // ----------------------------------------------------

        if (cmd_flag != 0) {

            uint8_t action = cmd_flag;
            cmd_flag = 0;

            if (action == 'D') {

                // Desplegar mecanismo

                Servo_FS90R_Action(1);
                deploy_status = 1;

            } else if (action == 'R') {

                // Replegar mecanismo

                Servo_FS90R_Action(0);
                deploy_status = 0;
            }
        }

        // ----------------------------------------------------
        // 3. LECTURA DE LOS SENSORES
        // ----------------------------------------------------

        BME280_Read(&temp_c100, &press_pa);

        MPU6050_Read(&ax, &ay, &az,
                     &gx, &gy, &gz);

        QMC5883L_Read(&mx, &my, &mz);

        adc_bat = ADC_Read_Battery();

        // ----------------------------------------------------
        // 4. CONSTRUCCION DE LA TRAMA DE TELEMETRIA
        // ----------------------------------------------------

        sprintf(tx_buffer,
                "$%ld,%lu,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u\n",
                temp_c100,
                press_pa,
                adc_bat,
                ax, ay, az,
                gx, gy, gz,
                mx, my, mz,
                deploy_status);

        // ----------------------------------------------------
        // 5. ENVIO DE TELEMETRIA AL ESP32
        // ----------------------------------------------------

        UART_Print(tx_buffer);

        // ----------------------------------------------------
        // 6. MANTENER BUZZER APAGADO
        // ----------------------------------------------------

        PORTD = BUZZER_OFF;

        // ----------------------------------------------------
        // 7. FRECUENCIA DE MUESTREO APROXIMADA DE 4 HZ
        // ----------------------------------------------------

        for (uint8_t d = 0; d < 22; d++) {

            __delay_ms(10);
        }
    }
}