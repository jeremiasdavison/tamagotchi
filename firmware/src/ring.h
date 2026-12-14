// AI Square — anillo de partículas (imagen principal).
//
// Núcleo sin dependencias de hardware. Genera partículas en coordenadas normalizadas (0..1):
//  - en la placa, ring.cpp las acumula en 240x240 con reparto bilineal (precisión de subpíxel);
//  - en la Mac, tools/ring_master.cpp usa este mismo código para renderizar a 4096 px o más.
#pragma once
#include <stdint.h>
#include <math.h>
#include <stdlib.h>

#ifndef RING_N
#define RING_N 7200  // partículas en la placa; el render maestro usa cientos de miles
#endif
#include "ring_state.h"

// 8 bytes por partícula
struct RingP {
  uint16_t ang;  // ángulo en 1/65536 de vuelta
  int16_t off;   // desvío radial en 1/256 de espesor
  uint8_t br;    // brillo base
  uint8_t sz;    // 0 = punto, 1 = suave, 2 = chispa
  uint8_t ph;    // fase de titileo y retardo de formación
  uint8_t kind;  // 0 = núcleo, 1 = halo, 2 = suelta
};

struct RingRng {
  uint32_t s;
  uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
  float f() { return (next() >> 8) * (1.0f / 16777216.0f); }
  float g() { float u1 = f() + 1e-7f, u2 = f(); return sqrtf(-2.0f * logf(u1)) * cosf(RING_TAU * u2); }
};

// grumos y huecos del anillo
static inline float ringDensity(float a) {
  float d = 0.62f + 0.22f * sinf(2 * a + 0.7f) + 0.14f * sinf(3 * a + 2.2f) + 0.10f * sinf(7 * a + 0.3f);
  return d < 0.12f ? 0.12f : (d > 1.0f ? 1.0f : d);
}

// El mismo conjunto de partículas en cualquier equipo (generador determinista).
static inline void ringGenerate(RingP *p, int n, uint32_t seed = 0x2545F491u) {
  RingRng r{seed};
  int i = 0;
  while (i < n) {
    float a = r.f() * RING_TAU;
    if (r.f() > ringDensity(a)) continue;
    float u = r.f(), z = r.f(), off, br;
    RingP q;
    q.ang = (uint16_t)((uint32_t)(a * (65536.0f / RING_TAU)) & 0xFFFF);
    q.ph = (uint8_t)(r.next() >> 24);
    if (u < 0.66f) {  // núcleo: banda fina y brillante
      q.kind = 0; off = r.g() * 0.23f; br = 150 + 105 * r.f();
      q.sz = z < 0.82f ? 0 : (z < 0.97f ? 1 : 2);
    } else if (u < 0.88f) {  // halo: polvo alrededor, más hacia afuera
      q.kind = 1; float g = fabsf(r.g()) * 0.8f; off = (r.f() < 0.8f) ? g : -g * 0.5f; br = 60 + 110 * r.f();
      q.sz = z < 0.90f ? 0 : (z < 0.99f ? 1 : 2);
    } else {  // sueltas: chispas que se alejan del anillo
      q.kind = 2; do { off = 0.8f - logf(r.f() + 1e-6f) * 1.1f; } while (off > 3.2f); br = 110 + 145 * r.f();
      q.sz = z < 0.60f ? 0 : (z < 0.90f ? 1 : 2);
    }
    q.br = (uint8_t)br;
    q.off = (int16_t)(off * 256.0f + (off >= 0 ? 0.5f : -0.5f));
    p[i++] = q;
  }
  // Ordenadas por ángulo: las vecinas en el arreglo caen en la misma zona de la pantalla, así el caché de
  // la memoria externa (PSRAM) las acumula sin fallar en cada píxel (probado: ~2x más rápido en la placa).
  qsort(p, n, sizeof(RingP), [](const void *a, const void *b) {
    return (int)((const RingP *)a)->ang - (int)((const RingP *)b)->ang;
  });
}

// seno/coseno: tabla en la placa (rápida), exacto en el render maestro
#ifndef RING_PRECISE
static float ringTab[4096];
static inline void ringInitTab() { for (int i = 0; i < 4096; i++) ringTab[i] = sinf(i * (RING_TAU / 4096.0f)); }
static inline float ringTabSin(uint32_t i) { return ringTab[i & 4095]; }
static inline void ringSC(uint16_t a, float &s, float &c) { s = ringTab[a >> 4]; c = ringTab[((a >> 4) + 1024) & 4095]; }
#else
static inline void ringInitTab() {}
static inline float ringTabSin(uint32_t i) { return sinf((i & 4095) * (RING_TAU / 4096.0f)); }
static inline void ringSC(uint16_t a, float &s, float &c) { float r = a * (RING_TAU / 65536.0f); s = sinf(r); c = cosf(r); }
#endif

// Posición y brillo de cada partícula en este instante. emit(x, y, brillo 0..1, tamaño).
template <class Emit>
static inline void ringRun(const RingP *P, int n, const RingState &s, Emit &&emit) {
  const float R0 = 0.335f;  // radio del anillo (fracción del ancho)
  const float T = 0.05f;    // espesor de referencia
  const int NB = 128;       // cubetas angulares: ondulaciones que viajan por el anillo
  float wob[NB + 1], thk[NB + 1], cmt[NB + 1];
  float cometA = fmodf(s.t * 3.2f, RING_TAU);
  for (int k = 0; k <= NB; k++) {
    float a = k * (RING_TAU / NB);
    float w = 0.022f * sinf(2 * a + 0.5f * s.t) + 0.015f * sinf(3 * a - 0.37f * s.t + 1.3f) + 0.009f * sinf(5 * a + 0.8f * s.t + 2.1f);
    w += s.speak * s.level * 0.05f * sinf(6 * a - 13 * s.t);                          // ondas al hablar
    w += s.listen * 0.015f * sinf(4 * a + 6 * s.t) * (0.3f + s.level);                // pulso al escuchar
    thk[k] = (1 + 0.45f * sinf(2 * a - 0.2f * s.t + 0.9f)) * (1 + 1.4f * s.listen * s.level + 0.4f * s.think);
    float d = fmodf(a - cometA + 3 * 3.14159265f, RING_TAU) - 3.14159265f;
    cmt[k] = s.think * expf(-d * d * 3.0f);                                           // cometa al pensar
    wob[k] = w;
  }
  float cr = cosf(s.roll), sr = sinf(s.roll);
  float m00 = cr * s.sx, m01 = -sr * s.sy, m10 = sr * s.sx, m11 = cr * s.sy;
  int32_t spinI = (int32_t)(fmodf(s.spin, RING_TAU) * (65536.0f / RING_TAU));
  float breathe = 1 + 0.012f * sinf(s.t * 1.1f) + 0.05f * s.level * (s.listen + s.speak);
  float gain = s.glow * (1 - 0.68f * s.sleep);
  uint32_t tt = (uint32_t)(s.t * 350.0f);
  const bool useBoost = s.think > 0.01f;  // el cometa solo se calcula al pensar
  for (int i = 0; i < n; i++) {
    const RingP &p = P[i];
    uint16_t ai = (uint16_t)(p.ang + spinI);
    float sn, cs;
    ringSC(ai, sn, cs);
    int k = ai >> 9;
    float fr = (ai & 511) * (1.0f / 512.0f);
    float w = wob[k] + (wob[k + 1] - wob[k]) * fr;
    float th = thk[k] + (thk[k + 1] - thk[k]) * fr;
    float boost = useBoost ? cmt[k] + (cmt[k + 1] - cmt[k]) * fr : 0.0f;
    uint32_t q = tt * (1u + (p.ph & 3u)) + ((uint32_t)p.ph << 4);
    float tw = 0.74f + 0.26f * ringTabSin(q);
    float dr = (tw - 0.74f) * (p.kind == 2 ? 0.045f : 0.015f);  // temblor radial: acompaña al titileo
    float r = R0 * breathe * (1 + w) + (p.off * (1.0f / 256.0f)) * T * th + dr + boost * 0.01f;
    float x0 = r * cs, y0 = r * sn;
    float x = 0.5f + s.cx + m00 * x0 + m01 * y0;
    float y = 0.5f + s.cy + m10 * x0 + m11 * y0;
    float v = (p.br * (1.0f / 255.0f)) * tw * gain * (1 + 0.9f * boost);
    if (s.form < 1.0f) {  // las partículas llegan desde afuera y se acomodan en el anillo
      float dly = (p.ph & 63) * (0.55f / 63.0f);
      float f = (s.form * 1.55f - dly) / 0.9f;
      f = f < 0 ? 0 : (f > 1 ? 1 : f);
      float e = 1 - (1 - f) * (1 - f) * (1 - f);
      float dsn, dcs;
      ringSC((uint16_t)((p.ph * 251u + p.ang) & 0xFFFF), dsn, dcs);
      float dist = (0.35f + 0.55f * (p.br * (1.0f / 255.0f))) * (1 - e);
      x += dcs * dist; y += dsn * dist;
      if (f < 0.15f) v *= f / 0.15f;
    }
    emit(x, y, v, p.sz);
  }
}
