#pragma once
#include <Arduino.h>
#include <WiFiClient.h>

// Audio de la placa: ES7210 (2 micrófonos) + ES8311 (parlante), I2S full duplex a 16 kHz / 16 bit.
bool audioInit();
bool audioReady();
// Graba mono mientras keepGoing() sea true (o hasta maxSamples). Devuelve cantidad de muestras.
extern volatile size_t audioRecN;  // muestras grabadas hasta ahora (para mandarlas mientras se graba)
size_t audioRecord(int16_t *buf, size_t maxSamples, bool (*keepGoing)());
// Reproduce PCM 16 bit mono 16 kHz leído de un stream HTTP (len bytes, o -1 = hasta que cierre).
void audioPlayStream(WiFiClient *s, int len);
void audioBeep(int freq, int ms, float vol = 0.25f);
void audioSetVolume(int vol);  // 0..100
void audioSetRate(int rate);   // 16000 para el micrófono, 24000 para la voz
extern volatile float micLevel;  // 0..1 para la UI
extern volatile float spkLevel;  // 0..1 para la UI
