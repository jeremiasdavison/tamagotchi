// AI Square — Waveshare ESP32-S3-Touch-LCD-1.54
// Interfaz con LVGL 8 + silueta luminosa (sin rasgos) dibujada con campos de distancia.
// Estética del vault de Jeremías: negro #080808, grises, acento #F5C418.
#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <Arduino_GFX_Library.h>
#include <lvgl.h>
#include <time.h>
#include <math.h>
#include "audio.h"
#include "ring_state.h"
#include "bolsillo.h"
#include "ca_roots.h"
#include "hid.h"
#include "ota.h"
#include <WiFiClientSecure.h>
#include <NimBLEDevice.h>
#include "ble_dictado.h"
#include <stdarg.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>

// ---------------------------------------------------------------- pines
#define LCD_DC 45
#define LCD_CS 21
#define LCD_SCK 38
#define LCD_MOSI 39
#define LCD_RST 40
#define LCD_BL 46
#define I2C_SDA 42
#define I2C_SCL 41
#define TP_RST 47
#define BTN_MIC 0   // BOOT: micrófono
#define BTN_UP 5    // volumen: tocar sube, mantener baja
#define BTN_DOWN 4  // botón del medio: suspender / reactivar
#define BAT_ADC 1
#define BAT_HOLD 2
#define CHG_PIN 3
#define CST816_ADDR 0x15
#define QMI_ADDR 0x6B
#define SW 240
#define SH 240
#define FW_VERSION "6.3"

Arduino_DataBus *bus = new Arduino_ESP32SPI(LCD_DC, LCD_CS, LCD_SCK, LCD_MOSI, GFX_NOT_DEFINED);
Arduino_GFX *panel = new Arduino_ST7789(bus, LCD_RST, 0, true, SW, SH);
Arduino_Canvas *g = new Arduino_Canvas(SW, SH, panel);  // lienzo de la silueta (lo muestra LVGL)
uint16_t *fb = nullptr;
Preferences prefs;

// ---------------------------------------------------------------- color
static inline uint16_t C(int r, int gg, int b) {
  r = constrain(r, 0, 255); gg = constrain(gg, 0, 255); b = constrain(b, 0, 255);
  return ((r & 0xF8) << 8) | ((gg & 0xFC) << 3) | (b >> 3);
}
struct RGB { float r, g, b; };
static inline RGB mixc(RGB a, RGB b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
static inline uint16_t C(RGB c) { return C((int)c.r, (int)c.g, (int)c.b); }
const RGB K_WHITE_V = {255, 255, 255}, K_BG = {8, 8, 8}, K_DIM = {68, 68, 68}, K_TXT = {136, 136, 136}, K_HI = {225, 228, 232}, K_ACC = {245, 196, 24};
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static inline float frand(float a, float b) { return a + (b - a) * (esp_random() % 10000) / 10000.0f; }
static inline float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
#define LVC(hex) lv_color_hex(hex)

// ---------------------------------------------------------------- expresiones -> postura de la silueta
enum Expr { E_IDLE, E_HAPPY, E_CURIOUS, E_THINKING, E_SLEEPY, E_SLEEP, E_SAD, E_ANGRY, E_SURPRISED, E_LOVE, E_DIZZY, E_WINK, E_COUNT };
const char *EXPR_NAMES[E_COUNT] = {"idle", "happy", "curious", "thinking", "sleepy", "sleep", "sad", "angry", "surprised", "love", "dizzy", "wink"};
struct Pose { float nod, tilt, glow, accent, breath; };
//                         nod   tilt  glow  acc   breath
const Pose POSES[E_COUNT] = {
  {0, 0.00, 1.00, 0.00, 1.0},     // idle
  {-4, 0.00, 1.25, 0.35, 1.6},    // happy
  {-1, 0.09, 1.10, 0.10, 1.0},    // curious
  {-3, -0.05, 1.00, 0.00, 0.8},   // thinking
  {6, 0.04, 0.65, 0.00, 0.6},     // sleepy
  {10, 0.07, 0.35, 0.00, 0.5},    // sleep
  {10, 0.00, 0.60, 0.00, 0.6},    // sad
  {-1, 0.00, 1.30, 0.60, 1.2},    // angry
  {-7, 0.00, 1.40, 0.30, 1.0},    // surprised
  {-2, 0.06, 1.30, 0.70, 1.3},    // love
  {0, 0.00, 1.00, 0.20, 1.0},     // dizzy
  {-3, 0.05, 1.20, 0.30, 1.4},    // wink
};
Pose pose = POSES[E_SLEEP];
Expr baseExpr = E_IDLE, tempExpr = E_IDLE, shownExpr = E_SLEEP;
uint32_t tempUntil = 0;
Expr exprFromName(const String &n) {
  for (int i = 0; i < E_COUNT; i++) if (n.equalsIgnoreCase(EXPR_NAMES[i])) return (Expr)i;
  return E_IDLE;
}
void react(Expr e, uint32_t ms) { tempExpr = e; tempUntil = millis() + ms; }

// ---------------------------------------------------------------- estado
struct Pet { bool asleep = false; } pet;  // "asleep" = pantalla en reposo por inactividad
uint32_t lastInteraction = 0, wakeUntil = 0;
// cabeza con inercia: el giroscopio le da impulso y un resorte la devuelve a su lugar
float jYaw = 0, jPitch = 0, jRoll = 0, vYaw = 0, vPitch = 0, vRoll = 0, jX = 0, jY = 0, vX = 0, vY = 0;
float lookX = 0, lookY = 0, lookTX = 0, lookTY = 0, bounce = 0, bounceV = 0, tiltX = 0, tiltY = 0;
uint32_t nextSaccade = 0;
bool touchLooking = false; float touchLX = 0, touchLY = 0;
int volume = 75, brightness = 85;
bool micEnabled = true, bleOn = false;
volatile bool bleDeferred = false, bleAdvPaused = false;  // BLE después del WiFi; anuncio pausado mientras el WiFi reintenta
bool mouseMode = false;  // modo "Mouse y presentador" (HID por BLE)
uint32_t tRender = 0, tLvgl = 0, frames = 0, fpsShown = 0;
uint32_t volShownUntil = 0;
String subText; uint32_t subUntil = 0;
bool panelOpen = false, ctlOpen = false;
// panel de control (conectores, charla, modo privado) y agenda de hoy: los pide la placa, los atiende el cerebro
volatile bool ctlWanted = false, ctlNew = false, agendaWanted = false, agendaNew = false;
String ctlJson, agendaJson, ctlOut[4]; volatile int ctlOutN = 0;
// energía: cuánto trabaja la placa según el uso (se decide una vez por segundo en powerTick)
enum Pw { PW_ACTIVE, PW_IDLE, PW_DIM, PW_OFF };
Pw pw = PW_ACTIVE; bool screenOff = false;
volatile uint32_t pollMs = 15000, infoMs = 60000;
uint32_t frameMs = 33, imuMs = 10, dimSince = 0;
volatile bool pollNow = false, wifiSleep = false, wifiPsMax = false;  // wifiPsMax: ahorro máximo de radio (solo en reposo)
bool forceOff = false;  // forceOff: solo diagnóstico, simula batería  // pollNow: al salir del reposo, consultar enseguida; wifiSleep: radio apagada con la pantalla

// ---------------------------------------------------------------- red / cerebro / voz
WiFiMulti wifiMulti;
WebServer portal(80);
bool portalOn = false, apiOn = false;
volatile bool wifiOk = false, bridgeOk = false, timeOk = false;
volatile int netCount = 0;
String cfgBridge, cfgToken, discHost; int discPort = 8787;
WiFiClientSecure *secureClient = nullptr;  // conexión al Worker abierta (keep-alive): cada TLS nuevo cuesta ~2,5 s
bool tlsReusado = false;
HTTPClient httpB;  // uno solo para todos los pedidos al Worker (solo desde netTask): un HTTPClient local cierra la conexión en su destructor  // el pedido en curso va por una conexión ya abierta (si falla, se abre otra y se reintenta)
bool bridgeHttps = false;
String bridgeHost, bridgeOrigin;
int bridgePort = 8787;
enum UiMode { UI_MESH, UI_BOLSILLO, UI_RING };
UiMode uiMode = UI_RING;  // imagen principal: anillo de partículas ("ui mesh" = cara wireframe, "ui bolsillo")
uint32_t ringT0 = 0;      // arranque de la animación de formación (0 = reiniciar)
lv_obj_t *lblBrand = nullptr;
InfoView infoQ[6];
int infoN = 0;
volatile int infoUnread = 0;
bool infoOpen = false;
String brainModel = "-", brainInfo = "", modelOpts = "", modelWanted = "";
volatile bool modelOptsNew = false, modelChange = false;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
String reqBody; volatile bool reqPending = false, thinkingNow = false;
volatile bool listenWanted = false, listenHeld = false, listening = false, speakingNow = false;
String resReply, resExpr; volatile bool resReady = false, resHasAudio = false;
float resDH = 0, resDE = 0, resDM = 0; bool resSleep = false, resWake = false;
int16_t *recBuf = nullptr;
const size_t REC_MAX = 16000 * 12;
const size_t DICT_MAX = 16000 * 60;  // dictado por Bluetooth: hasta un minuto
int batteryPct = -1; bool charging = false;

// texto para fuentes LVGL (sin tildes)
String fold(const String &s) {
  String o; o.reserve(s.length());
  for (unsigned i = 0; i < s.length(); i++) {
    uint8_t c = s[i];
    if (c < 0x80) { o += (char)c; continue; }
    if (c == 0xC3 && i + 1 < s.length()) {
      uint8_t d = s[++i];
      if (d >= 0xA0 && d <= 0xA5) o += 'a'; else if (d == 0xA7) o += 'c'; else if (d >= 0xA8 && d <= 0xAB) o += 'e';
      else if (d >= 0xAC && d <= 0xAF) o += 'i'; else if (d == 0xB1) o += 'n'; else if (d >= 0xB2 && d <= 0xB6) o += 'o';
      else if (d >= 0xB9 && d <= 0xBC) o += 'u'; else if (d >= 0x80 && d <= 0x85) o += 'A'; else if (d >= 0x88 && d <= 0x8B) o += 'E';
      else if (d >= 0x8C && d <= 0x8F) o += 'I'; else if (d == 0x91) o += 'N'; else if (d >= 0x92 && d <= 0x96) o += 'O'; else if (d >= 0x99 && d <= 0x9C) o += 'U';
    } else { while (i + 1 < s.length() && ((uint8_t)s[i + 1] & 0xC0) == 0x80) i++; }
  }
  return o;
}
void say(const String &t) { if (t.length()) { subText = fold(t); subUntil = millis() + 3000 + t.length() * 55; } }

// ================================================================ cara wireframe (malla luminosa tipo plexus)
static inline float gau(float du, float dv, float sx, float sy) {
  float a = du / sx, b = dv / sy, q = a * a + b * b;
  return q > 12 ? 0 : expf(-0.5f * q);
}
// cabeza masculina serena: mandíbula ancha, ceja marcada, ojos cerrados
float headZ(float u, float v, float &ell) {
  float z = -1; ell = 2;
  float A = 0.6f * (1 - 0.22f * max(0.0f, v - 0.25f)), B = 0.86f;
  float e = (u / A) * (u / A) + ((v + 0.02f) / B) * ((v + 0.02f) / B);
  if (e < 1) {
    ell = e;
    z = sqrtf(1 - e) * 0.55f;
    for (int s = -1; s <= 1; s += 2) {
      z -= gau(u - s * 0.25f, v + 0.1f, 0.12f, 0.07f) * 0.17f;      // cuencas
      z += gau(u - s * 0.25f, v + 0.09f, 0.085f, 0.03f) * 0.06f;    // párpados cerrados
      z += gau(u - s * 0.24f, v + 0.24f, 0.16f, 0.035f) * 0.09f;    // ceja marcada
      z += gau(fabsf(u) - 0.31f, v - 0.12f, 0.12f, 0.1f) * 0.04f;   // pómulo
      z += gau(fabsf(u) - 0.33f, v - 0.55f, 0.12f, 0.09f) * 0.04f;  // ángulo de mandíbula
    }
    z += gau(u, v - 0.02f, 0.055f, 0.16f) * 0.21f;   // tabique
    z += gau(u, v - 0.17f, 0.08f, 0.05f) * 0.13f;    // nariz
    z -= gau(fabsf(u) - 0.065f, v - 0.21f, 0.025f, 0.02f) * 0.05f;
    z += gau(u, v - 0.355f, 0.12f, 0.022f) * 0.035f; // labio superior
    z += gau(u, v - 0.43f, 0.11f, 0.026f) * 0.04f;   // labio inferior
    z -= gau(u, v - 0.39f, 0.13f, 0.01f) * 0.07f;    // boca
    z += gau(u, v - 0.64f, 0.16f, 0.07f) * 0.07f;    // mentón ancho
  }
  if (v > 0.45f && fabsf(u) < 0.32f) {  // cuello
    float zn = sqrtf(max(0.0f, 1 - (u / 0.32f) * (u / 0.32f))) * 0.28f;
    if (zn > z) { z = zn; ell = max((u / 0.32f) * (u / 0.32f), (v - 0.45f) / 0.75f); }
  }
  return z;
}

#define MPMAX 1150
#define EMAX 3600
struct MP { float u, v, z, nx, ny, nz, ell, mouthW; };
MP *mp = nullptr; int mpN = 0;  // tablas de la malla en PSRAM: liberan ~60 KB de RAM interna para TLS
uint16_t (*ed)[2] = nullptr; int eN = 0, featE = 0;
int16_t *psx = nullptr, *psy = nullptr; float *pb = nullptr;
struct Strand { bool on; float x, y, vx, vy; int16_t from; uint16_t age, life; };
Strand strands[70];
uint16_t bgRow[SH];
const RGB W_BG_TOP = {0, 0, 0}, W_BG_BOT = {0, 0, 0},  // negro puro: un degradé oscuro se ve partido en RGB565
 W_LINE = {120, 165, 225}, W_HOT = {225, 238, 255};

int addPt(float u, float v) {
  if (mpN >= MPMAX) return -1;
  float ell, e1, e2, e3, e4;
  float z = headZ(u, v, ell);
  if (z < 0) return -1;
  float gx = headZ(u + 0.01f, v, e1) - headZ(u - 0.01f, v, e2), gy = headZ(u, v + 0.01f, e3) - headZ(u, v - 0.01f, e4);
  float nx = -gx / 0.02f, ny = -gy / 0.02f, nn = sqrtf(nx * nx + ny * ny + 1);
  mp[mpN] = {u, v, z, nx / nn, ny / nn, 1 / nn, ell, gau(u, v - 0.43f, 0.14f, 0.08f)};
  return mpN++;
}
void addEdge(int a, int b) { if (a >= 0 && b >= 0 && eN < EMAX) { ed[eN][0] = a; ed[eN][1] = b; eN++; } }
// trazo de un rasgo: puntos sobre una curva unidos en orden
void stroke(float (*f)(float, float &, float &, float), float p, int n) {
  int prev = -1;
  for (int i = 0; i <= n; i++) { float u, v; f(i / (float)n, u, v, p); int k = addPt(u, v); if (k >= 0) { addEdge(prev, k); prev = k; } }
}
float lidF(float t, float &u, float &v, float s) { float x = t * 2 - 1; u = s * 0.25f + x * 0.095f; v = -0.085f + 0.022f * (1 - x * x); return 0; }
float lashF(float t, float &u, float &v, float s) { float x = t * 2 - 1; u = s * 0.25f + x * 0.085f; v = -0.10f + 0.01f * (1 - x * x); return 0; }
float browF(float t, float &u, float &v, float s) { float x = t * 2 - 1; u = s * (0.25f + x * 0.12f); v = -0.24f - 0.03f * (1 - x * x) + (s * x < 0 ? 0.01f : 0); return 0; }
float noseF(float t, float &u, float &v, float s) { u = s * 0.035f * t; v = -0.08f + t * 0.27f; return 0; }
float nostrilF(float t, float &u, float &v, float s) { float a = t * 3.0f; u = s * (0.045f + 0.035f * sinf(a)); v = 0.2f + 0.02f * cosf(a); return 0; }
float lipUF(float t, float &u, float &v, float s) { float x = t * 2 - 1; u = x * 0.13f; v = 0.375f - 0.012f * cosf(x * 3.14159f) + 0.01f * x * x; return 0; }
float lipLF(float t, float &u, float &v, float s) { float x = t * 2 - 1; u = x * 0.11f; v = 0.405f + 0.03f * (1 - x * x); return 0; }
float jawF(float t, float &u, float &v, float s) { float a = -2.6f + t * 2.2f; float A = 0.6f * (1 - 0.22f * max(0.0f, 0.86f * sinf(a) - 0.25f)); u = s * fabsf(cosf(a)) * A * 0.985f; v = 0.86f * sinf(a) * 0.985f - 0.02f; return 0; }

void buildMesh() {
  if (!mp) {
    mp = (MP *)ps_malloc(sizeof(MP) * MPMAX);
    ed = (uint16_t(*)[2])ps_malloc(sizeof(uint16_t) * 2 * EMAX);
    psx = (int16_t *)ps_malloc(sizeof(int16_t) * MPMAX); psy = (int16_t *)ps_malloc(sizeof(int16_t) * MPMAX);
    pb = (float *)ps_malloc(sizeof(float) * MPMAX);
  }
  for (int s = -1; s <= 1; s += 2) {
    stroke(lidF, s, 14); stroke(lashF, s, 12); stroke(browF, s, 16); stroke(noseF, s, 10); stroke(nostrilF, s, 8);
  }
  stroke(lipUF, 0, 22); stroke(lipLF, 0, 18);
  for (int s = -1; s <= 1; s += 2) stroke(jawF, s, 40);
  int curves = mpN; featE = eN;
  // superficie: grilla con leve desorden triangulada (look poligonal limpio)
  const float SP = 0.046f; const int GC = 32, GR = 46;
  int16_t (*gi)[GC] = (int16_t(*)[GC])ps_malloc(sizeof(int16_t) * GR * GC);
  for (int r = 0; r < GR; r++)
    for (int c = 0; c < GC; c++) {
      float u = -0.72f + c * SP + frand(-0.3f, 0.3f) * SP, v = -0.93f + r * SP + frand(-0.3f, 0.3f) * SP;
      gi[r][c] = (int16_t)addPt(u, v);
    }
  for (int r = 0; r < GR; r++)
    for (int c = 0; c < GC; c++) {
      int p0 = gi[r][c]; if (p0 < 0) continue;
      if (c + 1 < GC) addEdge(p0, gi[r][c + 1]);
      if (r + 1 < GR) addEdge(p0, gi[r + 1][c]);
      if (r + 1 < GR && c + 1 < GC) { if (esp_random() & 1) addEdge(p0, gi[r + 1][c + 1]); else if (gi[r][c + 1] >= 0) addEdge(gi[r][c + 1], gi[r + 1][c]); }
    }
  free(gi);
  for (int y = 0; y < SH; y++) bgRow[y] = C(mixc(W_BG_TOP, W_BG_BOT, y / (float)SH));
  Serial.printf("malla: %d puntos (%d de rasgos), %d aristas\n", mpN, curves, eN);
}

void drawSilhouette(Expr e, uint32_t now) {
  if (!mpN) buildMesh();
  const Pose &P = POSES[e];
  float k = 0.1f;
  pose.nod = lerpf(pose.nod, P.nod, k); pose.tilt = lerpf(pose.tilt, P.tilt, k); pose.glow = lerpf(pose.glow, P.glow, k);
  pose.accent = lerpf(pose.accent, P.accent, k); pose.breath = lerpf(pose.breath, P.breath, k);
  float t = now / 1000.0f;
  bool think = thinkingNow && !speakingNow;
  float R = 100;
  float hx = 120 + jX + (e == E_DIZZY ? sinf(t * 6) * 8 : 0);
  float hy = 112 + jY + pose.nod * 0.8f + bounce + sinf(t * 1.6f) * 1.2f * pose.breath;
  float mouth = speakingNow ? min(1.0f, spkLevel * 1.4f) : 0;
  float bright = constrain(pose.glow, 0.4f, 1.4f);
  float yaw = constrain(lookX * 0.4f + jYaw, -0.6f, 0.6f) + sinf(t * 0.35f) * 0.06f, pitch = constrain(-lookY * 0.22f + jPitch - pose.nod * 0.012f, -0.4f, 0.4f), roll = pose.tilt + jRoll;
  float cyw = cosf(yaw), syw = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch), crl = cosf(roll), srl = sinf(roll);
  float lx = -0.25f, ly = -0.45f, lz = 0.86f;
  RGB line = W_LINE;
  float warm = listening ? 0.55f : (speakingNow ? 0.25f + spkLevel * 0.4f : pose.accent * 0.5f);
  if (warm > 0.02f) line = mixc(line, K_ACC, warm);

  for (int y = 0; y < SH; y++) { uint16_t c = bgRow[y], *row = fb + y * SW; for (int x = 0; x < SW; x++) row[x] = c; }

  // proyectar
  for (int i = 0; i < mpN; i++) {
    MP &p = mp[i];
    float x = p.u * R, y = (p.v + p.mouthW * mouth * 0.05f) * R, z = p.z * R * 1.3f;
    float x1 = x * cyw + z * syw, z1 = -x * syw + z * cyw;
    float y1 = y * cp - z1 * sp, z2 = y * sp + z1 * cp;
    float x2 = x1 * crl - y1 * srl, y2 = x1 * srl + y1 * crl;
    float persp = 1 + z2 / 900.0f;
    psx[i] = (int16_t)(hx + x2 * persp); psy[i] = (int16_t)(hy + y2 * persp);
    float nx = p.nx * cyw + p.nz * syw, nz = -p.nx * syw + p.nz * cyw;
    float ny = p.ny * cp - nz * sp; nz = p.ny * sp + nz * cp;
    float diff = max(0.0f, nx * lx + ny * ly + nz * lz);
    float rim = p.ell > 0.8f ? (p.ell - 0.8f) * 3.0f : 0;  // borde brillante
    pb[i] = clamp01((0.05f + 1.0f * diff * diff + rim * 0.5f) * bright);
  }
  // superficie tenue sombreada (da volumen a la cara)
  for (int i = 0; i < mpN; i++) { float f = clamp01((1.05f - mp[i].v) / 0.45f) * pb[i]; if (f > 0.12f) g->fillRect(psx[i] - 2, psy[i] - 2, 5, 5, C(mixc(W_BG_BOT, line, f * f * 0.3f))); }
  // aristas
  for (int k = 0; k < eN; k++) {
    int a = ed[k][0], b = ed[k][1];
    int dx = psx[a] - psx[b], dy = psy[a] - psy[b];
    if (dx * dx + dy * dy > 700) continue;
    float br = (pb[a] + pb[b]) * 0.5f;
    float fadeNeck = clamp01((1.05f - max(mp[a].v, mp[b].v)) / 0.45f);  // el cuello se desvanece
    if (k < featE) br = max(br, 0.62f + 0.3f * br);                     // rasgos marcados
    br *= fadeNeck;
    if (br < 0.04f) continue;
    if (think) { float ph = sinf(t * 4 - mp[a].v * 6); if (ph > 0.85f) br = min(1.0f, br + 0.5f); }  // pulsos que bajan por la malla
    RGB c = br > 0.7f ? mixc(line, W_HOT, (br - 0.7f) * 3.3f) : mixc(W_BG_BOT, line, 0.15f + br * 1.2f);
    g->drawLine(psx[a], psy[a], psx[b], psy[b], C(c));
  }
  // nodos brillantes
  for (int i = 0; i < mpN; i += 2) if (pb[i] > 0.7f) g->drawPixel(psx[i], psy[i], C(mixc(line, W_HOT, pb[i])));

  // hilos que se desprenden del contorno (arriba y a los costados)
  int want = think ? 3 : (e == E_SLEEP ? 0 : 1);
  for (int s = 0; s < want; s++) {
    if (esp_random() % 3) continue;
    int i = esp_random() % mpN;
    if (mp[i].ell < 0.8f || mp[i].v > 0.5f) continue;
    for (auto &st : strands) if (!st.on) {
      float dx = mp[i].u, dy = mp[i].v - 0.05f, dn = sqrtf(dx * dx + dy * dy) + 0.01f;
      st = {true, (float)psx[i], (float)psy[i], dx / dn * frand(0.15f, 0.6f), dy / dn * frand(0.15f, 0.6f) - 0.1f, (int16_t)i, 0, (uint16_t)frand(70, 170)};
      break;
    }
  }
  for (auto &st : strands) {
    if (!st.on) continue;
    st.x += st.vx; st.y += st.vy; st.age++;
    if (st.age >= st.life) { st.on = false; continue; }
  }
  for (int a = 0; a < 70; a++) {
    Strand &s1 = strands[a];
    if (!s1.on) continue;
    float f = 1 - (float)s1.age / s1.life;
    uint16_t c = C(mixc(W_BG_BOT, line, f * 0.8f * bright));
    { float ddx = s1.x - psx[s1.from], ddy = s1.y - psy[s1.from]; if (ddx * ddx + ddy * ddy < 400) g->drawLine(s1.x, s1.y, psx[s1.from], psy[s1.from], c); }
    for (int b = a + 1; b < 70; b++) {
      Strand &s2 = strands[b];
      if (!s2.on) continue;
      float dx = s1.x - s2.x, dy = s1.y - s2.y;
      if (dx * dx + dy * dy < 500) g->drawLine(s1.x, s1.y, s2.x, s2.y, C(mixc(W_BG_BOT, line, f * 0.5f * bright)));
    }
    g->fillRect(s1.x, s1.y, 2, 2, C(mixc(W_BG_BOT, W_HOT, f * bright)));
  }
}

void drawSpark(float x, float y, float s, uint16_t c) {
  g->fillTriangle(x - s, y, x, y - s * 0.28f, x, y + s * 0.28f, c);
  g->fillTriangle(x + s, y, x, y - s * 0.28f, x, y + s * 0.28f, c);
  g->fillTriangle(x, y - s, x - s * 0.28f, y, x + s * 0.28f, y, c);
  g->fillTriangle(x, y + s, x - s * 0.28f, y, x + s * 0.28f, y, c);
}

void drawOverlays(uint32_t now) {
  if (infoUnread > 0) { g->fillCircle(132, 11, 3, C(K_ACC)); }
  drawSpark(120, 11, 4.5f, C(bridgeOk ? K_ACC : (wifiOk ? K_DIM : RGB{110, 45, 45})));
  if (uiMode == UI_RING) return;
  if (listening) {
    int m = 6 - (int)(micLevel * 4), L = 18 + (int)(micLevel * 10);
    uint16_t a = C(K_ACC);
    g->drawFastHLine(m, m, L, a); g->drawFastVLine(m, m, L, a);
    g->drawFastHLine(239 - m - L, m, L, a); g->drawFastVLine(239 - m, m, L, a);
    g->drawFastHLine(m, 239 - m, L, a); g->drawFastVLine(m, 239 - m - L, L, a);
    g->drawFastHLine(239 - m - L, 239 - m, L, a); g->drawFastVLine(239 - m, 239 - m - L, L, a);
  }
  if (speakingNow || listening) {
    float lvl = speakingNow ? spkLevel : micLevel;
    for (int i = 0; i < 21; i++) {
      float hgt = 2 + lvl * 16 * (0.3f + 0.7f * fabsf(sinf(i * 0.9f + now / 70.0f)));
      g->fillRect(70 + i * 5, 226 - hgt / 2, 2, hgt, C(mixc(K_DIM, K_ACC, speakingNow ? 1 : 0.4f + lvl)));
    }
  }
}

// ================================================================ LVGL: display, táctil, UI
static lv_disp_draw_buf_t drawBuf;
static lv_disp_drv_t dispDrv;
static lv_indev_drv_t indevDrv;
lv_obj_t *faceCanvas, *lblTime, *lblBatt, *lblSub, *volBox, *volBar, *volLbl;
lv_obj_t *iPnl, *iList, *iDate, *iAgenda, *iAvLbl, *cPnl, *cRows, *cFoot, *cChip[3], *cRemember, *cDict, *pBtSub, *ddModel, *pnl, *pTime, *pDate, *pWifi, *pWifiSub, *pBrain, *pBrainSub, *pBatt, *pBattSub, *pBattBar, *pBattIcon, *pBt, *pFoot, *sVol = nullptr, *sBri;
volatile bool tpDown = false; volatile int tpX = 0, tpY = 0;

void flushCb(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *c) {
  panel->draw16bitRGBBitmap(a->x1, a->y1, (uint16_t *)&c->full, a->x2 - a->x1 + 1, a->y2 - a->y1 + 1);
  lv_disp_flush_ready(d);
}
void touchCb(lv_indev_drv_t *, lv_indev_data_t *data) {
  data->state = (tpDown && !mouseMode && (panelOpen || ctlOpen || infoOpen)) ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
  data->point.x = tpX; data->point.y = tpY;
}

extern uint32_t ringUs[3];
extern volatile bool suspendWanted;
void onModel(lv_event_t *e);
void bleStop();
// paleta y piezas comunes de los paneles
#define COL_BG 0x050506
#define COL_CARD 0x101114
#define COL_LINE 0x1d1f24
#define COL_TXT 0xf2f3f5
#define COL_SUB 0x8b9099
#define COL_MUTE 0x5a5f68
#define COL_GOLD 0xF5C418
#define COL_GREEN 0x7fd18b
#define COL_BLUE 0x78a6ff
#define COL_RED 0xe5736a
void mouseSet(bool on);
void mouseTouch(bool down, int x, int y, uint32_t now);
void mouseImu(float dt);
void mouseUi();
extern float mouseSens, mbx, mby; extern bool mouseInvX, mouseInvY;
lv_obj_t *mPnl, *mDot, *mState, *mHint;
lv_obj_t *label(lv_obj_t *parent, const lv_font_t *f, uint32_t col, const char *txt) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, f, 0); lv_obj_set_style_text_color(l, LVC(col), 0);
  lv_label_set_text(l, txt);
  return l;
}
lv_obj_t *plain(lv_obj_t *parent, int w, int h) {  // contenedor transparente sin borde ni scroll
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0); lv_obj_set_style_radius(o, 0, 0);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}
lv_obj_t *card(lv_obj_t *parent, int w) {
  lv_obj_t *c = lv_obj_create(parent);
  lv_obj_set_size(c, w, LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(c, LVC(COL_CARD), 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(c, LVC(COL_LINE), 0); lv_obj_set_style_border_width(c, 1, 0);
  lv_obj_set_style_radius(c, 14, 0); lv_obj_set_style_pad_all(c, 10, 0); lv_obj_set_style_pad_row(c, 3, 0);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  return c;
}
lv_obj_t *thinBar(lv_obj_t *parent, int w, uint32_t col) {
  lv_obj_t *b = lv_bar_create(parent);
  lv_obj_set_size(b, w, 4);
  lv_obj_set_style_bg_color(b, LVC(0x23262b), LV_PART_MAIN); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(b, LVC(col), LV_PART_INDICATOR);
  lv_obj_set_style_radius(b, 2, LV_PART_MAIN); lv_obj_set_style_radius(b, 2, LV_PART_INDICATOR);
  lv_bar_set_range(b, 0, 100);
  return b;
}
lv_obj_t *section(lv_obj_t *parent, const char *txt) {  // título de sección en versalitas
  lv_obj_t *l = label(parent, &lv_font_montserrat_12, COL_MUTE, txt);
  lv_obj_set_style_text_letter_space(l, 2, 0);
  lv_obj_set_width(l, 220); lv_obj_set_style_pad_top(l, 4, 0);
  return l;
}
lv_obj_t *panelBase(lv_obj_t *scr, int x, int y, lv_flex_flow_t flow) {  // hoja de pantalla completa que se desliza
  lv_obj_t *p = lv_obj_create(scr);
  lv_obj_set_size(p, SW, SH); lv_obj_set_pos(p, x, y);
  lv_obj_set_style_bg_color(p, LVC(COL_BG), 0); lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(p, 0, 0); lv_obj_set_style_radius(p, 0, 0);
  lv_obj_set_style_pad_all(p, 10, 0); lv_obj_set_style_pad_row(p, 8, 0); lv_obj_set_style_pad_column(p, 8, 0);
  lv_obj_set_flex_flow(p, flow);
  lv_obj_set_scroll_dir(p, LV_DIR_VER); lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_OFF);
  return p;
}
lv_obj_t *header(lv_obj_t *parent, const char *title, lv_obj_t **right) {  // título grande + dato chico a la derecha
  lv_obj_t *h = plain(parent, 220, 32);
  lv_obj_t *t = label(h, &lv_font_montserrat_24, COL_TXT, title); lv_obj_align(t, LV_ALIGN_LEFT_MID, 2, 0);
  lv_obj_t *r = label(h, &lv_font_montserrat_12, COL_SUB, ""); lv_obj_align(r, LV_ALIGN_RIGHT_MID, -2, 2);
  if (right) *right = r;
  return h;
}
void styleSwitch(lv_obj_t *sw) {
  lv_obj_set_size(sw, 44, 24);
  lv_obj_set_style_bg_color(sw, LVC(0x2a2d33), LV_PART_MAIN); lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sw, LVC(COL_GOLD), (lv_style_selector_t)LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, (lv_style_selector_t)LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(sw, LVC(0xeceef1), LV_PART_KNOB);
  lv_obj_set_style_shadow_width(sw, 0, LV_PART_KNOB);
  lv_obj_set_ext_click_area(sw, 8);
}
// fila "nombre + descripción ........ interruptor"
lv_obj_t *toggleRow(lv_obj_t *parent, const char *name, const char *desc, bool on, lv_event_cb_t cb, intptr_t idx, lv_obj_t **swOut = nullptr) {
  lv_obj_t *c = card(parent, 220);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_ver(c, 8, 0);
  lv_obj_t *col = plain(c, 140, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(col, 1, 0);
  label(col, &lv_font_montserrat_16, on ? COL_TXT : COL_MUTE, name);
  lv_obj_t *d = label(col, &lv_font_montserrat_12, on ? COL_SUB : COL_MUTE, desc);
  lv_label_set_long_mode(d, LV_LABEL_LONG_DOT); lv_obj_set_width(d, 140);
  lv_obj_t *sw = lv_switch_create(c);
  styleSwitch(sw);
  if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
  lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, (void *)idx);
  if (swOut) *swOut = sw;
  return c;
}
lv_obj_t *chip(lv_obj_t *parent, const char *txt, int w, lv_event_cb_t cb, intptr_t idx) {
  lv_obj_t *b = lv_btn_create(parent);
  lv_obj_set_size(b, w, 34); lv_obj_set_style_radius(b, 17, 0);
  lv_obj_set_style_bg_color(b, LVC(COL_CARD), 0); lv_obj_set_style_border_color(b, LVC(COL_LINE), 0); lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_t *l = label(b, &lv_font_montserrat_14, COL_SUB, txt); lv_obj_center(l);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)idx);
  return b;
}
void chipActive(lv_obj_t *b, bool on) {
  lv_obj_set_style_bg_color(b, LVC(on ? COL_GOLD : COL_CARD), 0);
  lv_obj_set_style_border_color(b, LVC(on ? COL_GOLD : COL_LINE), 0);
  lv_obj_set_style_text_color(lv_obj_get_child(b, 0), LVC(on ? 0x111111 : COL_SUB), 0);
}
// deslizador con ícono, dentro de una tarjeta
lv_obj_t *sliderRow(lv_obj_t *parent, const char *icon, int val, lv_event_cb_t cb) {
  lv_obj_t *r = plain(parent, 200, 28);
  lv_obj_t *ic = label(r, &lv_font_montserrat_16, COL_SUB, icon); lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t *s = lv_slider_create(r);
  lv_obj_set_size(s, 156, 6); lv_obj_align(s, LV_ALIGN_RIGHT_MID, -6, 0);
  lv_obj_set_style_bg_color(s, LVC(0x23262b), LV_PART_MAIN);
  lv_obj_set_style_bg_color(s, LVC(COL_GOLD), LV_PART_INDICATOR);
  lv_obj_set_style_bg_grad_color(s, LVC(0xffe27a), LV_PART_INDICATOR); lv_obj_set_style_bg_grad_dir(s, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(s, LVC(0xf2f3f5), LV_PART_KNOB); lv_obj_set_style_pad_all(s, 6, LV_PART_KNOB);
  lv_obj_set_style_shadow_width(s, 0, LV_PART_KNOB);
  lv_obj_set_ext_click_area(s, 12);
  lv_slider_set_range(s, 0, 100); lv_slider_set_value(s, val, LV_ANIM_OFF);
  lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, nullptr);
  return s;
}
void applyBrightness() { ledcWrite(0, screenOff ? 0 : (pet.asleep ? 10 : map(constrain(brightness, 5, 100), 0, 100, 0, 1023))); }
void onVol(lv_event_t *e) { volume = lv_slider_get_value(lv_event_get_target(e)); audioSetVolume(volume); prefs.putInt("vol", volume); }
void onBri(lv_event_t *e) { brightness = lv_slider_get_value(lv_event_get_target(e)); applyBrightness(); prefs.putInt("bri", brightness); }

// conectores que informa el cerebro (lo que se puede prender o apagar en esta charla)
struct Conn { char id[16]; char n[20]; char d[30]; bool on; };
Conn ctlConn[10]; int ctlN = 0;
bool dictMode = false;  // true: la voz va a la PC como dictado (sin IA); false: habla con la IA
void onDictMode(lv_event_t *e);
bool ctlPriv = false, ctlRemember = false; char ctlPerfil[12] = ""; int ctlExp = 0, ctlCharla = 0;
lv_obj_t *cState;
bool agendaScroll = false;
void onConn(lv_event_t *e); void onChip(lv_event_t *e); void onNewChat(lv_event_t *e); void onRemember(lv_event_t *e);

// mosaico de estado: ícono + título chico, valor y detalle
lv_obj_t *tile(lv_obj_t *parent, const char *icon, const char *title, lv_obj_t **val, lv_obj_t **sub, lv_obj_t **icoOut = nullptr) {
  lv_obj_t *c = card(parent, 106);
  lv_obj_t *top = plain(c, 86, 16);
  lv_obj_t *ic = label(top, &lv_font_montserrat_12, COL_GOLD, icon); lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t *t = label(top, &lv_font_montserrat_12, COL_MUTE, title); lv_obj_align(t, LV_ALIGN_LEFT_MID, 18, 0);
  lv_obj_set_style_text_letter_space(t, 1, 0);
  *val = label(c, &lv_font_montserrat_16, COL_TXT, "-"); lv_label_set_long_mode(*val, LV_LABEL_LONG_DOT); lv_obj_set_width(*val, 86);
  *sub = label(c, &lv_font_montserrat_12, COL_SUB, ""); lv_label_set_long_mode(*sub, LV_LABEL_LONG_DOT); lv_obj_set_width(*sub, 86);
  if (icoOut) *icoOut = ic;
  return c;
}

void buildUI() {
  lv_obj_t *scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, LVC(0x000000), 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  faceCanvas = lv_canvas_create(scr);
  lv_canvas_set_buffer(faceCanvas, fb, SW, SH, LV_IMG_CF_TRUE_COLOR);
  lv_obj_set_pos(faceCanvas, 0, 0);
  lblTime = label(scr, &lv_font_montserrat_12, 0x7d8f99, ""); lv_obj_set_pos(lblTime, 10, 4);
  lblBatt = label(scr, &lv_font_montserrat_12, 0x7d8f99, ""); lv_obj_align(lblBatt, LV_ALIGN_TOP_RIGHT, -10, 4);
  lblBrand = label(scr, &lv_font_montserrat_20, 0xe6e6e6, "AI Square");
  lv_obj_align(lblBrand, LV_ALIGN_CENTER, 0, 1); lv_obj_set_style_text_opa(lblBrand, LV_OPA_TRANSP, 0);
  lblSub = label(scr, &lv_font_montserrat_14, 0x9a9a9a, "");
  lv_obj_set_width(lblSub, 220); lv_label_set_long_mode(lblSub, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(lblSub, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(lblSub, LV_ALIGN_BOTTOM_MID, 0, -8);
  volBox = lv_obj_create(scr);
  lv_obj_set_size(volBox, 150, 34); lv_obj_align(volBox, LV_ALIGN_BOTTOM_MID, 0, -12);
  lv_obj_set_style_bg_color(volBox, LVC(0x0c0c0c), 0); lv_obj_set_style_border_color(volBox, LVC(0x1a1a1a), 0);
  lv_obj_set_style_radius(volBox, 17, 0); lv_obj_set_style_pad_hor(volBox, 14, 0); lv_obj_clear_flag(volBox, LV_OBJ_FLAG_SCROLLABLE);
  volLbl = label(volBox, &lv_font_montserrat_12, 0x888888, LV_SYMBOL_VOLUME_MAX); lv_obj_align(volLbl, LV_ALIGN_LEFT_MID, 0, 0);
  volBar = thinBar(volBox, 90, 0xF5C418); lv_obj_align(volBar, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_flag(volBox, LV_OBJ_FLAG_HIDDEN);

  // ---------- Estado (se abre deslizando desde arriba)
  pnl = panelBase(scr, 0, -SH, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_t *hdr = plain(pnl, 220, 52);
  pTime = label(hdr, &lv_font_montserrat_32, COL_TXT, "--:--");
  pDate = label(hdr, &lv_font_montserrat_12, COL_SUB, ""); lv_obj_align(pDate, LV_ALIGN_BOTTOM_LEFT, 2, 0);
  lv_obj_t *dot = lv_obj_create(hdr); lv_obj_set_size(dot, 8, 8); lv_obj_set_style_radius(dot, 4, 0);
  lv_obj_set_style_bg_color(dot, LVC(COL_GOLD), 0); lv_obj_set_style_border_width(dot, 0, 0); lv_obj_align(dot, LV_ALIGN_TOP_RIGHT, -2, 14);
  lv_obj_t *brand = label(hdr, &lv_font_montserrat_14, COL_SUB, "AI Square"); lv_obj_align(brand, LV_ALIGN_TOP_RIGHT, -16, 8);

  lv_obj_t *c;
  tile(pnl, LV_SYMBOL_WIFI, "WIFI", &pWifi, &pWifiSub);
  tile(pnl, LV_SYMBOL_SETTINGS, "CEREBRO", &pBrain, &pBrainSub);
  c = tile(pnl, LV_SYMBOL_BATTERY_FULL, "BATERIA", &pBatt, &pBattSub, &pBattIcon); pBattBar = thinBar(c, 86, COL_TXT);
  tile(pnl, LV_SYMBOL_BLUETOOTH, "BLUETOOTH", &pBt, &pBtSub);
  c = card(pnl, 220); section(c, "MODELO DE IA");
  ddModel = lv_dropdown_create(c);
  lv_obj_set_width(ddModel, 198);
  lv_dropdown_set_options(ddModel, "-");
  lv_obj_set_style_bg_color(ddModel, LVC(0x16181c), 0); lv_obj_set_style_border_color(ddModel, LVC(COL_LINE), 0);
  lv_obj_set_style_text_color(ddModel, LVC(COL_GOLD), 0); lv_obj_set_style_text_font(ddModel, &lv_font_montserrat_14, 0);
  lv_obj_set_style_radius(ddModel, 10, 0);
  lv_obj_add_event_cb(ddModel, onModel, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(ddModel, [](lv_event_t *e) {
    lv_obj_t *list = lv_dropdown_get_list(lv_event_get_target(e));
    if (!list) return;
    lv_obj_set_style_bg_color(list, LVC(0x101114), 0); lv_obj_set_style_border_color(list, LVC(COL_LINE), 0);
    lv_obj_set_style_text_color(list, LVC(COL_TXT), 0); lv_obj_set_style_text_font(list, &lv_font_montserrat_14, 0);
    lv_obj_set_style_bg_color(list, LVC(COL_GOLD), LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(list, LVC(0x080808), LV_PART_SELECTED | LV_STATE_CHECKED);
  }, LV_EVENT_READY, nullptr);
  c = card(pnl, 220); lv_obj_set_style_pad_row(c, 6, 0);
  sVol = sliderRow(c, LV_SYMBOL_VOLUME_MAX, volume, onVol);
  sBri = sliderRow(c, LV_SYMBOL_EYE_OPEN, brightness, onBri);
  lv_obj_t *bm = lv_btn_create(pnl);
  lv_obj_set_size(bm, 220, 40); lv_obj_set_style_radius(bm, 14, 0);
  lv_obj_set_style_bg_color(bm, LVC(COL_CARD), 0); lv_obj_set_style_border_color(bm, LVC(COL_GOLD), 0); lv_obj_set_style_border_width(bm, 1, 0);
  lv_obj_set_style_shadow_width(bm, 0, 0);
  lv_obj_t *bml = label(bm, &lv_font_montserrat_14, COL_GOLD, LV_SYMBOL_BLUETOOTH "  Mouse y presentador"); lv_obj_center(bml);
  lv_obj_add_event_cb(bm, [](lv_event_t *) { mouseSet(true); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *bs = lv_btn_create(pnl);
  lv_obj_set_size(bs, 220, 40); lv_obj_set_style_radius(bs, 14, 0);
  lv_obj_set_style_bg_color(bs, LVC(COL_CARD), 0); lv_obj_set_style_border_color(bs, LVC(COL_LINE), 0); lv_obj_set_style_border_width(bs, 1, 0);
  lv_obj_set_style_shadow_width(bs, 0, 0);
  lv_obj_t *bl = label(bs, &lv_font_montserrat_14, COL_RED, LV_SYMBOL_POWER "  Suspender"); lv_obj_center(bl);
  lv_obj_add_event_cb(bs, [](lv_event_t *) { suspendWanted = true; }, LV_EVENT_CLICKED, nullptr);
  pFoot = label(pnl, &lv_font_montserrat_12, COL_MUTE, ""); lv_obj_set_width(pFoot, 220);
  lv_obj_set_style_text_align(pFoot, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_add_flag(pnl, LV_OBJ_FLAG_HIDDEN);

  // ---------- Hoy: agenda del día y avisos (se abre deslizando a la derecha)
  iPnl = panelBase(scr, -SW, 0, LV_FLEX_FLOW_COLUMN);
  header(iPnl, "Hoy", &iDate);
  iAgenda = plain(iPnl, 220, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(iAgenda, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(iAgenda, 6, 0);
  iAvLbl = section(iPnl, "AVISOS"); lv_obj_add_flag(iAvLbl, LV_OBJ_FLAG_HIDDEN);
  iList = plain(iPnl, 220, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(iList, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(iList, 6, 0);
  lv_obj_t *ihint = label(iPnl, &lv_font_montserrat_12, 0x3c4048, "Desliza a la izquierda para cerrar");
  lv_obj_set_width(ihint, 220); lv_obj_set_style_text_align(ihint, LV_TEXT_ALIGN_CENTER, 0); lv_obj_set_style_pad_top(ihint, 4, 0);
  lv_obj_add_flag(iPnl, LV_OBJ_FLAG_HIDDEN);

  // ---------- Control: conectores, modo y charla (se abre deslizando desde abajo)
  cPnl = panelBase(scr, 0, SH, LV_FLEX_FLOW_COLUMN);
  header(cPnl, "Control", &cState);
  section(cPnl, "CONECTORES");
  cRows = plain(cPnl, 220, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(cRows, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(cRows, 6, 0);
  { lv_obj_t *w = card(cRows, 220); label(w, &lv_font_montserrat_14, COL_SUB, "Cargando..."); }
  ctlRemember = prefs.getBool("ctlfix", false); dictMode = prefs.getBool("dmode", false);
  section(cPnl, "VOZ");
  toggleRow(cPnl, "Dictado", "escribe en la PC, sin IA", dictMode, onDictMode, 0, &cDict);
  section(cPnl, "MODO");
  lv_obj_t *chips = plain(cPnl, 220, 34);
  lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW); lv_obj_set_style_pad_column(chips, 6, 0);
  cChip[0] = chip(chips, "Todo", 62, onChip, 0); cChip[1] = chip(chips, "Foco", 62, onChip, 1); cChip[2] = chip(chips, "Privado", 84, onChip, 2);
  lv_obj_t *nb = lv_btn_create(cPnl);
  lv_obj_set_size(nb, 220, 40); lv_obj_set_style_radius(nb, 14, 0);
  lv_obj_set_style_bg_color(nb, LVC(COL_GOLD), 0); lv_obj_set_style_bg_grad_color(nb, LVC(0xd9a90f), 0); lv_obj_set_style_bg_grad_dir(nb, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_shadow_width(nb, 0, 0);
  lv_obj_t *nl = label(nb, &lv_font_montserrat_16, 0x111111, LV_SYMBOL_REFRESH "  Nueva charla"); lv_obj_center(nl);
  lv_obj_add_event_cb(nb, onNewChat, LV_EVENT_CLICKED, nullptr);
  toggleRow(cPnl, "Dejar fijo", "lo apagado sigue apagado", ctlRemember, onRemember, 0, &cRemember);
  cFoot = label(cPnl, &lv_font_montserrat_12, COL_MUTE, ""); lv_obj_set_width(cFoot, 220);
  lv_obj_set_style_text_align(cFoot, LV_TEXT_ALIGN_CENTER, 0); lv_label_set_long_mode(cFoot, LV_LABEL_LONG_WRAP);
  lv_obj_add_flag(cPnl, LV_OBJ_FLAG_HIDDEN);

  // ---------- vista del modo "Mouse y presentador" (encima de todo; los toques los maneja handleTouch)
  mPnl = lv_obj_create(scr);
  lv_obj_set_size(mPnl, SW, SH); lv_obj_set_pos(mPnl, 0, 0);
  lv_obj_set_style_bg_color(mPnl, LVC(0x080808), 0); lv_obj_set_style_bg_opa(mPnl, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(mPnl, 0, 0); lv_obj_set_style_radius(mPnl, 0, 0);
  lv_obj_clear_flag(mPnl, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *mt = label(mPnl, &lv_font_montserrat_20, 0xe6e6e6, "Mouse y presentador"); lv_obj_align(mt, LV_ALIGN_TOP_MID, 0, 18);
  mDot = lv_obj_create(mPnl); lv_obj_set_size(mDot, 14, 14); lv_obj_set_style_radius(mDot, 7, 0); lv_obj_set_style_border_width(mDot, 0, 0);
  lv_obj_align(mDot, LV_ALIGN_TOP_MID, 0, 62);
  mState = label(mPnl, &lv_font_montserrat_14, 0xdddddd, ""); lv_obj_align(mState, LV_ALIGN_TOP_MID, 0, 86);
  mHint = label(mPnl, &lv_font_montserrat_12, 0x666666, "");
  lv_obj_set_width(mHint, 210); lv_label_set_long_mode(mHint, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(mHint, LV_TEXT_ALIGN_CENTER, 0); lv_obj_align(mHint, LV_ALIGN_TOP_MID, 0, 116);
  const char *bn[2] = {"B  negro", LV_SYMBOL_CLOSE "  Salir"};
  for (int i = 0; i < 2; i++) {  // botones dibujados; handleTouch decide por zona (y > 190)
    lv_obj_t *b = lv_obj_create(mPnl);
    lv_obj_set_size(b, 104, 40); lv_obj_set_pos(b, 8 + i * 112, 192);
    lv_obj_set_style_radius(b, 10, 0); lv_obj_set_style_bg_color(b, LVC(0x141414), 0);
    lv_obj_set_style_border_color(b, LVC(i ? 0x2a2a2a : 0xF5C418), 0); lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *l = label(b, &lv_font_montserrat_14, i ? 0xdddddd : 0xF5C418, bn[i]); lv_obj_center(l);
  }
  lv_obj_add_flag(mPnl, LV_OBJ_FLAG_HIDDEN);
}

static void animUY(void *obj, int32_t v) { lv_obj_set_y((lv_obj_t *)obj, v); }
static void animUDone(lv_anim_t *a) { if (!ctlOpen) lv_obj_add_flag(cPnl, LV_OBJ_FLAG_HIDDEN); }
void setControl(bool open) {
  if (open == ctlOpen) return;
  ctlOpen = open;
  if (open) { ctlWanted = true; lv_obj_clear_flag(cPnl, LV_OBJ_FLAG_HIDDEN); lv_obj_scroll_to_y(cPnl, 0, LV_ANIM_OFF); }
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, cPnl); lv_anim_set_exec_cb(&a, animUY);
  lv_anim_set_values(&a, lv_obj_get_y(cPnl), open ? 0 : SH);
  lv_anim_set_time(&a, 280); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_ready_cb(&a, animUDone);
  lv_anim_start(&a);
  lastInteraction = millis();
}
void ctlPost(const String &body) {
  portENTER_CRITICAL(&mux);
  if (ctlOutN < 4) ctlOut[ctlOutN++] = body;
  portEXIT_CRITICAL(&mux);
  lastInteraction = millis();
}
void onConn(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  if (i < 0 || i >= ctlN) return;
  bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
  ctlConn[i].on = on;
  JsonDocument q; q["set"] = (const char *)ctlConn[i].id; q["on"] = on;
  if (!on && ctlRemember) q["fijo"] = true;
  String b; serializeJson(q, b); ctlPost(b);
}
void onChip(lv_event_t *e) {
  static const char *names[] = {"todo", "foco", "privado"};
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  JsonDocument q;
  if (i == 2) q["privado"] = !ctlPriv; else q["perfil"] = names[i];
  String b; serializeJson(q, b); ctlPost(b);
}
void onNewChat(lv_event_t *) { ctlPost("{\"accion\":\"nueva\"}"); lv_label_set_text(cFoot, "Charla nueva: contexto limpio y conectores como al inicio."); }
void onDictMode(lv_event_t *e) {
  dictMode = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
  prefs.putBool("dmode", dictMode);
  lv_label_set_text(cFoot, dictMode ? (dictActivo() ? "Dictado: lo que digas se escribe en la PC." : "Dictado activo, pero no hay PC conectada.") : "Hablás con la IA.");
}
void onRemember(lv_event_t *e) { ctlRemember = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED); prefs.putBool("ctlfix", ctlRemember); }

void updateControl() {
  if (!ctlNew || tpDown) return;
  ctlNew = false;
  lv_obj_clean(cRows);
  JsonDocument d;
  if (!ctlJson.length() || deserializeJson(d, ctlJson)) {
    ctlN = 0;
    lv_obj_t *w = card(cRows, 220); label(w, &lv_font_montserrat_16, COL_TXT, "Sin conexion"); label(w, &lv_font_montserrat_12, COL_SUB, "Revisa el cerebro (bridge o worker).");
    lv_label_set_text(cFoot, ""); lv_label_set_text(cState, "");
    return;
  }
  ctlN = 0;
  for (JsonObject o : d["conectores"].as<JsonArray>()) {
    if (ctlN >= 10) break;
    Conn &k = ctlConn[ctlN];
    strlcpy(k.id, o["id"] | "", sizeof k.id);
    strlcpy(k.n, fold(String((const char *)(o["n"] | ""))).c_str(), sizeof k.n);
    strlcpy(k.d, fold(String((const char *)(o["d"] | ""))).c_str(), sizeof k.d);
    k.on = o["on"] | true;
    toggleRow(cRows, k.n, k.d, k.on, onConn, ctlN);
    ctlN++;
  }
  ctlPriv = d["privado"] | false;
  strlcpy(ctlPerfil, d["perfil"] | "", sizeof ctlPerfil);
  ctlExp = d["expira_min"] | 0; ctlCharla = d["charla"] | 0;
  bool anyOff = false; for (int i = 0; i < ctlN; i++) anyOff |= !ctlConn[i].on;
  lv_obj_set_style_opa(cRows, ctlPriv ? LV_OPA_40 : LV_OPA_COVER, 0);
  chipActive(cChip[0], !ctlPriv && !anyOff && !ctlPerfil[0]);
  chipActive(cChip[1], !ctlPriv && !strcmp(ctlPerfil, "foco"));
  chipActive(cChip[2], ctlPriv);
  lv_label_set_text(cState, ctlPriv ? "PRIVADO" : (anyOff ? (ctlExp ? "TEMPORAL" : "FIJO") : ""));
  lv_obj_set_style_text_color(cState, LVC(ctlPriv ? COL_GOLD : COL_SUB), 0);
  char b[96];
  if (ctlPriv) snprintf(b, sizeof b, "Modo privado: solo conversa, sin herramientas.");
  else if (ctlExp) snprintf(b, sizeof b, "Charla: %d turnos. Vuelve a lo normal en %d min sin uso.", ctlCharla, ctlExp);
  else snprintf(b, sizeof b, "Charla: %d turnos.", ctlCharla);
  lv_label_set_text(cFoot, b);
}

// ---------------------------------------------------------------- Hoy: agenda del día
static int hmMin(const char *s) { return (s && strlen(s) >= 5) ? ((s[0] - '0') * 10 + (s[1] - '0')) * 60 + (s[3] - '0') * 10 + (s[4] - '0') : -1; }
static void stateCard(const char *title, const char *sub) {
  lv_obj_t *w = card(iAgenda, 220);
  label(w, &lv_font_montserrat_16, COL_TXT, title);
  if (sub && *sub) { lv_obj_t *l = label(w, &lv_font_montserrat_12, COL_SUB, sub); lv_obj_set_width(l, 198); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); }
}
void rebuildAgenda() {
  lv_obj_clean(iAgenda);
  struct tm t; int nowMin = -1;
  if (timeOk && getLocalTime(&t, 0)) {
    nowMin = t.tm_hour * 60 + t.tm_min;
    static const char *dias[] = {"dom", "lun", "mar", "mie", "jue", "vie", "sab"};
    static const char *mes[] = {"ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sep", "oct", "nov", "dic"};
    char b[32]; snprintf(b, sizeof b, "%s %d %s", dias[t.tm_wday], t.tm_mday, mes[t.tm_mon]); lv_label_set_text(iDate, b);
  }
  JsonDocument d;
  if (!agendaJson.length()) { stateCard("Cargando agenda...", ""); return; }
  if (deserializeJson(d, agendaJson)) { stateCard("No pude leer la agenda", ""); return; }
  const char *estado = d["estado"] | "ok";
  if (!strcmp(estado, "sin_conexion")) { stateCard("Calendario sin conectar", "Autoriza Google Calendar en Composio para ver tu dia aqui."); return; }
  if (!strcmp(estado, "sin_composio")) { stateCard("Falta Composio", "Conecta tus apps para ver la agenda."); return; }
  if (strcmp(estado, "ok")) { stateCard("No pude leer el calendario", fold(String((const char *)(d["msg"] | ""))).c_str()); return; }
  JsonArray ev = d["eventos"].as<JsonArray>();
  if (ev.size() == 0) { stateCard("Sin eventos hoy", "Tu dia esta libre."); return; }
  bool nextDone = false; lv_obj_t *focus = nullptr;
  for (JsonObject e : ev) {
    String title = fold(String((const char *)(e["t"] | "")));
    if (title.length() > 46) title = title.substring(0, 44) + "...";
    String place = fold(String((const char *)(e["l"] | "")));
    if (e["dia"] | false) {  // todo el día: tira finita arriba
      lv_obj_t *c = card(iAgenda, 220); lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW); lv_obj_set_style_pad_ver(c, 7, 0); lv_obj_set_style_pad_column(c, 8, 0);
      lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      label(c, &lv_font_montserrat_12, COL_GOLD, "TODO EL DIA");
      lv_obj_t *l = label(c, &lv_font_montserrat_14, COL_TXT, title.c_str()); lv_obj_set_width(l, 110); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
      continue;
    }
    const char *h = e["h"] | "", *f = e["f"] | "";
    int s0 = hmMin(h), e0 = hmMin(f); if (e0 < 0) e0 = s0 + 30;
    bool past = nowMin >= 0 && nowMin >= e0, cur = nowMin >= 0 && nowMin >= s0 && nowMin < e0;
    bool nxt = !past && !cur && nowMin >= 0 && !nextDone;
    if (cur || nxt) nextDone = true;
    uint32_t bar = cur ? COL_GOLD : (nxt ? COL_TXT : (past ? 0x23262b : 0x3a3e46));
    lv_obj_t *c = card(iAgenda, 220);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_border_side(c, LV_BORDER_SIDE_LEFT, 0); lv_obj_set_style_border_width(c, 3, 0); lv_obj_set_style_border_color(c, LVC(bar), 0);
    lv_obj_set_style_pad_ver(c, 8, 0);
    lv_obj_t *top = plain(c, 196, 16);
    String when = String(h) + (strlen(f) ? String(" - ") + f : String(""));
    lv_obj_t *tl = label(top, &lv_font_montserrat_14, cur ? COL_GOLD : (past ? COL_MUTE : COL_SUB), when.c_str()); lv_obj_align(tl, LV_ALIGN_LEFT_MID, 0, 0);
    if (cur || nxt) {
      String tag = cur ? String("AHORA") : (s0 - nowMin < 60 ? String("en ") + (s0 - nowMin) + " min" : String("en ") + (s0 - nowMin) / 60 + " h " + (s0 - nowMin) % 60);
      lv_obj_t *g2 = label(top, &lv_font_montserrat_12, cur ? COL_GOLD : COL_TXT, tag.c_str()); lv_obj_align(g2, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    lv_obj_t *tt = label(c, &lv_font_montserrat_16, past ? COL_MUTE : COL_TXT, title.c_str()); lv_obj_set_width(tt, 196); lv_label_set_long_mode(tt, LV_LABEL_LONG_WRAP);
    if (place.length()) { lv_obj_t *pl = label(c, &lv_font_montserrat_12, past ? COL_MUTE : COL_SUB, place.c_str()); lv_obj_set_width(pl, 196); lv_label_set_long_mode(pl, LV_LABEL_LONG_DOT); }
    if (!focus && (cur || nxt)) focus = c;
  }
  if (agendaScroll) {  // al abrir, que lo actual o lo que sigue quede arriba
    agendaScroll = false;
    lv_obj_update_layout(iPnl);
    if (focus) lv_obj_scroll_to_y(iPnl, max(0, (int)lv_obj_get_y(focus) - 46), LV_ANIM_OFF);
  }
}
void updateAgenda() { if (agendaNew) { agendaNew = false; rebuildAgenda(); } }

static void animY(void *obj, int32_t v) { lv_obj_set_y((lv_obj_t *)obj, v); }
static void animDone(lv_anim_t *a) { if (!panelOpen) lv_obj_add_flag(pnl, LV_OBJ_FLAG_HIDDEN); }
void updatePanel();
void setPanel(bool open) {
  if (open == panelOpen) return;
  panelOpen = open;
  if (open) { updatePanel(); lv_obj_clear_flag(pnl, LV_OBJ_FLAG_HIDDEN); lv_obj_scroll_to_y(pnl, 0, LV_ANIM_OFF); }
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, pnl); lv_anim_set_exec_cb(&a, animY);
  lv_anim_set_values(&a, lv_obj_get_y(pnl), open ? 0 : -SH);
  lv_anim_set_time(&a, 280); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_ready_cb(&a, animDone);
  lv_anim_start(&a);
  lastInteraction = millis();
}

void onModel(lv_event_t *e) {
  char buf[48]; lv_dropdown_get_selected_str(lv_event_get_target(e), buf, sizeof buf);
  modelWanted = buf; modelChange = true; brainModel = buf;
}
void updatePanel() {
  char b[64];
  if (modelOptsNew) { modelOptsNew = false; lv_dropdown_set_options(ddModel, modelOpts.c_str()); }
  if (!lv_dropdown_is_open(ddModel)) { int idx = lv_dropdown_get_option_index(ddModel, brainModel.c_str()); if (idx >= 0 && idx != (int)lv_dropdown_get_selected(ddModel)) lv_dropdown_set_selected(ddModel, idx); }
  struct tm t;
  if (timeOk && getLocalTime(&t, 0)) {
    static const char *dias[] = {"Domingo", "Lunes", "Martes", "Miercoles", "Jueves", "Viernes", "Sabado"};
    static const char *mes[] = {"ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sep", "oct", "nov", "dic"};
    snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min); lv_label_set_text(pTime, b);
    snprintf(b, sizeof b, "%s %d %s", dias[t.tm_wday], t.tm_mday, mes[t.tm_mon]); lv_label_set_text(pDate, b);
  }
  if (wifiOk) {
    lv_label_set_text(pWifi, fold(WiFi.SSID()).c_str());
    snprintf(b, sizeof b, "%d dBm", WiFi.RSSI()); lv_label_set_text(pWifiSub, b);
  } else { lv_label_set_text(pWifi, portalOn ? "Config" : "Sin red"); lv_label_set_text(pWifiSub, portalOn ? "AI-Square-Setup" : "buscando"); }
  lv_label_set_text(pBrain, bridgeOk ? fold(brainModel).c_str() : "Sin cerebro");
  lv_label_set_text(pBrainSub, bridgeOk ? fold(brainInfo).c_str() : "prende el bridge");
  lv_obj_set_style_text_color(pBrain, LVC(bridgeOk ? COL_GOLD : COL_SUB), 0);
  lv_obj_set_style_text_color(pWifi, LVC(wifiOk ? COL_TXT : COL_SUB), 0);
  if (batteryPct >= 0) {
    snprintf(b, sizeof b, "%d%%", batteryPct); lv_label_set_text(pBatt, b); lv_bar_set_value(pBattBar, batteryPct, LV_ANIM_OFF);
    uint32_t bc = charging ? COL_GREEN : (batteryPct < 20 ? COL_RED : COL_TXT);
    lv_obj_set_style_bg_color(pBattBar, LVC(bc), LV_PART_INDICATOR);
    lv_label_set_text(pBattIcon, charging ? LV_SYMBOL_CHARGE : (batteryPct > 80 ? LV_SYMBOL_BATTERY_FULL : batteryPct > 55 ? LV_SYMBOL_BATTERY_3 : batteryPct > 30 ? LV_SYMBOL_BATTERY_2 : batteryPct > 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY));
    lv_obj_set_style_text_color(pBattIcon, LVC(bc), 0);
  }
  lv_label_set_text(pBattSub, charging ? "Cargando" : "En uso");
  lv_label_set_text(pBt, bleOn ? "Activo" : "Apagado"); lv_obj_set_style_text_color(pBt, LVC(bleOn ? COL_GOLD : COL_SUB), 0);
  lv_label_set_text(pBtSub, bleOn ? "visible" : "el agente lo activa");
  snprintf(b, sizeof b, "fw %s  -  %s", FW_VERSION, wifiOk ? WiFi.localIP().toString().c_str() : "sin IP"); lv_label_set_text(pFoot, b);
}

void showMicState() {
  lv_bar_set_value(volBar, micEnabled ? 100 : 0, LV_ANIM_OFF);
  lv_label_set_text(volLbl, micEnabled ? LV_SYMBOL_AUDIO " mic" : LV_SYMBOL_MUTE " mic");
  lv_obj_set_style_bg_color(volBar, LVC(micEnabled ? 0xF5C418 : 0x444444), LV_PART_INDICATOR);
  lv_obj_clear_flag(volBox, LV_OBJ_FLAG_HIDDEN);
  volShownUntil = millis() + 1500;
}
void showVolume() {
  lv_obj_set_style_bg_color(volBar, LVC(0xF5C418), LV_PART_INDICATOR);
  lv_bar_set_value(volBar, volume, LV_ANIM_ON);
  lv_label_set_text(volLbl, volume == 0 ? LV_SYMBOL_MUTE : (volume < 50 ? LV_SYMBOL_VOLUME_MID : LV_SYMBOL_VOLUME_MAX));
  lv_obj_clear_flag(volBox, LV_OBJ_FLAG_HIDDEN);
  volShownUntil = millis() + 1500;
  if (sVol) lv_slider_set_value(sVol, volume, LV_ANIM_OFF);
}

// ---------------------------------------------------------------- táctil CST816
bool touchOk = false;
bool tpRead(int &x, int &y) {
  Wire.beginTransmission(CST816_ADDR); Wire.write(0x02);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(CST816_ADDR, 5) != 5) return false;
  uint8_t n = Wire.read(), xh = Wire.read(), xl = Wire.read(), yh = Wire.read(), yl = Wire.read();
  if ((n & 0x0F) == 0) return false;
  x = ((xh & 0x0F) << 8) | xl; y = ((yh & 0x0F) << 8) | yl;
  return x < SW && y < SH;
}
void tpInit() {
  pinMode(TP_RST, OUTPUT); digitalWrite(TP_RST, LOW); delay(10); digitalWrite(TP_RST, HIGH); delay(60);
  Wire.beginTransmission(CST816_ADDR); Wire.write(0xFE); Wire.write(0x01);
  touchOk = Wire.endTransmission() == 0;
}

// ---------------------------------------------------------------- IMU
bool imuOk = false; float ax = 0, ay = 0, az = 1, gx = 0, gy = 0, gz = 0;
void qmiW(uint8_t r, uint8_t v) { Wire.beginTransmission(QMI_ADDR); Wire.write(r); Wire.write(v); Wire.endTransmission(); }
void imuInit() {
  Wire.beginTransmission(QMI_ADDR); Wire.write(0x00); Wire.endTransmission(false);
  if (Wire.requestFrom(QMI_ADDR, 1) != 1 || Wire.read() != 0x05) return;
  qmiW(0x02, 0x40); qmiW(0x03, 0x16); qmiW(0x04, 0x55); qmiW(0x08, 0x03);  // acelerómetro ±4g + giroscopio ±512 dps
  imuOk = true;
}
void imuRead() {
  if (!imuOk) return;
  Wire.beginTransmission(QMI_ADDR); Wire.write(0x35); if (Wire.endTransmission(false)) return;
  if (Wire.requestFrom(QMI_ADDR, 12) != 12) return;
  int16_t v[6]; for (int i = 0; i < 6; i++) { uint8_t l = Wire.read(), h = Wire.read(); v[i] = (int16_t)((h << 8) | l); }
  ax = v[0] / 8192.0f; ay = v[1] / 8192.0f; az = v[2] / 8192.0f;
  gx = v[3] / 64.0f; gy = v[4] / 64.0f; gz = v[5] / 64.0f;  // grados por segundo
}

// ---------------------------------------------------------------- WiFi
void loadNets() {
  JsonDocument d; deserializeJson(d, prefs.getString("nets", "[]"));
  int n = 0;
  for (JsonArray a : d.as<JsonArray>()) { wifiMulti.addAP(a[0] | "", a[1] | ""); n++; }
  netCount = n;
}
// TLS en PSRAM: mbedTLS viene compilado para usar solo RAM interna (~40 KB por conexión) y con el Bluetooth prendido
// quedaban 11 KB: las conexiones al cerebro fallaban (-1). Los bloques grandes van a PSRAM; los chicos siguen en interna.
extern "C" int mbedtls_platform_set_calloc_free(void *(*)(size_t, size_t), void (*)(void *));
static void *tlsCalloc(size_t n, size_t sz) {
  size_t t = n * sz;
  void *p = t >= 512 ? heap_caps_calloc(n, sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
  return p ? p : heap_caps_calloc(n, sz, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
String passFor(const String &ssid) {  // clave guardada de una red (vacía si no está)
  JsonDocument d; deserializeJson(d, prefs.getString("nets", "[]"));
  for (JsonArray a : d.as<JsonArray>()) if (ssid == (const char *)(a[0] | "")) return String((const char *)(a[1] | ""));
  return "";
}
// Conexión rápida al arrancar: la última red que anduvo, con su canal y su router, sin escanear (WiFiMulti escanea los 13 canales).
bool wifiRapido() {
  String ssid = prefs.getString("wlast", ""); uint8_t bssid[6]; int ch = prefs.getInt("wch", 0);
  if (!ssid.length() || ch <= 0 || prefs.getBytes("wbssid", bssid, 6) != 6) return false;
  String pass = passFor(ssid);
  if (!pass.length() && !prefs.getBool("wopen", false)) return false;
  WiFi.begin(ssid.c_str(), pass.c_str(), ch, bssid);
  for (uint32_t t = millis(); millis() - t < 4000; vTaskDelay(pdMS_TO_TICKS(50))) if (WiFi.status() == WL_CONNECTED) return true;
  WiFi.disconnect(false, false);
  return false;
}
void wifiRecordar() {  // guardar la red actual para la conexión rápida del próximo arranque
  String ssid = WiFi.SSID(); int ch = WiFi.channel(); uint8_t *b = WiFi.BSSID(); uint8_t old[6];
  if (!b || !ssid.length()) return;
  if (ssid == prefs.getString("wlast", "") && ch == prefs.getInt("wch", 0) && prefs.getBytes("wbssid", old, 6) == 6 && !memcmp(old, b, 6)) return;
  prefs.putString("wlast", ssid); prefs.putInt("wch", ch); prefs.putBytes("wbssid", b, 6); prefs.putBool("wopen", passFor(ssid).length() == 0);
}
bool addNet(const String &ssid, const String &pass) {
  JsonDocument d; deserializeJson(d, prefs.getString("nets", "[]"));
  JsonArray arr = d.as<JsonArray>();
  for (JsonArray a : arr) if (ssid == (const char *)(a[0] | "")) { a[1] = pass; String o; serializeJson(d, o); prefs.putString("nets", o); return true; }
  JsonArray a = arr.add<JsonArray>(); a.add(ssid); a.add(pass);
  String o; serializeJson(d, o);
  if (o.length() > 3800) return false;
  prefs.putString("nets", o);
  wifiMulti.addAP(ssid.c_str(), pass.c_str()); netCount++;
  return true;
}
const char *PORTAL_HTML = R"HTML(<!doctype html><meta name=viewport content="width=device-width,initial-scale=1"><style>body{font-family:ui-monospace,Menlo,monospace;background:#080808;color:#888;padding:24px;max-width:420px;margin:auto}h2{color:#ddd;font-weight:600}h2 b{color:#F5C418}input,button{width:100%;padding:13px;margin:6px 0;border-radius:8px;border:1px solid #1a1a1a;background:#0c0c0c;color:#ddd;font:16px ui-monospace,monospace}button{background:#F5C418;color:#080808;font-weight:700;border:0}</style><title>AI Square</title><h2><b>&#10022;</b> AI Square wifi</h2><form method=post action=/save><input name=s placeholder="red (2.4 GHz)"><input name=p type=password placeholder="clave"><button>guardar</button></form>)HTML";
void startPortal() {
  if (portalOn) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("AI-Square-Setup", "aisquare1234");
  portal.on("/", []() { portal.send(200, "text/html", PORTAL_HTML); });
  portal.on("/save", HTTP_POST, []() {
    bool ok = portal.arg("s").length() && addNet(portal.arg("s"), portal.arg("p"));
    portal.send(200, "text/html", ok ? "<body style='background:#080808;color:#F5C418;font-family:monospace;padding:24px'>listo, me conecto." : "error");
  });
  portal.begin();
  portalOn = true;
}
void stopPortal() { if (!portalOn) return; WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA); portalOn = false; }

// ---------------------------------------------------------------- cerebro
bool configureBridgeUrl() {
  bridgeHttps = cfgBridge.startsWith("https://");
  int scheme = cfgBridge.indexOf("://");
  String rest = cfgBridge.substring(scheme + 3);
  int slash = rest.indexOf('/');
  if (slash >= 0) rest = rest.substring(0, slash);
  int colon = rest.indexOf(':');
  bridgeHost = colon >= 0 ? rest.substring(0, colon) : rest;
  bridgePort = colon >= 0 ? rest.substring(colon + 1).toInt() : (bridgeHttps ? 443 : 80);
  if (!bridgePort) bridgePort = bridgeHttps ? 443 : 80;
  bridgeOrigin = String(bridgeHttps ? "https://" : "http://") + bridgeHost;
  if (!((bridgeHttps && bridgePort == 443) || (!bridgeHttps && bridgePort == 80))) bridgeOrigin += ":" + String(bridgePort);
  return bridgeHost.length() > 0;
}
bool resolveBridge(String &host, int &port) {
  if (cfgBridge.startsWith("https://") || cfgBridge.startsWith("http://")) {
    if (!configureBridgeUrl()) return false;
    host = bridgeHost; port = bridgePort;
    return true;
  }
  bridgeHttps = false;
  if (cfgBridge.length()) {
    int c = cfgBridge.indexOf(':');
    host = c > 0 ? cfgBridge.substring(0, c) : cfgBridge; port = c > 0 ? cfgBridge.substring(c + 1).toInt() : 8787;
    bridgeHost = host; bridgePort = port;
    bridgeOrigin = "http://" + host + ":" + String(port);
    return host.length() > 0;
  }
  if (discHost.length()) {
    host = discHost; port = discPort;
    bridgeHost = host; bridgePort = port; bridgeHttps = false;
    bridgeOrigin = "http://" + host + ":" + String(port);
    return true;
  }
  int n = MDNS.queryService("deskpet", "tcp");
  if (n > 0) {
    discHost = MDNS.IP(0).toString(); discPort = MDNS.port(0);
    host = discHost; port = discPort;
    bridgeHost = host; bridgePort = port; bridgeHttps = false;
    bridgeOrigin = "http://" + host + ":" + String(port);
    Serial.printf("Bridge: %s:%d\n", host.c_str(), port);
    return true;
  }
  return false;
}
bool beginBridge(HTTPClient &http, const String &path, int timeoutMs) {
  String host; int port;
  if (!resolveBridge(host, port)) return false;
  http.setTimeout(timeoutMs); http.setConnectTimeout(2500);
  bool ok;
  if (bridgeHttps) {
    tlsReusado = secureClient && secureClient->connected();
    if (!tlsReusado) {  // objeto nuevo en cada conexión: reconectar el mismo objeto rompe el socket en el core 2.x
      if (secureClient) { secureClient->stop(); delete secureClient; }
      secureClient = new WiFiClientSecure();
      secureClient->setCACert(DESKPET_CA_ROOTS);
      secureClient->setHandshakeTimeout(10);
    }
    http.setReuse(true);
    ok = http.begin(*secureClient, bridgeOrigin + path);
  } else ok = http.begin(bridgeOrigin + path);
  if (!ok) return false;
  if (cfgToken.length()) {
    http.addHeader("X-Deskpet-Token", cfgToken);
    http.addHeader("Authorization", String("Bearer ") + cfgToken);
  }
  return true;
}
String stateJson(const char *event, const String &text) {
  JsonDocument d;
  d["event"] = event; d["text"] = text; d["agent"] = "deskpet"; d["intent"] = "chat";
  d["expression"] = EXPR_NAMES[shownExpr]; d["asleep"] = pet.asleep;
  d["battery"] = batteryPct; d["charging"] = charging; d["fw"] = FW_VERSION; d["voice"] = audioReady();
  String s; serializeJson(d, s); return s;
}
bool bridgeCall(const char *method, const String &path, const uint8_t *body, size_t len, const char *ctype, const String &stateHdr, JsonDocument &out, int timeoutMs) {
  HTTPClient &http = httpB; uint32_t t0 = millis();
  if (!beginBridge(http, path, timeoutMs)) { bridgeOk = false; return false; }
  if (ctype) http.addHeader("Content-Type", ctype);
  if (stateHdr.length()) http.addHeader("X-Deskpet-State", stateHdr);
  int code = !strcmp(method, "POST") ? http.POST((uint8_t *)body, len) : http.GET();
  if (code < 0 && tlsReusado) {  // la conexión guardada se había cerrado del otro lado: una nueva y otra vez
    http.end(); if (secureClient) secureClient->stop();
    if (!beginBridge(http, path, timeoutMs)) { bridgeOk = false; return false; }
    if (ctype) http.addHeader("Content-Type", ctype);
    if (stateHdr.length()) http.addHeader("X-Deskpet-State", stateHdr);
    code = !strcmp(method, "POST") ? http.POST((uint8_t *)body, len) : http.GET();
  }
  bool ok = false;
  if (code == 200) ok = !deserializeJson(out, http.getString());
  else { Serial.printf("Bridge %s %s -> %d\n", method, path.c_str(), code); if (code < 0) discHost = ""; }
  http.end();
  bridgeOk = (code == 200);
  if (!ok && secureClient) secureClient->stop();
  if (path != "/poll") Serial.printf("[t] %s %s -> %d en %lu ms%s\n", method, path.c_str(), code, (unsigned long)(millis() - t0), tlsReusado ? " (conexion reusada)" : "");
  return ok;
}
void pushInfo(const char *kind, const char *title, int count) {
  if ((!title || !title[0]) && count <= 0) return;
  InfoView it{};
  snprintf(it.kind, sizeof it.kind, "%s", (kind && kind[0]) ? kind : "note");
  snprintf(it.title, sizeof it.title, "%s", title ? title : "");
  it.count = count;
  portENTER_CRITICAL(&mux);
  if (infoN < 6) infoQ[infoN++] = it;
  else { memmove(&infoQ[0], &infoQ[1], sizeof(InfoView) * 5); infoQ[5] = it; }
  if (infoUnread < 99) infoUnread++;
  portEXIT_CRITICAL(&mux);
}
void playUrl(const String &path, int rate) {
  if (!audioReady()) return;
  HTTPClient &http = httpB; uint32_t t0 = millis();
  if (!beginBridge(http, path, 15000)) return;
  int code = http.GET();
  if (code < 0 && tlsReusado) { http.end(); if (secureClient) secureClient->stop(); if (!beginBridge(http, path, 15000)) return; code = http.GET(); }
  Serial.printf("[t] audio -> %d, primer byte en %lu ms%s\n", code, (unsigned long)(millis() - t0), tlsReusado ? " (conexion reusada)" : "");
  if (code == 200) { speakingNow = true; audioSetRate(rate); audioPlayStream(http.getStreamPtr(), http.getSize()); audioSetRate(16000); speakingNow = false; }
  bool sobra = code != 200 || (secureClient && secureClient->available() > 0);  // si quedó audio sin leer, la conexión no sirve para el próximo pedido
  http.end();
  if (sobra && secureClient) secureClient->stop();
}
void deliver(JsonDocument &d, bool proactive = false) {
  if (d["card"].is<JsonObject>()) {
    const char *kind = d["card"]["kind"] | "note";
    const char *title = d["card"]["title"] | "";
    if (!title[0]) title = d["card"]["summary"] | "";
    pushInfo(kind, title, d["card"]["count"] | 0);
  } else if (proactive) {
    const char *legacy = d["say"] | "";
    if (!legacy[0]) legacy = d["reply"] | "";
    if (legacy[0]) pushInfo("note", legacy, 0);
  }
  // Un /poll no habla, aunque traiga audio o expresión. Solo deja la tarjeta.
  if (proactive) return;
  String reply = d["reply"] | (d["say"] | "");
  String ex = d["expression"] | "";
  String audioPath = d["audio"] | "";
  int audioRate = d["audio_rate"] | 16000;
  bool hasAudio = audioReady() && audioPath.length() > 0;
  portENTER_CRITICAL(&mux);
  resReply = reply; resExpr = ex; resHasAudio = hasAudio;
  resDH = d["effects"]["hunger"] | 0.0f; resDE = d["effects"]["energy"] | 0.0f; resDM = d["effects"]["mood"] | 0.0f;
  resSleep = d["sleep"] | false; resWake = d["wake"] | false;
  resReady = reply.length() || ex.length() || resDH || resDE || resDM || resSleep || resWake;
  portEXIT_CRITICAL(&mux);
  if (hasAudio) { delay(80); playUrl(audioPath, audioRate); }
}
void apiRoute();
void fail(const char *msg) { JsonDocument e; e["reply"] = msg; e["expression"] = "sad"; deliver(e); }

bool dictVivo = false;
bool keepListeningDict();
// escucha: termina al soltar (push-to-talk) o, si fue un toque, al detectar silencio
volatile bool tapMode = false; uint32_t listenStart = 0, lastLoud = 0; bool heardVoice = false;
bool keepListening();
bool keepListeningDict() { return keepListening() && dictVivoEmpujar(recBuf, audioRecN); }
bool keepListening() {
  uint32_t now = millis();
  if (micLevel > 0.07f) { lastLoud = now; heardVoice = true; }
  if (!listenHeld) return false;
  if (tapMode) {
    if (heardVoice && now - lastLoud > 1300) return false;
    if (!heardVoice && now - listenStart > 5000) return false;
  }
  return true;
}

void netTask(void *) {
  uint32_t lastTry = 0, lastPoll = 0, lastInfo = 0, offlineSince = millis();
  bool mdnsUp = false, primera = true; int psAplicado = -1;  // primera: intentar al instante y por el camino rápido
  for (;;) {
    if (wifiSleep) {  // pantalla apagada con batería: la radio duerme del todo; al despertar vuelve sola
      if (WiFi.getMode() != WIFI_OFF) { if (mdnsUp) { MDNS.end(); mdnsUp = false; } WiFi.disconnect(true, false); WiFi.mode(WIFI_OFF); wifiOk = false; bridgeOk = false; }
      offlineSince = millis(); vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }
    if (WiFi.getMode() == WIFI_OFF) { WiFi.mode(WIFI_STA); WiFi.setHostname("ai-square"); lastTry = 0; }
    if (pollNow) { pollNow = false; lastPoll = 0; lastInfo = 0; }
    if (portalOn || apiOn) portal.handleClient();
    if (otaBusy) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }  // bajando firmware: la red es de OTA
    if (listenWanted) {
      listenWanted = false;
      size_t n = 0;
      listenStart = lastLoud = millis(); heardVoice = false;
      if (dictMode && !dictActivo()) { listenHeld = false; fail("Dictado: no hay PC conectada."); continue; }
      bool dictando = dictMode && dictActivo();
      dictVivo = dictando && prefs.getBool("dlive", true);
      if (dictVivo && !dictVivoInicio()) dictVivo = false;
      if (audioReady() && recBuf) { listening = true; n = audioRecord(recBuf, dictando ? DICT_MAX : REC_MAX, dictVivo ? keepListeningDict : keepListening); listening = false; }
      listenHeld = false;
      if (!audioReady()) fail("No tengo microfono andando.");
      else if (dictVivo) {
        thinkingNow = true;
        if (!dictVivoFin(recBuf, n)) fail("No pude mandar el audio a la PC.");
        thinkingNow = false;
      }
      else if (n < 16000 / 3 || (tapMode && !heardVoice)) { /* nada */ }
      else if (dictando) {
        thinkingNow = true;
        if (!dictEnviar(recBuf, n)) fail("No pude mandar el audio a la PC.");
        thinkingNow = false;
      }
      else if (!wifiOk) fail("Sin WiFi no puedo escucharte.");
      else {
        thinkingNow = true;
        JsonDocument d;
        if (bridgeCall("POST", "/listen", (uint8_t *)recBuf, n * 2, "application/octet-stream", stateJson("voice", ""), d, 90000)) deliver(d);
        else fail("No encuentro mi cerebro en la red.");
        thinkingNow = false;
      }
      lastPoll = millis();
    }
    if (WiFi.status() != WL_CONNECTED) {
      wifiOk = false; bridgeOk = false;
      if (mdnsUp) { MDNS.end(); mdnsUp = false; }
      // el WiFi se reintenta también con la PC del dictado conectada (si no, quedaba sin red para siempre); solo se evita mientras se graba
      if ((primera || millis() - lastTry > (portalOn ? 30000UL : 6000UL)) && !listenHeld) {
        lastTry = millis();
        if (primera) { primera = false; if (wifiRapido()) { vTaskDelay(pdMS_TO_TICKS(5)); continue; } }
        // el anuncio BLE le quita la antena al WiFi: pausarlo mientras reintenta (si no hay una PC usando el dictado)
        bool pauseAdv = bleOn && !dictActivo();
        if (pauseAdv) { NimBLEDevice::getAdvertising()->stop(); bleAdvPaused = true; }
        if (netCount > 0) wifiMulti.run(dictActivo() ? 5000 : 9000);
        if (pauseAdv && bleOn) { NimBLEDevice::getAdvertising()->start(); bleAdvPaused = false; }
      }
      if (portalOn && dictActivo()) stopPortal();
      if (!portalOn && !dictActivo() && (netCount == 0 || millis() - offlineSince > 90000UL)) startPortal();
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (!wifiOk) {
      wifiOk = true;
      Serial.printf("WiFi OK: %s  IP %s  (%lu ms desde el arranque)\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), (unsigned long)millis());
      wifiRecordar();
      stopPortal();
      psAplicado = -1;  // el ahorro de radio se ajusta abajo según el estado de energía
      configTzTime("<-03>3", "pool.ntp.org", "time.google.com");
      mdnsUp = MDNS.begin("ai-square");
      lastInfo = 0;
      if (!apiOn) { const char *hk[] = {"X-Deskpet-Token"}; portal.collectHeaders(hk, 1); portal.on("/cmd", HTTP_POST, apiRoute); portal.begin(); apiOn = true; }
    }
    offlineSince = millis();
    // radio: ahorro mínimo despierta (cada ida y vuelta de TLS esperaba una baliza: ~2,5 s por conexión); máximo solo en reposo
    if (psAplicado != (int)wifiPsMax) { psAplicado = wifiPsMax; WiFi.setSleep(wifiPsMax ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM); }
    if (!timeOk) { struct tm t; if (getLocalTime(&t, 0) && t.tm_year > 120) timeOk = true; }
    if (reqPending) {
      String body; portENTER_CRITICAL(&mux); body = reqBody; reqPending = false; portEXIT_CRITICAL(&mux);
      thinkingNow = true;
      JsonDocument d;
      if (bridgeCall("POST", "/brain", (const uint8_t *)body.c_str(), body.length(), "application/json", "", d, 90000)) deliver(d);
      else fail("No pude hablar con mi cerebro.");
      thinkingNow = false;
      lastPoll = millis();
    } else if (ctlOutN > 0 || ctlWanted) {
      String body = ""; bool post = false;
      portENTER_CRITICAL(&mux);
      if (ctlOutN > 0) { body = ctlOut[0]; for (int i = 1; i < ctlOutN; i++) ctlOut[i - 1] = ctlOut[i]; ctlOutN--; post = true; }
      else ctlWanted = false;
      portEXIT_CRITICAL(&mux);
      HTTPClient &http = httpB;
      if (beginBridge(http, "/control", 8000)) {
        http.addHeader("Content-Type", "application/json");
        int code = post ? http.POST(body) : http.GET();
        ctlJson = code == 200 ? http.getString() : String("");
        if (code < 0 && secureClient) secureClient->stop();
        ctlNew = true;
      }
      http.end();
    } else if (agendaWanted) {
      agendaWanted = false;
      HTTPClient &http = httpB;
      if (beginBridge(http, "/agenda", 25000) && http.GET() == 200) { agendaJson = http.getString(); agendaNew = true; }
      http.end();
    } else if (modelChange) {
      modelChange = false;
      JsonDocument q; q["modelo"] = modelWanted; String body; serializeJson(q, body);
      JsonDocument d;
      if (bridgeCall("POST", "/config", (const uint8_t *)body.c_str(), body.length(), "application/json", "", d, 8000)) brainModel = d["modelo"] | brainModel;
      lastInfo = millis();
    } else if (infoMs && (lastInfo == 0 || millis() - lastInfo > infoMs) && !listenHeld) {
      lastInfo = millis();
      JsonDocument d;
      if (bridgeCall("GET", "/", nullptr, 0, nullptr, "", d, 5000)) {
        brainModel = d["modelo"] | "-";
        String opts;
        for (JsonVariant m : d["modelos"].as<JsonArray>()) { if (opts.length()) opts += "\n"; opts += m.as<String>(); }
        if (opts.length() && opts != modelOpts) { modelOpts = opts; modelOptsNew = true; }
        int tools = d["herramientas_composio"] | 0;
        brainInfo = String((d["voz"] | false) ? "voz ok" : "sin voz") + (tools ? " - " + String(tools) + " apps" : "");
      }
    } else if (pollMs && millis() - lastPoll > pollMs && !listenHeld) {
      lastPoll = millis();
      JsonDocument d;
      if (bridgeCall("GET", "/poll", nullptr, 0, nullptr, "", d, 30000)) deliver(d, true);
    }
    vTaskDelay(pdMS_TO_TICKS(30));
  }
}

void askBrain(const char *event, const String &text) {
  if (!wifiOk) { react(E_SAD, 2500); say("Sin WiFi todavia"); return; }
  String s = stateJson(event, text);
  portENTER_CRITICAL(&mux); reqBody = s; reqPending = true; portEXIT_CRITICAL(&mux);
  thinkingNow = true;
}

// ---------------------------------------------------------------- interacciones
// energía: cuánto trabaja la placa según el uso. Activa = todo a pleno; reposo = menos cuadros, CPU y sensor más lentos;
// tenue = pantalla en 4 %; apagada = sin pantalla (se despierta con toque, botón o sacudida)
void applyPower(Pw p) {
  if (p == pw) return;
  bool wasQuiet = pw >= PW_DIM;
  pw = p;
  screenOff = (p == PW_OFF);
  switch (p) {
    case PW_ACTIVE: frameMs = 33;  imuMs = 10; pollMs = 15000; infoMs = 60000; setCpuFrequencyMhz(240); break;
    case PW_IDLE:   frameMs = 66;  imuMs = 20; pollMs = 30000; infoMs = 120000; setCpuFrequencyMhz(160); break;
    // reposo: fondo quieto (se dibuja una vez y se congela), brillo mínimo y cero consultas a la red
    case PW_DIM:    frameMs = 125; imuMs = 60; pollMs = 0; infoMs = 0; dimSince = millis(); setCpuFrequencyMhz(80); break;
    // apagada: además se apaga la radio WiFi (se reconecta al despertar); cargando o configurando la red, la radio queda
    case PW_OFF:    frameMs = 250; imuMs = 80; pollMs = 0; infoMs = 0; setCpuFrequencyMhz(80); break;
  }
  wifiSleep = (p == PW_OFF) && (!charging || forceOff) && !portalOn;
  wifiPsMax = p >= PW_DIM;
  if (wasQuiet && p < PW_DIM) pollNow = true;
  applyBrightness();
}
void wake() { forceOff = false; lastInteraction = millis(); if (pet.asleep) { pet.asleep = false; react(E_SURPRISED, 1200); } applyPower(PW_ACTIVE); applyBrightness(); wakeUntil = millis() + 90000; }
static void animIX(void *obj, int32_t v) { lv_obj_set_x((lv_obj_t *)obj, v); }
static void animIDone(lv_anim_t *a) { if (!infoOpen) lv_obj_add_flag(iPnl, LV_OBJ_FLAG_HIDDEN); }
int infoShown = -1;
void rebuildInfo() {
  InfoView snap[6]; int n;
  portENTER_CRITICAL(&mux); n = infoN; for (int i = 0; i < n && i < 6; i++) snap[i] = infoQ[i]; portEXIT_CRITICAL(&mux);
  infoShown = n;
  lv_obj_clean(iList);
  if (n) { lv_label_set_text(iAvLbl, (String("AVISOS  ") + n).c_str()); lv_obj_clear_flag(iAvLbl, LV_OBJ_FLAG_HIDDEN); }
  else lv_obj_add_flag(iAvLbl, LV_OBJ_FLAG_HIDDEN);
  for (int i = n - 1; i >= 0; i--) {  // el más nuevo arriba
    const InfoView &v = snap[i];
    String k = v.kind;
    uint32_t col = k == "mail" ? COL_GOLD : k == "granola" ? COL_GREEN : k == "cursor" ? COL_BLUE : COL_SUB;
    const char *nm = k == "mail" ? "MAIL" : k == "granola" ? "GRANOLA" : k == "cursor" ? "CURSOR" : "NOTA";
    lv_obj_t *c = card(iList, 220);
    lv_obj_set_style_border_side(c, LV_BORDER_SIDE_LEFT, 0); lv_obj_set_style_border_width(c, 3, 0); lv_obj_set_style_border_color(c, LVC(col), 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_t *top = plain(c, 196, 14);
    lv_obj_t *kl = label(top, &lv_font_montserrat_12, col, nm); lv_obj_align(kl, LV_ALIGN_LEFT_MID, 0, 0); lv_obj_set_style_text_letter_space(kl, 1, 0);
    if (v.count > 0) { lv_obj_t *cl = label(top, &lv_font_montserrat_12, COL_SUB, String(v.count).c_str()); lv_obj_align(cl, LV_ALIGN_RIGHT_MID, 0, 0); }
    lv_obj_t *tl = label(c, &lv_font_montserrat_14, COL_TXT, fold(String(v.title)).c_str());
    lv_obj_set_width(tl, 196); lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP);
  }
}
void setInfo(bool open) {
  if (open == infoOpen) return;
  infoOpen = open;
  if (uiMode != UI_BOLSILLO && iPnl) {
    if (open) { rebuildInfo(); rebuildAgenda(); agendaWanted = true; agendaScroll = true; lv_obj_clear_flag(iPnl, LV_OBJ_FLAG_HIDDEN); lv_obj_scroll_to_y(iPnl, 0, LV_ANIM_OFF); }
    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, iPnl); lv_anim_set_exec_cb(&a, animIX);
    lv_anim_set_values(&a, lv_obj_get_x(iPnl), open ? 0 : -SW);
    lv_anim_set_time(&a, 260); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_ready_cb(&a, animIDone);
    lv_anim_start(&a);
  }
  if (open) { portENTER_CRITICAL(&mux); infoUnread = 0; portEXIT_CRITICAL(&mux); }
  bolsilloReset();
  lastInteraction = millis();
}
void applyUiChrome() {
  if (!lblTime) return;
  if (uiMode == UI_BOLSILLO) {
    lv_obj_add_flag(lblTime, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(lblBatt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(0xF4F1E8), 0);
  } else {
    lv_obj_clear_flag(lblTime, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(lblBatt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(0x000000), 0);
  }
  bolsilloReset();
}
void pat() {
  if (pet.asleep) { wake(); return; }
  lastInteraction = millis();
  react(E_HAPPY, 1500); bounceV -= 2;
}
void startListen(bool tap) {
  if (listening || listenWanted || speakingNow) return;
  wake(); tapMode = tap; listenHeld = true; listenWanted = true;
}
void stopListen() { listenHeld = false; }
void changeVolume(int delta) {
  volume = constrain(volume + delta, 0, 100);
  audioSetVolume(volume); prefs.putInt("vol", volume);
  showVolume();
}

bool tDown = false;
// ---------------------------------------------------------------- modo "Mouse y presentador" (HID por BLE)
// El giroscopio mueve el cursor; tocar = clic izquierdo; mantener = arrastrar; deslizar izq/der = flechas; B = negro.
float mouseSens = 1.0f; bool mouseInvX = false, mouseInvY = false;
float mbx = 0, mby = 0;                       // sesgo del giroscopio (dps)
uint32_t mCalUntil = 0; float mCalX = 0, mCalY = 0; int mCalN = 0;
float mfx = 0, mfy = 0, mrx = 0, mry = 0;     // velocidad suavizada y resto fraccionario
uint8_t mBtn = 0;
void mouseSet(bool on) {
  if (on == mouseMode) return;
  Serial.printf("modo mouse %s | RAM libre antes %u KB\n", on ? "on" : "off", ESP.getFreeHeap() / 1024);
  if (on) {
    if (!imuOk) { Serial.println("modo mouse: sin IMU"); return; }
    if (panelOpen) setPanel(false);
    if (ctlOpen) setControl(false);
    if (infoOpen) setInfo(false);
    stopListen();
    if (bleOn) bleStop();  // NimBLE se reinicia con el perfil HID
    hidStart();
    mouseMode = true; bleOn = true;
    mCalUntil = millis() + 900; mCalX = mCalY = 0; mCalN = 0; mfx = mfy = mrx = mry = 0; mBtn = 0; tDown = false;
    lv_obj_clear_flag(mPnl, LV_OBJ_FLAG_HIDDEN);
  } else {
    hidMouse(0, 0, 0);
    hidStop();
    mouseMode = false; bleOn = false; mBtn = 0;
    lv_obj_add_flag(mPnl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(faceCanvas);
  }
  lastInteraction = millis();
  Serial.printf("modo mouse %s | RAM libre despues %u KB\n", on ? "on" : "off", ESP.getFreeHeap() / 1024);
}
// vista: estado de la conexión BLE
void mouseUi() {
  static int8_t lastSt = -2; static uint32_t t = 0;
  uint32_t now = millis();
  if (now - t < 200) return; t = now;
  int8_t st = now < mCalUntil ? -1 : (hidConnected() ? 1 : 0);
  if (st == lastSt) return; lastSt = st;
  lv_obj_set_style_bg_color(mDot, LVC(st == 1 ? 0xF5C418 : (st == 0 ? 0x444444 : 0xdddddd)), 0);
  lv_label_set_text(mState, st == 1 ? "Conectado" : (st == 0 ? "Esperando emparejar..." : "Calibrando..."));
  lv_label_set_text(mHint, st == 1 ? "Mové la placa para mover el cursor\ntocar = clic  -  mantener = arrastrar\ndeslizar < > = diapositivas"
                                   : (st == 0 ? "Buscá \"Deskpet\" en el Bluetooth de tu Mac o PC" : "Dejala quieta sobre la mesa"));
}
// giroscopio -> cursor (se llama a ~100 Hz desde handleImu)
void mouseImu(float dt) {
  uint32_t now = millis();
  if (now < mCalUntil) {  // calibración del sesgo al entrar
    mCalX += gx; mCalY += gy; mCalN++;
    if (now + 12 >= mCalUntil && mCalN > 5) { mbx = mCalX / mCalN; mby = mCalY / mCalN; }
    return;
  }
  float rx = gx - mbx, ry = gy - mby;
  if (fabsf(rx) < 1.5f && fabsf(ry) < 1.5f) { mbx += rx * 0.01f; mby += ry * 0.01f; }  // sigue el sesgo mientras está quieta
  auto dz = [](float w) { return fabsf(w) < 2.5f ? 0.0f : (w > 0 ? w - 2.5f : w + 2.5f); };  // zona muerta
  float vx = dz(ry) * (mouseInvX ? -1 : 1), vy = dz(rx) * (mouseInvY ? -1 : 1);
  mfx = lerpf(mfx, vx, 0.4f); mfy = lerpf(mfy, vy, 0.4f);  // suavizado
  float gain = 0.55f * mouseSens * (1.0f + fminf(sqrtf(mfx * mfx + mfy * mfy), 200.0f) / 150.0f);  // algo de aceleración
  mrx += mfx * gain * dt * 10.0f; mry += mfy * gain * dt * 10.0f;
  int ix = (int)mrx, iy = (int)mry; mrx -= ix; mry -= iy;
  static uint32_t lastTx = 0; static uint8_t lastBtn = 0; static int px = 0, py = 0;
  px += ix; py += iy;
  if ((px || py || mBtn != lastBtn) && now - lastTx >= 14) {
    int sx = constrain(px, -127, 127), sy = constrain(py, -127, 127);
    hidMouse(mBtn, sx, sy); px -= sx; py -= sy; lastTx = now; lastBtn = mBtn;
    if (sx || sy) lastInteraction = now;
  }
}
// toque: clic / arrastre / diapositivas / botones inferiores
void mouseTouch(bool down, int x, int y, uint32_t now) {
  static int x0, y0, lx, ly; static uint32_t t0; static int n; static bool drag, zone;
  if (down) {
    lastInteraction = now;
    if (!tDown) { tDown = true; x0 = x; y0 = y; t0 = now; n = 0; drag = false; zone = y > 190; }
    lx = x; ly = y; n++;
    if (!zone && !drag && now - t0 > 380 && abs(lx - x0) < 20 && abs(ly - y0) < 20) { drag = true; mBtn = 1; audioBeep(1200, 25, 0.08f); }  // mantener: botón apretado
    return;
  }
  if (!tDown) return;
  tDown = false;
  int dx = lx - x0, dy = ly - y0; uint32_t dur = now - t0;
  if (drag) { mBtn = 0; return; }                // soltar el arrastre
  if (n < 3 || dur < 60) return;                 // toque fantasma
  if (zone) {                                    // botones: B negro / Salir
    if (abs(dx) < 30 && abs(dy) < 30) { if (x0 < 120) hidTapKey(HID_KEY_B); else mouseSet(false); }
    return;
  }
  if (abs(dx) > 50 && abs(dx) > 2 * abs(dy) && dur < 900) { hidTapKey(dx > 0 ? HID_KEY_RIGHT : HID_KEY_LEFT); return; }  // diapositivas
  if (abs(dx) < 25 && abs(dy) < 25) {            // clic: apretar y soltar en dos reportes
    mBtn = 1; hidMouse(1, 0, 0); delay(30); mBtn = 0; hidMouse(0, 0, 0);
  }
}

int tx0, ty0, tx, ty, tSamples = 0; uint32_t tStart = 0; bool longFired = false;
void handleTouch() {
  int x, y;
  bool down = touchOk && tpRead(x, y);
  uint32_t now = millis();
  if (now < 4000) down = false;  // el táctil manda lecturas basura al arrancar
  tpDown = down; if (down) { tpX = x; tpY = y; }
  if (mouseMode) { mouseTouch(down, x, y, now); return; }
  if (down) {
    if (!tDown) { tDown = true; tx0 = x; ty0 = y; tStart = now; longFired = false; tSamples = 0; }
    tx = x; ty = y; tSamples++;
    if (screenOff && tSamples >= 3) wake();  // con la pantalla apagada, un toque sostenido la prende
    if (panelOpen || ctlOpen || infoOpen) return;
    touchLooking = true; touchLX = (x - 120) / 100.0f; touchLY = (y - 110) / 100.0f;
    if (!longFired && now - tStart > 450 && abs(tx - tx0) < 18 && abs(ty - ty0) < 18) {
      longFired = true;
      if (micEnabled) startListen(false); else { showMicState(); react(E_SAD, 1200); }
    }
  } else if (tDown) {
    tDown = false; touchLooking = false;
    int dx = tx - tx0, dy = ty - ty0;
    uint32_t dur = now - tStart;
    if (tSamples < 3 || dur < 60) return;  // toque fantasma del sensor: ignorar
    lastInteraction = now;
    if (panelOpen) {
      if (tSamples >= 3 && dy < -60 && ty0 > 120 && abs(dy) > 2 * abs(tx - tx0)) setPanel(false);  // deslizar hacia arriba desde abajo: cerrar
      return;
    }
    if (ctlOpen) {
      if (tSamples >= 3 && dy > 60 && ty0 < 120 && abs(dy) > 2 * abs(tx - tx0)) setControl(false);  // deslizar hacia abajo: cerrar
      return;
    }
    if (infoOpen) {
      if (dx < -60 && abs(dx) > 2 * abs(dy)) setInfo(false);
      else if (abs(dx) <= 40 && abs(dy) <= 40) setInfo(false);
      return;
    }
    if (longFired) { stopListen(); return; }
    if (ty0 < 90 && dy > 60 && abs(dy) > 2 * abs(dx) && dur < 900) { setPanel(true); return; }  // deslizar desde arriba: panel
    if (ty0 > 150 && dy < -60 && abs(dy) > 2 * abs(dx) && dur < 900) { setControl(true); return; }  // deslizar desde abajo: centro de control
    if (dx > 60 && abs(dx) > 2 * abs(dy) && dur < 900) { setInfo(true); return; }  // deslizar a la derecha: avisos
    if (abs(dx) > 40 || abs(dy) > 40) return;  // otros deslizamientos: nada
    if (dy < -60) { wake(); return; }
    pat();
  }
}

struct Btn { int pin; bool last; uint32_t t; bool held; uint32_t rep; } btns[3] = {{BTN_MIC, true, 0, false, 0}, {BTN_UP, true, 0, false, 0}, {BTN_DOWN, true, 0, false, 0}};
void handleButtons() {
  uint32_t now = millis();
  if (now < 3000) { for (auto &b : btns) b.last = digitalRead(b.pin); return; }
  for (auto &b : btns) {
    bool v = digitalRead(b.pin);
    if (!v && b.last && now - b.t > 40) {  // apretado
      b.t = now; b.held = false; b.rep = now;
      Serial.printf("boton GPIO %d\n", b.pin);
      lastInteraction = now;
      if (b.pin == BTN_MIC) {
        micEnabled = !micEnabled; prefs.putBool("mic", micEnabled);
        if (!micEnabled) stopListen();
        audioBeep(micEnabled ? 880 : 440, 70, 0.1f);
        showMicState();
      } else if (b.pin == BTN_DOWN) suspendWanted = true;
    }
    if (!v && !b.held && now - b.t > 600) b.held = true;
    if (!v && b.held && b.pin == BTN_UP && now - b.rep > 250) { b.rep = now; changeVolume(-10); }  // mantener: baja
    if (v && !b.last && b.pin == BTN_UP && !b.held && now - b.t > 30) changeVolume(10);           // tocar: sube
    b.last = v;
  }
}

// suspensión: sueño profundo; el botón del medio la despierta (arranca de nuevo en ~3 s)
volatile bool suspendWanted = false;
void enterSuspend() {
  Serial.println("suspendiendo");
  if (bleOn) bleStop();
  stopListen();
  lv_obj_t *m = lv_obj_create(lv_scr_act());
  lv_obj_set_size(m, SW, SH); lv_obj_set_style_bg_color(m, LVC(0x080808), 0); lv_obj_set_style_border_width(m, 0, 0); lv_obj_set_style_radius(m, 0, 0);
  lv_obj_t *t = label(m, &lv_font_montserrat_14, 0x888888, LV_SYMBOL_POWER "  En pausa"); lv_obj_center(t);
  lv_refr_now(nullptr);
  delay(700);
  for (int i = 900; i >= 0; i -= 60) { ledcWrite(0, i * brightness / 100); delay(15); }
  panel->displayOff();
  while (digitalRead(BTN_DOWN) == LOW) delay(10);  // esperar a que suelte el botón
  delay(80);
  gpio_hold_en((gpio_num_t)BAT_HOLD); gpio_deep_sleep_hold_en();  // mantener la placa alimentada con batería
  rtc_gpio_pullup_en((gpio_num_t)BTN_DOWN); rtc_gpio_pulldown_dis((gpio_num_t)BTN_DOWN);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)BTN_DOWN, 0);
  esp_deep_sleep_start();
}

float shakeScore = 0;
void handleImu() {
  static uint32_t last = 0;
  if (!imuOk || millis() - last < imuMs) return;
  float dt = min(0.05f, (millis() - last) / 1000.0f);
  last = millis();
  imuRead();
  if (mouseMode) { mouseImu(dt); return; }  // en modo mouse la física de la mascota queda quieta
  // giroscopio: se le resta el sesgo, que se recalibra solo mientras la placa está quieta
  static float bgx = 0, bgy = 0, bgz = 0; static bool biasInit = false;
  if (!biasInit) { bgx = gx; bgy = gy; bgz = gz; biasInit = true; }
  float rgx = gx - bgx, rgy = gy - bgy, rgz = gz - bgz;
  if (fabsf(rgx) < 4 && fabsf(rgy) < 4 && fabsf(rgz) < 4) { bgx += rgx * 0.02f; bgy += rgy * 0.02f; bgz += rgz * 0.02f; }
  auto dz = [](float w) { return fabsf(w) < 3 ? 0.0f : (w > 0 ? w - 3 : w + 3); };  // zona muerta
  // impulso proporcional al ángulo que giró la placa en este intervalo (la cabeza "se queda atrás")
  const float KG = 0.16f;
  vYaw += -dz(rgy) * dt * KG; vPitch += dz(rgx) * dt * KG; vRoll += -dz(rgz) * dt * KG * 0.8f;
  // acelerómetro filtrado: solo empujones reales mueven la cabeza
  static float fax = ax, fay = ay;
  float nax = lerpf(fax, ax, 0.3f), nay = lerpf(fay, ay, 0.3f);
  float dax = nax - fax, day = nay - fay; fax = nax; fay = nay;
  if (fabsf(dax) < 0.02f) dax = 0; if (fabsf(day) < 0.02f) day = 0;
  vX += -dax * 260; vY += day * 260;
  // resorte amortiguado, integrado en pasos fijos de 5 ms (estable con cualquier fps)
  const float K = 60, C = 6.5f;
  int steps = max(1, (int)ceilf(dt / 0.005f)); float h = dt / steps;
  for (int i = 0; i < steps; i++) {
    vYaw += (-K * jYaw - C * vYaw) * h;     jYaw += vYaw * h;
    vPitch += (-K * jPitch - C * vPitch) * h; jPitch += vPitch * h;
    vRoll += (-K * jRoll - C * vRoll) * h;   jRoll += vRoll * h;
    vX += (-K * jX - C * vX) * h;           jX += vX * h;
    vY += (-K * jY - C * vY) * h;           jY += vY * h;
  }
  jYaw = constrain(jYaw, -0.45f, 0.45f); jPitch = constrain(jPitch, -0.3f, 0.3f); jRoll = constrain(jRoll, -0.25f, 0.25f);
  jX = constrain(jX, -16.0f, 16.0f); jY = constrain(jY, -12.0f, 12.0f);
  vYaw = constrain(vYaw, -6.0f, 6.0f); vPitch = constrain(vPitch, -6.0f, 6.0f); vRoll = constrain(vRoll, -6.0f, 6.0f);
  vX = constrain(vX, -300.0f, 300.0f); vY = constrain(vY, -300.0f, 300.0f);
  if (fabsf(rgx) + fabsf(rgy) + fabsf(rgz) > 25) lastInteraction = millis();
  float mag = sqrtf(ax * ax + ay * ay + az * az);
  shakeScore = shakeScore * 0.93f + (fabsf(mag - 1) > 0.8f ? 1.0f : 0);
  if (shakeScore > 5) { shakeScore = 0; wake(); react(E_DIZZY, 3500); }
  static float rx = ax, ry = ay;
  rx = lerpf(rx, ax, 0.004f); ry = lerpf(ry, ay, 0.004f);
  tiltX = lerpf(tiltX, -(ax - rx) * 3.0f, 0.35f); tiltY = lerpf(tiltY, (ay - ry) * 3.0f, 0.35f);
}

void petTick() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last < 1000) return;
  last = now;
  struct tm t; bool night = timeOk && getLocalTime(&t, 0) && (t.tm_hour >= 23 || t.tm_hour < 7);
  bool wasAsleep = pet.asleep;
  // reposo: pantalla tenue tras 5 min sin uso (2 min de noche); cualquier toque la despierta
  if (!pet.asleep && now > wakeUntil && now - lastInteraction > (night ? 60000UL : 120000UL) && !speakingNow && !thinkingNow) pet.asleep = true;
  if (wasAsleep != pet.asleep) applyBrightness();
  {
    uint32_t idle = now - lastInteraction;
    bool busy = otaBusy || otaInTrial() || mouseMode || speakingNow || thinkingNow || listening || ctlOpen || panelOpen || infoOpen || now < wakeUntil;
    Pw want = busy ? PW_ACTIVE : idle < 60000UL ? PW_ACTIVE : !pet.asleep ? PW_IDLE : PW_DIM;
    if (want == PW_DIM && (!charging || forceOff) && idle > (night ? 240000UL : 480000UL)) want = PW_OFF;
    applyPower(want);
  }
  baseExpr = pet.asleep ? E_SLEEP : E_IDLE;
  charging = digitalRead(CHG_PIN) == LOW;
  static uint32_t lastSlow = 0;
  if (pw >= PW_DIM && now - lastSlow < 30000) return;  // en reposo el reloj y la batería se refrescan cada 30 s
  lastSlow = now;
  uint32_t mv = analogReadMilliVolts(BAT_ADC) * 3;
  batteryPct = mv > 2500 ? constrain(map(mv, 3400, 4150, 0, 100), 0, 100) : -1;
  char b[16];
  if (timeOk && getLocalTime(&t, 0)) { snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min); if (strcmp(lv_label_get_text(lblTime), b)) lv_label_set_text(lblTime, b); }
  if (batteryPct >= 0) { snprintf(b, sizeof b, "%s%d%%", charging ? LV_SYMBOL_CHARGE " " : "", batteryPct); if (strcmp(lv_label_get_text(lblBatt), b)) lv_label_set_text(lblBatt, b); }
  if (panelOpen) updatePanel();
  static uint32_t lastU = 0; if (ctlOpen && now - lastU > 20000) { lastU = now; ctlWanted = true; }
  static uint32_t lastA = 0; if (infoOpen && now - lastA > 300000) { lastA = now; agendaWanted = true; }
}

void consumeBrain() {
  if (!resReady) return;
  String r, ex; float dh, de, dm; bool sl, wk, au;
  portENTER_CRITICAL(&mux); r = resReply; ex = resExpr; dh = resDH; de = resDE; dm = resDM; sl = resSleep; wk = resWake; au = resHasAudio; resReady = false; portEXIT_CRITICAL(&mux);
  if (sl) { pet.asleep = true; applyBrightness(); }
  if (wk) wake();
  if (ex.length()) react(exprFromName(ex), 5000 + r.length() * 60);
  if (r.length() && !au) say(r);
  Serial.printf("<< (%s) %s\n", ex.c_str(), r.c_str());
}

// ---------------------------------------------------------------- render
void renderFrame() {
  if (mouseMode) return;  // la vista del mouse es estática: no gastar CPU en la silueta
  uint32_t now = millis();
  Expr e = (now < tempUntil) ? tempExpr : baseExpr;
  if (thinkingNow && !speakingNow) e = E_THINKING;
  if (listening) e = E_CURIOUS;
  shownExpr = e;
  if (touchLooking) { lookTX = touchLX; lookTY = touchLY; }
  else if (fabsf(tiltX) > 0.2f || fabsf(tiltY) > 0.2f) { lookTX = constrain(tiltX * 1.2f, -0.8f, 0.8f); lookTY = constrain(tiltY * 1.2f, -0.8f, 0.8f); }
  else if (now > nextSaccade) { lookTX = frand(-0.5f, 0.5f); lookTY = frand(-0.3f, 0.3f); if (esp_random() % 2) { lookTX = lookTY = 0; } nextSaccade = now + (uint32_t)frand(1500, 4500); }
  float lk = (fabsf(tiltX) > 0.2f || fabsf(tiltY) > 0.2f || touchLooking) ? 0.22f : 0.06f;
  lookX = lerpf(lookX, lookTX, lk); lookY = lerpf(lookY, lookTY, lk);
  bounceV += (0 - bounce) * 0.18f; bounceV *= 0.8f; bounce += bounceV;
  uint32_t t0 = micros();
  if (!panelOpen && !ctlOpen && uiMode == UI_BOLSILLO) {
    InfoView snap[6];
    int n = 0, unread = 0;
    portENTER_CRITICAL(&mux);
    n = infoN; unread = infoUnread;
    for (int i = 0; i < n && i < 6; i++) snap[i] = infoQ[i];
    portEXIT_CRITICAL(&mux);
    struct tm tmv; int hh = 0, mm = 0;
    if (timeOk && getLocalTime(&tmv, 0)) { hh = tmv.tm_hour; mm = tmv.tm_min; }
    BolsilloIn in{};
    in.hour = hh; in.minute = mm; in.battery = batteryPct < 0 ? 0 : batteryPct;
    in.bridge = bridgeOk; in.listening = listening; in.thinking = (e == E_THINKING);
    in.blink = !listening && e != E_THINKING && ((now / 180) % 24) == 0;
    in.info = infoOpen; in.unread = unread > 0; in.cards = snap; in.cardN = n;
    Dirty dirty = bolsilloPaint(fb, in);
    if (dirty.full) lv_obj_invalidate(faceCanvas);
    else if (dirty.any) {
      lv_area_t a;
      a.x1 = dirty.x; a.y1 = dirty.y; a.x2 = dirty.x + dirty.w - 1; a.y2 = dirty.y + dirty.h - 1;
      lv_obj_invalidate_area(faceCanvas, &a);
    }
  } else if (!panelOpen && !ctlOpen && !infoOpen && uiMode == UI_RING) {
    static RingState rs;
    static float spinAcc = 0, tAcc = 0;
    static uint32_t lastMs = 0;
    static int lastOpa = -1;
    if (!ringT0) ringT0 = now;
    float dt = lastMs ? fminf(0.1f, (now - lastMs) / 1000.0f) : 0.033f;
    lastMs = now;
    const Pose &P = POSES[e];
    pose.glow = lerpf(pose.glow, P.glow, 0.08f);
    float ks = 1 - expf(-dt * 6.0f);  // suavizado independiente de los cuadros por segundo
    bool think = thinkingNow && !speakingNow;
    rs.listen = lerpf(rs.listen, listening ? 1.0f : 0.0f, ks);
    rs.speak = lerpf(rs.speak, speakingNow ? 1.0f : 0.0f, ks);
    rs.think = lerpf(rs.think, think ? 1.0f : 0.0f, ks);
    rs.sleep = lerpf(rs.sleep, pet.asleep ? 1.0f : 0.0f, ks * 0.5f);
    float lvl = listening ? micLevel : (speakingNow ? spkLevel : 0.0f);
    rs.level = lerpf(rs.level, lvl, 1 - expf(-dt * 14.0f));
    float accT = fmaxf(P.accent, fmaxf(rs.listen * 0.85f, rs.speak * (0.35f + 0.5f * rs.level)));
    rs.accent = lerpf(rs.accent, accT, ks);
    rs.glow = pose.glow;
    float spd = 0.16f + 1.5f * rs.think + 0.25f * (rs.listen + rs.speak);
    spinAcc = fmodf(spinAcc + spd * dt, RING_TAU);
    tAcc = fmodf(tAcc + dt, 7200.0f);
    rs.spin = spinAcc; rs.t = tAcc;
    uint32_t el = now - ringT0;
    rs.form = clamp01(((float)el - 250.0f) / 2600.0f);
    // el movimiento de la placa (giroscopio) mueve y deforma el anillo, con la inercia ya calculada en handleImu
    rs.cx = jX / (float)SW + lookX * 0.012f;
    rs.cy = jY / (float)SH + lookY * 0.012f;
    rs.sx = 1 - fabsf(jYaw) * 0.5f; rs.sy = 1 - fabsf(jPitch) * 0.5f; rs.roll = jRoll * 1.6f;
    ringPaint(fb, rs);
    drawOverlays(now);
    lv_obj_invalidate(faceCanvas);
    // el nombre aparece cuando se forma el anillo y se desvanece solo
    float a = 0;
    if (el > 1100 && el < 5200) a = el < 2000 ? (el - 1100) / 900.0f : (el > 4200 ? (5200 - el) / 1000.0f : 1.0f);
    int opa = (int)(255 * clamp01(a));
    if (opa != lastOpa) { lv_obj_set_style_text_opa(lblBrand, (lv_opa_t)opa, 0); lastOpa = opa; }
  } else if (!panelOpen && !ctlOpen && !infoOpen) { drawSilhouette(e, now); drawOverlays(now); lv_obj_invalidate(faceCanvas); }
  if (infoOpen && uiMode != UI_BOLSILLO && infoN != infoShown) rebuildInfo();
  updateControl(); updateAgenda();
  tRender = micros() - t0; frames++;
  bool showSub = now < subUntil && !listening && !speakingNow;
  lv_label_set_text(lblSub, showSub ? subText.c_str() : "");
  if (showSub) lv_obj_set_style_text_opa(lblSub, (lv_opa_t)(255 * clamp01((subUntil - now) / 600.0f)), 0);
  if (volShownUntil && now > volShownUntil) { lv_obj_add_flag(volBox, LV_OBJ_FLAG_HIDDEN); volShownUntil = 0; }
}

// ---------------------------------------------------------------- consola
// ---------------------------------------------------------------- consola de comandos (serie y API para el agente)
void bleStart() {
  if (bleOn) return;
  NimBLEDevice::init("AI Square");
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->setScanResponse(true);
  if (prefs.getBool("dict", false)) dictSetup();
  adv->start();
  bleOn = true;
}
void bleStop() { if (!bleOn) return; NimBLEDevice::getAdvertising()->stop(); NimBLEDevice::deinit(true); dictReset(); bleOn = false; }

String fmt(const char *f, ...) {
  char b[600]; va_list ap; va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap); return String(b);
}

const char *HELP =
  "modo mouse|normal | mouse [sens <n>|invx|invy] | status | info | wifi | scan | wifilist | ble on|off | dictado on|off|dictar|ia|vivo|final | blescan [seg] | sensores | imu | bateria | temp | memoria |"
  " vol <0-100> | volup | voldown | brillo <0-100> | mic on|off | ui mesh|bolsillo | info abrir|cerrar | expr <idle|happy|curious|thinking|sleepy|sleep|sad|angry|surprised|love|dizzy> |"
  " actualizar [instalar <codigo>|estado|revertir] | say <texto> | panel abrir|cerrar | beep [hz] [ms] | control abrir|cerrar | hoy abrir|cerrar | modelo [nombre] | dormir | despertar | suspender | fps | reiniciar";

// remote=true: viene del agente de IA (no puede tocar redes guardadas, token ni puerto del bridge)
String runCmd(String l, bool remote) {
  l.trim();
  String w = l, arg = "";
  int sp = l.indexOf(' ');
  if (sp > 0) { w = l.substring(0, sp); arg = l.substring(sp + 1); arg.trim(); }
  w.toLowerCase();
  if (remote && (w == "wifiadd" || w == "wificlear" || w == "token" || w == "bridge" || w == "spi" || w == "shot"))
    return "ERR: ese comando solo se puede usar por USB";
  if (w == "wifiadd") {
    int tab = arg.indexOf('\t');
    String s = tab >= 0 ? arg.substring(0, tab) : arg, p = tab >= 0 ? arg.substring(tab + 1) : "";
    return addNet(s, p) ? "OK wifiadd " + s : "ERR wifiadd " + s;
  }
  if (w == "actualizar" || w == "update") return otaCommand(arg, remote);
  if (w == "wificlear") { prefs.putString("nets", "[]"); netCount = 0; return "OK wificlear"; }
  if (w == "bridge") { cfgBridge = arg; prefs.putString("bridge", cfgBridge); return "OK bridge=" + cfgBridge; }
  if (w == "token") { cfgToken = arg; prefs.putString("token", cfgToken); return "OK token"; }
  if (w == "spi") { prefs.putInt("spi", constrain(arg.toInt(), 20, 80)); Serial.println("OK spi (reiniciando)"); delay(100); ESP.restart(); }
  if (w == "status" || (w == "info" && !arg.length())) {
    struct tm t; char hora[24] = "-";
    if (timeOk && getLocalTime(&t, 0)) strftime(hora, sizeof hora, "%d/%m %H:%M", &t);
    return fmt("Deskpet fw %s | hora %s | wifi %s (%s, %d dBm, IP %s) | cerebro %s (%s) | bluetooth %s | modo %s | mic %s | vol %d | brillo %d | bateria %d%%%s | temp %.1fC | panel %s | reposo %s",
      FW_VERSION, hora, wifiOk ? "conectado" : "desconectado", WiFi.SSID().c_str(), WiFi.RSSI(), WiFi.localIP().toString().c_str(),
      bridgeOk ? "conectado" : "sin conexion", brainModel.c_str(), bleOn ? "activo" : "apagado", mouseMode ? "mouse" : "normal", micEnabled ? "on" : "off", volume, brightness,
      batteryPct, charging ? " cargando" : "", temperatureRead(), panelOpen ? "abierto" : "cerrado", pet.asleep ? "si" : "no");
  }
  if (w == "wifi") return fmt("SSID %s | RSSI %d dBm | canal %d | IP %s | gateway %s | MAC %s | redes guardadas %d",
      WiFi.SSID().c_str(), WiFi.RSSI(), WiFi.channel(), WiFi.localIP().toString().c_str(), WiFi.gatewayIP().toString().c_str(), WiFi.macAddress().c_str(), (int)netCount);
  if (w == "scan") {
    int n = WiFi.scanNetworks(false, true);
    String o = fmt("%d redes WiFi visibles:\n", n);
    for (int i = 0; i < n && i < 30; i++)
      o += fmt("  %-28s %4d dBm  canal %2d  %s\n", WiFi.SSID(i).length() ? WiFi.SSID(i).c_str() : "(oculta)", WiFi.RSSI(i), WiFi.channel(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "abierta" : "protegida");
    WiFi.scanDelete();
    return o;
  }
  if (w == "dictado") {
    if (arg == "on" || arg == "off") { prefs.putBool("dict", arg == "on"); bleStop(); if (arg == "on") bleStart(); }
    if (arg == "dictar" || arg == "ia") { dictMode = arg == "dictar"; prefs.putBool("dmode", dictMode); if (cDict) { if (dictMode) lv_obj_add_state(cDict, LV_STATE_CHECKED); else lv_obj_clear_state(cDict, LV_STATE_CHECKED); } }
    if (arg == "vivo" || arg == "final") prefs.putBool("dlive", arg == "vivo");
    return String("dictado ") + (prefs.getBool("dict", false) ? "on" : "off") + " | " + (dictMode ? "modo DICTADO" : "modo IA") + " | " + (prefs.getBool("dlive", true) ? "en vivo" : "al soltar") + (dictActivo() ? " | PC conectada" : " | sin PC");
  }
  if (w == "wifilist") {
    JsonDocument d; deserializeJson(d, prefs.getString("nets", "[]"));
    String o; for (JsonArray a : d.as<JsonArray>()) o += String("  ") + (const char *)(a[0] | "") + "\n";
    return o + fmt("%d redes guardadas", (int)netCount);
  }
  if (w == "modo") {
    if (arg == "mouse" || arg == "normal") { mouseSet(arg == "mouse"); return String("OK modo ") + (mouseMode ? "mouse (emparejar como Deskpet desde Bluetooth)" : "normal"); }
    return mouseMode ? "modo mouse" : "modo normal";
  }
  if (w == "mouse") {
    if (arg.startsWith("sens")) { mouseSens = constrain(arg.substring(4).toFloat(), 0.2f, 5.0f); prefs.putFloat("msens", mouseSens); }
    else if (arg == "invx") { mouseInvX = !mouseInvX; prefs.putBool("minvx", mouseInvX); }
    else if (arg == "invy") { mouseInvY = !mouseInvY; prefs.putBool("minvy", mouseInvY); }
    return fmt("mouse: %s | BLE %s | sens %.2f | invx %d invy %d | sesgo giro %.1f %.1f dps", mouseMode ? "activo" : "apagado", hidConnected() ? "conectado" : "sin conectar", mouseSens, mouseInvX, mouseInvY, mbx, mby);
  }
  if (w == "ble") {
    if (mouseMode) return "ocupado: modo mouse activo (usa: modo normal)";
    if (arg == "on") { bleStart(); return "Bluetooth activado (visible como AI Square)"; }
    if (arg == "off") { bleStop(); return "Bluetooth apagado"; }
    return bleOn ? "Bluetooth activo" : "Bluetooth apagado";
  }
  if (w == "blescan") {
    int secs = constrain(arg.length() ? arg.toInt() : 4, 1, 10);
    if (mouseMode) return "ocupado: modo mouse activo (usa: modo normal)";
    bool was = bleOn; bleStart();
    NimBLEScan *sc = NimBLEDevice::getScan();
    sc->setActiveScan(true); sc->setInterval(100); sc->setWindow(99);
    NimBLEScanResults r = sc->start(secs, false);
    String o = fmt("%d dispositivos Bluetooth en %d s:\n", r.getCount(), secs);
    for (int i = 0; i < r.getCount() && i < 25; i++) {
      NimBLEAdvertisedDevice d = r.getDevice(i);
      o += fmt("  %-24s %s  %d dBm\n", d.getName().length() ? d.getName().c_str() : "(sin nombre)", d.getAddress().toString().c_str(), d.getRSSI());
    }
    sc->clearResults();
    if (!was) bleStop();
    return o;
  }
  if (w == "imu" || w == "sensores") {
    String o = fmt("giroscopio x=%.0f y=%.0f z=%.0f dps | acelerometro x=%.2f y=%.2f z=%.2f g", gx, gy, gz, ax, ay, az) + fmt(" (inclinacion %s)", fabsf(az) > 0.8f ? (az > 0 ? "boca arriba" : "boca abajo") : "parada");
    if (false) o = fmt("acelerometro x=%.2f y=%.2f z=%.2f g (inclinacion %s)", ax, ay, az, fabsf(az) > 0.8f ? (az > 0 ? "boca arriba" : "boca abajo") : "parada");
    if (w == "sensores") o += fmt(" | bateria %d%%%s | temp chip %.1fC | microfono nivel %.2f | tactil %s", batteryPct, charging ? " cargando" : "", temperatureRead(), (float)micLevel, touchOk ? "ok" : "falla");
    return o;
  }
  if (w == "bateria") return fmt("bateria %d%%%s", batteryPct, charging ? " (cargando por USB)" : "");
  if (w == "temp") return fmt("temperatura del chip %.1f C", temperatureRead());
  if (w == "memoria") return fmt("RAM libre %u KB | PSRAM libre %u KB | uptime %lu s", ESP.getFreeHeap() / 1024, ESP.getFreePsram() / 1024, millis() / 1000);
  if (w == "vol") { volume = constrain(arg.toInt(), 0, 100); changeVolume(0); return fmt("volumen %d", volume); }
  if (w == "volup") { changeVolume(10); return fmt("volumen %d", volume); }
  if (w == "voldown") { changeVolume(-10); return fmt("volumen %d", volume); }
  if (w == "brillo") { brightness = constrain(arg.toInt(), 5, 100); applyBrightness(); prefs.putInt("bri", brightness); if (sBri) lv_slider_set_value(sBri, brightness, LV_ANIM_OFF); return fmt("brillo %d", brightness); }
  if (w == "mic") { micEnabled = arg != "off"; prefs.putBool("mic", micEnabled); showMicState(); return micEnabled ? "microfono activado" : "microfono apagado"; }
  if (w == "expr") { react(exprFromName(arg), 6000); return "OK expresion " + arg; }
  if (w == "say") { say(arg); return "OK"; }
  if (w == "ask") { wake(); askBrain("talk", arg); return "OK"; }
  if (w == "ui") {
    if (arg == "ring" || arg == "mesh" || arg == "bolsillo") {
      uiMode = arg == "ring" ? UI_RING : (arg == "mesh" ? UI_MESH : UI_BOLSILLO);
      if (uiMode == UI_RING) ringT0 = 0;  // vuelve a formarse el anillo
      prefs.putString("ui", arg); applyUiChrome(); return String("OK ui ") + arg;
    }
    return uiMode == UI_RING ? String("ui ring") : (uiMode == UI_MESH ? String("ui mesh") : String("ui bolsillo"));
  }
  if (w == "info") {
    if (arg == "abrir" || arg == "cerrar") { setInfo(arg == "abrir"); return infoOpen ? "info abierta" : "info cerrada"; }
    return fmt("avisos %d sin leer %d", infoN, (int)infoUnread);
  }
  if (w == "panel" || w == "panel1" || w == "panel0") { setPanel(w == "panel1" || arg == "abrir"); return panelOpen ? "panel abierto" : "panel cerrado"; }
  if (w == "beep") { int hz = arg.length() ? arg.toInt() : 880; int ms = arg.indexOf(' ') > 0 ? arg.substring(arg.indexOf(' ') + 1).toInt() : 150; audioBeep(constrain(hz, 100, 4000), constrain(ms, 20, 2000)); return "OK"; }
  if (w == "dormir" || w == "sleep") { pet.asleep = true; applyBrightness(); return "durmiendo"; }
  if (w == "despertar" || w == "wake") { wake(); return "despierto"; }
  if (w == "modelo") { if (!arg.length()) return "modelo actual: " + brainModel + " | opciones: " + modelOpts; modelWanted = arg; modelChange = true; brainModel = arg; return "cambiando modelo a " + arg; }
  if (w == "fisica") return fmt("jYaw %.3f jPitch %.3f jRoll %.3f jX %.1f jY %.1f | look %.2f %.2f -> %.2f %.2f | tilt %.2f %.2f | gyro %.1f %.1f %.1f", jYaw, jPitch, jRoll, jX, jY, lookX, lookY, lookTX, lookTY, tiltX, tiltY, gx, gy, gz);
  if (w == "energia") { static const char *nm[] = {"activa", "reposo", "tenue", "apagada"}; return fmt("energia: %s | cpu %u MHz | cuadro %lu ms | imu %lu ms | poll %lu s | red %s | pantalla %s | ram libre %u KB | sin uso %lu s | ocupada: voz=%d pensando=%d escucha=%d paneles=%d%d%d espera=%ld s", nm[pw], getCpuFrequencyMhz(), (unsigned long)frameMs, (unsigned long)imuMs, (unsigned long)pollMs / 1000, wifiSleep ? "apagada" : (wifiOk ? "ok" : "sin"), screenOff ? "apagada" : "encendida", ESP.getFreeHeap() / 1024, (unsigned long)((millis() - lastInteraction) / 1000), (int)speakingNow, (int)thinkingNow, (int)listening, (int)panelOpen, (int)ctlOpen, (int)infoOpen, (long)(wakeUntil > millis() ? (wakeUntil - millis()) / 1000 : 0)); }
  if (w == "inactivo") { lastInteraction = millis() - (uint32_t)arg.toInt() * 1000UL; wakeUntil = 0; return "OK simulando " + arg + " s sin uso"; }  // diagnóstico del ahorro
  if (w == "apagar") { forceOff = true; lastInteraction = millis() - 900000UL; wakeUntil = 0; return "OK simulando bateria y 15 min sin uso"; }
  if (w == "ctljson") { ctlJson = arg; ctlNew = true; return "OK"; }       // diagnóstico: inyecta lo que respondería /control
  if (w == "agendajson") { agendaJson = arg; agendaNew = true; return "OK"; }  // ídem con /agenda
  if (w == "control") { setControl(arg != "cerrar"); return ctlOpen ? "control abierto" : "control cerrado"; }
  if (w == "hoy") { setInfo(arg != "cerrar"); return infoOpen ? "hoy abierto" : "hoy cerrado"; }
  if (w == "scroll") { lv_obj_scroll_to_y(pnl, arg.toInt(), LV_ANIM_OFF); return "OK"; }
  if (w == "suspender") { suspendWanted = true; return "suspendiendo (se reactiva con el boton del medio)"; }
  if (w == "anillo") return fmt("anillo: particulas %lu us | color %lu us | total %lu us", (unsigned long)ringUs[0], (unsigned long)ringUs[1], (unsigned long)ringUs[2]);
  if (w == "fps") { static uint32_t lf = 0, lm = 0; uint32_t n = millis(); String o = fmt("fps %.1f | render %lu us | pantalla %lu us", (frames - lf) * 1000.0f / max(1UL, (unsigned long)(n - lm)), (unsigned long)tRender, (unsigned long)tLvgl); lf = frames; lm = n; return o; }
  if (w == "listen1") { listening = true; return "OK"; } if (w == "listen0") { listening = false; return "OK"; }
  if (w == "speak1") { speakingNow = true; spkLevel = 0.6f; return "OK"; } if (w == "speak0") { speakingNow = false; spkLevel = 0; return "OK"; }
  if (w == "think1") { thinkingNow = true; return "OK"; } if (w == "think0") { thinkingNow = false; return "OK"; }
  if (w == "reiniciar" || w == "reboot") { Serial.println("reiniciando"); delay(200); ESP.restart(); }
  if (w == "shot") {
    lv_img_dsc_t *snap = lv_snapshot_take(lv_scr_act(), LV_IMG_CF_TRUE_COLOR);
    if (snap) { Serial.print("SHOT\n"); Serial.write(snap->data, SW * SH * 2); Serial.flush(); lv_snapshot_free(snap); return ""; }
    return "ERR shot";
  }
  if (w == "help" || w == "ayuda") return String("Comandos: ") + HELP;
  return l.length() ? String("Comando desconocido. Comandos: ") + HELP : "";
}

String serialLine;
void handleSerial() {
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\r') continue;
    if (ch != '\n') { if (serialLine.length() < 1800) serialLine += ch; continue; }
    String r = runCmd(serialLine, false); serialLine = "";
    if (r.length()) Serial.println(r);
  }
}

// API HTTP para el agente: POST /cmd (cuerpo = comando). Corre en el loop principal para no chocar con LVGL.
volatile bool apiPending = false, apiDone = false; String apiLine, apiOut;
void handleApi() {
  if (!apiPending) return;
  apiOut = runCmd(apiLine, true);
  apiPending = false; apiDone = true;
}
void apiRoute() {
  if (cfgToken.length() && portal.header("X-Deskpet-Token") != cfgToken) { portal.send(401, "text/plain", "token incorrecto"); return; }
  if (apiPending) { portal.send(503, "text/plain", "ocupado"); return; }
  apiLine = portal.arg("plain"); apiDone = false; apiPending = true;
  uint32_t t0 = millis();
  while (!apiDone && millis() - t0 < 20000) vTaskDelay(pdMS_TO_TICKS(20));
  portal.send(apiDone ? 200 : 504, "text/plain; charset=utf-8", apiDone ? apiOut : "timeout");
}

// ---------------------------------------------------------------- setup / loop
static void otaSay(const char *m) {
  portENTER_CRITICAL(&mux); resReply = m; resExpr = "thinking"; resHasAudio = false; resReady = true; portEXIT_CRITICAL(&mux);
}

void setup() {
  otaNotify = otaSay;
  otaBegin(FW_VERSION);   // lo primero: si esta version arranca a prueba, el watchdog ya la vigila
  pinMode(BAT_HOLD, OUTPUT); digitalWrite(BAT_HOLD, HIGH); gpio_hold_dis((gpio_num_t)BAT_HOLD);
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) rtc_gpio_deinit((gpio_num_t)BTN_DOWN);
  pinMode(CHG_PIN, INPUT_PULLUP);
  for (auto &b : btns) pinMode(b.pin, INPUT_PULLUP);
  Serial.begin(115200);
  delay(200);
  Serial.println("\nDeskpet " FW_VERSION " boot");
  ledcSetup(0, 5000, 10); ledcAttachPin(LCD_BL, 0); ledcWrite(0, 0);
  prefs.begin("deskpet", false);
  int spiMhz = prefs.getInt("spi", 80);
  if (!panel->begin(spiMhz * 1000000)) Serial.println("Display init failed");
  panel->fillScreen(0);
  g->begin(GFX_SKIP_OUTPUT_BEGIN);
  fb = g->getFramebuffer();

  mouseSens = prefs.getFloat("msens", 1.0f); mouseInvX = prefs.getBool("minvx", false); mouseInvY = prefs.getBool("minvy", false);
  volume = prefs.getInt("vol", 75); brightness = prefs.getInt("bri", 85); micEnabled = prefs.getBool("mic", true);

  lv_init();
  size_t bufPx = SW * 40;
  lv_color_t *b1 = (lv_color_t *)heap_caps_malloc(bufPx * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  lv_color_t *b2 = (lv_color_t *)heap_caps_malloc(bufPx * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  lv_disp_draw_buf_init(&drawBuf, b1, b2, bufPx);
  lv_disp_drv_init(&dispDrv);
  dispDrv.hor_res = SW; dispDrv.ver_res = SH; dispDrv.flush_cb = flushCb; dispDrv.draw_buf = &drawBuf;
  lv_disp_drv_register(&dispDrv);
  lv_indev_drv_init(&indevDrv);
  indevDrv.type = LV_INDEV_TYPE_POINTER; indevDrv.read_cb = touchCb;
  lv_indev_drv_register(&indevDrv);
  buildUI();
  {
    String uiPref = prefs.getString("ui", "ring");
    uiMode = uiPref == "mesh" ? UI_MESH : (uiPref == "bolsillo" ? UI_BOLSILLO : UI_RING);
  }
  applyUiChrome();
  applyBrightness();

  Wire.begin(I2C_SDA, I2C_SCL, 400000);
  tpInit(); imuInit();
  bool aok = audioInit();
  if (aok) audioSetVolume(volume);
  recBuf = (int16_t *)ps_malloc(DICT_MAX * 2);
  Serial.printf("Touch %s, IMU %s, Audio %s, PSRAM %s\n", touchOk ? "OK" : "FAIL", imuOk ? "OK" : "FAIL", aok ? "OK" : "FAIL", recBuf ? "OK" : "FAIL");

  mbedtls_platform_set_calloc_free(tlsCalloc, heap_caps_free);
  cfgBridge = prefs.getString("bridge", ""); cfgToken = prefs.getString("token", "");
  WiFi.mode(WIFI_STA); WiFi.setHostname("ai-square");
  loadNets();
  bleDeferred = prefs.getBool("dict", false);  // el BLE arranca después del WiFi: si va primero, el WiFi no logra asociarse
  xTaskCreatePinnedToCore(netTask, "net", 16384, nullptr, 1, nullptr, 0);
  lastInteraction = millis(); wakeUntil = millis() + 60000;
  react(E_SLEEP, 1200);
  if (aok) { audioBeep(660, 90, 0.12f); audioBeep(990, 120, 0.12f); }
}

void loop() {
  if (bleDeferred && (wifiOk || millis() > 45000)) { bleDeferred = false; bleStart(); }  // WiFi listo (o 45 s sin red): recién ahí el BLE
  static uint32_t bootAt = millis(); static uint8_t stage = 0;
  if (stage == 0 && millis() - bootAt > 1200) { stage = 1; react(E_HAPPY, 1800); }
  if (suspendWanted) enterSuspend();
  handleSerial();
  handleApi();
  otaLoop(wifiOk, bridgeOk, frames > 45);
  handleTouch();
  handleButtons();
  handleImu();
  hidTick();
  if (mouseMode) mouseUi(); else petTick();
  consumeBrain();
  { String t; if (dictTexto(t)) say(t); }
  static uint32_t lastFrame = 0;
  uint32_t now = millis();
  bool frozen = pw == PW_DIM && now - dimSince > 2500;  // en reposo el fondo queda quieto: sin render ni envío a la pantalla
  if (!screenOff && !frozen && now - lastFrame >= frameMs) { lastFrame = now; renderFrame(); }
  uint32_t t1 = micros(); lv_timer_handler(); uint32_t dl = micros() - t1; if (dl > 2000) tLvgl = dl;
  delay(pw == PW_ACTIVE ? 1 : pw == PW_IDLE ? 6 : (frozen || screenOff) ? 40 : 15);
}
