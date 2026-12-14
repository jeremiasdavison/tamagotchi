// Vista previa en la Mac del anillo EXACTAMENTE como lo dibuja la placa (240x240 RGB565).
// Uso: ring_preview salida.ppm [escala] [t] [form] [nivel] [escucha] [habla] [piensa] [dormido] [acento] [cx] [cy]
#include "../firmware/src/ring.cpp"
#include <stdio.h>

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "uso: ring_preview salida.ppm [escala] [t] ...\n"); return 1; }
  auto arg = [&](int i, float d) { return argc > i ? (float)atof(argv[i]) : d; };
  int scale = (int)arg(2, 4);
  RingState s;
  s.t = arg(3, 7.3f); s.form = arg(4, 1); s.level = arg(5, 0); s.listen = arg(6, 0); s.speak = arg(7, 0);
  s.think = arg(8, 0); s.sleep = arg(9, 0); s.accent = arg(10, 0); s.cx = arg(11, 0); s.cy = arg(12, 0);
  s.spin = s.t * 0.18f;
  static uint16_t fb[RW * RH];
  ringPaint(fb, s);
  FILE *f = fopen(argv[1], "wb");
  fprintf(f, "P6\n%d %d\n255\n", RW * scale, RH * scale);
  for (int y = 0; y < RH * scale; y++)
    for (int x = 0; x < RW * scale; x++) {
      uint16_t c = fb[(y / scale) * RW + (x / scale)];
      uint8_t px[3] = {(uint8_t)(((c >> 11) << 3) | (c >> 13)), (uint8_t)((((c >> 5) & 63) << 2) | ((c >> 9) & 3)), (uint8_t)(((c & 31) << 3) | ((c & 31) >> 2))};
      fwrite(px, 1, 3, f);
    }
  fclose(f);
  return 0;
}
