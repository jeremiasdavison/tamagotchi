// AI Square — pintor del anillo para pantalla de 240x240 (RGB565).
//
// Para sacar el máximo de una pantalla chica:
//  - cada partícula se reparte entre 4 píxeles (bilineal): se mueve con precisión de subpíxel, sin saltos ni titileo;
//  - el brillo se acumula en 8 bits y recién al final se pasa a color de 16 bits, con tramado ordenado (Bayer 4x4)
//    para que los degradés oscuros no se vean en bandas.
// El firmware se compila por defecto optimizando tamaño (-Os); este bucle es el más caliente del dispositivo.
#if defined(ARDUINO) && defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O3")
#endif
#include "ring.h"
#ifdef ARDUINO
#include <Arduino.h>
#endif
#include <stdlib.h>
#include <string.h>

#define RW 240
#define RH 240

uint32_t ringUs[3] = {0, 0, 0};  // diagnóstico: tiempo de partículas, de color y total (µs)
static uint8_t *acc = nullptr;
static RingP *parts = nullptr;
static uint8_t gamma8[256];
static const uint8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

static inline void addPx(int x, int y, float a) {
  if ((unsigned)x >= RW || (unsigned)y >= RH) return;
  int v = (int)(a + 0.5f);
  if (v <= 0) return;
  uint8_t &q = acc[y * RW + x];
  int s = q + v;
  q = s > 255 ? 255 : s;
}

static inline void bil(float px, float py, float amp) {
  int ix = (int)(px + 2048.0f) - 2048, iy = (int)(py + 2048.0f) - 2048;
  float fx = px - ix, fy = py - iy;
  addPx(ix, iy, amp * (1 - fx) * (1 - fy));
  addPx(ix + 1, iy, amp * fx * (1 - fy));
  addPx(ix, iy + 1, amp * (1 - fx) * fy);
  addPx(ix + 1, iy + 1, amp * fx * fy);
}

void ringInit() {
  if (acc) return;
#ifdef ARDUINO
  acc = (uint8_t *)ps_malloc(RW * RH);
  parts = (RingP *)ps_malloc(sizeof(RingP) * RING_N);
  if (!acc) acc = (uint8_t *)malloc(RW * RH);
  if (!parts) parts = (RingP *)malloc(sizeof(RingP) * RING_N);
#else
  acc = (uint8_t *)malloc(RW * RH);
  parts = (RingP *)malloc(sizeof(RingP) * RING_N);
#endif
  if (!acc || !parts) return;
  memset(acc, 0, RW * RH);
  ringInitTab();
  ringGenerate(parts, RING_N);
  for (int i = 0; i < 256; i++) gamma8[i] = (uint8_t)(255.0f * powf(i / 255.0f, 0.82f) + 0.5f);
}

#ifdef ARDUINO
#define RING_NOW() micros()
#else
#define RING_NOW() 0u
#endif
void ringPaint(uint16_t *fb, const RingState &s) {
  uint32_t u0 = RING_NOW();
  ringInit();
  if (!acc || !parts) return;
  ringRun(parts, RING_N, s, [](float x, float y, float v, uint8_t sz) {
    float px = x * RW - 0.5f, py = y * RH - 0.5f;
    float amp = v * 235.0f;
    if (px < -3 || py < -3 || px > RW + 2 || py > RH + 2) return;
    bil(px, py, amp);
    if (sz) {  // partícula suave / chispa: aureola alrededor del píxel más cercano (sin reparto, es más barato)
      int ix = (int)(px + 2048.5f) - 2048, iy = (int)(py + 2048.5f) - 2048;
      float h = (sz == 1 ? 0.30f : 0.50f) * amp;
      addPx(ix + 1, iy, h); addPx(ix - 1, iy, h); addPx(ix, iy + 1, h); addPx(ix, iy - 1, h);
      if (sz == 2) { float d = 0.22f * amp; addPx(ix + 1, iy + 1, d); addPx(ix - 1, iy - 1, d); addPx(ix + 1, iy - 1, d); addPx(ix - 1, iy + 1, d); }
    }
  });

  uint32_t u1 = RING_NOW();
  // paleta: plata, que se entibia hacia dorado con el acento
  float m = s.accent < 0 ? 0 : (s.accent > 1 ? 1 : s.accent);
  float cr = 228 + (245 - 228) * m, cg = 233 + (196 - 233) * m, cb = 244 + (24 - 244) * m;
  uint8_t lr[256], lg[256], lb[256];
  for (int i = 0; i < 256; i++) {
    float u = gamma8[i] * (1.0f / 255.0f);
    lr[i] = (uint8_t)(cr * u); lg[i] = (uint8_t)(cg * u); lb[i] = (uint8_t)(cb * u);
  }
  uint8_t *a = acc;
  uint16_t *o = fb;
  for (int y = 0; y < RH; y++) {
    const uint8_t *bay = BAYER + ((y & 3) << 2);
    for (int x = 0; x < RW; x++, a++, o++) {
      if (!(x & 3) && *(const uint32_t *)a == 0) {  // cuatro píxeles vacíos de una vez
        ((uint32_t *)o)[0] = 0; ((uint32_t *)o)[1] = 0;
        a += 3; o += 3; x += 3;
        continue;
      }
      uint8_t v = *a;
      if (!v) { *o = 0; continue; }
      *a = 0;
      int d = bay[x & 3];
      int r = (lr[v] + (d >> 1)) >> 3, g = (lg[v] + (d >> 2)) >> 2, b = (lb[v] + (d >> 1)) >> 3;
      if (r > 31) r = 31;
      if (g > 63) g = 63;
      if (b > 31) b = 31;
      *o = (uint16_t)((r << 11) | (g << 5) | b);
    }
  }
  ringUs[0] = u1 - u0; ringUs[1] = RING_NOW() - u1; ringUs[2] = ringUs[0] + ringUs[1];
}
