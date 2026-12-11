# Composio y un agente de Cursor, sin meterlos en la ESP32

La placa tiene ~115 KB de framebuffer, un buffer de grabación de 384 KB en PSRAM y un solo token en NVS. No debe guardar OAuth, ni abrir una sesión MCP, ni recibir webhooks: está detrás del NAT de tu casa y el TLS de diez proveedores no entra en el presupuesto de RAM ni en el de atención. El bridge de la Mac ya es ese borde. Las dos integraciones se cuelgan de ahí, y la placa se entera por el `GET /poll` que ya hace cada 15 s.

Lo que hay hoy en `bridge/bridge.py`:

- `McpLink` (`bridge/mcp_link.py`) mantiene un HTTP streamable contra `COMPOSIO_MCP_URL`, con `COMPOSIO_API_KEY` como Bearer.
- Esas herramientas entran al modelo **solo en `think_grok`**, con prefijo `composio__`. El camino de Anthropic usa la lista fija `TOOLS` y no las ve. El test `test_composio_tools_are_only_injected_on_the_grok_path` traba esa diferencia.
- `composio.wait(0.1)` espera 100 ms. Si el MCP todavía no listó herramientas, ese turno sale sin ellas.
- `GET /poll` entrega `{say, expression, wake}` y, si hay audio, `audio` + `audio_rate`. El firmware descarta un JSON que no traiga reply, expresión, effects, sleep o wake. Una tarjeta sola (`card`) **no se muestra**. `firmware_will_deliver` en el simulador copia esa regla.

## Qué está conectado en Composio

Relevado el 2026-12-11, sin ejecutar ninguna herramienta que escriba:

| Toolkit | Estado |
|---|---|
| Gmail | activo |
| GitHub | activo (cuenta `jeremiasdavison`) |
| Granola | activo |
| Google Drive | sin conexión |
| Google Calendar | sin conexión |
| Notion | sin conexión |

Calendar, Drive y Notion aparecen como herramientas posibles y hoy no se pueden llamar. Conectarlos es un `COMPOSIO_MANAGE_CONNECTIONS` aparte, cuando haga falta. El primer lazo proactivo no los necesita.

Los MCP que se ven dentro de Cursor (Calendar, Slack, Notion, etc.) son otra cuenta de conexiones. El bridge solo ve lo que expone la URL de Composio.

## Arquitectura

```
ESP32  --GET /poll cada 15 s-->  bridge (Mac, :8787)
                                 |-- McpLink --> Composio (Gmail, GitHub, Granola)
                                 |-- POST https://api.cursor.com/v1/agents
                                 `-- POST /hook/cursor   (solo si el bridge es alcanzable por HTTPS)
```

La placa manda un estado chico (`X-Deskpet-State` / el JSON de `/brain`) y recibe una frase de menos de 200 caracteres, una expresión, y de ahora en más una tarjeta:

```json
{
  "say": "Tenés 3 mails sin leer.",
  "expression": "curious",
  "wake": false,
  "card": {"kind": "mail", "count": 3, "title": "Factura de la luz"}
}
```

`say` puede faltar: la tarjeta se dibuja y la placa no habla. Eso requiere el cambio de firmware del apartado de abajo. Hasta entonces, si se manda `expression`, la cara reacciona y el texto de la tarjeta se pierde.

### Lazo proactivo (en el bridge, no en la placa)

`host/deskpet_sim/composio_plan.py` es la decisión, ya testeada:

- De noche (23 a 7, la misma ventana que `petTick`) no se consulta nada.
- Gmail como máximo cada 5 minutos: `GMAIL_GET_LABEL` con `id=UNREAD` y `user_id=me`. Solo si el conteo cambió, `GMAIL_FETCH_EMAILS` con `query=is:unread`, `max_results=1`, `verbose=false`, `include_payload=false`. No se baja el cuerpo.
- Granola cada 15 minutos: `GRANOLA_MCP_LIST_MEETINGS`. El schema completo no vino en la búsqueda; hay que resolver los argumentos con `list_tools` la primera vez y cachearlos. No inventar campos.
- GitHub está conectado y **no** entra al lazo. Sirve cuando lo pedís por voz. Un listado de notificaciones se suma cuando el slug de lectura esté confirmado.
- Voz como máximo cada 30 minutos. Entre medio, tarjeta muda. El plan devuelve `speak=false` con el motivo `tarjeta muda`.
- Allowlist cerrada. El lazo no puede llamar nada que envíe, borre o pague. Eso sigue detrás del "sí" que el system prompt ya pide para `composio__COMPOSIO_MULTI_EXECUTE_TOOL`.

Rate limit: Composio cobra y limita por cuenta. Un `GET` de label cada 5 minutos son ~288 lecturas por día de Gmail, más una de Granola cada 15 minutos. No hay webhook de Gmail en este diseño a propósito: el poll del bridge alcanza para un aparato de escritorio, y un trigger de Composio exigiría una URL pública. Si más adelante el bridge vive en un lado con HTTPS, el trigger empuja a la misma bandeja en vez de acortar el poll.

### Seguridad

- `COMPOSIO_API_KEY` y la API key de Cursor viven en `bridge/data/secrets.env`, que ya está en `.gitignore`. No van a la NVS de la placa ni a un header que el firmware reenvíe.
- El token de la placa sigue siendo otro secreto, y el remoto sigue sin poder cambiar redes ni ese token.
- La tarjeta no lleva dirección de mail, cuerpo ni diff. `card_from_unread` aplasta el asunto a 48 caracteres y una sola línea.
- Confirmar en voz alta antes de mandar, borrar o pagar. El lazo proactivo ni siquiera tiene esas herramientas cargadas.
- Horario de sueño: ni consulta ni habla.

### Cambio mínimo en el firmware (cuando haya placa)

En `deliver()`, si viene `card` y no hay `say`, no llamar a `say()`: guardar el struct y dibujarlo en `drawOverlays` como una franja (los PNG `*-alert.png` son el layout). Seguir poniendo `resReady` cuando hay `card`. Hasta ese parche, el bridge puede mandar `say` corto y la placa habla el aviso, que es el comportamiento actual de los recordatorios.

## Agente de Cursor en la nube

Documentación usada el 2026-12-11:

- [Cloud Agents API v1](https://cursor.com/docs/cloud-agent/api/endpoints) (beta). Base `https://api.cursor.com`. Auth Basic (`-u $KEY:`) o Bearer.
- [Webhooks](https://cursor.com/docs/cloud-agent/api/webhooks).

La placa no llama a `api.cursor.com`. El bridge sí, con una key de [Cursor Dashboard → API Keys](https://cursor.com/dashboard) en `secrets.env` como `CURSOR_API_KEY`.

### Lanzar

`POST /v1/agents`

```json
{
  "prompt": {"text": "Arreglá el panel de estado del firmware"},
  "repos": [{"url": "https://github.com/jeremiasdavison/tamagotchi", "startingRef": "main"}],
  "autoCreatePR": true,
  "workOnCurrentBranch": false
}
```

`workOnCurrentBranch: false` es obligatorio en este diseño: el agente abre su rama `cursor/…` y, con `autoCreatePR`, el PR. No empuja a `main`. El simulador arma este cuerpo en `create_body()` y el test lo fija.

La respuesta trae `agent.id` (por ejemplo `bc-…`) y `run.id`. Se guardan en memoria del bridge, al lado de `DEVICE["ip"]`.

`POST /v1/agents` no documenta un campo `webhook` (a la fecha de esta nota). El estado se lee. Los project chats sí aceptan webhook: `POST /v1/projects/{id}/chats` con

```json
{
  "prompt": {"text": "..."},
  "conversationKey": "deskpet",
  "webhook": {
    "url": "https://<bridge-publico>/hook/cursor",
    "secret": "<32+ caracteres>"
  }
}
```

Eso manda un `statusChange` firmado cuando el run termina o falla, no cuando arranca. Firma: header `X-Webhook-Signature: sha256=<hmac-sha256 del body crudo>`, más `X-Webhook-ID` para deduplicar (reintenta hasta 3 veces, espera 3 s, no reintenta 400/401/403/404/405/410). `verify_webhook()` en el simulador es esa cuenta. El bridge tiene que contestar 2xx antes de hablar con la placa.

Mientras el bridge solo escucha en la LAN, no hay webhook que valga. El poll alcanza.

### Enterarse

Cada 20–30 s, fuera del turno de voz, el bridge hace `GET /v1/agents/{agentId}/runs/{runId}`.

Estados activos: `CREATING`, `RUNNING`, `WAITING_FOR_BACKGROUND_WORK`. Terminales: `FINISHED`, `ERROR`, `CANCELLED`, `EXPIRED`.

`summarize_for_device()` lo aplasta a una tarjeta:

- `RUNNING` → expresión `thinking`, sin `say` (no hablar cada poll).
- `FINISHED` → `say` "El agente terminó.", expresión `happy`, `wake: true`, y en `card` la rama, `prUrl` y como máximo 140 caracteres de `result`.
- `ERROR` / `EXPIRED` / `CANCELLED` → una frase y expresión `sad`.

Eso entra en la misma bandeja que `/say`. La placa lo recibe en el `/poll` de los 15 s. No hace falta SSE en la ESP32: `GET /v1/agents/{id}/runs/{runId}/stream` se puede usar desde el bridge si se quiere el texto antes, y publicar una sola tarjeta al final.

### Voz y botones

- Voz: una herramienta nueva del bridge, `lanzar_agente_nube(repo, tarea)`, al lado de `lanzar_agente_codigo` (esa abre Terminal.app en la Mac; esta abre el VM de Cursor y sobrevive si cerrás la terminal). Misma regla que ya está en el system prompt: decir en voz alta repo y tarea, y esperar el sí.
- "¿Cómo va el agente?" llama a `GET` del run guardado y habla el `say` de arriba.
- Botón: el BOOT ya es mute y el del medio ya suspende. No les cargaría el agente. Un doble toque en la pantalla (hoy el toque simple es `pat`) puede pedir el estado, sin voz. Es un gesto nuevo: hay que sumarlo en `handleTouch` y en `Pointer.step`, con un test como los de `test_gestures.py`, antes de subirlo a la placa.
- No se manda `envVars` con secretos de Composio al agente. Si el agente necesita un MCP, se declara en `mcpServers` del create, con un header propio, no con la key de la placa.

### Límites

La API está en beta y puede cambiar. Crear chats de proyecto está limitado (el doc cita 60 por minuto y 600 por hora en ese endpoint). Un Deskpet lanza un agente cuando se lo pedís, no en loop. Si `POST` devuelve 409 (`agent_busy`), el bridge dice "sigo con el anterior" y no abre otro.

## Orden de implementación

1. Elegir cara (`docs/DISENO.md`) y meterla detrás de `ui mesh|…` con default `mesh`.
2. Enseñar a `deliver()` a guardar `card` y dibujarla sin obligar a hablar.
3. Pasar las herramientas de Composio también al camino Anthropic, y esperar el `ready` de `McpLink` en el primer turno en vez de 100 ms.
4. Hilo proactivo en el bridge usando `composio_plan.plan`, allowlist de arriba.
5. `CURSOR_API_KEY` en `secrets.env`, herramienta `lanzar_agente_nube`, poll del run, tarjeta en `/poll`.
6. Webhook solo si el bridge tiene HTTPS de verdad. Si no, el poll de 20 s es el diseño, no un parche.
