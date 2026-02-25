/*
 * Hervidor Inteligente - ESP32 S2 Mini
 * Control PID de resistencia calefactora mediante SSR
 * Doble termistor NTC 100k para monitoreo de temperatura
 * Detección automática de ebullición
 *
 * Hardware:
 * - ESP32 S2 Mini con 4MB Flash
 * - Termistor 1 NTC 100k en GPIO4 (ADC1_CH3): 3.3V→R_serie 24k→pin→NTC→GND
 * - Termistor 2 NTC 100k en GPIO5 (ADC1_CH4): 3.3V→R_serie 24k→pin→NTC→GND
 * - SSR en GPIO3: HIGH = resistencia activa, LOW = resistencia apagada
 *
 * Lógica:
 * - Control PID: activa el SSR en pulsos crecientes para calentar gradualmente
 * - Límite de seguridad: 120°C → apaga SSR inmediatamente
 * - Detección de ebullición: temperatura estable > temp_objetivo durante 30s
 *
 * Autor: ACNXD | Fecha: Febrero 2026
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <AsyncWebSocket.h>
#include <ArduinoJson.h>
#include <time.h>
#include "WiFiManager_ACNXD.h"

// ─── Pines ESP32 S2 ────────────────────────────────────────────────────────
#define THERMISTOR1_PIN   4    // ADC1_CH3 - termistor lado positivo resistencia
#define THERMISTOR2_PIN   5    // ADC1_CH4 - termistor lado negativo resistencia
#define SSR_PIN           3    // SSR: HIGH=ON, LOW=OFF
#define LED_STATUS        15   // LED integrado S2 Mini

// ─── Termistor NTC ────────────────────────────────────────────────────────
#define R_SERIE           24000.0f  // Resistencia en serie (24k ohm)
#define R_NOM             650000.0f // Resistencia nominal calibrada (medido: ~650k a temp ambiente)
#define BETA              3950.0f   // Coeficiente BETA del NTC
#define T_NOM             298.15f   // 25°C en Kelvin
#define ADC_MAX           4095.0f   // Resolución 12 bits ESP32 S2
#define VCC               3.3f      // Tensión de referencia
#define ADC_SAMPLES       16        // Muestras para promedio (reduce ruido)

// ─── Seguridad y temperaturas de operación ──────────────────────────────────
#define TEMP_LIMITE_SEGURIDAD  240.0f  // Límite soft por defecto (°C)
#define TEMP_LIMITE_HW_DEFAULT 249.0f  // Límite hardware absoluto (máx termistor: 249°C)
// Dos fases de operación:
//   FASE 1 - Calentamiento rápido: PID usa cfgSetpoint (~230°C), SSR al máximo
//            hasta que el bimetálico de la resistencia corta el circuito (plateau)
//   FASE 2 - Mantenimiento: modoMantenimiento=true, SSR SIEMPRE ON,
//            la resistencia de mantenimiento regula ~160°C mediante su propio bimetálico
#define TEMP_SETPOINT_CALOR    230.0f  // setpoint PID fase calentamiento rápido
#define TEMP_MANTENIMIENTO     160.0f  // referencia temp de mantenimiento (configurable)
#define TEMP_MIN_VALID         50.0f
#define TEMP_MAX_VALID         250.0f
#define TEMP_MAX_CHANGE        15.0f   // Cambio máximo entre lecturas (°C)

// ─── PID ────────────────────────────────────────────────────────────────────
// No se usa PWM analógico: se activa el SSR durante 'onTime' ms y se apaga
// durante 'offTime' ms dentro de un ciclo de PERIOD_PID ms.
#define PERIOD_PID    5000UL   // Periodo del ciclo PID en ms (5 segundos)
#define KP            0.6f
#define KI            0.08f
#define KD            0.15f

// ─── Detección de ebullición ────────────────────────────────────────────────
#define EBULLICION_DELTA      1.0f    // Variación máxima de temperatura para detectar estabilidad (°C)
#define EBULLICION_TIEMPO    30000UL  // Tiempo mínimo estable cerca del objetivo (ms)

// ─── Auto-reinicio ──────────────────────────────────────────────────────────
#define AUTO_REINICIO_TIEMPO 120000UL // 2 minutos parado → reinicia calentamiento automáticamente

// ─── NTP / Horario ──────────────────────────────────────────────────────────
#define NTP_SERVER        "pool.ntp.org"
#define NTP_OFFSET        -10800L    // UTC-3 (ajustar según zona)
#define NTP_UPDATE_MS     3600000UL  // resync NTP cada hora
bool   ntpSynced        = false;
unsigned long lastNtpSync = 0;

WiFiManager_ACNXD* wifiManager;

// ─── Variables de temperatura ──────────────────────────────────────────────
float temp1 = 0.0f;    // Termistor 1
float temp2 = 0.0f;    // Termistor 2
float tempMax1 = 0.0f; // Máximo histórico T1 en esta sesión
float tempMax2 = 0.0f; // Máximo histórico T2 en esta sesión
float lastValidTemp1 = -999.0f;  // -999 = sin lectura previa válida (fuerza aceptar primera)
float lastValidTemp2 = -999.0f;
int invalidReadings1 = 0;
int invalidReadings2 = 0;

// ─── PID state ──────────────────────────────────────────────────────────────
bool   ssrActive    = false;   // Estado actual del SSR
bool   manualMode   = false;   // Modo manual
bool   manualSSR    = false;   // Estado SSR en modo manual
bool   sistemaActivo = false;  // ¿El ciclo de calentamiento está en marcha?
bool   ebullicionDetectada = false;

float  pidSetpoint  = TEMP_SETPOINT_CALOR;
float  pidIntegral  = 0.0f;
float  pidLastError = 0.0f;
float  pidOutput    = 0.0f;    // 0.0 – 1.0: fracción del ciclo que el SSR estará ON

unsigned long pidCycleStart = 0;   // Inicio del ciclo PID actual
unsigned long ssrOnStart    = 0;   // Momento en que se encendió el SSR en este ciclo

// ─── Detección de ebullición ────────────────────────────────────────────────
float  tempEstableRef   = 0.0f;
unsigned long tiempoEstableStart = 0;
bool   midiendo_estabilidad = false;

// ─── Detección de plateau (SSR al 100% y temp no sube → termostato actuó) ──
float  tempPlateauRef       = 0.0f;   // temp al inicio del plateau
unsigned long tiempoPlateauStart = 0; // millis al inicio del plateau
bool   midiendo_plateau     = false;
#define PLATEAU_TIEMPO      60000UL   // SSR al 100% sin subir temp durante 60s
#define PLATEAU_DELTA       2.0f      // subida máxima para considerar plateau (°C)
#define PLATEAU_PID_UMBRAL  0.85f     // PID output mínimo para considerar "al máximo"
#define REHEAT_TEMP         140.0f    // si baja de aquí → volver a calentar

// ─── Auto-reinicio ──────────────────────────────────────────────────────────
unsigned long tiempoDetenido = 0;  // millis() en que sistemaActivo pasó a false

// ─── Horario bloqueado (no operar de noche) ─────────────────────────────────
// El rango bloqueado es [cfgHoraBloqueoInicio, cfgHoraBloqueoFin)
// Si inicio > fin → el rango cruza medianoche (ej. 23-7)
int  cfgHoraBloqueoInicio = 0;   // hora inicio bloqueo (0-23)
int  cfgHoraBloqueoFin    = 7;   // hora fin bloqueo (0-23)
bool cfgHorarioActivo     = true; // false = desactivar restricción horaria
bool bloqueadoPorHorario  = false;
unsigned long horarioBypassHasta = 0; // millis() hasta cuando se ignora el horario (bypass temporal)

// ─── Contadores de sesión ────────────────────────────────────────────────────
uint16_t contadorEbulliciones   = 0;    // ebulliciones desde último reinicio
float    ultimaEbullicionTemp   = 0.0f;
unsigned long ultimaEbullicionMs = 0;
unsigned long tiempoCalentandoMs = 0;   // ms acumulados calentando esta sesión
unsigned long calentandoDesde   = 0;    // millis cuando sistemaActivo se puso true

// ─── Configuración (persiste en LittleFS) ──────────────────────────────────
float cfgSetpoint      = TEMP_SETPOINT_CALOR;   // Setpoint PID fase calentamiento rápido
float cfgTempMantenimiento = TEMP_MANTENIMIENTO; // Temp referencia mantenimiento (informativa)
float cfgTempReheat    = 140.0f;                // Si baja de aquí en fase mantenimiento → recalentar
float cfgLimiteSeg     = TEMP_LIMITE_SEGURIDAD;
float cfgLimiteHW      = TEMP_LIMITE_HW_DEFAULT;
float cfgKp            = KP;
float cfgKi            = KI;
float cfgKd            = KD;
unsigned long cfgPeriod = PERIOD_PID;

// ─── Estado de fases ─────────────────────────────────────────────────────────────────
// false = fase 1 (calentamiento rápido PID)
// true  = fase 2 (mantenimiento: SSR ON continuo, bimétálico regula)
bool modoMantenimiento = false;

// ─── Protección HW con retardo (5 s continuos sobre cfgLimiteHW) ────────────
unsigned long limiteHWDesde = 0;   // millis() cuando empezó a superar cfgLimiteHW
bool limiteHWSuperado = false;      // true mientras T >= cfgLimiteHW

// ─── Archivos ──────────────────────────────────────────────────────────────
const String CONFIG_FILE       = "config_hervidor.txt";
const String LOG_FILE          = "temp_log.txt";
const String BACKUP_SERVER_FILE = "backup_server.txt";
const unsigned long MIN_FREE_SPACE = 51200;

// ─── Temporización ─────────────────────────────────────────────────────────
unsigned long lastTempRead  = 0;
unsigned long lastLogSave   = 0;
const unsigned long TEMP_READ_INTERVAL = 1000;    // Leer temperatura cada 1s
const unsigned long LOG_SAVE_INTERVAL  = 10000;   // Guardar log cada 10s

bool systemOK = false;
int  errorCount = 0;
String backupServerURL = "";

// ─── WebSocket ──────────────────────────────────────────────────────────────
AsyncWebSocket* ws = nullptr;
unsigned long lastWSUpdate = 0;
const unsigned long WS_UPDATE_INTERVAL = 2000;

// ─── Declaraciones adelantadas ──────────────────────────────────────────────
void saveConfig();
void backupLogFile();
void applyPID();
void setSSR(bool state);

// ═══════════════════════════════════════════════════════════════════════════
// NTP y horario
// ═══════════════════════════════════════════════════════════════════════════
void syncNTP() {
    if (!wifiManager->isConnected()) return;
    configTime(NTP_OFFSET, 0, NTP_SERVER);
    // esperar sincronización (máx 4s)
    unsigned long t0 = millis();
    while (!time(nullptr) && millis() - t0 < 4000) delay(100);
    time_t now = time(nullptr);
    if (now > 1000000) {
        ntpSynced = true;
        lastNtpSync = millis();
        struct tm ti; localtime_r(&now, &ti);
        Serial.printf("✓ NTP sync: %02d:%02d:%02d\n", ti.tm_hour, ti.tm_min, ti.tm_sec);
    }
}

// Devuelve true si la hora actual está dentro del rango de bloqueo
bool isHoraBloqueada() {
    if (!cfgHorarioActivo) return false;
    if (horarioBypassHasta > 0 && millis() < horarioBypassHasta) return false; // bypass activo
    if (!ntpSynced) return false;  // sin hora sincronizada: no bloquear
    time_t ahora = time(nullptr);
    struct tm ti; localtime_r(&ahora, &ti);
    int h = ti.tm_hour;
    if (cfgHoraBloqueoInicio <= cfgHoraBloqueoFin) {
        return (h >= cfgHoraBloqueoInicio && h < cfgHoraBloqueoFin);
    } else {
        return (h >= cfgHoraBloqueoInicio || h < cfgHoraBloqueoFin);
    }
}

// Retorna hora actual como string HH:MM:SS (o "--:--:--" si no sincronizado)
String getHoraActual() {
    if (!ntpSynced) return "--:--:--";
    time_t ahora = time(nullptr);
    struct tm ti; localtime_r(&ahora, &ti);
    char buf[10];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", ti.tm_hour, ti.tm_min, ti.tm_sec);
    return String(buf);
}

// ═══════════════════════════════════════════════════════════════════════════
// SSR
// ═══════════════════════════════════════════════════════════════════════════
void setSSR(bool state) {
    ssrActive = state;
    digitalWrite(SSR_PIN, state ? HIGH : LOW);
}

// ═══════════════════════════════════════════════════════════════════════════
// Lectura ADC con promedio para NTC
// ═══════════════════════════════════════════════════════════════════════════
float readADCAvg(int pin) {
    long sum = 0;
    for (int i = 0; i < ADC_SAMPLES; i++) {
        sum += analogRead(pin);
        delayMicroseconds(200);
    }
    return (float)sum / ADC_SAMPLES;
}

// Conversión ADC → temperatura NTC (Steinhart-Hart simplificado con BETA)
// Divisor de tensión: VCC — R_SERIE(24k) — pin_ADC — NTC(100k) — GND
// El ADC mide el punto medio: mayor temp → menor rNTC → mayor vOut
// rNTC = R_SERIE * vOut / (VCC - vOut)
float adcToTemp(float adcVal) {
    if (adcVal <= 0.0f || adcVal >= ADC_MAX) return -999.0f;
    float vOut  = adcVal * VCC / ADC_MAX;
    float rNTC  = R_SERIE * vOut / (VCC - vOut);
    if (rNTC <= 0.0f) return -999.0f;
    float steinhart = log(rNTC / R_NOM) / BETA + 1.0f / T_NOM;
    return (1.0f / steinhart) - 273.15f;
}

bool validateTemp(float temp, float lastValid, int &invalidCnt) {
    if (temp < TEMP_MIN_VALID || temp > TEMP_MAX_VALID) return false;
    if (lastValid <= -900.0f) return true;  // primera lectura válida: aceptar sin comparar delta
    if (fabsf(temp - lastValid) > TEMP_MAX_CHANGE) return false;
    return true;
}

// ═══════════════════════════════════════════════════════════════════════════
// Lectura de termistores
// ═══════════════════════════════════════════════════════════════════════════
void readTemperatures() {
    float adc1raw = readADCAvg(THERMISTOR1_PIN);
    float adc2raw = readADCAvg(THERMISTOR2_PIN);
    float raw1 = adcToTemp(adc1raw);
    float raw2 = adcToTemp(adc2raw);

    // Debug ADC crudo (ayuda a diagnosticar problemas de pin/conexión)
    Serial.printf("ADC1: %.0f (%.3fV) -> %.1f°C | ADC2: %.0f (%.3fV) -> %.1f°C\n",
        adc1raw, adc1raw*3.3f/4095.0f, raw1,
        adc2raw, adc2raw*3.3f/4095.0f, raw2);

    // Termistor 1
    if (raw1 > -900.0f && validateTemp(raw1, lastValidTemp1, invalidReadings1)) {
        temp1 = raw1;
        lastValidTemp1 = raw1;
        invalidReadings1 = 0;
        if (temp1 > tempMax1) tempMax1 = temp1;
    } else {
        invalidReadings1++;
    }

    // Termistor 2
    if (raw2 > -900.0f && validateTemp(raw2, lastValidTemp2, invalidReadings2)) {
        temp2 = raw2;
        lastValidTemp2 = raw2;
        invalidReadings2 = 0;
        if (temp2 > tempMax2) tempMax2 = temp2;
    } else {
        invalidReadings2++;
    }

    Serial.printf("🌡 T1: %.1f°C  T2: %.1f°C  SSR: %s  PID: %.2f\n",
                  temp1, temp2, ssrActive ? "ON" : "OFF", pidOutput);
}

// ═══════════════════════════════════════════════════════════════════════════
// PID con ciclo de encendido/apagado
// ═══════════════════════════════════════════════════════════════════════════
void applyPID() {
    if (manualMode || !sistemaActivo) return;

    float tMax = max(temp1, temp2);

    // ── Protección: límite HW (emergencia absoluta, solo si supera 5 s continuos) ──
    if (tMax >= cfgLimiteHW) {
        if (!limiteHWSuperado) {
            limiteHWSuperado = true;
            limiteHWDesde    = millis();
            Serial.printf("⚠ LIMITE HW: T=%.1f°C ≥ %.1f°C → esperando 5s...\n", tMax, cfgLimiteHW);
        } else if (millis() - limiteHWDesde >= 5000UL) {
            setSSR(false);
            sistemaActivo     = false;
            modoMantenimiento = false;
            tiempoDetenido    = millis();
            pidIntegral       = 0.0f;
            limiteHWSuperado  = false;
            String ev = String(millis()) + ",EVENT,EMERGENCIA_HW," +
                        String(tMax, 1) + "," + String(cfgLimiteHW, 1) + "\n";
            wifiManager->saveFile(LOG_FILE, ev);
            Serial.printf("🚨 EMERGENCIA HW: T=%.1f°C ≥ %.1f°C por 5s → SSR OFF + sistema detenido\n", tMax, cfgLimiteHW);
        }
        return;  // mientras espera o después de la emergencia, no continúa
    } else {
        // Temperatura bajó de cfgLimiteHW → resetear temporizador
        limiteHWSuperado = false;
        limiteHWDesde    = 0;
    }

    // ── Límite seg soft (solo en fase calentamiento, en mantenimiento el bimétálico ya regula) ──
    if (!modoMantenimiento && tMax >= cfgLimiteSeg) {
        setSSR(false);
        pidIntegral = constrain(pidIntegral - 0.1f, -1.0f, 1.0f);
        Serial.printf("⚠ LIMITE SEG: T=%.1f°C ≥ %.1f°C → SSR OFF (PID sigue activo)\n", tMax, cfgLimiteSeg);
        return;
    }

    // ── FASE 2: MANTENIMIENTO — SSR siempre ON, bimétálico de resistencia regula ──
    // El bimétálico interno de la resistencia de mantenimiento corta/abre a ~160°C
    // El SSR solo suministra corriente; la resistencia se autorregula
    if (modoMantenimiento) {
        if (!ssrActive) setSSR(true);  // mantener SSR ON siempre
        pidOutput = 1.0f;             // reportar 100% para el monitor
        return;
    }

    // ── FASE 1: CALENTAMIENTO RÁPIDO — PID con setpoint alto ──
    unsigned long now = millis();
    float error = cfgSetpoint - tMax;

    float P = cfgKp * error;
    pidIntegral += cfgKi * error;
    pidIntegral  = constrain(pidIntegral, -1.0f, 1.0f);
    float D      = cfgKd * (error - pidLastError);
    pidLastError = error;

    pidOutput = constrain(P + pidIntegral + D, 0.0f, 1.0f);

    unsigned long onTime  = (unsigned long)(pidOutput * cfgPeriod);
    unsigned long elapsed = now - pidCycleStart;

    if (elapsed >= cfgPeriod) {
        pidCycleStart = now;
        if (onTime > 100) {
            setSSR(true);
            ssrOnStart = now;
        } else {
            setSSR(false);
        }
    } else if (ssrActive && elapsed >= onTime) {
        setSSR(false);
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// Detección de ebullición
// ═══════════════════════════════════════════════════════════════════════════
void detectEbullicion() {
    if (!sistemaActivo && !ebullicionDetectada) return;

    float tMax = max(temp1, temp2);

    // ── Reheat: si ya se detectó ebullición pero la temperatura bajó mucho,
    //    el agua se enfrió → volver a calentar automáticamente ──────────────
    if (ebullicionDetectada) {
        if (tMax < REHEAT_TEMP) {
            ebullicionDetectada  = false;
            midiendo_estabilidad = false;
            midiendo_plateau     = false;
            manualMode           = false;
            sistemaActivo        = true;
            pidIntegral  = 0.0f;
            pidLastError = 0.0f;
            pidOutput    = 0.0f;
            pidCycleStart = millis();
            tiempoDetenido = 0;
            String ev = String(millis()) + ",EVENT,REHEAT," + String(tMax, 1) + "\n";
            wifiManager->saveFile(LOG_FILE, ev);
            Serial.printf("🔥 REHEAT: T=%.1f°C < %.1f°C → reiniciando calentamiento\n", tMax, REHEAT_TEMP);
        }
        return;
    }

    if (!sistemaActivo) return;

    // ── Método 1: temperatura estable cerca del objetivo (delta ±1°C, 30s) ──
    // Solo si el PID no está saturado (SSR no al máximo)
    if (pidOutput < PLATEAU_PID_UMBRAL) {
        if (tMax < (cfgSetpoint - 5.0f)) {
            midiendo_estabilidad = false;
        } else {
            if (!midiendo_estabilidad) {
                midiendo_estabilidad = true;
                tempEstableRef = tMax;
                tiempoEstableStart = millis();
            } else if (fabsf(tMax - tempEstableRef) <= EBULLICION_DELTA) {
                if (millis() - tiempoEstableStart >= EBULLICION_TIEMPO) {
                    ebullicionDetectada = true;
                    contadorEbulliciones++;
                    ultimaEbullicionTemp = tMax;
                    ultimaEbullicionMs   = millis();
                    setSSR(false);
                    sistemaActivo = false;
                    tiempoDetenido = millis();
                    String ev = String(millis()) + ",EVENT,EBULLICION_DETECTADA," + String(tMax, 1) + "\n";
                    wifiManager->saveFile(LOG_FILE, ev);
                    Serial.printf("♨ EBULLICIÓN DETECTADA (estable): T=%.1f°C por %lus [total:%u]\n",
                                  tMax, EBULLICION_TIEMPO / 1000, contadorEbulliciones);
                    return;
                }
            } else {
                tempEstableRef = tMax;
                tiempoEstableStart = millis();
            }
        }
        midiendo_plateau = false;  // reset plateau si PID no saturado
        return;
    }

    // ── Método 2: plateau — SSR al máximo pero temperatura no sube ──────────
    // (termostato bimetálico de la resistencia cortó → agua hirviendo)
    if (!midiendo_plateau) {
        midiendo_plateau   = true;
        tempPlateauRef     = tMax;
        tiempoPlateauStart = millis();
        midiendo_estabilidad = false;
    } else {
        // Si la temp sube más de PLATEAU_DELTA, resetear referencia
        if (tMax > tempPlateauRef + PLATEAU_DELTA) {
            tempPlateauRef     = tMax;
            tiempoPlateauStart = millis();
        }
        // Si llevamos PLATEAU_TIEMPO con SSR al máx y temp sin subir significativamente
        if (millis() - tiempoPlateauStart >= PLATEAU_TIEMPO) {
            ebullicionDetectada = true;
            contadorEbulliciones++;
            ultimaEbullicionTemp = tMax;
            ultimaEbullicionMs   = millis();
            setSSR(false);
            sistemaActivo = false;
            tiempoDetenido = millis();
            String ev = String(millis()) + ",EVENT,EBULLICION_PLATEAU," + String(tMax, 1) + "\n";
            wifiManager->saveFile(LOG_FILE, ev);
            Serial.printf("♨ EBULLICIÓN DETECTADA (plateau): T=%.1f°C, SSR al máx por %lus [total:%u]\n",
                          tMax, PLATEAU_TIEMPO / 1000, contadorEbulliciones);
        }
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// Configuración persistente
// ═══════════════════════════════════════════════════════════════════════════
void saveConfig() {
    // setpoint_calor,limiteSeg,Kp,Ki,Kd,period,limiteHW,horaInicio,horaFin,horarioActivo,tempMantenimiento,tempReheat
    String cfg = String(cfgSetpoint, 2) + "," +
                 String(cfgLimiteSeg, 2) + "," +
                 String(cfgKp, 4) + "," +
                 String(cfgKi, 4) + "," +
                 String(cfgKd, 4) + "," +
                 String(cfgPeriod) + "," +
                 String(cfgLimiteHW, 2) + "," +
                 String(cfgHoraBloqueoInicio) + "," +
                 String(cfgHoraBloqueoFin) + "," +
                 String(cfgHorarioActivo ? 1 : 0) + "," +
                 String(cfgTempMantenimiento, 2) + "," +
                 String(cfgTempReheat, 2);
    wifiManager->deleteFile(CONFIG_FILE);
    wifiManager->saveFile(CONFIG_FILE, cfg);
}

void loadConfig() {
    if (!wifiManager->fileExists(CONFIG_FILE)) {
        saveConfig();
        return;
    }
    String s = wifiManager->readFile(CONFIG_FILE);
    int p = 0, q;
    auto nextField = [&]() -> String {
        q = s.indexOf(',', p);
        String f = (q < 0) ? s.substring(p) : s.substring(p, q);
        p = q + 1;
        return f;
    };
    cfgSetpoint  = nextField().toFloat();
    cfgLimiteSeg = nextField().toFloat();
    cfgKp        = nextField().toFloat();
    cfgKi        = nextField().toFloat();
    cfgKd        = nextField().toFloat();
    cfgPeriod    = (unsigned long)nextField().toInt();
    float hw     = nextField().toFloat();
    if (hw > 50.0f && hw <= 300.0f) cfgLimiteHW = hw;
    // Horario (campos opcionales: compatibilidad con config antigua)
    String fHI = nextField(); if (fHI.length() > 0) { int v=fHI.toInt(); if(v>=0&&v<=23) cfgHoraBloqueoInicio=v; }
    String fHF = nextField(); if (fHF.length() > 0) { int v=fHF.toInt(); if(v>=0&&v<=23) cfgHoraBloqueoFin=v; }
    String fHA = nextField(); if (fHA.length() > 0) cfgHorarioActivo = (fHA.toInt() == 1);
    String fTM = nextField(); if (fTM.length() > 0) { float v=fTM.toFloat(); if(v>=50&&v<=200) cfgTempMantenimiento=v; }
    String fRH = nextField(); if (fRH.length() > 0) { float v=fRH.toFloat(); if(v>=50&&v<=200) cfgTempReheat=v; }
    if (cfgSetpoint  < 50.0f  || cfgSetpoint  > 249.0f)  cfgSetpoint  = TEMP_SETPOINT_CALOR;
    if (cfgLimiteSeg < 50.0f  || cfgLimiteSeg > cfgLimiteHW) cfgLimiteSeg = TEMP_LIMITE_SEGURIDAD;
    if (cfgPeriod    < 200    || cfgPeriod    > 60000)    cfgPeriod    = PERIOD_PID;
}

// ═══════════════════════════════════════════════════════════════════════════
// Log
// ═══════════════════════════════════════════════════════════════════════════
void logTemperature() {
    // Formato: timestamp,temp1,temp2,ssrActive,pidOutput,sistemaActivo,ebullicion
    String logEntry = String(millis()) + "," +
                      String(temp1, 2) + "," +
                      String(temp2, 2) + "," +
                      (ssrActive ? "1" : "0") + "," +
                      String((int)(pidOutput * 100)) + "," +
                      (sistemaActivo ? "1" : "0") + "," +
                      (ebullicionDetectada ? "1" : "0") + "\n";
    wifiManager->saveFile(LOG_FILE, logEntry);
}

void checkDiskSpace() {
    size_t freeSpace = LittleFS.totalBytes() - LittleFS.usedBytes();
    if (freeSpace < MIN_FREE_SPACE) {
        Serial.println(F("⚠ ESPACIO BAJO - Iniciando backup..."));
        backupLogFile();
    }
}

void backupLogFile() {
    if (backupServerURL.length() == 0) {
        wifiManager->deleteFile(LOG_FILE);
        Serial.println(F("✓ Log local borrado (sin backup)"));
        return;
    }
    if (!wifiManager->isConnected()) return;
    String logData = wifiManager->readFile(LOG_FILE);
    if (logData.length() == 0) return;
    WiFiClient wclient;
    HTTPClient http;
    http.begin(wclient, backupServerURL);
    http.addHeader("Content-Type", "text/plain");
    http.addHeader("X-Device-ID", wifiManager->getChipId());
    int httpCode = http.POST(logData);
    if (httpCode == HTTP_CODE_OK || httpCode == HTTP_CODE_CREATED) {
        wifiManager->deleteFile(LOG_FILE);
        Serial.println(F("✓ Backup exitoso"));
    }
    http.end();
}

// ═══════════════════════════════════════════════════════════════════════════
// WebSocket
// ═══════════════════════════════════════════════════════════════════════════
void onWebSocketEvent(AsyncWebSocket *server, AsyncWebSocketClient *client,
                      AwsEventType type, void *arg, uint8_t *data, size_t len) {
    if (type == WS_EVT_CONNECT) {
        Serial.printf("WS cliente #%u conectado\n", client->id());
        lastWSUpdate = 0;
    } else if (type == WS_EVT_DISCONNECT) {
        Serial.printf("WS cliente #%u desconectado\n", client->id());
    } else if (type == WS_EVT_DATA) {
        AwsFrameInfo *info = (AwsFrameInfo*)arg;
        if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT) {
            data[len] = 0;
            String cmd = String((char*)data);
            if (cmd == "auto") {
                manualMode = false;
                client->text("{\"status\":\"ok\",\"mode\":\"auto\"}");
            } else if (cmd == "ssr_on") {
                manualMode = true;
                setSSR(true);
                client->text("{\"status\":\"ok\",\"ssr\":true}");
            } else if (cmd == "ssr_off") {
                manualMode = true;
                setSSR(false);
                client->text("{\"status\":\"ok\",\"ssr\":false}");
            }
        }
    }
}

void broadcastWebSocketData() {
    if (!ws || ws->count() == 0) return;
    JsonDocument doc;
    doc["temp1"]            = temp1;
    doc["temp2"]            = temp2;
    doc["temp_max1"]        = tempMax1;
    doc["temp_max2"]        = tempMax2;
    doc["ssr_active"]       = ssrActive;
    doc["pid_output"]       = (int)(pidOutput * 100);
    doc["setpoint"]         = cfgSetpoint;
    doc["limite_seg"]       = cfgLimiteSeg;
    doc["limite_hw"]        = cfgLimiteHW;
    doc["sistema_activo"]   = sistemaActivo;
    doc["ebullicion"]       = ebullicionDetectada;
    doc["modo_mantenimiento"]= modoMantenimiento;
    doc["manual_mode"]      = manualMode;
    doc["uptime"]           = millis() / 1000;
    doc["free_heap"]        = ESP.getFreeHeap();
    doc["disk_free"]        = LittleFS.totalBytes() - LittleFS.usedBytes();
    doc["errores"]          = errorCount;
    // Auto-reinicio: segundos restantes (0 si sistema activo o parado manual)
    if (!sistemaActivo && !ebullicionDetectada && !manualMode && tiempoDetenido > 0) {
        unsigned long transcurrido = millis() - tiempoDetenido;
        doc["autoreinicio_seg"] = (transcurrido < AUTO_REINICIO_TIEMPO)
            ? (int)((AUTO_REINICIO_TIEMPO - transcurrido) / 1000)
            : 0;
    } else {
        doc["autoreinicio_seg"] = -1;  // -1 = no aplica
    }
    // Contadores y horario
    doc["contador_ebulliciones"]  = contadorEbulliciones;
    doc["ultima_ebullicion_temp"] = ultimaEbullicionTemp;
    doc["bloqueado_horario"]      = bloqueadoPorHorario;
    doc["horario_activo"]         = cfgHorarioActivo;
    doc["hora_bloqueo_inicio"]    = cfgHoraBloqueoInicio;
    doc["hora_bloqueo_fin"]       = cfgHoraBloqueoFin;
    doc["hora_actual"]            = getHoraActual();
    doc["ntp_sync"]               = ntpSynced;
    doc["bypass_horario"]         = (horarioBypassHasta > 0 && millis() < horarioBypassHasta);
    doc["bypass_resta_min"]       = (horarioBypassHasta > millis()) ? (int)((horarioBypassHasta - millis()) / 60000) : 0;
    doc["temp_mantenimiento"]     = cfgTempMantenimiento;
    doc["temp_reheat"]            = cfgTempReheat;
    // Estado WiFi
    bool esAP   = wifiManager->isAPMode();
    bool esConn = wifiManager->isConnected();
    doc["wifi_mode"]  = esAP ? "AP" : (esConn ? "STA" : "Conectando");
    doc["wifi_ip"]    = wifiManager->getLocalIP();
    doc["ap_ssid"]    = esAP  ? wifiManager->getDeviceName() : "";
    doc["wifi_rssi"]  = esConn ? (int)wifiManager->getRSSI() : 0;
    String output;
    serializeJson(doc, output);
    ws->textAll(output);
}

// ═══════════════════════════════════════════════════════════════════════════
// Rutas HTTP
// ═══════════════════════════════════════════════════════════════════════════
void handleGetStatus();
void handleSetValues();
void handleGetLog();
void handleClearLog();

void setupWebRoutes() {
    WebServer* server = wifiManager->getServer();

    server->on("/status",        HTTP_GET, handleGetStatus);
    server->on("/set_valores",   HTTP_GET, handleSetValues);
    server->on("/get_log",       HTTP_GET, handleGetLog);
    server->on("/clear_log",     HTTP_GET, handleClearLog);
    server->on("/get_graph_data",HTTP_GET, handleGetLog);

    // ── API de estados del sistema ──────────────────────────────────────────
    server->on("/api/estados", []() {
        // Estado descriptivo
        String estado;
        if (bloqueadoPorHorario)        estado = "bloqueado_horario";
        else if (!sistemaActivo && ebullicionDetectada) estado = "agua_lista";
        else if (sistemaActivo && pidOutput >= PLATEAU_PID_UMBRAL) estado = "calentando_max";
        else if (sistemaActivo)         estado = "calentando";
        else if (manualMode)            estado = "manual";
        else                            estado = "detenido";

        unsigned long ahora = millis();
        unsigned long tiempoCalActual = tiempoCalentandoMs;
        if (sistemaActivo && calentandoDesde > 0)
            tiempoCalActual += (ahora - calentandoDesde);

        String json = "{";
        json += "\"estado\":\"" + estado + "\",";
        json += "\"sistema_activo\":" + String(sistemaActivo?"true":"false") + ",";
        json += "\"ebullicion_activa\":" + String(ebullicionDetectada?"true":"false") + ",";
        json += "\"manual_mode\":" + String(manualMode?"true":"false") + ",";
        json += "\"ssr_active\":" + String(ssrActive?"true":"false") + ",";
        json += "\"pid_output\":" + String((int)(pidOutput*100)) + ",";
        json += "\"temp1\":" + String(temp1,2) + ",";
        json += "\"temp2\":" + String(temp2,2) + ",";
        json += "\"contador_ebulliciones\":" + String(contadorEbulliciones) + ",";
        json += "\"ultima_ebullicion_temp\":" + String(ultimaEbullicionTemp,1) + ",";
        json += "\"ultima_ebullicion_hace_s\":" + (ultimaEbullicionMs>0 ? String((ahora-ultimaEbullicionMs)/1000) : String(-1)) + ",";
        json += "\"tiempo_calentando_s\":" + String(tiempoCalActual/1000) + ",";
        json += "\"bloqueado_horario\":" + String(bloqueadoPorHorario?"true":"false") + ",";
        json += "\"hora_actual\":\"" + getHoraActual() + "\",";
        json += "\"ntp_sync\":" + String(ntpSynced?"true":"false") + ",";
        json += "\"horario_activo\":" + String(cfgHorarioActivo?"true":"false") + ",";
        json += "\"hora_bloqueo_inicio\":" + String(cfgHoraBloqueoInicio) + ",";
        json += "\"hora_bloqueo_fin\":" + String(cfgHoraBloqueoFin) + ",";
        json += "\"uptime_s\":" + String(ahora/1000);
        json += "}";
        wifiManager->sendCorsHeaders();
        wifiManager->getServer()->send(200, "application/json", json);
    });

    // ── Configurar horario nocturno ─────────────────────────────────────────
    server->on("/set_horario", []() {
        WebServer* srv = wifiManager->getServer();
        bool changed = false;
        if (srv->hasArg("inicio")) { int v=srv->arg("inicio").toInt(); if(v>=0&&v<=23){cfgHoraBloqueoInicio=v;changed=true;} }
        if (srv->hasArg("fin"))    { int v=srv->arg("fin").toInt();    if(v>=0&&v<=23){cfgHoraBloqueoFin=v;  changed=true;} }
        if (srv->hasArg("activo")) { cfgHorarioActivo=(srv->arg("activo")=="1"); changed=true; }
        if (changed) saveConfig();
        String json = "{\"status\":\"ok\",\"inicio\":" + String(cfgHoraBloqueoInicio) +
                      ",\"fin\":" + String(cfgHoraBloqueoFin) +
                      ",\"activo\":" + String(cfgHorarioActivo?"true":"false") + "}";
        wifiManager->sendCorsHeaders();
        wifiManager->getServer()->send(200, "application/json", json);
    });

    // ── Consultar horario ───────────────────────────────────────────────────
    server->on("/get_horario", []() {
        String json = "{\"inicio\":" + String(cfgHoraBloqueoInicio) +
                      ",\"fin\":" + String(cfgHoraBloqueoFin) +
                      ",\"activo\":" + String(cfgHorarioActivo?"true":"false") +
                      ",\"bloqueado_ahora\":" + String(bloqueadoPorHorario?"true":"false") +
                      ",\"hora_actual\":\"" + getHoraActual() + "\"" +
                      ",\"ntp_sync\":" + String(ntpSynced?"true":"false") + "}";
        wifiManager->sendCorsHeaders();
        wifiManager->getServer()->send(200, "application/json", json);
    });

    // ── Bypass temporal del horario (para pruebas) ──────────────────────
    server->on("/bypass_horario", []() {
        WebServer* srv = wifiManager->getServer();
        // ?horas=2  → desactivar bloqueo por 2 horas. ?horas=0 → cancelar bypass
        int horas = srv->hasArg("horas") ? srv->arg("horas").toInt() : 2;
        if (horas <= 0) {
            horarioBypassHasta = 0;
            Serial.println(F("🔓 Bypass horario CANCELADO"));
        } else {
            if (horas > 12) horas = 12;  // máximo 12h
            horarioBypassHasta = millis() + (unsigned long)horas * 3600000UL;
            // Si estaba bloqueado, reactivar calentamiento
            if (bloqueadoPorHorario) {
                bloqueadoPorHorario  = false;
                sistemaActivo        = true;
                ebullicionDetectada  = false;
                modoMantenimiento    = false;
                midiendo_estabilidad = false;
                midiendo_plateau     = false;
                pidIntegral   = 0.0f;
                pidLastError  = 0.0f;
                pidCycleStart = millis();
                calentandoDesde = millis();
                tiempoDetenido  = 0;
                String ev = String(millis()) + ",EVENT,BYPASS_HORARIO," + String(horas) + "h\n";
                wifiManager->saveFile(LOG_FILE, ev);
            }
            Serial.printf("🔓 Bypass horario ACTIVO por %d hora(s)\n", horas);
        }
        int restaMin = (horarioBypassHasta > millis()) ? (int)((horarioBypassHasta-millis())/60000) : 0;
        String json = "{\"status\":\"ok\",\"bypass_activo\":" + String(horas>0?"true":"false") +
                      ",\"resta_min\":" + String(restaMin) + "}";
        wifiManager->sendCorsHeaders();
        wifiManager->getServer()->send(200, "application/json", json);
    });

    // Control manual del SSR
    server->on("/force_ssr", []() {
        if (wifiManager->getServer()->hasArg("estado")) {
            int estado = wifiManager->getServer()->arg("estado").toInt();
            // Protección hardware: no activar SSR si temperatura supera límite absoluto
            float tActual = max(temp1, temp2);
            if (estado == 1 && tActual >= cfgLimiteHW) {
                String json = "{\"status\":\"blocked\",\"reason\":\"temp_limite_hardware\",\"temp\":" +
                              String(tActual, 1) + ",\"limite\":" + String(cfgLimiteHW, 1) + "}";
                wifiManager->sendCorsHeaders();
                wifiManager->getServer()->send(403, "application/json", json);
                return;
            }
            manualMode = true;
            setSSR(estado == 1);
            String ev = String(millis()) + ",MANUAL," +
                        (ssrActive ? "SSR_ON" : "SSR_OFF") + "," +
                        String(temp1, 2) + "," + String(temp2, 2) + "\n";
            wifiManager->saveFile(LOG_FILE, ev);
            String json = "{\"status\":\"ok\",\"ssr\":" + String(ssrActive ? "true" : "false") + "}";
            wifiManager->sendCorsHeaders();
            wifiManager->getServer()->send(200, "application/json", json);
        } else {
            wifiManager->sendResponse("Error: falta 'estado'", 400);
        }
    });

    // Iniciar ciclo de calentamiento
    server->on("/iniciar", []() {
        manualMode           = false;
        sistemaActivo        = true;
        ebullicionDetectada  = false;
        modoMantenimiento    = false;
        midiendo_estabilidad = false;
        midiendo_plateau     = false;
        pidIntegral   = 0.0f;
        pidLastError  = 0.0f;
        pidOutput     = 0.0f;
        pidCycleStart = millis();
        calentandoDesde = millis();
        tiempoDetenido  = 0;
        String ev = String(millis()) + ",EVENT,INICIO," +
                    String(temp1, 2) + "," + String(temp2, 2) + "\n";
        wifiManager->saveFile(LOG_FILE, ev);
        Serial.println(F("▶ CALENTAMIENTO INICIADO (FASE 1: calentamiento rápido)"));
        wifiManager->sendCorsHeaders();
        wifiManager->getServer()->send(200, "application/json", "{\"status\":\"ok\",\"sistema\":true}");
    });

    // Detener ciclo
    server->on("/detener", []() {
        sistemaActivo     = false;
        modoMantenimiento = false;
        manualMode        = false;
        setSSR(false);
        pidIntegral    = 0.0f;
        tiempoDetenido = millis();
        String ev = String(millis()) + ",EVENT,DETENIDO," +
                    String(temp1, 2) + "," + String(temp2, 2) + "\n";
        wifiManager->saveFile(LOG_FILE, ev);
        Serial.println(F("⏹ CALENTAMIENTO DETENIDO"));
        wifiManager->sendCorsHeaders();
        wifiManager->getServer()->send(200, "application/json", "{\"status\":\"ok\",\"sistema\":false}");
    });

    server->on("/auto_mode", []() {
        manualMode = false;
        String ev = String(millis()) + ",AUTO_MODE,REACTIVATED," + String(temp1, 2) + "\n";
        wifiManager->saveFile(LOG_FILE, ev);
        wifiManager->sendCorsHeaders();
        wifiManager->getServer()->send(200, "application/json", "{\"status\":\"ok\",\"manual_mode\":false}");
    });

    server->on("/set_backup_server", []() {
        if (wifiManager->getServer()->hasArg("url")) {
            backupServerURL = wifiManager->getServer()->arg("url");
            wifiManager->deleteFile(BACKUP_SERVER_FILE);
            wifiManager->saveFile(BACKUP_SERVER_FILE, backupServerURL);
            wifiManager->sendResponse("Backup configurado: " + backupServerURL);
        } else {
            wifiManager->sendResponse("Error: falta 'url'", 400);
        }
    });

    server->on("/Borrar_file", []() {
        if (wifiManager->getServer()->hasArg("file")) {
            wifiManager->deleteFile(wifiManager->getServer()->arg("file"));
            wifiManager->sendResponse("OK");
        } else {
            wifiManager->sendResponse("Falta 'file'", 400);
        }
    });

    server->on("/load_file", []() {
        if (wifiManager->getServer()->hasArg("file")) {
            String content = wifiManager->readFile(wifiManager->getServer()->arg("file"));
            wifiManager->sendResponse(content.length() > 0 ? content : "vacío", content.length() > 0 ? 200 : 404);
        } else {
            wifiManager->sendResponse("Falta 'file'", 400);
        }
    });

    server->on("/OTA", []() {
        if (wifiManager->getServer()->hasArg("enable")) {
            bool en = wifiManager->getServer()->arg("enable") == "1";
            wifiManager->enableOTA(en);
            wifiManager->sendResponse(en ? "<h3>OTA ACTIVADO</h3>" : "<h3>OTA DESACTIVADO</h3>");
        } else {
            wifiManager->sendResponse("Falta 'enable'", 400);
        }
    });

    server->on("/controlajax", []() { wifiManager->sendResponse("OK"); });
}

void handleGetStatus() {
    String json = "{";
    json += "\"temp1\":"          + String(temp1, 2)           + ",";
    json += "\"temp2\":"          + String(temp2, 2)           + ",";
    json += "\"temp_max1\":"      + String(tempMax1, 2)        + ",";
    json += "\"temp_max2\":"      + String(tempMax2, 2)        + ",";
    json += "\"ssr_active\":"     + String(ssrActive ? "true" : "false") + ",";
    json += "\"pid_output\":"     + String((int)(pidOutput * 100))       + ",";
    json += "\"setpoint\":"       + String(cfgSetpoint, 2)     + ",";
    json += "\"limite_seg\":"     + String(cfgLimiteSeg, 2)    + ",";
    json += "\"limite_hw\":"      + String(cfgLimiteHW, 2)     + ",";
    json += "\"kp\":"             + String(cfgKp, 4)           + ",";
    json += "\"ki\":"             + String(cfgKi, 4)           + ",";
    json += "\"kd\":"             + String(cfgKd, 4)           + ",";
    json += "\"period\":"         + String(cfgPeriod)          + ",";
    json += "\"sistema_activo\":" + String(sistemaActivo ? "true" : "false") + ",";
    json += "\"ebullicion\":"     + String(ebullicionDetectada ? "true" : "false") + ",";
    json += "\"modo_mantenimiento\":" + String(modoMantenimiento ? "true" : "false") + ",";
    json += "\"manual_mode\":"    + String(manualMode ? "true" : "false") + ",";
    // Auto-reinicio: segundos restantes
    if (!sistemaActivo && !ebullicionDetectada && !manualMode && tiempoDetenido > 0) {
        unsigned long tr = millis() - tiempoDetenido;
        json += "\"autoreinicio_seg\":" +
                String(tr < AUTO_REINICIO_TIEMPO ? (int)((AUTO_REINICIO_TIEMPO - tr) / 1000) : 0) + ",";
    } else {
        json += "\"autoreinicio_seg\":-1,";
    }
    json += "\"contador_ebulliciones\":" + String(contadorEbulliciones) + ",";
    json += "\"ultima_ebullicion_temp\":" + String(ultimaEbullicionTemp,1) + ",";
    json += "\"bloqueado_horario\":"  + String(bloqueadoPorHorario?"true":"false") + ",";
    json += "\"horario_activo\":"     + String(cfgHorarioActivo?"true":"false") + ",";
    json += "\"hora_bloqueo_inicio\":" + String(cfgHoraBloqueoInicio) + ",";
    json += "\"hora_bloqueo_fin\":"    + String(cfgHoraBloqueoFin) + ",";
    json += "\"hora_actual\":\""       + getHoraActual() + "\",";
    json += "\"ntp_sync\":"           + String(ntpSynced?"true":"false") + ",";
    json += "\"bypass_horario\":"  + String(horarioBypassHasta>millis()?"true":"false") + ",";
    json += "\"bypass_resta_min\":" + String(horarioBypassHasta>millis()?(int)((horarioBypassHasta-millis())/60000):0) + ",";
    json += "\"temp_mantenimiento\":" + String(cfgTempMantenimiento,1) + ",";
    json += "\"temp_reheat\":"     + String(cfgTempReheat,1) + ",";
    json += "\"uptime\":"         + String(millis())            + ",";
    json += "\"errores\":"        + String(errorCount)         + ",";
    json += "\"wifi_rssi\":"      + String(wifiManager->getRSSI()) + ",";
    json += "\"free_heap\":"      + String(ESP.getFreeHeap())  + ",";
    json += "\"disk_free\":"      + String(LittleFS.totalBytes() - LittleFS.usedBytes()) + ",";
    json += "\"disk_total\":"     + String(LittleFS.totalBytes()) + ",";
    bool _ap = wifiManager->isAPMode(), _conn = wifiManager->isConnected();
    json += "\"wifi_mode\":\""    + String(_ap ? "AP" : (_conn ? "STA" : "Conectando")) + "\",";
    json += "\"wifi_ip\":\""      + wifiManager->getLocalIP() + "\",";
    json += "\"ap_ssid\":\""      + (_ap ? wifiManager->getDeviceName() : "") + "\"}";
    wifiManager->sendCorsHeaders();
    wifiManager->getServer()->send(200, "application/json", json);
}

void handleSetValues() {
    WebServer* server = wifiManager->getServer();
    bool changed = false;
    if (server->hasArg("setpoint")) {
        float v = server->arg("setpoint").toFloat();
        if (v >= 20.0f && v <= 249.0f) { cfgSetpoint = v; changed = true; }
    }
    if (server->hasArg("limiteHW")) {
        float v = server->arg("limiteHW").toFloat();
        if (v >= 100.0f && v <= 300.0f) { cfgLimiteHW = v; changed = true; }
    }
    if (server->hasArg("limiteSeg")) {
        float v = server->arg("limiteSeg").toFloat();
        if (v >= 50.0f && v <= cfgLimiteHW) { cfgLimiteSeg = v; changed = true; }
    }
    if (server->hasArg("kp"))     { cfgKp     = server->arg("kp").toFloat();  changed = true; }
    if (server->hasArg("ki"))     { cfgKi     = server->arg("ki").toFloat();  changed = true; }
    if (server->hasArg("kd"))     { cfgKd     = server->arg("kd").toFloat();  changed = true; }
    if (server->hasArg("period"))       { cfgPeriod = (unsigned long)server->arg("period").toInt(); changed = true; }
    if (server->hasArg("horaInicio"))   { int v=server->arg("horaInicio").toInt(); if(v>=0&&v<=23){cfgHoraBloqueoInicio=v;changed=true;} }
    if (server->hasArg("horaFin"))      { int v=server->arg("horaFin").toInt();    if(v>=0&&v<=23){cfgHoraBloqueoFin=v;  changed=true;} }
    if (server->hasArg("horarioActivo")){ cfgHorarioActivo=(server->arg("horarioActivo")=="1"); changed=true; }
    if (server->hasArg("tempMantenimiento")) {
        float v=server->arg("tempMantenimiento").toFloat();
        if(v>=50&&v<=200){cfgTempMantenimiento=v;changed=true;}
    }
    if (server->hasArg("tempReheat")) {
        float v=server->arg("tempReheat").toFloat();
        if(v>=50&&v<cfgTempMantenimiento){cfgTempReheat=v;changed=true;}
    }
    if (changed) {
        saveConfig();
        String ev = String(millis()) + ",CONFIG_CHANGE," +
                    String(cfgSetpoint, 2) + "," + String(cfgLimiteSeg, 2) + "\n";
        wifiManager->saveFile(LOG_FILE, ev);
    }
    String json = "{\"status\":\"ok\",\"setpoint\":" + String(cfgSetpoint, 2) +
                  ",\"limite_hw\":"   + String(cfgLimiteHW, 2) +
                  ",\"limite_seg\":"  + String(cfgLimiteSeg, 2) +
                  ",\"kp\":"          + String(cfgKp, 4) +
                  ",\"ki\":"          + String(cfgKi, 4) +
                  ",\"kd\":"          + String(cfgKd, 4) +
                  ",\"period\":"      + String(cfgPeriod) + "}";
    wifiManager->sendCorsHeaders();
    server->send(200, "application/json", json);
}

void handleGetLog() {
    if (!wifiManager->fileExists(LOG_FILE)) {
        wifiManager->sendResponse("", 200);
        return;
    }
    File file = LittleFS.open("/" + LOG_FILE, "r");
    wifiManager->sendCorsHeaders();
    wifiManager->getServer()->streamFile(file, "text/plain");
    file.close();
}

void handleClearLog() {
    wifiManager->deleteFile(LOG_FILE);
    wifiManager->sendResponse("{\"status\":\"ok\",\"message\":\"Log borrado\"}");
}

// ═══════════════════════════════════════════════════════════════════════════
// Setup & Loop
// ═══════════════════════════════════════════════════════════════════════════
void setup() {
    Serial.begin(115200);
    delay(100);

    Serial.println(F("\n╔═══════════════════════════════════════════════╗"));
    Serial.println(F("║   Hervidor Inteligente - ACNXD v3.0          ║"));
    Serial.println(F("║   ESP32 S2 Mini - Control PID + SSR           ║"));
    Serial.println(F("╚═══════════════════════════════════════════════╝\n"));

    // Configurar pines
    pinMode(SSR_PIN,    OUTPUT);
    pinMode(LED_STATUS, OUTPUT);
    digitalWrite(SSR_PIN,    HIGH);  // SSR ON al arrancar (indica encendido al operario)
    ssrActive = true;
    digitalWrite(LED_STATUS, HIGH);
    Serial.println(F("⚡ SSR: ON (encendido inicial)"));

    // Configurar ADC
    analogReadResolution(12);
    // ESP32-S2: configurar atenuación individualmente por pin (ADC_11db = 0-3.3V)
    analogSetPinAttenuation(THERMISTOR1_PIN, ADC_11db);
    analogSetPinAttenuation(THERMISTOR2_PIN, ADC_11db);
    delay(50);
    // Warmup: ESP32-S2 primeras lecturas ADC son 0 hasta estabilizar el SAR
    for (int i = 0; i < 20; i++) {
        analogRead(THERMISTOR1_PIN);
        analogRead(THERMISTOR2_PIN);
        delay(5);
    }
    Serial.println(F("\u2713 ADC calibrado"));

    wifiManager = new WiFiManager_ACNXD();
    if (!wifiManager->begin()) { 
        Serial.println(F("WiFi en modo AP"));
    }

    ws = wifiManager->getWebSocket();
    ws->onEvent(onWebSocketEvent);
    Serial.println(F("✓ WebSocket configurado"));

    setupWebRoutes();
    wifiManager->setupBaseRoutes();

    loadConfig();

    if (wifiManager->fileExists(BACKUP_SERVER_FILE)) {
        backupServerURL = wifiManager->readFile(BACKUP_SERVER_FILE);
        backupServerURL.trim();
    }

    pidCycleStart = millis();
    readTemperatures();

    // Sincronizar NTP si hay WiFi
    syncNTP();

    // ── Auto-inicio: el hervidor arranca calentando siempre al encender ──
    manualMode          = false;
    sistemaActivo       = true;
    ebullicionDetectada = false;
    midiendo_estabilidad = false;
    midiendo_plateau    = false;
    pidIntegral  = 0.0f;
    pidLastError = 0.0f;
    pidOutput    = 0.0f;
    tiempoDetenido = 0;
    calentandoDesde = millis();
    // Si el horario está bloqueado al arrancar, no iniciar automáticamente
    if (isHoraBloqueada()) {
        sistemaActivo     = false;
        bloqueadoPorHorario = true;
        calentandoDesde   = 0;
        Serial.printf("🌙 HORARIO BLOQUEADO: %02d:00-%02d:00 → sistema en espera\n",
                      cfgHoraBloqueoInicio, cfgHoraBloqueoFin);
    } else {
        bloqueadoPorHorario = false;
    }
    String evInicio = String(millis()) + ",EVENT," + (sistemaActivo?"INICIO_AUTO":"BLOQ_HORARIO") + "," +
                      String(temp1, 2) + "," + String(temp2, 2) + "\n";
    wifiManager->saveFile(LOG_FILE, evInicio);
    Serial.println(sistemaActivo ? F("▶ AUTO-INICIO: calentamiento iniciado al arrancar") : F("⏸ Esperando fin de horario bloqueado"));

    systemOK = true;
    Serial.println(F("✓ Sistema iniciado\n"));
}

void loop() {
    wifiManager->handleClient();
    wifiManager->handleOTA();

    // Broadcast WebSocket
    if (millis() - lastWSUpdate >= WS_UPDATE_INTERVAL) {
        broadcastWebSocketData();
        lastWSUpdate = millis();
    }

    // Reconexión WiFi periódica
    static unsigned long lastWiFiCheck = 0;
    if (millis() - lastWiFiCheck > 30000) {
        wifiManager->checkWiFiConnection();
        lastWiFiCheck = millis();
    }

    // ── Resync NTP periódico ────────────────────────────────────────────────
    if (millis() - lastNtpSync >= NTP_UPDATE_MS || (!ntpSynced && wifiManager->isConnected())) {
        syncNTP();
    }

    // ── Verificar horario bloqueado ─────────────────────────────────────────
    {
        bool hb = isHoraBloqueada();
        if (hb && !bloqueadoPorHorario) {
            // Entró en horario bloqueado → detener
            bloqueadoPorHorario = true;
            if (sistemaActivo) {
                sistemaActivo = false;
                setSSR(false);
                tiempoDetenido = millis();
                String ev = String(millis()) + ",EVENT,BLOQ_HORARIO_INICIO," + String(temp1,2) + "\n";
                wifiManager->saveFile(LOG_FILE, ev);
                Serial.printf("🌙 HORARIO: entrando en bloqueo %02d:00-%02d:00\n",
                              cfgHoraBloqueoInicio, cfgHoraBloqueoFin);
            }
        } else if (!hb && bloqueadoPorHorario) {
            // Salió del horario bloqueado → reactivar
            bloqueadoPorHorario  = false;
            manualMode           = false;
            sistemaActivo        = true;
            ebullicionDetectada  = false;
            midiendo_estabilidad = false;
            midiendo_plateau     = false;
            pidIntegral  = 0.0f;
            pidLastError = 0.0f;
            pidCycleStart = millis();
            tiempoDetenido = 0;
            calentandoDesde = millis();
            String ev = String(millis()) + ",EVENT,BLOQ_HORARIO_FIN," + String(temp1,2) + "\n";
            wifiManager->saveFile(LOG_FILE, ev);
            Serial.printf("☀ HORARIO: fin de bloqueo → calentamiento reiniciado\n");
        }
    }

    // ── Tracking tiempo calentando ──────────────────────────────────────────
    if (sistemaActivo && calentandoDesde == 0) calentandoDesde = millis();
    if (!sistemaActivo && calentandoDesde > 0) {
        tiempoCalentandoMs += millis() - calentandoDesde;
        calentandoDesde = 0;
    }

    // ── Auto-reinicio: si parado > 2 min, sin horario bloqueado, volver a calentar ──
    if (!sistemaActivo && !ebullicionDetectada && !manualMode && !bloqueadoPorHorario) {
        if (tiempoDetenido == 0) tiempoDetenido = millis();
        if (millis() - tiempoDetenido >= AUTO_REINICIO_TIEMPO) {
            manualMode           = false;
            sistemaActivo        = true;
            ebullicionDetectada  = false;
            modoMantenimiento    = false;
            midiendo_estabilidad = false;
            midiendo_plateau     = false;
            pidIntegral   = 0.0f;
            pidLastError  = 0.0f;
            pidOutput     = 0.0f;
            pidCycleStart   = millis();
            calentandoDesde = millis();
            tiempoDetenido  = 0;
            String evAuto = String(millis()) + ",EVENT,AUTO_REINICIO," +
                            String(temp1, 2) + "," + String(temp2, 2) + "\n";
            wifiManager->saveFile(LOG_FILE, evAuto);
            Serial.println(F("🔄 AUTO-REINICIO: 2 min parado → calentamiento reiniciado"));
        }
    } else if (sistemaActivo) {
        tiempoDetenido = 0;
    }

    // Lectura de temperatura
    if (millis() - lastTempRead >= TEMP_READ_INTERVAL) {
        readTemperatures();
        // Guardia hardware absoluta (actúa incluso en modo manual)
        if (max(temp1, temp2) >= cfgLimiteHW && ssrActive) {
            setSSR(false);
            manualMode        = false;
            sistemaActivo     = false;
            modoMantenimiento = false;
            tiempoDetenido    = millis();
            Serial.printf("🚨 LIMITE HW: T=%.1f°C ≥ %.1f°C → SSR OFF forzado\n", max(temp1, temp2), cfgLimiteHW);
        }
        detectEbullicion();
        applyPID();
        // LED de estado: parpadea cuando sistema activo, fijo cuando inactivo
        if (sistemaActivo) {
            digitalWrite(LED_STATUS, (millis() / 500) % 2);
        } else {
            digitalWrite(LED_STATUS, ebullicionDetectada ? HIGH : LOW);
        }
        lastTempRead = millis();
    }

    // Guardar log
    if (millis() - lastLogSave >= LOG_SAVE_INTERVAL) {
        logTemperature();
        lastLogSave = millis();
    }

    // Verificar espacio en disco
    static unsigned long lastDiskCheck = 0;
    if (millis() - lastDiskCheck > 60000) {
        checkDiskSpace();
        lastDiskCheck = millis();
    }

    delay(10);
}
