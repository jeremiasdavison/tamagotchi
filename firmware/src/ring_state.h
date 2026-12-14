// AI Square — estado del anillo de partículas y funciones de dibujo para la placa.
#pragma once
#include <stdint.h>

#define RING_TAU 6.28318531f

struct RingState {
  float t = 0;        // segundos
  float spin = 0;     // giro acumulado del anillo (rad, módulo 2π)
  float form = 1;     // formación al arrancar: 0 = dispersas, 1 = anillo completo
  float level = 0;    // nivel de audio 0..1 (micrófono al escuchar, parlante al hablar)
  float listen = 0, speak = 0, think = 0, sleep = 0;  // 0..1, suavizados por quien llama
  float glow = 1;     // brillo general (según la expresión)
  float accent = 0;   // tinte dorado 0..1
  float cx = 0, cy = 0;            // desplazamiento del centro (fracción del ancho): giroscopio
  float sx = 1, sy = 1, roll = 0;  // deformación y giro por el movimiento de la placa
};


void ringInit();                                    // reserva memoria y genera las partículas (ring.cpp)
void ringPaint(uint16_t *fb, const RingState &s);   // dibuja un cuadro de 240x240 RGB565 (ring.cpp)
