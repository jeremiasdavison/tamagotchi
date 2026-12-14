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
