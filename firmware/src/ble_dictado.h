// Dictado por Bluetooth (BLE): la placa graba y manda el audio a la PC (tools/dictado.py),
// que lo transcribe localmente y lo escribe donde esté el cursor.
#pragma once
#include <Arduino.h>

void dictSetup();   // crear el servicio; llamar después de NimBLEDevice::init y antes de anunciar
void dictReset();   // llamar cuando se apaga el Bluetooth
bool dictActivo();  // hay una PC conectada y escuchando
bool dictEnviar(const int16_t *pcm, size_t n);  // bloquea; 16 kHz mono
bool dictTexto(String &out);                    // texto que devolvió la PC, para mostrarlo
