/*
 * WiFiManager_ACNXD.h
 * Clase para gestión WiFi reutilizable en proyectos ESP8266
 * Incluye: Conexión WiFi, Modo AP, mDNS, OTA, Servidor HTTP base
 * 
 * Autor: ACNXD
 * Fecha: Dic 2025
 */

#ifndef WIFIMANAGER_ACNXD_H
#define WIFIMANAGER_ACNXD_H

#include <ESP8266WiFi.h>
#include <ESP8266WiFiMulti.h>
#include <WiFiClient.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <WiFiUdp.h>
#include <ArduinoOTA.h>
#include <ESP8266HTTPClient.h>
#include <DNSServer.h>
#include "FS.h"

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
    
    // Servidor HTTP
    ESP8266WebServer* server;
    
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
    ESP8266WebServer* getServer();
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
    
    // Backup configuration
    String getBackupURL();        // Retorna URL completa para backup
    String getBackupDomain();     // Retorna solo el dominio
    String getBackupURI();        // Retorna solo la URI
};

#endif
