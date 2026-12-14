# ✦ AI Square

<p align="center"><img src="docs/brand/ai-square-ring-2048.png" width="360" alt="AI Square"></p>

Asistente de productividad de escritorio en una Waveshare ESP32-S3-Touch-LCD-1.54. Imagen principal: un anillo de partículas que reacciona a la voz, al pensamiento y al movimiento de la placa. Voz y cerebro (OpenAI), con acceso a tu vault, a tus apps de Composio y control total de la placa.

## Puesta en marcha

1. Redes WiFi (lee las claves del Llavero, aprobás cada una en macOS):
   `python3 tools/cargar_wifi.py`
2. Claude: `ant auth login`
3. Voz: creá una clave en console.x.ai y guardala en `bridge/data/secrets.env` como `XAI_API_KEY=...`
4. Bridge: `bridge/.venv/bin/python bridge/bridge.py`

## Uso

| Gesto / botón | Qué hace |
|---|---|
| BOOT (botón del micrófono) | Cada toque apaga o prende el micrófono |
| Botón PLUS (GPIO 5) | Tocar sube el volumen, mantener lo baja |
| Botón del medio (GPIO 4) | Suspender (sueño profundo) / reactivar |
| Mantener apretada la pantalla | Hablarle, solo si el micrófono está prendido (soltar = envía) |
| Deslizar hacia abajo desde arriba | Panel: hora, WiFi, cerebro IA, batería, Bluetooth, modelo de IA, volumen, brillo y Suspender |
| Deslizar hacia arriba (desde abajo) en el panel | Cerrar el panel |
| Deslizar hacia arriba desde abajo | Centro de control: interruptores por conector (Vault, Gmail, Calendario, Granola, Mac, agentes), modos Todo / Foco / Privado y "Nueva charla" |
| Deslizar hacia la derecha | Hoy: agenda del día (Google Calendar) y, debajo, los avisos mudos. Un punto dorado indica avisos sin leer. Deslizar a la izquierda cierra |
| Imagen principal | `ui ring` (default, anillo de partículas), `ui mesh` (cara wireframe) o `ui bolsillo` por serial |
| Mover o girar la placa | La cara reacciona con inercia (giroscopio) |
| Sacudir | Se marea |

La silueta brilla en blanco en reposo, amarillo cuando escucha o habla, y un destello la recorre cuando piensa.

## Composio

En `bridge/data/secrets.env` completá `COMPOSIO_MCP_URL` (la URL del servidor MCP que armaste en Composio) y `COMPOSIO_API_KEY`, y reiniciá el bridge. Grok va a poder usar todas esas apps.

Desde la Mac: `curl -XPOST localhost:8788/say -d '{"text":"hola"}'`

## Firmware

`cd firmware && pio run -t upload`. Consola serie: `status`, `scan`, `wifilist`, `vol 0-100`, `mode human|eyes`, `expr <nombre>`, `ask <texto>`.
El firmware original quedó en `../backup_firmware/`.

## Actualizaciones por WiFi

La placa se actualiza sola desde los releases de GitHub, siempre con tu confirmación y con vuelta atrás automática si la versión nueva falla. Cómo funciona, comandos y **cómo recuperarla por USB si todo falla**: [`docs/OTA.md`](docs/OTA.md).

## Control de la placa por el agente

El agente usa la herramienta `placa` (API `POST http://<ip-placa>/cmd` con el token) para: escanear WiFi, activar Bluetooth y escanear dispositivos, leer sensores, batería y temperatura, cambiar volumen, brillo, micrófono, modelo, expresión, abrir el panel, suspender o reiniciar. Por seguridad no puede tocar redes guardadas, el token ni la dirección del bridge (eso solo por USB).

## Agentes de código

Pedile por voz que abra Claude Code (o Grok Build, si tenés su CLI `grok` instalada) en una carpeta de `~/Projects` con una tarea. AI Square confirma qué va a lanzar y, con tu sí, abre una Terminal nueva con el agente trabajando a la vista.

## Sin la Mac

El cerebro puede correr en un Worker de Cloudflare en vez de `bridge/bridge.py`. Pasos de `wrangler`, secretos y el comando `bridge https://…` de la placa: `worker/README.md`. `/poll` no habla: los avisos se leen deslizando a la derecha.

## Sin la placa

El paquete `host/` corre gestos, expresiones, el contrato del bridge y las tres caras propuestas, y vuelca PNGs de 240×240 en `docs/previews/`.

```bash
cd host
python3 -m pip install -r requirements.txt
python3 -m pytest -q
python3 poc.py
```

Mapa del render y por qué se siente lento: `docs/ARQUITECTURA.md`. Las tres caras: `docs/DISENO.md`. Composio y un agente de Cursor en la nube: `docs/INTEGRACIONES.md`.

## Imagen principal y nombre

El anillo lo dibuja `firmware/src/ring.h` (el mismo código sirve para la placa y para imágenes de alta resolución). En la placa se acumula en 240x240 con reparto bilineal entre píxeles (movimiento con precisión de subpíxel) y tramado ordenado al pasar a color de 16 bits, para sacarle el máximo a la pantalla.
Para regenerar las imágenes en 4096 px (sobre negro y con transparencia): `tools/ring_master.sh`. Vista previa en la Mac de lo que dibuja la placa: `tools/ring_preview.cpp`.
Nombre visible del dispositivo: **AI Square** (Bluetooth, hostname, red de configuración `AI-Square-Setup` con clave `aisquare1234`, panel y arranque).
