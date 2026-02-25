/*
 * WiFiManager_ACNXD.h
 * Clase para gestión WiFi reutilizable en proyectos ESP32
 * Incluye: Conexión WiFi, Modo AP, mDNS, OTA, Servidor HTTP base
 * 
 * Autor: ACNXD
 * Fecha: Enero 2026
 * Migrado de ESP8266 a ESP32
 */

#ifndef WIFIMANAGER_ACNXD_H
#define WIFIMANAGER_ACNXD_H

#include <WiFi.h>
#include <WiFiClient.h>
#include <WebServer.h>
#include <ESPAsyncWebServer.h>
#include <AsyncWebSocket.h>
#include <ESPmDNS.h>
#include <WiFiUdp.h>
#include <ArduinoOTA.h>
#include <HTTPClient.h>
#include <DNSServer.h>
#include <LittleFS.h>

class WiFiManager_ACNXD {
private:
    // Variables WiFi
    char* ssid;
    char* password;
    bool wifiConnected;
    bool apMode;
    int connectionAttempts;
    
    // Configuración de backup (del config.t)
    String backupDomain;   // Campo [4] del config.t
    String backupURI;      // Campo [2] del config.t
    String backupURL;      // URL completa construida
    
    // Configuración AP
    IPAddress apIP;
    char deviceName[32];
    String devicePassword;
    String customDeviceName;
    String deviceDescription;
    String deviceSerialNumber;
    
    // Servidor HTTP
    WebServer* server;
    AsyncWebServer* asyncServer;
    AsyncWebSocket* ws;
    
    // DNS Server para portal cautivo
    DNSServer* dnsServer;
    
    // Upload de archivos
    File uploadFile;
    
    // Clientes
    WiFiClient client;
    HTTPClient http;
    
    // OTA
    bool otaEnabled;
    
    // Funciones privadas
    void generateDeviceName();
    bool tryConnectWiFi(int maxAttempts);
    void startAPMode();
    void setupOTA();
    bool verifica_archivos_iniciales();
    String getContentType(String filename);
    bool handleFileRead(String path);
    void handleFileUpload();
    
public:
    WiFiManager_ACNXD();
    ~WiFiManager_ACNXD();
    
    // Inicialización
    bool begin();
    bool loadConfig();
    bool saveConfig(String data);
    
    // Gestión WiFi
    void checkWiFiConnection();
    bool isConnected();
    bool isAPMode();
    String getLocalIP();
    String getDeviceName();
    
    // Servidor HTTP
    WebServer* getServer();
    AsyncWebSocket* getWebSocket();
    void handleClient();
    void setupBaseRoutes();
    
    // OTA
    void enableOTA(bool enable = true);
    void handleOTA();
    
    // Utilidades HTTP
    int callURL(String url, String* response);
    void sendCorsHeaders(String origin = "*");
    void sendResponse(String msg, int code = 200);
    
    // Gestión de archivos
    bool saveFile(String nombre, String data);
    bool fileExists(String nombre);
    String readFile(String nombre);
    void deleteFile(String nombre);
    void listFiles();
    String getFileList();
    
    // Información del sistema
    void printSystemInfo();
    long getRSSI();
    uint32_t getVcc();
    String getChipId();
    
    // Identificación de dispositivo
    void setCustomDeviceName(String name);
    void setDeviceDescription(String desc);
    void setDeviceSerialNumber(String serial);
    String getCustomDeviceName();
    String getDeviceDescription();
    String getDeviceSerialNumber();
    void setupMDNSServices();
    bool loadDeviceInfo();
    bool saveDeviceInfo();
    
    // Backup configuration
    String getBackupURL();        // Retorna URL completa para backup
    String getBackupDomain();     // Retorna solo el dominio
    String getBackupURI();        // Retorna solo la URI
};

#endif
