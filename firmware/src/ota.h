#pragma once
// Actualizaciones por WiFi (OTA) con periodo de prueba y vuelta atrás automática.
//
// Flujo:
//   1. "actualizar" baja el manifiesto (firmware.json) del último release de GitHub y anuncia versión y cambios.
//   2. "actualizar instalar" (solo después de anunciar) baja firmware.bin a la partición OTA libre, verifica
//      el SHA-256 contra el manifiesto, la marca para el próximo arranque y reinicia.
//   3. La versión nueva arranca "a prueba" (estado PENDING_VERIFY del bootloader). Solo se marca válida si en
//      90 s logra WiFi, pantalla y respuesta del cerebro (Worker o bridge) durante 10 s seguidos.
//      Si se cuelga (watchdog), se reinicia por cualquier motivo o no pasa la prueba, el bootloader vuelve
//      solo a la versión anterior.
#include <Arduino.h>

#ifndef FW_BUILD
#define FW_BUILD 0          // compilación local: CI pone el número de corrida de GitHub Actions
#endif
#ifndef FW_COMMIT
#define FW_COMMIT "local"
#endif

void otaBegin(const char *fwVersion);                   // lo primero en setup()
void otaLoop(bool wifiOk, bool brainOk, bool screenOk); // en cada vuelta de loop()
bool otaInTrial();                                      // true mientras la versión nueva está a prueba
String otaCommand(String arg, bool remote);             // comando "actualizar ..."
String otaVersion();                                    // "5.6 b42 abc1234"
extern void (*otaNotify)(const char *msg);              // aviso corto para mostrar en la placa (lo pone main)
extern volatile bool otaBusy;                           // true mientras baja el .bin: la red del cerebro se pausa
