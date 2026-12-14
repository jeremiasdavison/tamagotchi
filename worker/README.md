# AI Square bridge (Cloudflare Worker)

Mismo contrato HTTP que `bridge/bridge.py`, sin la Mac prendida. La placa lo usa si en la NVS guardás una URL `https://`. Si `bridge` está vacío, sigue el mDNS de la Mac.

`GET /poll` devuelve `{}` o `{card}` y nada más. No hay TTS en ese camino. `/listen` y `/brain` sí pueden devolver `audio`, porque son un pedido.

## Qué corre acá y qué no

| Endpoint | Worker | Notas |
|---|---|---|
| `GET /` | estado, modelo, si hay voz | |
| `GET /poll` | saca una tarjeta de la cola | nunca `say` ni `audio` |
| `POST /say` | encola una tarjeta muda | `speech: false` |
| `POST /listen` | STT + LLM + TTS | PCM 16 kHz adentro, PCM 24 kHz en `GET /audio/:id` |
| `POST /brain` | LLM + TTS | igual que la placa cuando manda texto |
| `POST /config` | guarda el modelo | |
| `GET /control`, `POST /control` | avisos prendidos o apagados (Gmail, Granola, Cursor), charla nueva, modo privado | `{"set":"gmail","on":false}`, `{"accion":"nueva"}`, `{"privado":true}` |
| `GET /agenda` | eventos de hoy de Google Calendar (por Composio) | hora de Buenos Aires |
| `GET /audio/:id` | PCM desde KV, vive 10 minutos | |
| `POST /agent` | `POST https://api.cursor.com/v1/agents` | `workOnCurrentBranch: false` |
| cron `*/5 * * * *` | Gmail, Granola, el run de Cursor | solo tarjetas |

Queda en la Mac, porque necesita la máquina: vault de Obsidian, `osascript`, Spotify, volumen, `placa` por la IP local, Claude Code en una Terminal. El Worker no los tiene.

## Voz y modelo

Si hay `OPENAI_API_KEY`, STT es `gpt-4o-mini-transcribe`, el chat usa el modelo elegido en el panel de la placa (`gpt-5.4-mini` por defecto; también `gpt-5.4-nano`, `gpt-4.1-mini`, `gpt-4o-mini`) y el TTS es `gpt-4o-mini-tts` con voz masculina formal (`cedar`). Si hay `XAI_API_KEY`, usa `https://api.x.ai` (`/v1/stt`, `/v1/chat/completions` con `grok-4.7`, `/v1/tts` con la voz `rex`). La voz se filtra para el parlante de 1" (paso alto, sin saturar).

Sin ninguna de las dos claves, `/brain` contesta en texto con Workers AI (`@cf/meta/llama-3.3-70b-instruct-fp8-fast`, binding `[ai]` ya incluido en `wrangler.toml`).

Un `/listen` hace tres llamadas HTTP dentro del request. El límite de CPU del Worker (30 s en el plan de pago, menos en el free) puede cortarlo antes que el timeout de 90 s de la placa. Si pasa, la respuesta es `expression: dizzy` y no se cobra un audio.

## TLS en la ESP32

`workers.dev` lo firma Google Trust Services (WE1 → GTS Root R4, y ese R4 viene cruzado por GlobalSign Root CA). `firmware/src/ca_roots.h` trae las dos raíces en un solo PEM. `WiFiClientSecure::setCACert` se lo pasa a mbedtls, que acepta varios certificados concatenados.

El handshake necesita RAM interna (del orden de 40 KB, además de los buffers). El audio grabado está en PSRAM (384 KB). Si el handshake falla con la grabación viva, el síntoma es un `begin` que devuelve false o un código HTTP menor a 0. No uses `setInsecure()`: el token viajaría sin verificar el nombre.

## Deploy

Desde `worker/`, con Node 22:

```bash
npm install
npx wrangler login
cp .dev.vars.example .dev.vars
# editá .dev.vars para `wrangler dev`. No lo subas.

npx wrangler secret put DESKPET_TOKEN
npx wrangler secret put XAI_API_KEY          # o OPENAI_API_KEY
npx wrangler secret put COMPOSIO_API_KEY     # opcional, si no está el cron no llama
npx wrangler secret put CURSOR_API_KEY       # opcional

npx wrangler deploy
```

`wrangler deploy` aprovisiona el namespace KV `AUDIO` y la clase Durable Object `DeskpetHub` (migración `v1`, SQLite). La URL queda en `https://deskpet-bridge.<subdominio>.workers.dev`.

Comprobación local, sin tocar la cuenta:

```bash
npm test
npm run typecheck
npx wrangler deploy --dry-run
```

## Placa

Por el serial, una vez:

```
token <el mismo DESKPET_TOKEN>
bridge https://deskpet-bridge.<subdominio>.workers.dev
```

La placa manda `X-Deskpet-Token` y `Authorization: Bearer`. Para volver a la Mac: `bridge` vacío (o `bridge 192.168.1.10:8787`) y el mDNS de siempre.
