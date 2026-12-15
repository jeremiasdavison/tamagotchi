# Dictado por Bluetooth

Mantené apretada la pantalla de la placa, hablá (hasta 1 minuto) y el texto se escribe
donde esté el cursor de la computadora. La transcripción corre en la computadora
(faster-whisper): no usa APIs ni tokens. No necesita WiFi.

## En la placa (una sola vez)

El firmware ya tiene que incluir el dictado (`cd firmware && pio run -t upload`).
Por consola serie:

```
dictado on
mic on
```

Queda guardado. Si la placa ya se configuró desde otra computadora, no hace falta repetirlo.

## En vivo o al soltar

Por defecto es **en vivo**: la placa manda el audio mientras hablás y la Mac escribe cada tramo en la
primera pausa (cada ~2,5 s o más), sin esperar a que sueltes. Por consola serie:

```
dictado vivo     # en vivo (default)
dictado final    # graba todo, manda al soltar y transcribe junto
```

## En la Mac

Necesita Python 3.9 o más nuevo. Desde la carpeta del repo:

```bash
python3 -m venv .venv-dictado
.venv-dictado/bin/pip install -r tools/requirements-dictado.txt
.venv-dictado/bin/python tools/dictado.py
```

La primera vez descarga el modelo de voz (unos 480 MB). macOS va a pedir permisos para la
app desde la que lo corrés (Terminal): **Bluetooth** y, en Ajustes > Privacidad y
seguridad, **Accesibilidad** (para pegar el texto).

## Que arranque solo (Mac)

Para no correr el programa cada vez, dejalo como servicio en segundo plano. Se inicia al abrir sesión,
se reinicia si se cae y se reconecta solo cuando la placa aparece:

```bash
bash tools/dictado_mac_autoinicio.sh instalar      # opciones: --modelo base, --enter
bash tools/dictado_mac_autoinicio.sh estado        # ver si corre (y las últimas líneas del log)
bash tools/dictado_mac_autoinicio.sh quitar
```

El instalador imprime el programa de Python al que hay que darle **Accesibilidad** y **Bluetooth** en
Ajustes > Privacidad y seguridad (una sola vez). Log: `~/Library/Logs/ai-square-dictado.log`.

## En Windows

```powershell
pip install -r tools/requirements-dictado.txt
python tools/dictado.py
```

## Opciones

| Opción | Para qué |
|---|---|
| `--enter` | aprieta Enter después del texto |
| `--modelo base` | más rápido, se equivoca más (default `small`) |
| `--idioma en` | dictar en inglés |

## A tener en cuenta

- La placa acepta una computadora a la vez: cerrá el programa en una antes de usarlo en la otra.
- La primera placa que encuentra queda guardada en `tools/.dictado_device`; borrá ese archivo para buscar otra.
- El enlace Bluetooth no va cifrado.
- Con celulares no funciona: hace falta la computadora para transcribir.
