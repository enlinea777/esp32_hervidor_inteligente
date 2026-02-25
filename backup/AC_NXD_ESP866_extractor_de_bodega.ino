/*
 * Monitor de Temperatura con Dallas DS18B20
 * Control automático de ventiladores
 * Registro de datos y backup automático
 * 
 * Hardware:
 * - ESP8266 (NodeMCU, Wemos D1 Mini, etc.)
 * - Sensor Dallas DS18B20 en pin D4
 * - Ventiladores/Relés en pines D2 y D3
 * 
 * Características:
 * - Lectura de temperatura cada 10 segundos
 * - Control automático de ventiladores según umbrales
 * - Registro en memoria flash
 * - Backup automático cuando queda poco espacio
 * - API REST para configuración
 * - Interfaz web de monitoreo
 * 
 * Autor: ACNXD
 * Fecha: Diciembre 2025
 */

#include <OneWire.h>
#include <DallasTemperature.h>
#include "WiFiManager_ACNXD.h"

// Definir modo de lectura de VCC
ADC_MODE(ADC_VCC);

// Pines
#define ONE_WIRE_BUS D4    // Pin del sensor DS18B20
#define FAN_PIN_1 D2       // Pin ventilador 1
#define FAN_PIN_2 D3       // Pin ventilador 2
#define LED_STATUS D0      // LED de estado (opcional)

// Configuración OneWire y Dallas
OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature sensors(&oneWire);

// WiFi Manager
WiFiManager_ACNXD* wifiManager;

// Variables de temperatura
float currentTemp = 0.0;
float tempMin = 25.0;      // Umbral mínimo (apagar ventiladores)
float tempMax = 28.0;      // Umbral máximo (encender ventiladores en PWM)
float tempMaxExtreme = 35.0; // Umbral máximo extremo (ventilador al 100%)
bool fansActive = false;
int fanSpeed = 180;        // Velocidad PWM normal (0-255), default 70%
int currentFanSpeed = 0;   // Velocidad actual aplicada
bool manualMode = false;   // Modo manual del ventilador
bool manualFanState = false; // Estado manual del ventilador
bool extremeMode = false;  // Modo extremo activado
bool kickStartActive = false; // Kick-start en progreso
unsigned long kickStartTime = 0; // Tiempo de inicio del kick-start
const unsigned long KICK_START_DURATION = 2000; // Duración del impulso inicial (2 segundos)

// Calibración y validación del sensor
float tempOffset = 0.0;    // Offset de calibración (ej: -10.0 para restar 10°C)
float lastValidTemp = 25.0; // Última temperatura válida
const String CALIBRATION_FILE = "calibration.txt";
const float TEMP_MIN_VALID = -10.0;  // Temperatura mínima válida
const float TEMP_MAX_VALID = 50.0;   // Temperatura máxima válida
const float TEMP_MAX_CHANGE = 5.0;   // Cambio máximo entre lecturas (°C)
int invalidReadings = 0;

// Variables de tiempo
unsigned long lastTempRead = 0;
unsigned long lastLogSave = 0;
const unsigned long TEMP_READ_INTERVAL = 10000;  // 10 segundos
const unsigned long LOG_SAVE_INTERVAL = 10000;   // 10 segundos

// Archivos de configuración y logs
const String CONFIG_TEMP_FILE = "config_temp.txt";
const String LOG_FILE = "temp_log.txt";
const String BACKUP_SERVER_FILE = "backup_server.txt";

// Control de espacio en disco
const unsigned long MIN_FREE_SPACE = 51200; // 50 KB

// Variables de estado
bool systemOK = false;
int errorCount = 0;
String backupServerURL = "";

// Declaraciones de funciones
void setupPins();
void setupSensor();
void loadTempConfig();
void saveTempConfig();
void loadCalibration();
void saveCalibration();
void readTemperature();
bool validateTemperature(float temp);
float applyCalibration(float rawTemp);
void controlFans();
void logTemperature();
void checkDiskSpace();
void backupLogFile();
void setupWebRoutes();
String getSystemStatus();
void handleSetValues();
void handleGetStatus();
void handleGetLog();
void handleClearLog();
void handleGetGraph();


void setup() {
    Serial.begin(115200);
    delay(100);
    
    Serial.println(F("\n\n"));
    Serial.println(F("╔════════════════════════════════════════════╗"));
    Serial.println(F("║   Monitor de Temperatura - ACNXD v1.0     ║"));
    Serial.println(F("║   Control automático de ventiladores      ║"));
    Serial.println(F("╚════════════════════════════════════════════╝"));
    Serial.println();
    
    // Configurar pines
    setupPins();
    
    // Inicializar WiFi Manager
    wifiManager = new WiFiManager_ACNXD();
    if (!wifiManager->begin()) {
        Serial.println(F("WiFi en modo AP - Configura la conexión"));
    }
    
    // Configurar rutas web
    setupWebRoutes();
    wifiManager->setupBaseRoutes();
    
    // Configurar sensor de temperatura
    setupSensor();
    
    // Cargar configuración de temperatura
    loadTempConfig();
    
    // Cargar calibración del sensor
    loadCalibration();
    
    // Cargar URL de backup
    if (wifiManager->fileExists(BACKUP_SERVER_FILE)) {
        backupServerURL = wifiManager->readFile(BACKUP_SERVER_FILE);
        backupServerURL.trim();
        Serial.print(F("Servidor backup: "));
        Serial.println(backupServerURL);
    }
    
    // Habilitar OTA si no está en modo AP
    if (!wifiManager->isAPMode()) {
        wifiManager->enableOTA(true);
    }
    
    // Test inicial del sensor
    readTemperature();
    
    systemOK = true;
    Serial.println(F("\n✓ Sistema iniciado correctamente"));
    Serial.println(F("═══════════════════════════════════════════\n"));
}

void loop() {
    // Manejar cliente web
    wifiManager->handleClient();
    
    // Manejar OTA
    wifiManager->handleOTA();
    
    // Verificar conexión WiFi periódicamente
    static unsigned long lastWiFiCheck = 0;
    if (millis() - lastWiFiCheck > 30000) { // Cada 30 segundos
        wifiManager->checkWiFiConnection();
        lastWiFiCheck = millis();
    }
    
    // Leer temperatura cada 10 segundos
    if (millis() - lastTempRead >= TEMP_READ_INTERVAL) {
        readTemperature();
        controlFans();
        lastTempRead = millis();
    }
    
    // Guardar log cada 10 segundos
    if (millis() - lastLogSave >= LOG_SAVE_INTERVAL) {
        logTemperature();
        lastLogSave = millis();
    }
    
    // Verificar espacio en disco
    static unsigned long lastDiskCheck = 0;
    if (millis() - lastDiskCheck > 60000) { // Cada minuto
        checkDiskSpace();
        lastDiskCheck = millis();
    }
    
    delay(10);
}

void setupPins() {
    Serial.println(F("Configurando pines..."));
    
    pinMode(FAN_PIN_1, OUTPUT);
    pinMode(FAN_PIN_2, OUTPUT);
    pinMode(LED_STATUS, OUTPUT);
    
    digitalWrite(FAN_PIN_1, LOW);
    digitalWrite(FAN_PIN_2, LOW);
    digitalWrite(LED_STATUS, LOW);
    
    Serial.println(F("✓ Pines configurados"));
}

void setupSensor() {
    Serial.println(F("Inicializando sensor DS18B20..."));
    sensors.begin();
    
    int deviceCount = sensors.getDeviceCount();
    Serial.print(F("Sensores detectados: "));
    Serial.println(deviceCount);
    
    if (deviceCount == 0) {
        Serial.println(F("⚠ ADVERTENCIA: No se detectó ningún sensor DS18B20"));
        Serial.println(F("  Verifica la conexión en pin D4"));
        errorCount++;
    } else {
        Serial.println(F("✓ Sensor DS18B20 OK"));
        sensors.setResolution(12); // Máxima resolución
    }
}

void loadTempConfig() {
    Serial.println(F("Cargando configuración de temperatura..."));
    
    if (!wifiManager->fileExists(CONFIG_TEMP_FILE)) {
        Serial.println(F("No existe configuración, usando valores por defecto"));
        Serial.print(F("  Temp Min: "));
        Serial.print(tempMin);
        Serial.println(F("°C"));
        Serial.print(F("  Temp Max: "));
        Serial.print(tempMax);
        Serial.println(F("°C"));
        Serial.print(F("  Temp Max Extrema: "));
        Serial.print(tempMaxExtreme);
        Serial.println(F("°C"));
        Serial.print(F("  Velocidad PWM: "));
        Serial.println(fanSpeed);
        saveTempConfig();
        return;
    }
    
    String config = wifiManager->readFile(CONFIG_TEMP_FILE);
    // Formato: min,max,maxExtreme,speed
    int comma1 = config.indexOf(',');
    int comma2 = config.indexOf(',', comma1 + 1);
    int comma3 = config.indexOf(',', comma2 + 1);
    
    if (comma1 > 0) {
        tempMin = config.substring(0, comma1).toFloat();
        
        if (comma2 > 0) {
            tempMax = config.substring(comma1 + 1, comma2).toFloat();
            
            if (comma3 > 0) {
                tempMaxExtreme = config.substring(comma2 + 1, comma3).toFloat();
                fanSpeed = config.substring(comma3 + 1).toInt();
            } else {
                tempMaxExtreme = config.substring(comma2 + 1).toFloat();
            }
        } else {
            tempMax = config.substring(comma1 + 1).toFloat();
        }
        
        // Validar valores
        if (tempMin >= tempMax || tempMax >= tempMaxExtreme || tempMin < 0 || tempMaxExtreme > 100) {
            Serial.println(F("⚠ Valores inválidos, usando defaults"));
            tempMin = 25.0;
            tempMax = 28.0;
            tempMaxExtreme = 35.0;
            fanSpeed = 180;
            saveTempConfig();
        } else {
            Serial.println(F("✓ Configuración cargada:"));
            Serial.print(F("  Temp Min: "));
            Serial.print(tempMin);
            Serial.println(F("°C"));
            Serial.print(F("  Temp Max: "));
            Serial.print(tempMax);
            Serial.println(F("°C"));
            Serial.print(F("  Temp Max Extrema: "));
            Serial.print(tempMaxExtreme);
            Serial.println(F("°C"));
            Serial.print(F("  Velocidad PWM: "));
            Serial.print(fanSpeed);
            Serial.print(F(" ("));
            Serial.print((fanSpeed * 100) / 255);
            Serial.println(F("%)"));
        }
    }
}

void saveTempConfig() {
    String config = String(tempMin, 2) + "," + String(tempMax, 2) + "," + 
                    String(tempMaxExtreme, 2) + "," + String(fanSpeed);
    wifiManager->deleteFile(CONFIG_TEMP_FILE);
    
    if (wifiManager->saveFile(CONFIG_TEMP_FILE, config)) {
        Serial.println(F("✓ Configuración guardada"));
    } else {
        Serial.println(F("✗ Error guardando configuración"));
    }
}

void loadCalibration() {
    Serial.println(F("Cargando calibración del sensor..."));
    
    if (!wifiManager->fileExists(CALIBRATION_FILE)) {
        Serial.println(F("No hay calibración, usando offset = 0°C"));
        Serial.println(F("  Use /set_calibration?offset=X para calibrar"));
        return;
    }
    
    String calibStr = wifiManager->readFile(CALIBRATION_FILE);
    tempOffset = calibStr.toFloat();
    
    Serial.println(F("✓ Calibración cargada:"));
    Serial.print(F("  Offset: "));
    Serial.print(tempOffset, 2);
    Serial.println(F("°C"));
    Serial.print(F("  (Si sensor lee X°C, se mostrará "));
    Serial.print(tempOffset >= 0 ? "X+" : "X");
    Serial.print(tempOffset, 1);
    Serial.println(F("°C)"));
}

void saveCalibration() {
    wifiManager->deleteFile(CALIBRATION_FILE);
    String calibStr = String(tempOffset, 2);
    
    if (wifiManager->saveFile(CALIBRATION_FILE, calibStr)) {
        Serial.println(F("✓ Calibración guardada"));
    } else {
        Serial.println(F("✗ Error guardando calibración"));
    }
}

void readTemperature() {
    sensors.requestTemperatures();
    float rawTemp = sensors.getTempCByIndex(0);
    
    // Verificar si la lectura es válida del sensor
    if (rawTemp == DEVICE_DISCONNECTED_C) {
        Serial.println(F("✗ Sensor desconectado"));
        errorCount++;
        digitalWrite(LED_STATUS, HIGH);
        return;
    }
    
    // Aplicar calibración
    float calibratedTemp = applyCalibration(rawTemp);
    
    // Validar temperatura
    if (!validateTemperature(calibratedTemp)) {
        Serial.print(F("⚠ Lectura anómala: "));
        Serial.print(rawTemp, 2);
        Serial.print(F("°C (calibrada: "));
        Serial.print(calibratedTemp, 2);
        Serial.println(F("°C) - IGNORADA"));
        invalidReadings++;
        
        if (invalidReadings > 5) {
            Serial.println(F("━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"));
            Serial.println(F("⚠️  ADVERTENCIA: Múltiples lecturas inválidas"));
            Serial.println(F("Posibles causas:"));
            Serial.println(F("  1. Sensor defectuoso"));
            Serial.println(F("  2. Falta resistencia pull-up 4.7kΩ"));
            Serial.println(F("  3. Conexiones flojas"));
            Serial.println(F("  4. Calibración incorrecta"));
            Serial.print(F("Temp cruda: "));
            Serial.print(rawTemp, 2);
            Serial.println(F("°C"));
            Serial.print(F("Offset actual: "));
            Serial.print(tempOffset, 2);
            Serial.println(F("°C"));
            Serial.println(F("━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"));
            invalidReadings = 0;
        }
        
        digitalWrite(LED_STATUS, HIGH);
        return;
    }
    
    // Lectura válida
    invalidReadings = 0;
    currentTemp = calibratedTemp;
    lastValidTemp = calibratedTemp;
    digitalWrite(LED_STATUS, LOW);
    
    // Mostrar en Serial
    Serial.print(F("🌡  Temp: "));
    Serial.print(currentTemp, 2);
    Serial.print(F("°C"));
    
    if (tempOffset != 0) {
        Serial.print(F(" [cruda: "));
        Serial.print(rawTemp, 2);
        Serial.print(F("°C, offset: "));
        Serial.print(tempOffset, 2);
        Serial.print(F("°C]"));
    }
    
    Serial.print(F(" | Ventiladores: "));
    Serial.println(fansActive ? "ON" : "OFF");
}

bool validateTemperature(float temp) {
    // Verificar rango válido
    if (temp < TEMP_MIN_VALID || temp > TEMP_MAX_VALID) {
        return false;
    }
    
    // Si es la primera lectura después de calibrar (lastValidTemp es 25.0 por defecto),
    // permitir cualquier cambio
    if (lastValidTemp == 25.0 && invalidReadings == 0) {
        return true;
    }
    
    // Verificar cambio razonable respecto a última lectura válida
    float change = abs(temp - lastValidTemp);
    if (change > TEMP_MAX_CHANGE) {
        return false;
    }
    
    return true;
}

float applyCalibration(float rawTemp) {
    return rawTemp + tempOffset;
}

void controlFans() {
    // Si está en modo manual, no hacer nada
    if (manualMode) {
        return;
    }
    
    // Verificar si el kick-start ha terminado
    if (kickStartActive && (millis() - kickStartTime >= KICK_START_DURATION)) {
        kickStartActive = false;
        // Bajar a la velocidad configurada después del impulso
        currentFanSpeed = extremeMode ? 255 : fanSpeed;
        analogWrite(FAN_PIN_1, currentFanSpeed);
        analogWrite(FAN_PIN_2, currentFanSpeed);
        
        Serial.println(F("✓ Kick-start completado - velocidad ajustada"));
        Serial.print(F("  Nueva velocidad: "));
        Serial.print(currentFanSpeed);
        Serial.print(F("/255 ("));
        Serial.print((currentFanSpeed * 100) / 255);
        Serial.println(F("%)"));
    }
    
    // Determinar velocidad objetivo
    int targetSpeed = 0;
    bool shouldActivate = false;
    
    // Verificar modo extremo
    if (currentTemp >= tempMaxExtreme) {
        targetSpeed = 255;
        shouldActivate = true;
        if (!extremeMode) {
            extremeMode = true;
            Serial.println(F("🔥 MODO EXTREMO ACTIVADO"));
        }
    } else if (currentTemp >= tempMax) {
        targetSpeed = fanSpeed;
        shouldActivate = true;
        if (extremeMode && currentTemp < tempMax) {
            extremeMode = false;
            Serial.println(F("✓ Modo extremo desactivado"));
        }
    } else if (currentTemp <= tempMin) {
        targetSpeed = 0;
        shouldActivate = false;
        extremeMode = false;
    } else {
        // Zona de histéresis - mantener estado actual
        shouldActivate = fansActive;
        targetSpeed = currentFanSpeed;
    }
    
    // Detectar cambio de estado OFF -> ON
    if (shouldActivate && !fansActive && targetSpeed > 0) {
        // Iniciar kick-start: impulso al 100% por 2 segundos
        kickStartActive = true;
        kickStartTime = millis();
        currentFanSpeed = 255; // Impulso al máximo
        
        analogWrite(FAN_PIN_1, currentFanSpeed);
        analogWrite(FAN_PIN_2, currentFanSpeed);
        fansActive = true;
        
        Serial.println(F("═══════════════════════════════════════"));
        Serial.println(F("🚀 KICK-START: Impulso inicial 100%"));
        Serial.print(F("   Duración: "));
        Serial.print(KICK_START_DURATION);
        Serial.println(F(" ms"));
        Serial.print(F("   Velocidad objetivo: "));
        Serial.print(targetSpeed);
        Serial.print(F("/255 ("));
        Serial.print((targetSpeed * 100) / 255);
        Serial.println(F("%)"));
        Serial.print(F("   Temperatura: "));
        Serial.print(currentTemp, 2);
        Serial.println(F("°C"));
        Serial.println(F("═══════════════════════════════════════"));
        
        String event = String(millis()) + ",EVENT,KICK_START," + 
                       String(currentTemp, 2) + "," + String(targetSpeed) + "\n";
        wifiManager->saveFile(LOG_FILE, event);
        
    } else if (!shouldActivate && fansActive) {
        // Apagar ventiladores
        currentFanSpeed = 0;
        analogWrite(FAN_PIN_1, 0);
        analogWrite(FAN_PIN_2, 0);
        fansActive = false;
        kickStartActive = false;
        extremeMode = false;
        
        Serial.println(F("────────────────────────────────────"));
        Serial.println(F("⚡ VENTILADORES APAGADOS"));
        Serial.print(F("   Temperatura: "));
        Serial.print(currentTemp, 2);
        Serial.println(F("°C"));
        Serial.println(F("────────────────────────────────────"));
        
        String event = String(millis()) + ",EVENT,FAN_OFF," + 
                       String(currentTemp, 2) + "\n";
        wifiManager->saveFile(LOG_FILE, event);
        
    } else if (fansActive && !kickStartActive && targetSpeed != currentFanSpeed) {
        // Ajustar velocidad sin kick-start (cambio de velocidad en caliente)
        currentFanSpeed = targetSpeed;
        analogWrite(FAN_PIN_1, currentFanSpeed);
        analogWrite(FAN_PIN_2, currentFanSpeed);
        
        Serial.println(F("⚙️  Ajuste de velocidad:"));
        Serial.print(F("   Nueva velocidad: "));
        Serial.print(currentFanSpeed);
        Serial.print(F("/255 ("));
        Serial.print((currentFanSpeed * 100) / 255);
        Serial.println(F("%)"));
        
        String event = String(millis()) + ",EVENT,SPEED_CHANGE," + 
                       String(currentTemp, 2) + "," + String(currentFanSpeed) + "\n";
        wifiManager->saveFile(LOG_FILE, event);
    }
}

void logTemperature() {
    // Formato: timestamp,temperatura,estado_ventiladores
    String logEntry = String(millis()) + "," + 
                      String(currentTemp, 2) + "," + 
                      (fansActive ? "1" : "0") + "\n";
    
    if (!wifiManager->saveFile(LOG_FILE, logEntry)) {
        Serial.println(F("✗ Error guardando log"));
        errorCount++;
    }
}

void checkDiskSpace() {
    FSInfo fs_info;
    SPIFFS.info(fs_info);
    
    size_t freeSpace = fs_info.totalBytes - fs_info.usedBytes;
    
    Serial.print(F("💾 Espacio libre: "));
    Serial.print(freeSpace);
    Serial.println(F(" bytes"));
    
    if (freeSpace < MIN_FREE_SPACE) {
        Serial.println(F("⚠ ESPACIO BAJO - Iniciando backup..."));
        backupLogFile();
    }
}

void backupLogFile() {
    if (backupServerURL.length() == 0) {
        Serial.println(F("⚠ No hay servidor de backup configurado"));
        // Borrar archivo viejo para liberar espacio
        wifiManager->deleteFile(LOG_FILE);
        Serial.println(F("✓ Log local borrado (sin backup)"));
        return;
    }
    
    if (!wifiManager->isConnected()) {
        Serial.println(F("⚠ No hay conexión WiFi para backup"));
        return;
    }
    
    // Leer contenido del log
    String logData = wifiManager->readFile(LOG_FILE);
    
    if (logData.length() == 0) {
        Serial.println(F("Log vacío, nada que respaldar"));
        return;
    }
    
    Serial.println(F("📤 Enviando backup al servidor..."));
    
    // Preparar petición HTTP POST
    WiFiClient client;
    HTTPClient http;
    
    http.begin(client, backupServerURL);
    http.addHeader("Content-Type", "text/plain");
    http.addHeader("X-Device-ID", wifiManager->getChipId());
    
    int httpCode = http.POST(logData);
    
    if (httpCode == HTTP_CODE_OK || httpCode == HTTP_CODE_CREATED) {
        String response = http.getString();
        Serial.println(F("✓ Backup exitoso"));
        Serial.print(F("  Respuesta: "));
        Serial.println(response);
        
        // Borrar log local tras backup exitoso
        wifiManager->deleteFile(LOG_FILE);
        Serial.println(F("✓ Log local borrado"));
    } else {
        Serial.print(F("✗ Error en backup, código: "));
        Serial.println(httpCode);
        errorCount++;
    }
    
    http.end();
}

void setupWebRoutes() {
    ESP8266WebServer* server = wifiManager->getServer();
    
    // Ruta para obtener estado actual
    server->on("/status", HTTP_GET, handleGetStatus);
    
    // Ruta para configurar valores
    server->on("/set_valores", HTTP_GET, handleSetValues);
    
    // Ruta para obtener log
    server->on("/get_log", HTTP_GET, handleGetLog);
    
    // Ruta para limpiar log
    server->on("/clear_log", HTTP_GET, handleClearLog);
    
    // Ruta para datos de gráfico
    server->on("/get_graph_data", HTTP_GET, handleGetGraph);
    
    // Ruta para calibrar el sensor
    server->on("/set_calibration", HTTP_GET, []() {
        if (wifiManager->getServer()->hasArg("offset")) {
            tempOffset = wifiManager->getServer()->arg("offset").toFloat();
            saveCalibration();
            
            Serial.println(F("═══════════════════════════════════════"));
            Serial.println(F("🔧 CALIBRACIÓN ACTUALIZADA"));
            Serial.print(F("   Nuevo offset: "));
            Serial.print(tempOffset, 2);
            Serial.println(F("°C"));
            Serial.println(F("═══════════════════════════════════════"));
            
            String json = "{\"status\":\"ok\",\"offset\":" + String(tempOffset, 2) + "}";
            wifiManager->sendCorsHeaders();
            wifiManager->getServer()->send(200, "application/json", json);
        } else {
            wifiManager->sendResponse("Error: falta parámetro 'offset'", 400);
        }
    });
    
    // Ruta para obtener temperatura cruda (sin calibración)
    server->on("/raw_temp", HTTP_GET, []() {
        sensors.requestTemperatures();
        float rawTemp = sensors.getTempCByIndex(0);
        
        String json = "{";
        json += "\"raw_temperature\":" + String(rawTemp, 2) + ",";
        json += "\"offset\":" + String(tempOffset, 2) + ",";
        json += "\"calibrated_temperature\":" + String(rawTemp + tempOffset, 2);
        json += "}";
        
        wifiManager->sendCorsHeaders();
        wifiManager->getServer()->send(200, "application/json", json);
    });
    
    // Ruta para configurar servidor de backup
    server->on("/set_backup_server", HTTP_GET, []() {
        if (wifiManager->getServer()->hasArg("url")) {
            backupServerURL = wifiManager->getServer()->arg("url");
            wifiManager->deleteFile(BACKUP_SERVER_FILE);
            wifiManager->saveFile(BACKUP_SERVER_FILE, backupServerURL);
            wifiManager->sendResponse("Servidor de backup configurado: " + backupServerURL);
        } else {
            wifiManager->sendResponse("Error: falta parámetro 'url'", 400);
        }
    });
    
    // Endpoint para borrar archivo específico
    server->on("/Borrar_file", HTTP_GET, []() {
        if (wifiManager->getServer()->hasArg("file")) {
            String filename = wifiManager->getServer()->arg("file");
            wifiManager->deleteFile(filename);
            wifiManager->sendResponse("Archivo " + filename + " borrado");
        } else {
            wifiManager->sendResponse("Se requiere parámetro 'file'", 400);
        }
    });
    
    // Endpoint para cargar archivo específico
    server->on("/load_file", HTTP_GET, []() {
        if (wifiManager->getServer()->hasArg("file")) {
            String filename = wifiManager->getServer()->arg("file");
            String content = wifiManager->readFile(filename);
            if (content.length() > 0) {
                wifiManager->sendResponse(content);
            } else {
                wifiManager->sendResponse("Archivo no encontrado o vacío", 404);
            }
        } else {
            wifiManager->sendResponse("Se requiere parámetro 'file'", 400);
        }
    });
    
    // Endpoint para activar OTA
    server->on("/OTA", HTTP_GET, []() {
        if (wifiManager->getServer()->hasArg("enable")) {
            if (wifiManager->getServer()->arg("enable") == "1") {
                wifiManager->enableOTA(true);
                wifiManager->sendResponse("<h3>OTA ACTIVADO</h3><p>Ahora puedes actualizar via Arduino IDE</p>");
            } else {
                wifiManager->enableOTA(false);
                wifiManager->sendResponse("<h3>OTA DESACTIVADO</h3>");
            }
        } else {
            wifiManager->sendResponse("Se requiere parámetro 'enable' (0 o 1)", 400);
        }
    });
    
    // Endpoint para control AJAX genérico
    server->on("/controlajax", HTTP_GET, []() {
        wifiManager->sendResponse("OK");
    });
    
    // Endpoint para forzar estado del ventilador
    server->on("/force_ventilador", HTTP_GET, []() {
        if (wifiManager->getServer()->hasArg("estado")) {
            int estado = wifiManager->getServer()->arg("estado").toInt();
            int speed = wifiManager->getServer()->hasArg("speed") ? 
                        wifiManager->getServer()->arg("speed").toInt() : fanSpeed;
            
            manualMode = true;
            // estado: 1=PRENDIDO, 0=APAGADO
            manualFanState = (estado == 1);
            
            if (manualFanState) {
                currentFanSpeed = speed;
                analogWrite(FAN_PIN_1, currentFanSpeed);
                analogWrite(FAN_PIN_2, currentFanSpeed);
            } else {
                currentFanSpeed = 0;
                analogWrite(FAN_PIN_1, 0);
                analogWrite(FAN_PIN_2, 0);
            }
            fansActive = manualFanState;
            
            String event = String(millis()) + ",MANUAL," + 
                           (manualFanState ? "FAN_ON_" + String(currentFanSpeed) : "FAN_OFF") + "," + 
                           String(currentTemp, 2) + "\n";
            wifiManager->saveFile(LOG_FILE, event);
            
            Serial.println(F("═══════════════════════════════════════"));
            Serial.print(F("🎛️  MODO MANUAL: Ventilador "));
            if (manualFanState) {
                Serial.print(F("PRENDIDO - Velocidad: "));
                Serial.print(currentFanSpeed);
                Serial.print(F("/255 ("));
                Serial.print((currentFanSpeed * 100) / 255);
                Serial.println(F("%)"));
            } else {
                Serial.println(F("APAGADO"));
            }
            Serial.println(F("═══════════════════════════════════════"));
            
            String json = "{\"status\":\"ok\",\"manual_mode\":true,\"fan_state\":" + 
                          String(manualFanState ? "true" : "false") + 
                          ",\"fan_speed\":" + String(currentFanSpeed) + "}";
            wifiManager->sendCorsHeaders();
            wifiManager->getServer()->send(200, "application/json", json);
        } else {
            wifiManager->sendResponse("Error: falta parámetro 'estado'", 400);
        }
    });
    
    // Endpoint para volver a modo automático
    server->on("/auto_mode", HTTP_GET, []() {
        manualMode = false;
        
        String event = String(millis()) + ",AUTO_MODE,REACTIVATED," + 
                       String(currentTemp, 2) + "\n";
        wifiManager->saveFile(LOG_FILE, event);
        
        Serial.println(F("═══════════════════════════════════════"));
        Serial.println(F("🔄 MODO AUTOMÁTICO ACTIVADO"));
        Serial.println(F("═══════════════════════════════════════"));
        
        // Evaluar inmediatamente qué debe hacer
        controlFans();
        
        String json = "{\"status\":\"ok\",\"manual_mode\":false}";
        wifiManager->sendCorsHeaders();
        wifiManager->getServer()->send(200, "application/json", json);
    });
    
    // Servir archivos estáticos
    server->onNotFound([]() {
        String path = wifiManager->getServer()->uri();
        
        if (path.endsWith("/")) path += "index.html";
        
        String contentType = "text/html";
        if (path.endsWith(".css")) contentType = "text/css";
        else if (path.endsWith(".js")) contentType = "application/javascript";
        else if (path.endsWith(".json")) contentType = "application/json";
        
        if (SPIFFS.exists(path)) {
            File file = SPIFFS.open(path, "r");
            wifiManager->getServer()->streamFile(file, contentType);
            file.close();
            return;
        }
        
        wifiManager->sendResponse("Archivo no encontrado: " + path, 404);
    });
    
    Serial.println(F("✓ Rutas web configuradas"));
}

void handleGetStatus() {
    // Obtener temperatura cruda actual
    sensors.requestTemperatures();
    float rawTemp = sensors.getTempCByIndex(0);
    
    String json = "{";
    json += "\"temperatura\":" + String(currentTemp, 2) + ",";
    json += "\"temperatura_cruda\":" + String(rawTemp, 2) + ",";
    json += "\"offset_calibracion\":" + String(tempOffset, 2) + ",";
    json += "\"temp_min\":" + String(tempMin, 2) + ",";
    json += "\"temp_max\":" + String(tempMax, 2) + ",";
    json += "\"temp_max_extreme\":" + String(tempMaxExtreme, 2) + ",";
    json += "\"ventiladores\":" + String(fansActive ? "true" : "false") + ",";
    json += "\"fan_speed\":" + String(fanSpeed) + ",";
    json += "\"current_fan_speed\":" + String(currentFanSpeed) + ",";
    json += "\"extreme_mode\":" + String(extremeMode ? "true" : "false") + ",";
    json += "\"manual_mode\":" + String(manualMode ? "true" : "false") + ",";
    json += "\"kick_start_active\":" + String(kickStartActive ? "true" : "false") + ",";
    json += "\"uptime\":" + String(millis()) + ",";
    json += "\"errores\":" + String(errorCount) + ",";
    json += "\"wifi_rssi\":" + String(wifiManager->getRSSI()) + ",";
    json += "\"free_heap\":" + String(ESP.getFreeHeap()) + ",";
    json += "\"vcc\":" + String(wifiManager->getVcc());
    
    FSInfo fs_info;
    SPIFFS.info(fs_info);
    json += ",\"disk_free\":" + String(fs_info.totalBytes - fs_info.usedBytes);
    json += ",\"disk_total\":" + String(fs_info.totalBytes);
    
    json += "}";
    
    wifiManager->sendCorsHeaders();
    wifiManager->getServer()->send(200, "application/json", json);
    
    Serial.println(F("📊 Estado consultado via web"));
}

void handleSetValues() {
    ESP8266WebServer* server = wifiManager->getServer();
    
    if (!server->hasArg("min") || !server->hasArg("max")) {
        wifiManager->sendResponse("Error: se requieren parámetros 'min' y 'max'", 400);
        return;
    }
    
    float newMin = server->arg("min").toFloat();
    float newMax = server->arg("max").toFloat();
    float newMaxExtreme = server->hasArg("maxExtreme") ? server->arg("maxExtreme").toFloat() : tempMaxExtreme;
    int newSpeed = server->hasArg("speed") ? server->arg("speed").toInt() : fanSpeed;
    
    // Validar
    if (newMin >= newMax || newMax >= newMaxExtreme || newMin < 0 || newMaxExtreme > 100) {
        wifiManager->sendResponse("Error: valores inválidos. Min < Max < MaxExtreme y entre 0-100", 400);
        return;
    }
    
    if (newSpeed < 0 || newSpeed > 255) {
        wifiManager->sendResponse("Error: velocidad debe estar entre 0 y 255", 400);
        return;
    }
    
    float oldMin = tempMin;
    float oldMax = tempMax;
    float oldMaxExtreme = tempMaxExtreme;
    int oldSpeed = fanSpeed;
    
    tempMin = newMin;
    tempMax = newMax;
    tempMaxExtreme = newMaxExtreme;
    fanSpeed = newSpeed;
    saveTempConfig();
    
    // Registrar cambio
    String event = String(millis()) + ",CONFIG_CHANGE," + 
                   String(tempMin, 2) + "-" + String(tempMax, 2) + "-" + 
                   String(tempMaxExtreme, 2) + ",PWM:" + String(fanSpeed) + "\n";
    wifiManager->saveFile(LOG_FILE, event);
    
    Serial.println(F("═══════════════════════════════════════"));
    Serial.println(F("⚙  CONFIGURACIÓN ACTUALIZADA"));
    Serial.print(F("   Min: "));
    Serial.print(oldMin, 1);
    Serial.print(F("°C → "));
    Serial.print(tempMin, 1);
    Serial.println(F("°C"));
    Serial.print(F("   Max: "));
    Serial.print(oldMax, 1);
    Serial.print(F("°C → "));
    Serial.print(tempMax, 1);
    Serial.println(F("°C"));
    Serial.print(F("   Max Extrema: "));
    Serial.print(oldMaxExtreme, 1);
    Serial.print(F("°C → "));
    Serial.print(tempMaxExtreme, 1);
    Serial.println(F("°C"));
    Serial.print(F("   Velocidad: "));
    Serial.print(oldSpeed);
    Serial.print(F(" → "));
    Serial.print(fanSpeed);
    Serial.print(F(" ("));
    Serial.print((fanSpeed * 100) / 255);
    Serial.println(F("%)"));
    Serial.println(F("═══════════════════════════════════════"));
    
    String json = "{\"status\":\"ok\",\"temp_min\":" + String(tempMin, 2) + 
                  ",\"temp_max\":" + String(tempMax, 2) +
                  ",\"temp_max_extreme\":" + String(tempMaxExtreme, 2) +
                  ",\"fan_speed\":" + String(fanSpeed) + "}";
    
    wifiManager->sendCorsHeaders();
    server->send(200, "application/json", json);
}

void handleGetLog() {
    // WiFiManager ya maneja servir archivos directamente
    // El navegador procesará el archivo de texto
    if (!wifiManager->fileExists(LOG_FILE)) {
        wifiManager->sendResponse("", 200);
        return;
    }
    
    File file = SPIFFS.open(LOG_FILE, "r");
    wifiManager->sendCorsHeaders();
    wifiManager->getServer()->streamFile(file, "text/plain");
    file.close();
    
    Serial.println(F("📋 Log consultado via web"));
}

void handleClearLog() {
    wifiManager->deleteFile(LOG_FILE);
    Serial.println(F("🗑  Log borrado manualmente"));
    wifiManager->sendResponse("{\"status\":\"ok\",\"message\":\"Log borrado\"}");
}

void handleGetGraph() {
    // Enviar últimas N lecturas para gráfico
    handleGetLog(); // Reutilizar función
}
