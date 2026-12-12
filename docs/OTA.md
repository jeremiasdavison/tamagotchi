# Actualizaciones por WiFi (OTA) con vuelta atrás

## Cómo funciona

1. **CI** (`.github/workflows/firmware.yml`): cada push a `main` compila el firmware y publica un release `fw-<n>` con `firmware.bin`, `firmware.bin.sha256` y `firmware.json` (versión, build, commit, SHA-256, tamaño, cambios). El repo es público, así que la placa baja sin credenciales.
2. **Buscar**: `actualizar` (consola serie, `POST /cmd`, o la herramienta `actualizar_firmware` del agente) baja `firmware.json` del último release y anuncia versión y cambios. No instala nada.
3. **Instalar**: `actualizar instalar <codigo>` (el código son los 8 primeros caracteres del SHA-256 anunciado). Baja el `.bin` por HTTPS a la partición OTA libre (`app0`/`app1`), calcula el SHA-256 mientras escribe, **y solo si coincide con el manifiesto** activa la partición y reinicia.
4. **Periodo de prueba**: la versión nueva arranca en estado `PENDING_VERIFY`. Se marca válida (`esp_ota_mark_app_valid_cancel_rollback`) solo si sostiene 8 s seguidos WiFi + pantalla (frames renderizando) + respuesta del cerebro (Worker o bridge), dentro de 90 s.
5. **Vuelta atrás**: si no pasa la prueba en 90 s, si se cuelga (el loop principal está vigilado por el watchdog de tareas, 20 s), o si se reinicia por cualquier motivo antes de validarse (corte, panic, `reiniciar`), el bootloader marca la imagen como abortada y arranca la versión anterior. El bootloader del core (arduino-esp32 2.x / IDF 4.4) trae `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=1`; no hace falta código manual. Una versión descartada no se vuelve a ofrecer (hay que forzarla por USB).

El agente **no instala sin confirmación**: la herramienta le exige anunciar versión y cambios y esperar el "sí" de Jeremías, y por `/cmd` la instalación remota rechaza cualquier código que no sea el del anuncio vigente (la oferta vence a los 15 min). Por USB se puede instalar directo.

## Comandos

| Comando | Qué hace |
|---|---|
| `actualizar` / `actualizar buscar` | Busca y anuncia (no instala) |
| `actualizar instalar <codigo>` | Instala lo anunciado |
| `actualizar estado` | Versión, partición, si está a prueba, último resultado |
| `actualizar revertir` | Vuelve a la versión de la otra partición |
| `actualizar url <url>` (solo USB) | Cambia el manifiesto (pruebas); sin argumento, vuelve al de GitHub |
| `actualizar instalar forzar` (solo USB) | Reinstala una versión descartada |

## Seguridad

Quien pueda publicar un release en este repo decide qué corre la placa; TLS autentica a GitHub y el SHA-256 protege la descarga, pero no hay firma de la imagen. Mantené `main` protegido (PR + revisión). El primer firmware con OTA hay que flashearlo por USB.

## Si todo falla: recuperar por USB

La vuelta atrás cubre versiones que arrancan mal. Si la placa igual queda muerta (por ejemplo, si se corrompe el bootloader o la tabla de particiones):

1. Conectala por USB-C. Si no aparece el puerto, mantené **BOOT** (botón del lado) apretado mientras la conectás: entra en modo descarga.
2. `cd firmware && pio run -t upload` reescribe bootloader, tabla de particiones y app. Los datos (WiFi guardado, token) quedan.
3. Si querés dejarla de fábrica: `pio run -t erase` y después `pio run -t upload` (hay que volver a cargar WiFi, `bridge` y `token` por serie).
4. Sin PlatformIO: bajá `firmware.bin` del último release y `esptool.py --chip esp32s3 write_flash 0x10000 firmware.bin` (solo la app; para bootloader y particiones usá el comando de arriba).
