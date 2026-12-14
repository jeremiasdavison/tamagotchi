# Deskpet: mapa del repo y por qué la UI se siente lenta

Pantalla: Waveshare ESP32-S3-Touch-LCD-1.54, ST7789 **240×240**, RGB565. El firmware es un solo sketch, `firmware/src/main.cpp` (LVGL 8.4 + Arduino_GFX). El cerebro no está en la placa: es `bridge/bridge.py`, un HTTP en la Mac.

## Árbol

| Ruta | Rol |
|---|---|
| `firmware/platformio.ini` | ESP32-S3, 16 MB, PSRAM, LVGL 8.4, GFX 1.4.9, NimBLE, ArduinoJson |
| `firmware/include/lv_conf.h` | Color 16 bit, fuentes Montserrat 12/14/20/32, snapshot |
| `firmware/src/main.cpp` | Display, gestos, IMU, WiFi, API `/cmd`, malla de la cara, paneles LVGL |
| `firmware/src/audio.*` | ES7210 (mic) + ES8311 (parlante), I2S 16 kHz. `micLevel` / `spkLevel` alimentan la UI |
| `firmware/src/es7210.*`, `es8311.*` | Drivers de los codecs |
| `bridge/bridge.py` | STT/TTS, LLM (xAI, OpenAI o Anthropic), vault, recordatorios, `POST /say`, `GET /poll` |
| `bridge/mcp_link.py` | Sesión MCP persistente contra la URL de Composio |
| `tools/cargar_wifi.py` | Pasa redes del Llavero de macOS por USB. No corre en la nube |
| `host/` | Simulador y tests sin la placa. Ver abajo |

No hay un frontend web del aparato. La "UI" es el framebuffer de 240×240 más tres hojas LVGL (estado, control y hoy) que lo tapan.

## Cómo se dibuja un frame

1. `loop()` apunta a 30 fps (`now - lastFrame >= 33`).
2. `renderFrame()` elige la expresión y, si el panel y la hoja de uso están cerrados, llama a `drawSilhouette` + `drawOverlays` sobre el framebuffer de `Arduino_Canvas` (115 200 bytes, el canvas de LVGL apunta al mismo buffer).
3. `lv_obj_invalidate(faceCanvas)` marca **toda** la pantalla.
4. `lv_timer_handler()` copia el canvas en franjas de 60 filas (`SW * 60` píxeles, dos buffers DMA) y `flushCb` las manda por SPI con `draw16bitRGBBitmap`.

La malla se arma una vez (`buildMesh`). En cada frame se limpia el fondo, se proyectan los puntos, se hace un `fillRect` de 5×5 por punto iluminado y un `drawLine` por arista. LVGL después redibuja hora, batería, subtítulo y la pastilla de volumen encima.

Medición del simulador con semilla 1 (la placa usa `esp_random()`, así que la malla cambia en cada arranque):

| Dato | Valor |
|---|---|
| Puntos | 1120 |
| Aristas | 2706 (240 son rasgos) |
| `fillRect` 5×5 que pasan el umbral | 915 |
| `drawLine` que pasan el umbral | 2574 |
| Llamadas GFX por frame | **3489** |
| Píxeles limpiados | 57 600 |
| Bytes SPI si el canvas se invalida entero | **115 200** |
| `sinf`/`cosf` de la pose | 6 (están fuera del bucle de puntos) |
| Pares de "hilos" revisados | 2415 (70 partículas, O(n²)) |

Presupuesto de 30 fps: **33,3 ms**. Modelo (no es un trace de la placa): 0,05 µs por píxel de clear, más N µs por `fillRect`/`drawLine`, más 0,12 µs por byte de SPI.

- A 5 µs por primitiva (optimista): **34,2 ms**. Ya no entra, y falta el texto de LVGL.
- A 30 µs por primitiva (un `drawLine` corto virtual en Arduino_GFX): **121 ms**, cerca de 8 fps.

El raster en CPython de un frame tardó ~21 ms en esta máquina. Ese número no es la ESP32: ahí cada primitiva cruza una llamada virtual de GFX y después el SPI. El hecho medido, independiente del modelo, es el conteo: casi 3500 primitivas y un flush de toda la pantalla, cada frame, aunque la cara apenas respire.

## Entrada

- **Táctil CST816** por I2C, leído en el `loop` (no en un timer de LVGL). El driver de LVGL solo recibe el dedo cuando alguna hoja (estado, control u hoy) está abierta.
- Toque corto: `pat()` (rebote + expresión happy).
- Mantener ~450 ms quieto: push-to-talk, si el micrófono está prendido.
- Deslizar desde arriba: panel. Desde abajo: centro de control. Hacia la derecha: agenda de hoy y avisos.
- Los primeros 4 s se tiran (el CST816 manda basura al boot). Menos de 3 muestras o menos de 60 ms se considera fantasma.
- **BOOT (GPIO 0):** mute del mic. **GPIO 5:** volumen (toque sube, mantener baja). **GPIO 4:** suspende a deep sleep.
- **QMI8658:** el giroscopio empuja la cabeza con un resorte. Sacudir pone `dizzy`. Esa física está en el mismo `loop` que el render.

Bug de gestos, reproducido en `host/tests/test_gestures.py`: el `wake()` por deslizar hacia arriba es código muerto. Cualquier swipe con `|dy| > 40` retorna en "otros deslizamientos" antes de llegar a ese `if`.

## Cómo habla con el cerebro

La placa no abre TLS al modelo. `netTask` (núcleo 0) hace HTTP al bridge, puerto 8787, descubierto por mDNS `_deskpet._tcp` o por `bridge host:puerto` guardado en NVS.

| Método | Camino | Quién bloquea |
|---|---|---|
| `POST /listen` | PCM 16 kHz, hasta 12 s | `netTask` (el render sigue) |
| `POST /brain` | JSON de estado + texto | `netTask`, timeout 90 s |
| `GET /poll` | cada 15 s, bandeja de `/say` y recordatorios | `netTask`, timeout 30 s |
| `GET/POST /control` | al abrir el control y al tocar un interruptor | `netTask` |
| `GET /agenda` | al abrir "Hoy", luego cada 5 min | `netTask` |
| `POST /config` | cambio de modelo | `netTask` |
| `GET /audio/ID` | PCM de la voz | `playUrl` bloquea `netTask` hasta que termina el audio, así que durante la frase no hay poll |
| `POST /cmd` | el bridge le pega a la placa | el comando corre en el `loop` de la UI |

`/cmd` con `scan` o `blescan` llama a `WiFi.scanNetworks` / `NimBLEScan` **en el loop de la UI**. La cara se congela esos segundos. `apiRoute` espera esa respuesta hasta 20 s desde `netTask`.

Token: header `X-Deskpet-Token`. Localhost en el bridge no lo exige. Por remoto no se puede `wifiadd`, `token`, `bridge` ni `shot`.

## Otras causas de que se vea mal

- **Texto AA sobre una malla que se mueve.** Montserrat se mezcla cada frame con un fondo que cambió. Los glifos quedan turbios. Encima `fold()` le saca los tildes antes de mostrarlos, así que el texto en español sale sin acentos aunque la fuente los tenga.
- **La malla no es un personaje estable.** El jitter y la diagonal de cada triángulo salen de `esp_random()`. Cada boot es otra cara.
- **Prioridad de expresiones.** `listening` pisa todo (pasa a `curious`). `thinking` pisa la reacción, salvo mientras está hablando. Un `happy` de un toque no se ve si el modelo está pensando.
- **Dos UIs apiladas.** La cara es un raster propio y los paneles son flex-wrap de tarjetas de 106 px con Montserrat 12. En 240 px se lee apretado, y al animar el panel 280 ms la cara de abajo queda congelada en el último frame.
- **`String` dentro de `portENTER_CRITICAL`.** Copiar `resReply` bajo el spinlock puede allocar. Es un deadlock latente con el allocator del otro núcleo, no un redraw.
- **El README miente un comando.** Documenta `mode human|eyes` y `runCmd` no tiene `mode`. El test `test_readme_mode_command_is_not_implemented` lo deja fijo.

## Qué no se tocó en el firmware

El renderer de la placa sigue igual: sin hardware no hay forma seria de verificar un cambio de SPI o de LVGL. El reemplazo está medido en `host/` y las propuestas están en `docs/DISENO.md`. El paso siguiente, cuando haya placa, es un modo `ui mesh|bolsillo|modulo|cristal` con default `mesh`.

## Correr la prueba acá

```bash
cd host
python3 -m pip install -r requirements.txt
python3 -m pytest -q
python3 poc.py
```

`pytest` cubre gestos, prioridad de expresiones, el JSON de `/poll` (y el hecho de que una `card` sola hoy se descarta), el cuerpo de `POST /v1/agents`, la firma del webhook y el plan de lecturas de Composio. `poc.py` escribe `docs/previews/*.png` y `docs/previews/poc-report.json`.

En esta corrida: **32 tests, ok**. La sesión simulada fue: toque → `pat` / cara `happy`; swipe desde arriba → `panel_open`; swipe para cerrar → `panel_close`; mantener → `listen_start` y cara `curious`.

## Energía

`petTick` (una vez por segundo) elige un estado según el uso y `applyPower` ajusta todo junto:

| Estado | Cuándo | CPU | Pantalla | IMU | Red |
|---|---|---|---|---|---|
| activa | uso reciente (< 60 s), hablando, paneles abiertos | 240 MHz | brillo elegido, 33 ms por cuadro | 10 ms | `/poll` cada 15 s |
| reposo corto | 60 s sin uso | 160 MHz | brillo elegido, 66 ms por cuadro | 20 ms | `/poll` cada 30 s |
| reposo | 2 min sin uso (1 de noche) | 80 MHz | brillo mínimo, fondo quieto (se dibuja una vez y no se vuelve a enviar) | 60 ms | ninguna consulta |
| apagada | 8 min sin uso (4 de noche), solo con batería | 80 MHz | apagada | 80 ms | radio WiFi apagada |

Al despertar (toque, botón o sacudida) vuelve a 240 MHz, reconecta si hacía falta y consulta enseguida. Con el cable
(cargando) nunca se apaga la pantalla ni la radio. WiFi usa `WIFI_PS_MAX_MODEM`. Diagnóstico por serial:
`energia` (estado y por qué sigue "ocupada"), `inactivo <seg>` (simula tiempo sin uso), `apagar` (simula batería y 15 min).
