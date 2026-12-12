#include "hid.h"
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>

// Un solo descriptor compuesto: Report ID 1 = teclado, Report ID 2 = mouse.
static const uint8_t REPORT_MAP[] = {
  // teclado
  0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
  0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,  // modificadores
  0x95, 0x01, 0x75, 0x08, 0x81, 0x01,                                                              // reservado
  0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,                          // LEDs (salida)
  0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
  0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,  // 6 teclas
  0xC0,
  // mouse: 3 botones + X/Y relativos (-127..127) + rueda
  0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02, 0x09, 0x01, 0xA1, 0x00,
  0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
  0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
  0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
  0xC0, 0xC0};

static NimBLEServer *srv = nullptr;
static NimBLECharacteristic *inKeys = nullptr, *inMouse = nullptr;
static volatile bool connected = false;
static uint32_t keyReleaseAt = 0;

class SrvCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *s, ble_gap_conn_desc *d) override {
    connected = true;
    s->updateConnParams(d->conn_handle, 9, 15, 0, 400);  // 11-18 ms: cursor fluido
  }
  void onDisconnect(NimBLEServer *s) override {
    connected = false;
    NimBLEDevice::getAdvertising()->start();  // quedar visible para reconectar
  }
};
static SrvCb srvCb;

bool hidStart() {
  if (srv) return true;
  NimBLEDevice::init("Deskpet");
  NimBLEDevice::setSecurityAuth(true, false, true);  // bonding + Secure Connections, sin PIN (Just Works): macOS y Windows
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
  srv = NimBLEDevice::createServer();
  srv->setCallbacks(&srvCb);
  NimBLEHIDDevice *hid = new NimBLEHIDDevice(srv);
  inKeys = hid->inputReport(1);
  hid->outputReport(1);
  inMouse = hid->inputReport(2);
  hid->manufacturer()->setValue("Deskpet");
  hid->pnp(0x02, 0x303A, 0x4B01, 0x0100);
  hid->hidInfo(0x00, 0x01);
  hid->reportMap((uint8_t *)REPORT_MAP, sizeof REPORT_MAP);
  hid->startServices();
  hid->setBatteryLevel(100);
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->setAppearance(0x03C2);  // mouse
  adv->addServiceUUID(hid->hidService()->getUUID());
  adv->setScanResponse(true);
  adv->start();
  return true;
}

void hidStop() {
  if (!srv) return;
  NimBLEDevice::getAdvertising()->stop();
  NimBLEDevice::deinit(true);  // libera servidor, HID y controlador
  srv = nullptr; inKeys = inMouse = nullptr; connected = false; keyReleaseAt = 0;
}

bool hidConnected() { return srv && connected; }

void hidMouse(uint8_t buttons, int8_t dx, int8_t dy) {
  if (!hidConnected()) return;
  uint8_t r[4] = {(uint8_t)(buttons & 7), (uint8_t)dx, (uint8_t)dy, 0};
  inMouse->setValue(r, sizeof r); inMouse->notify();
}

static void keyReport(uint8_t key) {
  uint8_t r[8] = {0, 0, key, 0, 0, 0, 0, 0};
  inKeys->setValue(r, sizeof r); inKeys->notify();
}
void hidTapKey(uint8_t keycode) {
  if (!hidConnected()) return;
  keyReport(keycode);
  keyReleaseAt = millis() + 40;
}
void hidTick() {
  if (keyReleaseAt && (int32_t)(millis() - keyReleaseAt) >= 0) { keyReleaseAt = 0; if (hidConnected()) keyReport(0); }
}
