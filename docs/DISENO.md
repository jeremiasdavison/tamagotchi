# Tres caras para el ST7789 de 240×240

La malla actual es una escultura que se recalcula 30 veces por segundo. Las tres propuestas tiran esa escultura. Ninguna usa `sinf` por punto, ninguna llama a `drawLine` miles de veces, y las tres se dibujan con rectángulos de píxeles enteros (sin antialiasing: en esta resolución el gris de una fuente suave se ve sucio).

Los PNG están en `docs/previews/` a 240×240. `comparacion.png` es la misma grilla a 2×, nearest-neighbor. `index.html` los muestra con `image-rendering: pixelated`.

Presupuesto, mismo modelo que en `docs/ARQUITECTURA.md` (8 µs por forma grande, 0,12 µs/byte de SPI). "Dirty" es el rectángulo que cambia en un parpadeo o en un dígito, no la pantalla entera.

| Cara | Formas | SPI dirty | ms dirty | ms si se manda todo el frame |
|---|---:|---:|---:|---:|
| Actual (3489 primitivas) | — | 115 200 B siempre | — | 34 ms optimista, 121 ms conservador |
| Bolsillo | 24 | 19 200 B | 2,5 | 14 |
| Módulo | 40 | 256 B | 0,4 | 14 |
| Cristal | 36 | 12 000 B | 1,7 | 14 |

Mandar los 115 200 bytes igual cabe en el frame **si el CPU dejó de dibujar la malla**. El salto grande es no invalidar el canvas entero: un parpadeo no tiene que reenviar el reloj. Hoy `lv_obj_invalidate(faceCanvas)` lo hace siempre.

## 1. Bolsillo

Referencias: [Playdate](https://play.date) (1 bit, margen grande, un dato por vez, dither en vez de grises) y la barra de estado del [Flipper Zero](https://flipper.net) (hora, un ícono de radio, pila, un solo naranja).

Qué se ve: papel cálido y tinta negra. Hora pixelada arriba a la izquierda, pila de barras arriba a la derecha, un cuadrado naranja si el bridge responde. Al centro un disco con dos ojos y una boca. Abajo una sola palabra: `EN CALMA`, `ESCUCHA`, `PIENSA`. Al escuchar, el disco se invierte a naranja y aparecen las esquinas, el mismo gesto de "está grabando" que ya tiene el firmware, pero de un trazo.

En la placa: un blit del disco (o redibujarlo con el círculo entero, son ~10 mil píxeles, una vez) y un dirty-rect de ~40 filas cuando parpadea. Cero trigonometría. La fuente es un bitmap 5×7 escalado ×2, no Montserrat: no hay que mezclar alphas contra el fondo.

Cuándo elegirlo: si la pantalla tiene que leerse como mascota a un metro, en la mesa.

## 2. Módulo

Referencias: la cara del [OP-1 de Teenage Engineering](https://teenage.engineering/products/op-1) (negro, un amarillo, etiquetas de una palabra, un número grande) y la matriz de puntos de Nothing / Rabbit R1 (el glifo es la grilla, no un dibujo encima de la grilla). El amarillo es el `#F5C418` que el firmware ya usa.

Qué se ve: puntos apagados cada 8 px. La hora en ×4. La cara son lámparas de 3×3 prendidas sobre esa grilla: dos ojos y una boca. Escuchar prende los ojos de amarillo. Abajo, `MIC`, `VOL` y la pila, en una sola línea. Un aviso de mail es una franja ámbar, no un panel nuevo.

En la placa: el fondo de puntos puede vivir en flash (o dibujarse una vez al abrir la cara). Cada frame de animación escribe unas decenas de lámparas. El dirty teórico de un parpadeo son 256 bytes. Ojo: si LVGL sigue invalidando el canvas completo, el SPI sigue en ~14 ms. El CPU igual baja de 121 ms a menos de un frame.

Cuándo elegirlo: si Deskpet es un instrumento de escritorio y la cara es un indicador, no un personaje.

## 3. Cristal

Referencias: el LCD de segmentos de un Casio (segmentos apagados visibles, pero finos) y las caras del [Pwnagotchi](https://pwnagotchi.ai) (la expresión es el estado, y cambia cuando pasa algo, no 30 veces por segundo).

Qué se ve: verde STN, reloj de 7 segmentos con los segmentos muertos dibujados a 1 px, y abajo una cara de pocos frames. Reposo: párpados bajos. Escucha: ojos redondos y una boca chica. Piensa: ojos hacia un lado y raya. Aviso: ojos abiertos, `LLEGO ALGO` y el conteo.

En la placa este es el que menos trabaja. El reloj se redibuja una vez por minuto. La cara, cuando cambia la expresión. Entre medio no hay nada que mandar por SPI: se puede dejar de llamar a `lv_timer_handler` en loop cerrado y pasar a refrescar por evento. Eso también baja el consumo del ST7789, que hoy recibe un frame completo aunque la pose solo se haya movido un grado.

Cuándo elegirlo: si lo que molesta es que "se mueve todo el tiempo y se ve mal". Es el reemplazo más directo de la malla.

## Cuál implementaría primero

**Cristal**, como cara de reposo, con el parpadeo y la palabra de estado de **Bolsillo** si la querés más viva. Módulo queda mejor como la pantalla de estado (la que hoy es el panel deslizable), no como la cara de todos los días: en 240 px un panel de ocho tarjetas no entra, una grilla de tres datos sí.

Para no dejar la placa sin la cara actual: un comando `ui cristal|bolsillo|modulo|mesh`, default `mesh`, hasta verlo en el ST7789 de verdad. Los PNG de acá son el contrato visual de ese modo. El simulador ya los genera con `python3 poc.py`.

## Qué implica en el código de la placa

Hoy la cara y LVGL comparten el framebuffer y el invalidado es total. El camino corto, sin reescribir los paneles:

1. Seguir usando el canvas de 240×240 como framebuffer.
2. Reemplazar `drawSilhouette` por `render_cristal` / `render_bolsillo` / `render_modulo` (el Python es la spec; el C son `fillRect` del mismo GFX, o writes directos al `uint16_t *fb`).
3. Invalidar solo la franja que cambió (`lv_obj_invalidate_area`), no el canvas entero.
4. Sacar hora y batería del label de Montserrat cuando la cara nueva ya los dibuja. Si no, LVGL los vuelve a mezclar encima.
5. Dejar los paneles LVGL para configurar modelo, brillo y suspender. No hace falta que la cara de reposo sea un widget tree.
