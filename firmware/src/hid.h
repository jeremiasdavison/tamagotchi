// HID por Bluetooth LE (HID over GATT): mouse + teclado compuestos. Visible como "Deskpet".
#pragma once
#include <Arduino.h>

#define HID_KEY_RIGHT 0x4F
#define HID_KEY_LEFT 0x50
#define HID_KEY_B 0x05

bool hidStart();        // inicia NimBLE con el perfil HID y empieza a anunciarse
void hidStop();         // apaga todo y libera la RAM de NimBLE
bool hidConnected();
void hidTick();         // soltar teclas pendientes; llamar en cada vuelta del loop
void hidMouse(uint8_t buttons, int8_t dx, int8_t dy);  // buttons: bit0 = izquierdo
void hidTapKey(uint8_t keycode);                       // apretar y soltar una tecla
