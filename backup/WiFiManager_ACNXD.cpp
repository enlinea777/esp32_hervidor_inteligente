/*
 * WiFiManager_ACNXD.cpp
 * Implementación de la clase WiFiManager para ESP8266
 */

#include "WiFiManager_ACNXD.h"

// Constantes HTML para portal de configuración
const String HTML_1 = "<html><head>";
const String HTML_2 = "</head><body>";
const String HTML_3 = "</body></html>";
const String responseHTML = HTML_1 + "<title>Configuracion</title><meta charset='UTF-8'>" + HTML_2 + "<a href=\"/Upload\"><h1>Cargar archivos</h1></a><p>Esta pagina es solo para la configuracion inicial.</p><p>Sube los archivos: index.html, jquery.js, bootstrap.min.css</p>" + HTML_3;
const String uploadHTML = "<html><head><title>Upload</title><meta charset='UTF-8'></head><body><h2>Subir Archivos</h2><form action=\"/admin_rec\" enctype=\"multipart/form-data\" method=\"post\"><input type=\"file\" name=\"filename\"><input type=\"submit\" value=\"Enviar\"></form><br><a href='/'>Volver</a></body></html>";
const String volver_html = "<br><br><a href='javascript:history.back(1)'>Volver</a>";

WiFiManager_ACNXD::WiFiManager_ACNXD() {
    wifiConnected = false;
    apMode = false;
    connectionAttempts = 0;
    otaEnabled = false;
    apIP = IPAddress(192, 168, 4, 1);
    server = new ESP8266WebServer(80);
    dnsServer = nullptr;
    ssid = nullptr;
    password = nullptr;
    generateDeviceName();
}

WiFiManager_ACNXD::~WiFiManager_ACNXD() {
    if (server) delete server;
    if (dnsServer) delete dnsServer;
    if (ssid) free(ssid);
    if (password) free(password);
}

bool WiFiManager_ACNXD::verifica_archivos_iniciales() {
    bool a = SPIFFS.exists("/index.html");
    bool b = SPIFFS.exists("/jquery.js");
    bool c = SPIFFS.exists("/bootstrap.min.css");
    return (a && b && c);
}

String WiFiManager_ACNXD::getContentType(String filename) {
    if (server->hasArg("download")) return "application/octet-stream";
    else if (filename.endsWith(".htm")) return "text/html";
    else if (filename.endsWith(".html")) return "text/html";
    else if (filename.endsWith(".css")) return "text/css";
    else if (filename.endsWith(".js")) return "application/javascript";
    else if (filename.endsWith(".png")) return "image/png";
    else if (filename.endsWith(".gif")) return "image/gif";
    else if (filename.endsWith(".jpg")) return "image/jpeg";
    else if (filename.endsWith(".ico")) return "image/x-icon";
    else if (filename.endsWith(".xml")) return "text/xml";
    else if (filename.endsWith(".pdf")) return "application/x-pdf";
    else if (filename.endsWith(".zip")) return "application/x-zip";
    else if (filename.endsWith(".gz")) return "application/x-gzip";
    return "text/plain";
}

bool WiFiManager_ACNXD::handleFileRead(String path) {
    Serial.print(F("handleFileRead: "));
    Serial.println(path);
    
    // Agregar "/" al inicio si no existe
    if (!path.startsWith("/")) {
        path = "/" + path;
    }
    
    // Si termina en "/" o "/conf", agregar index.html
    if (path.endsWith("/") || path.endsWith("/conf")) {
        path += "index.html";
    }
    
    String contentType = getContentType(path);
    
    Serial.print(F("  Buscando: "));
    Serial.println(path);
    
    if (SPIFFS.exists(path)) {
        File file = SPIFFS.open(path, "r");
        if (file) {
            Serial.print(F("  ✓ Sirviendo archivo ("));
            Serial.print(file.size());
            Serial.print(F(" bytes, tipo: "));
            Serial.print(contentType);
            Serial.println(F(")"));
            
            server->streamFile(file, contentType);
            file.close();
            return true;
        }
    }
    
    Serial.println(F("  ✗ Archivo no encontrado"));
    return false;
}

void WiFiManager_ACNXD::generateDeviceName() {
    uint32_t chipId = ESP.getChipId();
    sprintf(deviceName, "ACNXD_%X", chipId);
    devicePassword = "123654" + String(chipId, HEX);
    
    Serial.print(F("Chip ID decimal: "));
    Serial.println(chipId);
    Serial.print(F("Chip ID hex: "));
    Serial.println(chipId, HEX);
    Serial.print(F("Nombre dispositivo: "));
    Serial.println(deviceName);
}

bool WiFiManager_ACNXD::begin() {
    Serial.println(F("\n=== WiFiManager ACNXD Iniciando ==="));
    
    if (!SPIFFS.begin()) {
        Serial.println(F("ERROR: No se pudo montar SPIFFS"));
        return false;
    }
    
    printSystemInfo();
    
    // Configurar rutas del servidor HTTP ANTES de iniciar
    setupBaseRoutes();
    
    // Iniciar el servidor HTTP
    server->begin();
    Serial.println(F("Servidor HTTP iniciado en puerto 80"));
    
    // Intentar cargar configuración
    if (!loadConfig()) {
        Serial.println(F("No hay configuración WiFi, iniciando en modo AP"));
        startAPMode();
        return false;
    }
    
    // Intentar conectar a WiFi
    if (tryConnectWiFi(30)) {
        wifiConnected = true;
        Serial.print(F("Conectado! IP: "));
        Serial.println(WiFi.localIP());
        
        // Iniciar mDNS
        if (MDNS.begin(deviceName)) {
            Serial.print(F("mDNS iniciado: "));
            Serial.print(deviceName);
            Serial.println(F(".local"));
            MDNS.addService("http", "tcp", 80);
        }
        
        return true;
    } else {
        Serial.println(F("No se pudo conectar, iniciando modo AP"));
        startAPMode();
        return false;
    }
}

bool WiFiManager_ACNXD::loadConfig() {
    if (!SPIFFS.exists("/config.t")) {
        Serial.println(F("Archivo config.t no existe"));
        return false;
    }
    
    File cFile = SPIFFS.open("/config.t", "r");
    if (!cFile) {
        Serial.println(F("Error abriendo config.t"));
        return false;
    }
    
    String configData = cFile.readString();
    cFile.close();
    
    Serial.print(F("Config leída: "));
    Serial.println(configData);
    
    // Parsear configuración (formato: ssid,password,uri,path,domain,nombre,clave,...)
    int commaPos[10];
    int commaCount = 0;
    int startPos = 0;
    
    // Encontrar todas las comas
    for (int i = 0; i < configData.length() && commaCount < 10; i++) {
        if (configData[i] == ',') {
            commaPos[commaCount++] = i;
        }
    }
    
    if (commaCount < 1) return false;
    
    // [0] SSID
    String ssidStr = configData.substring(0, commaPos[0]);
    
    // [1] Password
    String passStr = "";
    if (commaCount >= 1) {
        int endPos = (commaCount > 1) ? commaPos[1] : configData.length();
        passStr = configData.substring(commaPos[0] + 1, endPos);
    }
    
    // [2] URI (para backup)
    if (commaCount >= 2) {
        int endPos = (commaCount > 2) ? commaPos[2] : configData.length();
        backupURI = configData.substring(commaPos[1] + 1, endPos);
        backupURI.trim();
        Serial.print(F("Backup URI: "));
        Serial.println(backupURI);
    }
    
    // [4] Dominio (para backup)
    if (commaCount >= 4) {
        int endPos = (commaCount > 4) ? commaPos[4] : configData.length();
        backupDomain = configData.substring(commaPos[3] + 1, endPos);
        backupDomain.trim();
        Serial.print(F("Backup Domain: "));
        Serial.println(backupDomain);
    }
    
    // Construir URL completa de backup
    if (backupDomain.length() > 0 && backupURI.length() > 0) {
        // Asegurar que el dominio no tenga http:// al inicio
        String cleanDomain = backupDomain;
        cleanDomain.replace("http://", "");
        cleanDomain.replace("https://", "");
        
        // Construir URL
        backupURL = "http://" + cleanDomain;
        if (!backupURI.startsWith("/")) {
            backupURL += "/";
        }
        backupURL += backupURI;
        
        Serial.print(F("URL de Backup completa: "));
        Serial.println(backupURL);
    }
    
    // Asignar memoria para SSID y password
    ssid = (char*)malloc(ssidStr.length() + 1);
    password = (char*)malloc(passStr.length() + 1);
    strcpy(ssid, ssidStr.c_str());
    strcpy(password, passStr.c_str());
    
    Serial.print(F("SSID: "));
    Serial.println(ssid);
    
    return true;
}

bool WiFiManager_ACNXD::saveConfig(String data) {
    File configFile = SPIFFS.open("/config.t", "w");
    if (!configFile) {
        Serial.println(F("Error guardando configuración"));
        return false;
    }
    configFile.print(data);
    configFile.close();
    Serial.println(F("Configuración guardada"));
    return true;
}

bool WiFiManager_ACNXD::tryConnectWiFi(int maxAttempts) {
    Serial.print(F("Conectando a WiFi"));
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid, password);
    
    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < maxAttempts) {
        delay(500);
        Serial.print(".");
        attempts++;
    }
    Serial.println();
    
    return (WiFi.status() == WL_CONNECTED);
}

void WiFiManager_ACNXD::handleFileUpload() {
    HTTPUpload &upload = server->upload();
    
    if (upload.status == UPLOAD_FILE_START) {
        String filename = "/" + upload.filename;
        Serial.print(F("Upload Start: "));
        Serial.println(filename);
        
        if (SPIFFS.exists(filename)) {
            SPIFFS.remove(filename);
        }
        
        uploadFile = SPIFFS.open(filename, "w");
        
        if (!uploadFile) {
            Serial.println(F("Error abriendo archivo para escritura"));
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (uploadFile) {
            uploadFile.write(upload.buf, upload.currentSize);
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (uploadFile) {
            uploadFile.close();
            Serial.print(F("Upload End: "));
            Serial.print(upload.filename);
            Serial.print(F(" ("));
            Serial.print(upload.totalSize);
            Serial.println(F(" bytes)"));
        }
    }
}

void WiFiManager_ACNXD::startAPMode() {
    apMode = true;
    WiFi.mode(WIFI_AP);
    WiFi.softAPConfig(apIP, apIP, IPAddress(255, 255, 255, 0));
    WiFi.softAP(deviceName, devicePassword.c_str());
    
    // Iniciar servidor DNS para portal cautivo
    dnsServer = new DNSServer();
    dnsServer->setErrorReplyCode(DNSReplyCode::NoError);
    dnsServer->start(53, "*", apIP);
    
    Serial.println(F("\n=== MODO AP ACTIVO ==="));
    Serial.print(F("Red: "));
    Serial.println(deviceName);
    Serial.print(F("Password: "));
    Serial.println(devicePassword);
    Serial.print(F("IP: "));
    Serial.println(WiFi.softAPIP());
    Serial.println(F("DNS Captivo activo - cualquier URL redirige al portal"));
}

void WiFiManager_ACNXD::checkWiFiConnection() {
    if (apMode) return;
    
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println(F("WiFi desconectado, reconectando..."));
        WiFi.disconnect();
        WiFi.reconnect();
        
        int attempts = 0;
        while (WiFi.status() != WL_CONNECTED && attempts < 20) {
            delay(500);
            Serial.print(".");
            attempts++;
        }
        
        if (WiFi.status() == WL_CONNECTED) {
            Serial.println(F("\nReconectado!"));
        } else {
            Serial.println(F("\nError reconectando"));
        }
    }
}

void WiFiManager_ACNXD::setupOTA() {
    ArduinoOTA.setPort(8266);
    ArduinoOTA.setHostname(deviceName);
    ArduinoOTA.setPassword("acnxd2021");
    
    ArduinoOTA.onStart([]() {
        Serial.println(F("OTA: Iniciando actualización"));
    });
    
    ArduinoOTA.onEnd([]() {
        Serial.println(F("\nOTA: Finalizado"));
    });
    
    ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
        Serial.printf("OTA Progreso: %u%%\r", (progress / (total / 100)));
    });
    
    ArduinoOTA.onError([](ota_error_t error) {
        Serial.printf("OTA Error[%u]: ", error);
        if (error == OTA_AUTH_ERROR) Serial.println(F("Auth Failed"));
        else if (error == OTA_BEGIN_ERROR) Serial.println(F("Begin Failed"));
        else if (error == OTA_CONNECT_ERROR) Serial.println(F("Connect Failed"));
        else if (error == OTA_RECEIVE_ERROR) Serial.println(F("Receive Failed"));
        else if (error == OTA_END_ERROR) Serial.println(F("End Failed"));
    });
    
    ArduinoOTA.begin();
    Serial.println(F("OTA Habilitado"));
}

void WiFiManager_ACNXD::enableOTA(bool enable) {
    if (enable && !otaEnabled) {
        setupOTA();
        otaEnabled = true;
    }
    otaEnabled = enable;
}

void WiFiManager_ACNXD::handleOTA() {
    if (otaEnabled) {
        ArduinoOTA.handle();
    }
}

ESP8266WebServer* WiFiManager_ACNXD::getServer() {
    return server;
}

void WiFiManager_ACNXD::handleClient() {
    if (apMode && dnsServer) {
        dnsServer->processNextRequest();
    }
    server->handleClient();
    if (!apMode) {
        MDNS.update();
    }
}

void WiFiManager_ACNXD::setupBaseRoutes() {
    // Ruta raíz - intentar servir index.html desde SPIFFS
    server->on("/", [this]() {
        // Primero intentar leer desde SPIFFS
        if (handleFileRead("/index.html")) {
            return;
        }
        
        // Si no existe y estamos en modo AP, mostrar página de configuración
        if (apMode && !verifica_archivos_iniciales()) {
            sendResponse(responseHTML);
            return;
        }
        
        // Si no existe en modo STA, mostrar error
        sendResponse("index.html no encontrado", 404);
    });
    
    // Ruta para Upload de archivos
    server->on("/Upload", [this]() {
        sendResponse(uploadHTML);
    });
    
    // Ruta para recibir archivos subidos
    server->on("/admin_rec", HTTP_POST, [this]() {
        String html = HTML_1 + "<meta charset=\"utf-8\">" + HTML_2;
        html += "<h2>Archivo Cargado Correctamente</h2>";
        html += volver_html + HTML_3;
        sendResponse(html);
    }, [this]() {
        handleFileUpload();
    });
    
    // Portal cautivo / Manejador de rutas no encontradas
    server->onNotFound([this]() {
        Serial.print(F("onNotFound: "));
        Serial.println(server->uri());
        
        // PRIMERO: Verificar si no hay archivos iniciales en modo AP
        if (!verifica_archivos_iniciales()) {
            if (apMode && !server->uri().endsWith("/config.t")) {
                Serial.println(F("-> Mostrando página de configuración"));
                sendResponse(responseHTML);
                return;
            }
        }
        
        // SEGUNDO: Intentar servir el archivo solicitado desde SPIFFS
        if (handleFileRead(server->uri())) {
            Serial.println(F("-> Archivo servido desde SPIFFS"));
            return;
        }
        
        // TERCERO: Si estamos en modo AP, redirigir al portal (DNS cautivo)
        if (apMode) {
            Serial.print(F("Portal cautivo: redirigiendo "));
            Serial.print(server->uri());
            Serial.println(F(" -> página de configuración"));
            sendResponse(responseHTML);
            return;
        }
        
        // CUARTO: En modo STA, mostrar error 404
        String message = "File Not Found\n\n";
        message += "URI: " + server->uri() + "\n";
        message += "Method: " + String((server->method() == HTTP_GET) ? "GET" : "POST") + "\n";
        message += "Arguments: " + String(server->args()) + "\n";
        
        for (uint8_t i = 0; i < server->args(); i++) {
            message += " " + server->argName(i) + ": " + server->arg(i) + "\n";
        }
        
        Serial.print(message);
        sendCorsHeaders();
        server->send(404, "text/plain", message);
    });
    
    // Ruta para configuración WiFi
    server->on("/carga_config", [this]() {
        String data = server->arg("linea");
        if (saveConfig(data)) {
            sendResponse("Configuración guardada. Reinicia el dispositivo.");
        } else {
            sendResponse("Error guardando configuración", 500);
        }
    });
    
    // Ruta para reiniciar
    server->on("/reboot", [this]() {
        sendResponse("Reiniciando...");
        delay(500);
        ESP.restart();
    });
    
    // Ruta para resetear
    server->on("/Reset", [this]() {
        SPIFFS.format();
        sendResponse("Dispositivo reseteado. Busca la red " + String(deviceName));
        delay(500);
        ESP.restart();
    });
    
    // Ruta para listar archivos
    server->on("/Ver_archivos", [this]() {
        sendResponse(getFileList());
    });
    
    // Ruta para obtener voltaje
    server->on("/Voltaje", [this]() {
        sendResponse(String(ESP.getVcc()));
    });
    
    // Ruta para escanear redes WiFi
    server->on("/Redes_WIFI", [this]() {
        String html = "Escaneando redes...<br>";
        int n = WiFi.scanNetworks();
        
        if (n == 0) {
            html += "No se encontraron redes<br>";
        } else {
            html += String(n) + " redes encontradas:<br>";
            for (int i = 0; i < n; i++) {
                html += String(i + 1) + ": " + WiFi.SSID(i);
                html += " (" + String(WiFi.RSSI(i)) + " dBm)";
                html += (WiFi.encryptionType(i) == ENC_TYPE_NONE) ? " [Abierta]" : " [Segura]";
                html += "<br>";
            }
        }
        sendResponse(html);
    });
    
    // Información del sistema
    server->on("/Detalle_config", [this]() {
        String msg = "=== Información del Sistema ===<br><br>";
        msg += "Chip ID: " + String(ESP.getChipId(), HEX) + "<br>";
        msg += "Flash Size: " + String(ESP.getFlashChipSize()) + " bytes<br>";
        msg += "Free Heap: " + String(ESP.getFreeHeap()) + " bytes<br>";
        msg += "Vcc: " + String(ESP.getVcc()) + " mV<br>";
        
        if (!apMode) {
            msg += "WiFi RSSI: " + String(WiFi.RSSI()) + " dBm<br>";
            msg += "IP: " + WiFi.localIP().toString() + "<br>";
        }
        
        FSInfo fs_info;
        SPIFFS.info(fs_info);
        msg += "<br>Filesystem:<br>";
        msg += "Total: " + String(fs_info.totalBytes) + " bytes<br>";
        msg += "Usado: " + String(fs_info.usedBytes) + " bytes<br>";
        msg += "Libre: " + String(fs_info.totalBytes - fs_info.usedBytes) + " bytes<br>";
        
        sendResponse(msg);
    });
}

void WiFiManager_ACNXD::sendCorsHeaders(String origin) {
    if (server->hasHeader("Origin")) {
        String originValue = server->header("Origin");
        server->sendHeader("Access-Control-Allow-Origin", originValue);
        server->sendHeader("Access-Control-Allow-Headers", "Origin, X-Requested-With, Content-Type, Accept");
        server->sendHeader("Access-Control-Allow-Methods", "GET,POST,OPTIONS");
        server->sendHeader("Access-Control-Max-Age", "600");
    }
}

void WiFiManager_ACNXD::sendResponse(String msg, int code) {
    sendCorsHeaders();
    server->sendHeader("Connection", "close");
    server->send(code, "text/html", msg);
}

int WiFiManager_ACNXD::callURL(String url, String* response) {
    http.begin(client, url);
    http.setReuse(true);
    http.setUserAgent("ESP8266-ACNXD");
    
    int httpCode = http.GET();
    if (httpCode > 0) {
        if (httpCode == HTTP_CODE_OK) {
            *response = http.getString();
            http.end();
            return 0;
        } else {
            http.end();
            return 2;
        }
    } else {
        http.end();
        return 1;
    }
}

bool WiFiManager_ACNXD::saveFile(String nombre, String data) {
    File file = SPIFFS.open("/" + nombre, "a+");
    if (!file) {
        Serial.println("Error abriendo: " + nombre);
        return false;
    }
    file.print(data);
    file.close();
    return true;
}

bool WiFiManager_ACNXD::fileExists(String nombre) {
    return SPIFFS.exists("/" + nombre);
}

String WiFiManager_ACNXD::readFile(String nombre) {
    if (!fileExists(nombre)) return "";
    
    File file = SPIFFS.open("/" + nombre, "r");
    if (!file) return "";
    
    String content = file.readString();
    file.close();
    return content;
}

void WiFiManager_ACNXD::deleteFile(String nombre) {
    SPIFFS.remove("/" + nombre);
}

void WiFiManager_ACNXD::listFiles() {
    Serial.println(F("\n=== Archivos en SPIFFS ==="));
    Dir dir = SPIFFS.openDir("/");
    while (dir.next()) {
        Serial.print(dir.fileName());
        File f = dir.openFile("r");
        Serial.print(" - ");
        Serial.print(f.size());
        Serial.println(" bytes");
        f.close();
    }
}

String WiFiManager_ACNXD::getFileList() {
    String list = "";
    Dir dir = SPIFFS.openDir("/");
    while (dir.next()) {
        list += dir.fileName() + ",";
    }
    return list;
}

void WiFiManager_ACNXD::printSystemInfo() {
    Serial.println(F("\n=== Información del Sistema ==="));
    Serial.print(F("Chip ID: "));
    Serial.println(ESP.getChipId(), HEX);
    Serial.print(F("Flash Size: "));
    Serial.println(ESP.getFlashChipSize());
    Serial.print(F("Free Heap: "));
    Serial.println(ESP.getFreeHeap());
}

bool WiFiManager_ACNXD::isConnected() {
    return wifiConnected && (WiFi.status() == WL_CONNECTED);
}

bool WiFiManager_ACNXD::isAPMode() {
    return apMode;
}

String WiFiManager_ACNXD::getLocalIP() {
    if (apMode) {
        return WiFi.softAPIP().toString();
    }
    return WiFi.localIP().toString();
}

String WiFiManager_ACNXD::getDeviceName() {
    return String(deviceName);
}

long WiFiManager_ACNXD::getRSSI() {
    return WiFi.RSSI();
}

uint32_t WiFiManager_ACNXD::getVcc() {
    return ESP.getVcc();
}

String WiFiManager_ACNXD::getChipId() {
    return String(ESP.getChipId(), HEX);
}

String WiFiManager_ACNXD::getBackupURL() {
    return backupURL;
}

String WiFiManager_ACNXD::getBackupDomain() {
    return backupDomain;
}

String WiFiManager_ACNXD::getBackupURI() {
    return backupURI;
}
