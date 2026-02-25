# ☕ Hervidor Inteligente — ESP32-S2 Mini

Control inteligente de un hervidor eléctrico doméstico mediante ESP32-S2 Mini, doble termistor NTC, SSR y control PID por fases, con interfaz web en tiempo real, detección automática de ebullición y horario nocturno.

---

## Todo es en base a que las resistencias 

- esto en base a un problema con el [hervidor](https://www.mercadolibre.cl/hervidor-de-agua-termo-electrico-agua-hervidor-68-litros/up/MLCU3155747214) ya que la resistencia con la que vienen estos hervidores fallan mucho dado que no tienen limite ni control de calefaccion.
con este proyecto el elemento calefactor esta bien y protegido.

[Resistencia Aliexpress](https://es.aliexpress.com/item/32760486860.html?spm=a2g0o.order_list.order_list_main.83.690b194dW7rTvO&gatewayAdapt=glo2esp)

[referencia](https://es.aliexpress.com/w/wholesale-Elemento-Calentador-de-banda-delgada-para-electrod.html?spm=a2g0o.detail.search.0)

----
## 📋 Características

- ✅ **Doble termistor NTC** (GPIO4 y GPIO5) para lectura redundante de temperatura
- ✅ **Control PID** de la resistencia calefactora mediante SSR (relé de estado sólido)
- ✅ **Dos fases de operación**: calentamiento rápido (FASE 1) y mantenimiento (FASE 2)
- ✅ **Detección automática de ebullición** por plateau térmico y estabilidad
- ✅ **SSR siempre ON en modo mantenimiento** — el bimetálico interno regula ~160°C
- ✅ **Auto-reinicio** tras 2 minutos detenido
- ✅ **Horario nocturno** configurable (no opera entre horas definidas)
- ✅ **Bypass temporal del horario** desde la interfaz web
- ✅ **Sincronización NTP** (UTC-3 por defecto)
- ✅ **Protección hardware** con retardo de 5 segundos (evita falsos disparos)
- ✅ **Interfaz web responsive** con gráfico en tiempo real (WebSocket)
- ✅ **API REST completa** + endpoint `/api/estados`
- ✅ **Persistencia de configuración** en LittleFS
- ✅ **Log de eventos** y backup a servidor HTTP
- ✅ **Portal cautivo WiFiManager** para configuración inicial
- ✅ **OTA** activable desde la web
- ✅ **PWA** (Progressive Web App) con service worker

---

## 🔧 Hardware

### Placa principal

| Parámetro      | Valor                          |
|----------------|--------------------------------|
| Modelo         | **Lolin ESP32-S2 Mini**        |
| SoC            | ESP32-S2 (Xtensa LX7, 240 MHz) |
| Flash          | 4 MB                           |
| RAM            | 320 KB SRAM                    |
| USB            | USB-C nativo (USB OTG)         |
| Dimensiones    | 34.3 × 25.4 mm                 |
| Alimentación   | 5V via USB-C                   |

### Esquema de pines utilizados

| GPIO  | Función                          | Descripción                                        |
|-------|----------------------------------|----------------------------------------------------|
| GPIO4 | ADC1_CH3 — Termistor 1           | NTC lado positivo de la resistencia calefactora    |
| GPIO5 | ADC1_CH4 — Termistor 2           | NTC lado negativo de la resistencia calefactora    |
| GPIO3 | SSR control                      | HIGH = resistencia activa, LOW = apagada           |
| GPIO15| LED de estado                    | LED integrado S2 Mini                              |

### Circuito termistor NTC (×2, idénticos)

```
3.3V ──── R_SERIE (24 kΩ) ──── GPIO (ADC) ──── NTC ──── GND
```

El ADC mide el punto medio del divisor de tensión. A mayor temperatura, el NTC baja su resistencia y sube el voltaje en el ADC.

**Fórmula de conversión (Steinhart-Hart simplificada con β):**

```
rNTC      = R_SERIE * Vout / (Vcc - Vout)
steinhart = ln(rNTC / R_NOM) / BETA + 1 / T_NOM
T (°C)    = (1 / steinhart) - 273.15
```

| Parámetro   | Valor       | Nota                                        |
|-------------|-------------|---------------------------------------------|
| R_SERIE     | 24 000 Ω    | Resistencia en serie                        |
| R_NOM       | 650 000 Ω   | Valor calibrado a temperatura ambiente      |
| β (BETA)    | 3950        | Coeficiente del termistor                   |
| T_NOM       | 298.15 K    | 25°C en Kelvin                              |
| ADC_SAMPLES | 16          | Promedio de lecturas para reducir ruido     |
| ADC_MAX     | 4095        | Resolución 12 bits                          |

> **Nota de calibración:** El valor nominal del NTC en el datasheet es 100 kΩ, pero la medición real a temperatura ambiente arrojó ~650 kΩ. Se usa este valor calibrado para lecturas precisas.

---

## ⚙️ Lógica de operación

### Dos fases de calentamiento

#### FASE 1 — Calentamiento rápido (PID)
- El PID usa `cfgSetpoint` (~230°C por defecto) como objetivo
- El SSR se activa en pulsos proporcionales al output del PID
- La resistencia calefactora principal calienta el agua rápidamente
- Se mantiene hasta detectar la **ebullición por plateau**

#### FASE 2 — Mantenimiento (SSR ON continuo)
- Cuando se detecta ebullición, `modoMantenimiento = true`
- El SSR permanece **siempre ON**
- La resistencia de mantenimiento tiene un **bimetálico interno** que regula ~160°C autónomamente
- Si la temperatura cae por debajo de `cfgTempReheat` (140°C) → vuelve a FASE 1

### Detección de ebullición

Se usan dos métodos en paralelo:

| Método        | Condición                                                                 | Tiempo |
|---------------|---------------------------------------------------------------------------|--------|
| **Estabilidad** | T ≥ `cfgTempMantenimiento - 10°C` y PID output < 0.85 con variación < 1°C | 30 s   |
| **Plateau**   | PID output ≥ 0.85 (SSR al máximo) pero T no sube más de 2°C              | 60 s   |

Ambos métodos activan FASE 2 con SSR ON.

### Control PID (ciclo time-proportional)

No se usa PWM analógico. El SSR se enciende durante `onTime` ms dentro de un ciclo de `cfgPeriod` ms:

```
|<————————— cfgPeriod (5000 ms) —————————>|
|████████████░░░░░░░░░░░░░░░░░░░░░░░░░░░░|
  <-onTime->   <———————offTime——————>
   SSR ON              SSR OFF

onTime = pidOutput × cfgPeriod
```

### Protecciones

| Protección        | Umbral default | Comportamiento                                                       |
|-------------------|----------------|----------------------------------------------------------------------|
| Límite software   | 240°C          | Apaga SSR, PID sigue activo (solo en FASE 1)                         |
| Límite hardware   | 249°C          | Apaga SSR + detiene sistema, solo si supera el límite **5 s continuos** |
| Lectura inválida  | ±15°C cambio   | Descarta la lectura, usa la última válida                            |
| Auto-reinicio     | 2 min detenido | Reinicia FASE 1 automáticamente                                      |

---

## 📦 Particiones Flash (4 MB)

```
nvs        data  nvs     0x9000    0x5000   (20 KB)
otadata    data  ota     0xe000    0x2000   (8 KB)
app0       app   ota_0   0x10000   0x1F0000 (1.94 MB)
littlefs   data  spiffs  0x200000  0x200000 (2 MB)
```

---

## 🚀 Instalación

### Requisitos

- [PlatformIO](https://platformio.org/) (extensión VS Code o CLI)
- Python 3.x
- ESP32-S2 Mini conectado via USB-C

### 1. Compilar y subir firmware

```bash
~/.platformio/penv/bin/pio run -t upload
```

### 2. Subir el filesystem (interfaz web)

```bash
~/.platformio/penv/bin/pio run -t uploadfs
```

> ⚠️ Subir el filesystem es necesario la primera vez y cada vez que se modifiquen archivos en `/data`

### 3. Monitor serial

```bash
~/.platformio/penv/bin/pio device monitor
# Baudrate: 115200
```

---

## 📡 Configuración inicial (WiFi)

1. Al encender por primera vez, el ESP32 arranca en **modo AP**
2. Conectarse a la red `ACNXD_XXXXXXX` (contraseña: `123654XXXXXXX`)
3. Abrir `http://192.168.4.1` en el navegador
4. Configurar las credenciales WiFi
5. El dispositivo se reinicia y se conecta a la red configurada
6. La IP asignada aparece en el serial y en la interfaz web

---

## 🌐 API REST

### Estado del sistema

#### `GET /status`

```json
{
  "temp1": 158.3,
  "temp2": 161.1,
  "temp_max1": 162.0,
  "temp_max2": 163.5,
  "ssr_active": true,
  "pid_output": 100,
  "setpoint": 230.0,
  "limite_seg": 240.0,
  "limite_hw": 249.0,
  "sistema_activo": true,
  "ebullicion": false,
  "modo_mantenimiento": true,
  "manual_mode": false,
  "autoreinicio_seg": -1,
  "contador_ebulliciones": 3,
  "ultima_ebullicion_temp": 161.4,
  "bloqueado_horario": false,
  "horario_activo": true,
  "hora_bloqueo_inicio": 0,
  "hora_bloqueo_fin": 7,
  "hora_actual": "14:32:55",
  "ntp_sync": true,
  "bypass_horario": false,
  "bypass_resta_min": 0,
  "uptime": 3600,
  "free_heap": 180000,
  "disk_free": 1800000,
  "wifi_rssi": -52,
  "wifi_mode": "STA",
  "wifi_ip": "192.168.1.105"
}
```

#### `GET /api/estados`
Estado completo en formato extendido (compatible con integraciones externas como Alexa / Matter).

---

### Control de calentamiento

| Endpoint                  | Descripción                              |
|---------------------------|------------------------------------------|
| `GET /iniciar`            | Inicia FASE 1 (calentamiento PID)        |
| `GET /detener`            | Detiene el sistema, SSR OFF              |
| `GET /force_ssr?estado=1` | Fuerza SSR ON/OFF (modo manual)          |
| `GET /auto_mode`          | Vuelve al modo automático                |

---

### Configuración PID y umbrales

#### `GET /set_valores`

| Parámetro            | Rango          | Descripción                              |
|----------------------|----------------|------------------------------------------|
| `setpoint`           | 20 – 249 °C    | Temperatura objetivo FASE 1 (PID)        |
| `limiteSeg`          | 50 – limHW °C  | Límite soft (solo FASE 1)                |
| `limiteHW`           | 100 – 300 °C   | Límite hardware (requiere 5 s continuos) |
| `kp`                 | float          | Ganancia proporcional PID                |
| `ki`                 | float          | Ganancia integral PID                    |
| `kd`                 | float          | Ganancia derivativa PID                  |
| `period`             | 200 – 30000 ms | Período del ciclo PID                    |
| `tempMantenimiento`  | 50 – 200 °C    | Referencia temperatura de mantenimiento  |
| `tempReheat`         | 50 – tempMant  | Umbral para volver a FASE 1              |

---

### Horario nocturno

| Endpoint                                        | Descripción                                  |
|-------------------------------------------------|----------------------------------------------|
| `GET /set_horario?inicio=0&fin=7&activo=1`      | Configura el bloqueo nocturno                |
| `GET /get_horario`                              | Obtiene configuración actual del horario     |
| `GET /bypass_horario?horas=N`                   | Bypass temporal (0 = cancelar, máx 12 h)     |

---

### Logs y archivos

| Endpoint                                 | Descripción                          |
|------------------------------------------|--------------------------------------|
| `GET /get_log`                           | Descarga log CSV                     |
| `GET /clear_log`                         | Borra el log                         |
| `GET /load_file?file=nombre.txt`         | Lee un archivo del filesystem        |
| `GET /Borrar_file?file=nombre.txt`       | Borra un archivo del filesystem      |
| `GET /set_backup_server?url=http://...`  | Configura servidor de backup         |

---

### OTA

| Endpoint            | Descripción       |
|---------------------|-------------------|
| `GET /OTA?enable=1` | Activa OTA        |
| `GET /OTA?enable=0` | Desactiva OTA     |

- Host: `ACNXD_XXXXXXX.local` · Puerto: `3232` · Password: `acnxd2021`

---

## 📊 Archivos en LittleFS

| Archivo                | Contenido                                         |
|------------------------|---------------------------------------------------|
| `config_hervidor.txt`  | Configuración PID, umbrales, horario (12 campos)  |
| `temp_log.txt`         | Log CSV de temperaturas y eventos                 |
| `backup_server.txt`    | URL del servidor de backup                        |
| `config.t`             | Credenciales WiFi (gestionado por WiFiManager)    |

**Formato `config_hervidor.txt`:**
```
setpoint_calor,limiteSeg,Kp,Ki,Kd,period,limiteHW,horaInicio,horaFin,horarioActivo,tempMantenimiento,tempReheat
230.00,240.00,0.6000,0.0800,0.1500,5000,249.00,0,7,1,160.00,140.00
```

---

## 🖥️ Interfaz Web

Acceder desde el navegador a `http://<IP_DEL_ESP32>/`

### Badges de estado

| Badge                          | Condición                                  |
|--------------------------------|--------------------------------------------|
| 🌙 Bloqueado horario           | Dentro del horario nocturno activo         |
| ♨️ Mantenimiento (SSR ON)      | FASE 2 activa                              |
| ♨️ Agua lista                  | Ebullición detectada                       |
| �� Calentando al máximo        | FASE 1, PID ≥ 85%                          |
| ▶ Calentando                   | FASE 1, PID < 85%                          |
| 🔧 Manual                      | Modo manual activo                         |
| ⏹ Detenido                    | Sistema inactivo                           |
| ⏱ Bypass activo: XX min        | Bypass horario con cuenta regresiva        |

---

## 🔍 Diagnóstico

### Serial Monitor (115200 baud)

```
🌡 T1: 158.3°C  T2: 161.1°C  SSR: ON  PID: 1.00
⚠ LIMITE SEG: T=240.5°C ≥ 240.0°C → SSR OFF (PID sigue activo)
⚠ LIMITE HW: T=249.1°C ≥ 249.0°C → esperando 5s...
🚨 EMERGENCIA HW: T=250.0°C ≥ 249.0°C por 5s → SSR OFF + sistema detenido
♨️ EBULLICION detectada (plateau): T=161.2°C → modo mantenimiento ON
🔄 REHEAT: T=138.5°C < 140.0°C → volviendo a FASE 1
```

### Eventos en el log

```
millis,EVENT,EBULLICION,161.2,160.0
millis,EVENT,EMERGENCIA_HW,250.0,249.0
millis,EVENT,REHEAT,138.5,160.0
millis,CONFIG_CHANGE,230.00,240.00
```

---

## 🛠️ Resolución de problemas

| Síntoma | Causa probable | Solución |
|---------|---------------|----------|
| Temperaturas muy altas o bajas | R_NOM descalibrado | Medir resistencia del NTC a 25°C y actualizar `#define R_NOM` |
| Sistema se detiene inesperadamente | Pico de temperatura supera cfgLimiteHW 5 s | Aumentar `cfgLimiteHW` o revisar termistor |
| Ebullición no detectada | Bimetálico no actúa / plateau muy lento | Ajustar `PLATEAU_TIEMPO` o verificar la resistencia |
| Interfaz web no carga | Filesystem no subido | Ejecutar `pio run -t uploadfs` |
| WiFi no conecta | Credenciales incorrectas | Conectarse al AP y reconfigurar |
| Setpoint no guarda > 200°C | Firmware desactualizado | Recompilar y subir firmware |

---

## 📐 Parámetros por defecto

| Parámetro                 | Valor    | Descripción                              |
|---------------------------|----------|------------------------------------------|
| `TEMP_SETPOINT_CALOR`     | 230°C    | Setpoint PID para FASE 1                 |
| `TEMP_MANTENIMIENTO`      | 160°C    | Referencia temperatura de mantenimiento  |
| `TEMP_LIMITE_SEGURIDAD`   | 240°C    | Límite soft (apaga SSR, PID continúa)    |
| `TEMP_LIMITE_HW_DEFAULT`  | 249°C    | Límite hardware (detiene todo tras 5 s)  |
| `cfgTempReheat`           | 140°C    | Umbral para volver a FASE 1              |
| `KP`                      | 0.6      | Ganancia proporcional                    |
| `KI`                      | 0.08     | Ganancia integral                        |
| `KD`                      | 0.15     | Ganancia derivativa                      |
| `PERIOD_PID`              | 5000 ms  | Período del ciclo PID                    |
| `AUTO_REINICIO_TIEMPO`    | 120 s    | Tiempo detenido antes de auto-reinicio   |
| `cfgHoraBloqueoInicio`    | 0:00     | Inicio del horario nocturno              |
| `cfgHoraBloqueoFin`       | 7:00     | Fin del horario nocturno                 |
| `NTP_OFFSET`              | -10800 s | UTC-3                                    |

---

## 🔐 Seguridad

- Cambiar contraseña del AP en `WiFiManager_ACNXD.cpp` (`devicePassword`)
- Cambiar contraseña OTA (`acnxd2021`) en el mismo archivo
- No exponer el puerto 80 del ESP32 a Internet sin autenticación adicional

---

## 📄 Licencia

Proyecto desarrollado por **ACNXD** — Febrero 2026

---

## 📚 Referencias

- [Lolin S2 Mini Pinout](https://www.wemos.cc/en/latest/s2/s2_mini.html)
- [ESP32-S2 Datasheet](https://www.espressif.com/sites/default/files/documentation/esp32-s2_datasheet_en.pdf)
- [ESP32 Arduino Core](https://github.com/espressif/arduino-esp32)
- [ESPAsyncWebServer](https://github.com/me-no-dev/ESPAsyncWebServer)
- [ArduinoJson](https://arduinojson.org/)
- [LittleFS ESP32](https://github.com/lorol/LITTLEFS)

---

## 📷 Galería

### Fecha de compra 12 Septiempbre 2025 - falla del hervidor en noviembre

| | |
|---|---|
| ![](imagenes/IMG_20250912_211226539_HDR.jpg) | ![](imagenes/IMG_20250912_211229970_HDR.jpg) |

### Diciembre 2025 — Recambio inicial contra el anterior, fecha de compra 

| | |
|---|---|
| ![](imagenes/IMG_20251227_150319862_HDR.jpg) | ![](imagenes/IMG_20251227_150333460_HDR.jpg) |

### Febrero 2026 — a solo 2 meces se quemo en su circunferencia por falta de contacto y falta de restriccion en el elemento calefactor.  

| | |
|---|---|
| ![](imagenes/IMG_20260221_215827177_HDR.jpg) | ![](imagenes/IMG_20260221_215830974_HDR.jpg) |
| ![](imagenes/IMG_20260221_215837743_HDR.jpg) | ![](imagenes/IMG_20260221_215851614_HDR.jpg) |

### Febrero 2026 — Resultado final, algo burdo pero funcional, 2 termistores, un ssr de 40A y una fuente de poder de un cargador para celulares.

| | |
|---|---|
| ![](imagenes/IMG_20260222_025433475_HDR.jpg) | ![](imagenes/IMG_20260222_025437513_HDR.jpg) |
| ![](imagenes/IMG_20260222_025443919_HDR.jpg) | |





