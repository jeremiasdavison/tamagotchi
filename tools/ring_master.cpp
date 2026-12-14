// Render maestro de alta resolución del anillo de AI Square (mismo código que la placa, ring.h).
// Uso: ring_master salida.ppm [lado=4096] [partículas=450000] [t=7.3]
//      Se convierte a PNG con tools/ring_master.sh (fondo negro y versión con transparencia).
#define RING_PRECISE
#include "../firmware/src/ring.h"
#include <stdio.h>
#include <stdlib.h>
#include <vector>

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "uso: ring_master salida.ppm [lado] [particulas] [t]\n"); return 1; }
  const int S = argc > 2 ? atoi(argv[2]) : 4096;
  const int N = argc > 3 ? atoi(argv[3]) : 450000;
  RingState st;
  st.t = argc > 4 ? (float)atof(argv[4]) : 7.3f;
  st.spin = st.t * 0.18f;

  std::vector<RingP> P(N);
  ringGenerate(P.data(), N);
  std::vector<float> L((size_t)S * S, 0.0f);
  const float sc = S / 4096.0f;  // el grano se mantiene fino en píxeles de un 4096

  ringRun(P.data(), N, st, [&](float x, float y, float v, uint8_t sz) {
    float sig = (sz == 0 ? 0.60f : sz == 1 ? 1.00f : 1.60f) * sc;
    if (sig < 0.45f) sig = 0.45f;
    float amp = v * (sz == 0 ? 0.95f : sz == 1 ? 0.85f : 1.0f);
    float px = x * S, py = y * S;
    int R = (int)ceilf(sig * 3.0f);
    int x0 = (int)floorf(px) - R, y0 = (int)floorf(py) - R;
    float k = -1.0f / (2 * sig * sig);
    for (int yy = y0; yy <= y0 + 2 * R + 1; yy++) {
      if (yy < 0 || yy >= S) continue;
      for (int xx = x0; xx <= x0 + 2 * R + 1; xx++) {
        if (xx < 0 || xx >= S) continue;
        float dx = xx + 0.5f - px, dy = yy + 0.5f - py;
        L[(size_t)yy * S + xx] += amp * expf((dx * dx + dy * dy) * k);
      }
    }
  });

  // curva de tono suave (no se quema el centro del anillo) y plata ligeramente fría
  FILE *f = fopen(argv[1], "wb");
  fprintf(f, "P6\n%d %d\n255\n", S, S);
  const float K = 1.45f;
  std::vector<uint8_t> row((size_t)S * 3);
  for (int y = 0; y < S; y++) {
    for (int x = 0; x < S; x++) {
      float l = 1.0f - expf(-L[(size_t)y * S + x] * K);
      l = powf(l, 0.92f);
      row[x * 3 + 0] = (uint8_t)(l * 232.0f + 0.5f);
      row[x * 3 + 1] = (uint8_t)(l * 237.0f + 0.5f);
      row[x * 3 + 2] = (uint8_t)(l * 247.0f + 0.5f);
    }
    fwrite(row.data(), 1, row.size(), f);
  }
  fclose(f);
  return 0;
}
