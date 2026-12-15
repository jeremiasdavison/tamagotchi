// Protocolo (característica TX, notificaciones):
//   'B' + uint32 muestras   |   'D' + uint16 secuencia + IMA ADPCM   |   'E'
// El ADPCM arranca con predictor 0 e índice 0; la primera muestra va en los 4 bits bajos.
#include "ble_dictado.h"
#include <NimBLEDevice.h>

#define UUID_SERVICIO "6f0d1a10-9c4e-4b7a-9d2e-a15a0a4e0001"
#define UUID_TX       "6f0d1a10-9c4e-4b7a-9d2e-a15a0a4e0002"
#define UUID_RX       "6f0d1a10-9c4e-4b7a-9d2e-a15a0a4e0003"

static NimBLECharacteristic *tx = nullptr;
static volatile bool suscrito = false;
static volatile uint16_t conexion = 0, mtu = 23;
static char texto[200];
static volatile bool hayTexto = false;

class ServidorCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *s, ble_gap_conn_desc *d) override {
    conexion = d->conn_handle; mtu = 23;
    s->updateConnParams(d->conn_handle, 12, 24, 0, 400);
  }
  void onDisconnect(NimBLEServer *) override { suscrito = false; }
  void onMTUChange(uint16_t m, ble_gap_conn_desc *) override { mtu = m; }
};
class TxCb : public NimBLECharacteristicCallbacks {
  void onSubscribe(NimBLECharacteristic *, ble_gap_conn_desc *d, uint16_t v) override {
    conexion = d->conn_handle; suscrito = v & 1;
  }
};
class RxCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c) override {
    if (hayTexto) return;
    std::string v = c->getValue();
    size_t n = min(v.size(), sizeof texto - 1);
    memcpy(texto, v.data(), n); texto[n] = 0;
    hayTexto = true;
  }
};
static ServidorCb servidorCb;
static TxCb txCb;
static RxCb rxCb;

void dictSetup() {
  NimBLEDevice::setMTU(517);
  NimBLEServer *s = NimBLEDevice::createServer();
  s->setCallbacks(&servidorCb, false);
  NimBLEService *sv = s->createService(UUID_SERVICIO);
  tx = sv->createCharacteristic(UUID_TX, NIMBLE_PROPERTY::NOTIFY);
  tx->setCallbacks(&txCb);
  sv->createCharacteristic(UUID_RX, NIMBLE_PROPERTY::WRITE)->setCallbacks(&rxCb);
  sv->start();
  NimBLEDevice::getAdvertising()->addServiceUUID(UUID_SERVICIO);
}

void dictReset() { tx = nullptr; suscrito = false; }
bool dictActivo() { return tx && suscrito; }

bool dictTexto(String &out) {
  if (!hayTexto) return false;
  out = texto; hayTexto = false;
  return true;
}

// notify() de NimBLE 1.4 descarta en silencio si no hay buffers: acá se reintenta.
static bool enviar(const uint8_t *p, size_t len) {
  for (int intento = 0; intento < 400; intento++) {
    if (!dictActivo()) return false;
    os_mbuf *om = ble_hs_mbuf_from_flat(p, len);
    if (om && ble_gattc_notify_custom(conexion, tx->getHandle(), om) == 0) return true;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  return false;
}

static const int16_t PASOS[89] = {
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
  107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
  876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
  4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
  22385, 24623, 27086, 29794, 32767};
static const int8_t SALTOS[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static uint8_t codificar(int16_t s, int &pred, int &idx) {
  int paso = PASOS[idx], dif = s - pred;
  uint8_t c = 0;
  if (dif < 0) { c = 8; dif = -dif; }
  int delta = paso >> 3;
  if (dif >= paso) { c |= 4; dif -= paso; delta += paso; }
  if (dif >= paso >> 1) { c |= 2; dif -= paso >> 1; delta += paso >> 1; }
  if (dif >= paso >> 2) { c |= 1; delta += paso >> 2; }
  pred = constrain(c & 8 ? pred - delta : pred + delta, -32768, 32767);
  idx = constrain(idx + SALTOS[c & 7], 0, 88);
  return c;
}

static size_t vN = 0; static int vPred = 0, vIdx = 0; static uint16_t vSec = 0;
bool dictVivoInicio() {
  vN = 0; vPred = vIdx = 0; vSec = 0;
  static uint8_t s = 'S';
  return enviar(&s, 1);
}
static bool vivoMandar(const int16_t *pcm, size_t n, bool todo) {
  static uint8_t p[244];
  size_t carga = min((size_t)(mtu - 3), sizeof p) - 3;
  while (n - vN >= (todo ? 1 : carga * 2)) {
    size_t k = 0;
    while (k < carga && vN < n) {
      uint8_t b = codificar(pcm[vN++], vPred, vIdx);
      if (vN < n) b |= codificar(pcm[vN++], vPred, vIdx) << 4;
      p[3 + k++] = b;
    }
    p[0] = 'D'; memcpy(p + 1, &vSec, 2); vSec++;
    if (!enviar(p, 3 + k)) return false;
  }
  return true;
}
bool dictVivoEmpujar(const int16_t *pcm, size_t n) { return vivoMandar(pcm, n, false); }
bool dictVivoFin(const int16_t *pcm, size_t n) {
  static uint8_t e = 'E';
  return vivoMandar(pcm, n, true) && enviar(&e, 1);
}

bool dictEnviar(const int16_t *pcm, size_t n) {
  static uint8_t p[244];
  p[0] = 'B'; uint32_t total = n; memcpy(p + 1, &total, 4);
  if (!enviar(p, 5)) return false;
  size_t carga = min((size_t)(mtu - 3), sizeof p) - 3;
  int pred = 0, idx = 0;
  uint16_t sec = 0;
  for (size_t i = 0; i < n;) {
    size_t k = 0;
    while (k < carga && i < n) {
      uint8_t b = codificar(pcm[i++], pred, idx);
      if (i < n) b |= codificar(pcm[i++], pred, idx) << 4;
      p[3 + k++] = b;
    }
    p[0] = 'D'; memcpy(p + 1, &sec, 2); sec++;
    if (!enviar(p, 3 + k)) return false;
  }
  p[0] = 'E';
  return enviar(p, 1);
}
