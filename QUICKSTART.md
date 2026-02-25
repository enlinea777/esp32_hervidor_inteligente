# 🚀 Guía Rápida de Inicio

## Conexiones Rápidas

```
Sensor DS18B20:
├─ VCC  → 3.3V
├─ GND  → GND
└─ DATA → GPIO 5 (+ resistencia 4.7kΩ pull-up a 3.3V)

Ventilador 4 hilos (12V):
├─ +12V → Fuente externa 12V
├─ GND  → GND común
├─ PWM  → GPIO 18
└─ TACH → GPIO 23
```

## Compilar y Subir

```bash
# 1. Compilar
pio run

# 2. Subir firmware
pio run --target upload

# 3. Subir archivos web
pio run --target uploadfs

# 4. Monitor serial
pio device monitor
```

## Primera Configuración

1. **Conectar al AP del ESP32:**
   - Red: `ACNXD_XXXXXXX`
   - Password: `123654XXXXXXX`

2. **Abrir navegador:**
   - URL: `http://192.168.4.1`

3. **Configurar WiFi:**
   - Ir a configuración
   - Introducir SSID y password de tu red
   - Reiniciar dispositivo

4. **Acceder por red local:**
   - Buscar IP en monitor serial
   - O usar: `http://ACNXD_XXXXXXX.local`

## Endpoints Esenciales

```bash
# Ver estado
http://IP_DEL_ESP32/status

# Configurar umbrales
http://IP_DEL_ESP32/set_valores?min=25&max=28&maxExtreme=35&speed=180

# Activar OTA
http://IP_DEL_ESP32/OTA?enable=1

# Control manual ventilador
http://IP_DEL_ESP32/force_ventilador?estado=1&speed=200

# Modo automático
http://IP_DEL_ESP32/auto_mode

# Calibrar sensor
http://IP_DEL_ESP32/set_calibration?offset=0.5

# Ver log
http://IP_DEL_ESP32/get_log

# Borrar log
http://IP_DEL_ESP32/clear_log
```

## Valores por Defecto

```ini
Temperatura mínima:  25°C (apaga ventilador)
Temperatura máxima:  28°C (enciende ventilador)
Temperatura extrema: 35°C (ventilador 100%)
Velocidad PWM:       180/255 (~70%)
Lectura temp:        cada 10 segundos
Lectura RPM:         cada 1 segundo
Log guardado:        cada 10 segundos
```

## Actualización OTA

```bash
# 1. Activar OTA desde web
http://IP_DEL_ESP32/OTA?enable=1

# 2. Desde PlatformIO
pio run --target upload --upload-port ACNXD_XXXXXXX.local

# 3. Desde Arduino IDE
- Tools → Port → ACNXD_XXXXXXX at IP_ADDRESS
- Upload
- Password: acnxd2021
```

## Troubleshooting Rápido

❌ **Ventilador no arranca**
→ Aumentar velocidad: `/set_valores?speed=200`
→ Verificar conexión GPIO 18

❌ **Sin lectura temperatura**
→ Verificar resistencia pull-up 4.7kΩ
→ Calibrar: `/set_calibration?offset=X`

❌ **No lee RPM**
→ Verificar conexión GPIO 23
→ Verificar que ventilador tiene señal TACH

❌ **WiFi no conecta**
→ Resetear: `/Reset`
→ Reconfigurar en modo AP

❌ **OTA no funciona**
→ Activar: `/OTA?enable=1`
→ Verificar en misma red
→ Password: acnxd2021

## Monitor Serial (115200 baud)

Salida típica:
```
🌡  Temp: 26.50°C | Ventilador: ON | RPM: 1450
🚀 KICK-START: Impulso inicial 100%
✓ Kick-start completado - velocidad ajustada
```

## LED de Estado (GPIO 22)

- 🟢 **Apagado:** Todo OK
- 🔴 **Encendido:** Error sensor

## Archivos de Configuración

Ubicación: LittleFS root (`/`)

```
config.t          - WiFi y backup (SSID,PASS,...)
config_temp.txt   - Umbrales (min,max,extreme,speed)
calibration.txt   - Offset calibración
temp_log.txt      - Log de temperaturas
backup_server.txt - URL servidor backup
```

## Ejemplos de API

### Python
```python
import requests

# Estado
r = requests.get('http://192.168.1.100/status')
print(r.json())

# Configurar
r = requests.get('http://192.168.1.100/set_valores',
                 params={'min': 25, 'max': 28, 'speed': 180})
```

### curl
```bash
# Estado
curl http://192.168.1.100/status

# Configurar
curl "http://192.168.1.100/set_valores?min=25&max=28&speed=180"

# Control manual
curl "http://192.168.1.100/force_ventilador?estado=1&speed=200"
```

### JavaScript
```javascript
// Estado
fetch('http://192.168.1.100/status')
  .then(r => r.json())
  .then(data => console.log(data));

// Configurar
fetch('http://192.168.1.100/set_valores?min=25&max=28&speed=180')
  .then(r => r.json())
  .then(data => console.log(data));
```

## Backup Automático

Configurar servidor de backup:
```bash
curl "http://192.168.1.100/set_backup_server?url=http://mi-servidor.com/api/logs"
```

El ESP32 enviará automáticamente el log cuando el espacio libre < 50KB.

Headers enviados:
- `Content-Type: text/plain`
- `X-Device-ID: CHIP_ID`

Formato del log:
```csv
timestamp,temperatura,ventilador,rpm
12345,26.5,1,1450
12355,26.6,1,1452
```

## Referencias Rápidas

- 📖 [README completo](README.md)
- 📋 [Detalles de migración](MIGRACION.md)
- 🔧 [ESP32 Arduino Core](https://docs.espressif.com/projects/arduino-esp32/)
- 🌡️ [DS18B20 Datasheet](https://datasheets.maximintegrated.com/en/ds/DS18B20.pdf)

---

**¿Problemas?** Revisa el monitor serial y el LED de estado.

**¿Mejoras?** Edita y recompila con `pio run --target upload`.

**¡Sistema listo para usar!** 🎉
