// Deskpet v4 — Waveshare ESP32-S3-Touch-LCD-1.54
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
#include "bolsillo.h"
#include "ca_roots.h"
#include "hid.h"
#include <WiFiClientSecure.h>
#include <NimBLEDevice.h>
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
#define FW_VERSION "5.8"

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
bool mouseMode = false;  // modo "Mouse y presentador" (HID por BLE)
uint32_t tRender = 0, tLvgl = 0, frames = 0, fpsShown = 0;
uint32_t volShownUntil = 0;
String subText; uint32_t subUntil = 0;
bool panelOpen = false, usageOpen = false;
volatile bool usageWanted = false, usageNew = false; String usageJson;

// ---------------------------------------------------------------- red / cerebro / voz
WiFiMulti wifiMulti;
WebServer portal(80);
bool portalOn = false, apiOn = false;
volatile bool wifiOk = false, bridgeOk = false, timeOk = false;
volatile int netCount = 0;
String cfgBridge, cfgToken, discHost; int discPort = 8787;
WiFiClientSecure *secureClient = nullptr;  // uno nuevo por pedido: reutilizarlo rompe el socket en el core 2.x
bool bridgeHttps = false;
String bridgeHost, bridgeOrigin;
int bridgePort = 8787;
enum UiMode { UI_MESH, UI_BOLSILLO };
UiMode uiMode = UI_MESH;  // cara por defecto: malla wireframe (Bolsillo con "ui bolsillo")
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
lv_obj_t *iPnl, *iList, *iCount, *uPnl, *uBlock, *uBlockSub, *uHoy, *uSem, *uApiTitle, *uReq, *uReqBar, *uTok, *uTokBar, *uApiHoy, *uGrok, *pBtSub, *ddModel, *pnl, *pTime, *pDate, *pWifi, *pWifiSub, *pBrain, *pBrainSub, *pBatt, *pBattSub, *pBattBar, *pBt, *pBars[3], *pFoot, *sVol = nullptr, *sBri;
volatile bool tpDown = false; volatile int tpX = 0, tpY = 0;

void flushCb(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *c) {
  panel->draw16bitRGBBitmap(a->x1, a->y1, (uint16_t *)&c->full, a->x2 - a->x1 + 1, a->y2 - a->y1 + 1);
  lv_disp_flush_ready(d);
}
void touchCb(lv_indev_drv_t *, lv_indev_data_t *data) {
  data->state = (tpDown && !mouseMode && (panelOpen || usageOpen || infoOpen)) ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
  data->point.x = tpX; data->point.y = tpY;
}

extern volatile bool suspendWanted;
void onModel(lv_event_t *e);
void bleStop();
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
lv_obj_t *card(lv_obj_t *parent, int w) {
  lv_obj_t *c = lv_obj_create(parent);
  lv_obj_set_size(c, w, LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(c, LVC(0x0c0c0c), 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(c, LVC(0x1a1a1a), 0); lv_obj_set_style_border_width(c, 1, 0);
  lv_obj_set_style_radius(c, 10, 0); lv_obj_set_style_pad_all(c, 8, 0); lv_obj_set_style_pad_row(c, 2, 0);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  return c;
}
lv_obj_t *thinBar(lv_obj_t *parent, int w, uint32_t col) {
  lv_obj_t *b = lv_bar_create(parent);
  lv_obj_set_size(b, w, 3);
  lv_obj_set_style_bg_color(b, LVC(0x1a1a1a), LV_PART_MAIN); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(b, LVC(col), LV_PART_INDICATOR);
  lv_obj_set_style_radius(b, 2, LV_PART_MAIN); lv_obj_set_style_radius(b, 2, LV_PART_INDICATOR);
  lv_bar_set_range(b, 0, 100);
  return b;
}
lv_obj_t *slider(lv_obj_t *parent, const char *name, int val, lv_event_cb_t cb) {
  lv_obj_t *c = card(parent, 220);
  label(c, &lv_font_montserrat_12, 0x555555, name);
  lv_obj_t *s = lv_slider_create(c);
  lv_obj_set_width(s, 190); lv_obj_set_height(s, 4);
  lv_obj_set_style_pad_row(c, 12, 0); lv_obj_set_style_pad_bottom(c, 12, 0);
  lv_obj_set_style_bg_color(s, LVC(0x1a1a1a), LV_PART_MAIN);
  lv_obj_set_style_bg_color(s, LVC(0xF5C418), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(s, LVC(0xdddddd), LV_PART_KNOB); lv_obj_set_style_pad_all(s, 5, LV_PART_KNOB);
  lv_obj_set_style_shadow_width(s, 0, LV_PART_KNOB);
  lv_obj_set_ext_click_area(s, 14);
  lv_slider_set_range(s, 0, 100); lv_slider_set_value(s, val, LV_ANIM_OFF);
  lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, nullptr);
  return s;
}
void applyBrightness() { ledcWrite(0, pet.asleep ? 40 : map(constrain(brightness, 5, 100), 0, 100, 0, 1023)); }
void onVol(lv_event_t *e) { volume = lv_slider_get_value(lv_event_get_target(e)); audioSetVolume(volume); prefs.putInt("vol", volume); }
void onBri(lv_event_t *e) { brightness = lv_slider_get_value(lv_event_get_target(e)); applyBrightness(); prefs.putInt("bri", brightness); }

void buildUI() {
  lv_obj_t *scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, LVC(0x000000), 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  faceCanvas = lv_canvas_create(scr);
  lv_canvas_set_buffer(faceCanvas, fb, SW, SH, LV_IMG_CF_TRUE_COLOR);
  lv_obj_set_pos(faceCanvas, 0, 0);
  lblTime = label(scr, &lv_font_montserrat_12, 0x7d8f99, ""); lv_obj_set_pos(lblTime, 10, 4);
  lblBatt = label(scr, &lv_font_montserrat_12, 0x7d8f99, ""); lv_obj_align(lblBatt, LV_ALIGN_TOP_RIGHT, -10, 4);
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

  // ---------- panel deslizable
  pnl = lv_obj_create(scr);
  lv_obj_set_size(pnl, SW, SH); lv_obj_set_pos(pnl, 0, -SH);
  lv_obj_set_style_bg_color(pnl, LVC(0x080808), 0); lv_obj_set_style_bg_opa(pnl, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(pnl, 0, 0); lv_obj_set_style_radius(pnl, 0, 0);
  lv_obj_set_style_pad_all(pnl, 10, 0); lv_obj_set_style_pad_row(pnl, 8, 0); lv_obj_set_style_pad_column(pnl, 8, 0);
  lv_obj_set_flex_flow(pnl, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_scroll_dir(pnl, LV_DIR_VER); lv_obj_set_scrollbar_mode(pnl, LV_SCROLLBAR_MODE_OFF);

  lv_obj_t *hdr = lv_obj_create(pnl);
  lv_obj_set_size(hdr, 220, 50); lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(hdr, 0, 0);
  lv_obj_set_style_pad_all(hdr, 0, 0); lv_obj_clear_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
  pTime = label(hdr, &lv_font_montserrat_32, 0xe6e6e6, "--:--");
  pDate = label(hdr, &lv_font_montserrat_12, 0x555555, ""); lv_obj_align(pDate, LV_ALIGN_BOTTOM_LEFT, 2, 0);
  lv_obj_t *dot = lv_obj_create(hdr); lv_obj_set_size(dot, 8, 8); lv_obj_set_style_radius(dot, 4, 0);
  lv_obj_set_style_bg_color(dot, LVC(0xF5C418), 0); lv_obj_set_style_border_width(dot, 0, 0); lv_obj_align(dot, LV_ALIGN_TOP_RIGHT, -2, 12);
  lv_obj_t *brand = label(hdr, &lv_font_montserrat_12, 0x888888, "deskpet"); lv_obj_align(brand, LV_ALIGN_TOP_RIGHT, -16, 7);

  lv_obj_t *c;
  c = card(pnl, 106); label(c, &lv_font_montserrat_12, 0x555555, "WiFi");
  pWifi = label(c, &lv_font_montserrat_14, 0xdddddd, "-"); lv_label_set_long_mode(pWifi, LV_LABEL_LONG_DOT); lv_obj_set_width(pWifi, 88);
  pWifiSub = label(c, &lv_font_montserrat_12, 0x666666, "");
  c = card(pnl, 106); label(c, &lv_font_montserrat_12, 0x555555, "Cerebro IA");
  pBrain = label(c, &lv_font_montserrat_14, 0xdddddd, "-"); lv_label_set_long_mode(pBrain, LV_LABEL_LONG_DOT); lv_obj_set_width(pBrain, 88);
  pBrainSub = label(c, &lv_font_montserrat_12, 0x666666, ""); lv_label_set_long_mode(pBrainSub, LV_LABEL_LONG_DOT); lv_obj_set_width(pBrainSub, 88);
  c = card(pnl, 106); label(c, &lv_font_montserrat_12, 0x555555, "Bateria");
  pBatt = label(c, &lv_font_montserrat_14, 0xdddddd, "-"); pBattSub = label(c, &lv_font_montserrat_12, 0x666666, "");
  pBattBar = thinBar(c, 88, 0xdddddd);
  c = card(pnl, 106); label(c, &lv_font_montserrat_12, 0x555555, "Bluetooth");
  pBt = label(c, &lv_font_montserrat_14, 0xdddddd, "Apagado"); pBtSub = label(c, &lv_font_montserrat_12, 0x666666, "el agente lo activa");
  c = card(pnl, 220); label(c, &lv_font_montserrat_12, 0x555555, "Modelo de IA");
  ddModel = lv_dropdown_create(c);
  lv_obj_set_width(ddModel, 200);
  lv_dropdown_set_options(ddModel, "-");
  lv_obj_set_style_bg_color(ddModel, LVC(0x141414), 0); lv_obj_set_style_border_color(ddModel, LVC(0x2a2a2a), 0);
  lv_obj_set_style_text_color(ddModel, LVC(0xF5C418), 0); lv_obj_set_style_text_font(ddModel, &lv_font_montserrat_14, 0);
  lv_obj_set_style_radius(ddModel, 8, 0);
  lv_obj_add_event_cb(ddModel, onModel, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(ddModel, [](lv_event_t *e) {
    lv_obj_t *list = lv_dropdown_get_list(lv_event_get_target(e));
    if (!list) return;
    lv_obj_set_style_bg_color(list, LVC(0x101010), 0); lv_obj_set_style_border_color(list, LVC(0x2a2a2a), 0);
    lv_obj_set_style_text_color(list, LVC(0xdddddd), 0); lv_obj_set_style_text_font(list, &lv_font_montserrat_14, 0);
    lv_obj_set_style_bg_color(list, LVC(0xF5C418), LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(list, LVC(0x080808), LV_PART_SELECTED | LV_STATE_CHECKED);
  }, LV_EVENT_READY, nullptr);
  sVol = slider(pnl, "Volumen", volume, onVol);
  sBri = slider(pnl, "Brillo", brightness, onBri);
  lv_obj_t *bm = lv_btn_create(pnl);
  lv_obj_set_size(bm, 220, 40); lv_obj_set_style_radius(bm, 10, 0);
  lv_obj_set_style_bg_color(bm, LVC(0x141414), 0); lv_obj_set_style_border_color(bm, LVC(0xF5C418), 0); lv_obj_set_style_border_width(bm, 1, 0);
  lv_obj_set_style_shadow_width(bm, 0, 0);
  lv_obj_t *bml = label(bm, &lv_font_montserrat_14, 0xF5C418, LV_SYMBOL_BLUETOOTH "  Mouse y presentador"); lv_obj_center(bml);
  lv_obj_add_event_cb(bm, [](lv_event_t *) { mouseSet(true); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *bs = lv_btn_create(pnl);
  lv_obj_set_size(bs, 220, 40); lv_obj_set_style_radius(bs, 10, 0);
  lv_obj_set_style_bg_color(bs, LVC(0x141414), 0); lv_obj_set_style_border_color(bs, LVC(0x2a2a2a), 0); lv_obj_set_style_border_width(bs, 1, 0);
  lv_obj_set_style_shadow_width(bs, 0, 0);
  lv_obj_t *bl = label(bs, &lv_font_montserrat_14, 0xdddddd, LV_SYMBOL_POWER "  Suspender"); lv_obj_center(bl);
  lv_obj_add_event_cb(bs, [](lv_event_t *) { suspendWanted = true; }, LV_EVENT_CLICKED, nullptr);
  pFoot = label(pnl, &lv_font_montserrat_12, 0x444444, ""); lv_obj_set_width(pFoot, 220);
  lv_obj_set_style_text_align(pFoot, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_add_flag(pnl, LV_OBJ_FLAG_HIDDEN);

  // ---------- avisos (se abre deslizando a la derecha): tarjetas mudas de mail, Granola, Cursor
  iPnl = lv_obj_create(scr);
  lv_obj_set_size(iPnl, SW, SH); lv_obj_set_pos(iPnl, -SW, 0);
  lv_obj_set_style_bg_color(iPnl, LVC(0x080808), 0); lv_obj_set_style_bg_opa(iPnl, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(iPnl, 0, 0); lv_obj_set_style_radius(iPnl, 0, 0);
  lv_obj_set_style_pad_all(iPnl, 10, 0); lv_obj_set_style_pad_row(iPnl, 8, 0);
  lv_obj_set_flex_flow(iPnl, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(iPnl, LV_DIR_VER); lv_obj_set_scrollbar_mode(iPnl, LV_SCROLLBAR_MODE_OFF);
  lv_obj_t *ih = lv_obj_create(iPnl);
  lv_obj_set_size(ih, 220, 30); lv_obj_set_style_bg_opa(ih, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(ih, 0, 0);
  lv_obj_set_style_pad_all(ih, 0, 0); lv_obj_clear_flag(ih, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *it = label(ih, &lv_font_montserrat_20, 0xe6e6e6, "Avisos"); lv_obj_align(it, LV_ALIGN_LEFT_MID, 0, 0);
  iCount = label(ih, &lv_font_montserrat_12, 0x666666, ""); lv_obj_align(iCount, LV_ALIGN_RIGHT_MID, 0, 0);
  iList = lv_obj_create(iPnl);
  lv_obj_set_size(iList, 220, LV_SIZE_CONTENT); lv_obj_set_style_bg_opa(iList, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(iList, 0, 0);
  lv_obj_set_style_pad_all(iList, 0, 0); lv_obj_set_style_pad_row(iList, 8, 0);
  lv_obj_set_flex_flow(iList, LV_FLEX_FLOW_COLUMN); lv_obj_clear_flag(iList, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *ihint = label(iPnl, &lv_font_montserrat_12, 0x444444, "Toca o desliza a la izquierda para cerrar");
  lv_obj_set_width(ihint, 220); lv_obj_set_style_text_align(ihint, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_add_flag(iPnl, LV_OBJ_FLAG_HIDDEN);

  // ---------- hoja de uso de IA (se abre deslizando de abajo hacia arriba)
  uPnl = lv_obj_create(scr);
  lv_obj_set_size(uPnl, SW, SH); lv_obj_set_pos(uPnl, 0, SH);
  lv_obj_set_style_bg_color(uPnl, LVC(0x080808), 0); lv_obj_set_style_bg_opa(uPnl, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(uPnl, 0, 0); lv_obj_set_style_radius(uPnl, 0, 0);
  lv_obj_set_style_pad_all(uPnl, 10, 0); lv_obj_set_style_pad_row(uPnl, 8, 0);
  lv_obj_set_flex_flow(uPnl, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(uPnl, LV_DIR_VER); lv_obj_set_scrollbar_mode(uPnl, LV_SCROLLBAR_MODE_OFF);
  lv_obj_t *hd = lv_obj_create(uPnl);
  lv_obj_set_size(hd, 220, 30); lv_obj_set_style_bg_opa(hd, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(hd, 0, 0);
  lv_obj_set_style_pad_all(hd, 0, 0); lv_obj_clear_flag(hd, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *ht = label(hd, &lv_font_montserrat_20, 0xe6e6e6, "Uso de IA"); lv_obj_align(ht, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t *hdot = lv_obj_create(hd); lv_obj_set_size(hdot, 8, 8); lv_obj_set_style_radius(hdot, 4, 0);
  lv_obj_set_style_bg_color(hdot, LVC(0xF5C418), 0); lv_obj_set_style_border_width(hdot, 0, 0); lv_obj_align(hdot, LV_ALIGN_RIGHT_MID, -2, 0);

  lv_obj_t *c1 = card(uPnl, 220);
  label(c1, &lv_font_montserrat_12, 0x555555, "Claude Code - esta Mac");
  uBlock = label(c1, &lv_font_montserrat_32, 0xF5C418, "-");
  uBlockSub = label(c1, &lv_font_montserrat_12, 0x888888, "tokens en el bloque de 5 h");
  uHoy = label(c1, &lv_font_montserrat_12, 0xdddddd, "");
  uSem = label(c1, &lv_font_montserrat_12, 0xdddddd, "");

  lv_obj_t *c2 = card(uPnl, 220);
  uApiTitle = label(c2, &lv_font_montserrat_12, 0x555555, "Cerebro Deskpet");
  uReq = label(c2, &lv_font_montserrat_12, 0x888888, "Pedidos por minuto"); uReqBar = thinBar(c2, 198, 0xF5C418);
  uTok = label(c2, &lv_font_montserrat_12, 0x888888, "Tokens por minuto"); uTokBar = thinBar(c2, 198, 0xdddddd);
  uApiHoy = label(c2, &lv_font_montserrat_12, 0xdddddd, "");

  lv_obj_t *c3 = card(uPnl, 220);
  label(c3, &lv_font_montserrat_12, 0x555555, "Grok");
  uGrok = label(c3, &lv_font_montserrat_14, 0xdddddd, "-"); lv_label_set_long_mode(uGrok, LV_LABEL_LONG_WRAP); lv_obj_set_width(uGrok, 200);

  lv_obj_t *nt = label(uPnl, &lv_font_montserrat_12, 0x444444, "Los limites de los planes claude.ai y SuperGrok no se publican por API.");
  lv_obj_set_width(nt, 220); lv_label_set_long_mode(nt, LV_LABEL_LONG_WRAP);
  lv_obj_add_flag(uPnl, LV_OBJ_FLAG_HIDDEN);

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

String human(long n) {
  if (n >= 1000000) return String(n / 1e6, 2) + "M";
  if (n >= 1000) return String(n / 1e3, 1) + "k";
  return String(n);
}
static void animUY(void *obj, int32_t v) { lv_obj_set_y((lv_obj_t *)obj, v); }
static void animUDone(lv_anim_t *a) { if (!usageOpen) lv_obj_add_flag(uPnl, LV_OBJ_FLAG_HIDDEN); }
void setUsage(bool open) {
  if (open == usageOpen) return;
  usageOpen = open;
  if (open) { usageWanted = true; lv_obj_clear_flag(uPnl, LV_OBJ_FLAG_HIDDEN); lv_obj_scroll_to_y(uPnl, 0, LV_ANIM_OFF); }
  lv_anim_t a; lv_anim_init(&a);
  lv_anim_set_var(&a, uPnl); lv_anim_set_exec_cb(&a, animUY);
  lv_anim_set_values(&a, lv_obj_get_y(uPnl), open ? 0 : SH);
  lv_anim_set_time(&a, 280); lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_ready_cb(&a, animUDone);
  lv_anim_start(&a);
  lastInteraction = millis();
}
void updateUsage() {
  if (!usageNew) return;
  usageNew = false;
  JsonDocument d;
  if (deserializeJson(d, usageJson)) return;
  JsonObject cc = d["claude_code"];
  lv_label_set_text(uBlock, human(cc["bloque_tokens"] | 0L).c_str());
  String sub = String("tokens en el bloque de 5 h");
  if (!cc["bloque_reinicia"].isNull()) sub += String(" - reinicia ") + (const char *)cc["bloque_reinicia"];
  else sub = "sin bloque activo de 5 h";
  lv_label_set_text(uBlockSub, sub.c_str());
  lv_label_set_text(uHoy, (String("Hoy  ") + human(cc["hoy_tokens"] | 0L) + "  -  " + String((int)(cc["hoy_mensajes"] | 0)) + " msj").c_str());
  lv_label_set_text(uSem, (String("7 dias  ") + human(cc["semana_tokens"] | 0L) + "  -  " + String((int)(cc["semana_mensajes"] | 0)) + " msj").c_str());
  JsonObject br = d["cerebro"];
  lv_label_set_text(uApiTitle, (String("Cerebro Deskpet - ") + (const char *)(br["modelo"] | "-")).c_str());
  long lr = String((const char *)(br["limit-requests"] | "0")).toInt(), rr = String((const char *)(br["remaining-requests"] | "0")).toInt();
  long lt = String((const char *)(br["limit-tokens"] | "0")).toInt(), rt = String((const char *)(br["remaining-tokens"] | "0")).toInt();
  if (lr > 0) { lv_label_set_text(uReq, (String("Pedidos/min  ") + human(rr) + " / " + human(lr)).c_str()); lv_bar_set_value(uReqBar, (int)(100 * rr / lr), LV_ANIM_ON); }
  else lv_label_set_text(uReq, "Pedidos/min  (se ve tras la primera consulta)");
  if (lt > 0) { lv_label_set_text(uTok, (String("Tokens/min  ") + human(rt) + " / " + human(lt)).c_str()); lv_bar_set_value(uTokBar, (int)(100 * rt / lt), LV_ANIM_ON); }
  else lv_label_set_text(uTok, "Tokens/min  -");
  lv_label_set_text(uApiHoy, (String("Hoy  ") + human(br["tokens_hoy"] | 0L) + " tok  -  " + String((int)(br["pedidos_hoy"] | 0)) + " pedidos").c_str());
  lv_label_set_text(uGrok, fold(String((const char *)(d["grok"]["estado"] | "-"))).c_str());
}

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
  } else { lv_label_set_text(pWifi, portalOn ? "Config" : "Sin red"); lv_label_set_text(pWifiSub, portalOn ? "Deskpet-Setup" : "buscando"); }
  lv_label_set_text(pBrain, bridgeOk ? fold(brainModel).c_str() : "Desconectado");
  lv_label_set_text(pBrainSub, bridgeOk ? fold(brainInfo).c_str() : "prende el bridge");
  lv_obj_set_style_text_color(pBrain, LVC(bridgeOk ? 0xF5C418 : 0x888888), 0);
  if (batteryPct >= 0) { snprintf(b, sizeof b, "%d%%", batteryPct); lv_label_set_text(pBatt, b); lv_bar_set_value(pBattBar, batteryPct, LV_ANIM_OFF); }
  lv_label_set_text(pBattSub, charging ? "Cargando" : "En uso");
  lv_label_set_text(pBt, bleOn ? "Activo" : "Apagado"); lv_obj_set_style_text_color(pBt, LVC(bleOn ? 0xF5C418 : 0xdddddd), 0);
  lv_label_set_text(pBtSub, bleOn ? "visible: Deskpet" : "el agente lo activa");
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
const char *PORTAL_HTML = R"HTML(<!doctype html><meta name=viewport content="width=device-width,initial-scale=1"><style>body{font-family:ui-monospace,Menlo,monospace;background:#080808;color:#888;padding:24px;max-width:420px;margin:auto}h2{color:#ddd;font-weight:600}h2 b{color:#F5C418}input,button{width:100%;padding:13px;margin:6px 0;border-radius:8px;border:1px solid #1a1a1a;background:#0c0c0c;color:#ddd;font:16px ui-monospace,monospace}button{background:#F5C418;color:#080808;font-weight:700;border:0}</style><h2><b>&#10022;</b> deskpet wifi</h2><form method=post action=/save><input name=s placeholder="red (2.4 GHz)"><input name=p type=password placeholder="clave"><button>guardar</button></form>)HTML";
void startPortal() {
  if (portalOn) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("Deskpet-Setup", "deskpet1234");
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
    if (secureClient) { secureClient->stop(); delete secureClient; }
    secureClient = new WiFiClientSecure();
    secureClient->setCACert(DESKPET_CA_ROOTS);
    secureClient->setHandshakeTimeout(10);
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
  HTTPClient http;
  if (!beginBridge(http, path, timeoutMs)) { bridgeOk = false; return false; }
  if (ctype) http.addHeader("Content-Type", ctype);
  if (stateHdr.length()) http.addHeader("X-Deskpet-State", stateHdr);
  int code = !strcmp(method, "POST") ? http.POST((uint8_t *)body, len) : http.GET();
  bool ok = false;
  if (code == 200) ok = !deserializeJson(out, http.getString());
  else { Serial.printf("Bridge %s %s -> %d\n", method, path.c_str(), code); if (code < 0) discHost = ""; }
  http.end();
  bridgeOk = (code == 200);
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
  HTTPClient http;
  if (!beginBridge(http, path, 15000)) return;
  if (http.GET() == 200) { speakingNow = true; audioSetRate(rate); audioPlayStream(http.getStreamPtr(), http.getSize()); audioSetRate(16000); speakingNow = false; }
  http.end();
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

// escucha: termina al soltar (push-to-talk) o, si fue un toque, al detectar silencio
volatile bool tapMode = false; uint32_t listenStart = 0, lastLoud = 0; bool heardVoice = false;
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
  bool mdnsUp = false;
  for (;;) {
    if (portalOn || apiOn) portal.handleClient();
    if (listenWanted) {
      listenWanted = false;
      size_t n = 0;
      listenStart = lastLoud = millis(); heardVoice = false;
      if (audioReady() && recBuf) { listening = true; n = audioRecord(recBuf, REC_MAX, keepListening); listening = false; }
      listenHeld = false;
      if (!audioReady()) fail("No tengo microfono andando.");
      else if (n < 16000 / 3 || (tapMode && !heardVoice)) { /* nada */ }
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
      if (millis() - lastTry > (portalOn ? 30000UL : 6000UL) && !listenHeld) {
        lastTry = millis();
        if (netCount > 0) wifiMulti.run(9000);
      }
      if (!portalOn && (netCount == 0 || millis() - offlineSince > 90000UL)) startPortal();
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (!wifiOk) {
      wifiOk = true;
      Serial.printf("WiFi OK: %s  IP %s\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
      stopPortal();
      configTzTime("<-03>3", "pool.ntp.org", "time.google.com");
      mdnsUp = MDNS.begin("deskpet-pet");
      lastInfo = 0;
      if (!apiOn) { const char *hk[] = {"X-Deskpet-Token"}; portal.collectHeaders(hk, 1); portal.on("/cmd", HTTP_POST, apiRoute); portal.begin(); apiOn = true; }
    }
    offlineSince = millis();
    if (!timeOk) { struct tm t; if (getLocalTime(&t, 0) && t.tm_year > 120) timeOk = true; }
    if (reqPending) {
      String body; portENTER_CRITICAL(&mux); body = reqBody; reqPending = false; portEXIT_CRITICAL(&mux);
      thinkingNow = true;
      JsonDocument d;
      if (bridgeCall("POST", "/brain", (const uint8_t *)body.c_str(), body.length(), "application/json", "", d, 90000)) deliver(d);
      else fail("No pude hablar con mi cerebro.");
      thinkingNow = false;
      lastPoll = millis();
    } else if (usageWanted) {
      usageWanted = false;
      HTTPClient http;
      if (beginBridge(http, "/usage", 20000) && http.GET() == 200) { usageJson = http.getString(); usageNew = true; }
      http.end();
    } else if (modelChange) {
      modelChange = false;
      JsonDocument q; q["modelo"] = modelWanted; String body; serializeJson(q, body);
      JsonDocument d;
      if (bridgeCall("POST", "/config", (const uint8_t *)body.c_str(), body.length(), "application/json", "", d, 8000)) brainModel = d["modelo"] | brainModel;
      lastInfo = millis();
    } else if ((lastInfo == 0 || millis() - lastInfo > 60000) && !listenHeld) {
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
    } else if (millis() - lastPoll > 15000 && !listenHeld) {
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
void wake() { if (pet.asleep) { pet.asleep = false; react(E_SURPRISED, 1200); applyBrightness(); } wakeUntil = millis() + 90000; lastInteraction = millis(); }
static void animIX(void *obj, int32_t v) { lv_obj_set_x((lv_obj_t *)obj, v); }
static void animIDone(lv_anim_t *a) { if (!infoOpen) lv_obj_add_flag(iPnl, LV_OBJ_FLAG_HIDDEN); }
int infoShown = -1;
void rebuildInfo() {
  InfoView snap[6]; int n;
  portENTER_CRITICAL(&mux); n = infoN; for (int i = 0; i < n && i < 6; i++) snap[i] = infoQ[i]; portEXIT_CRITICAL(&mux);
  infoShown = n;
  lv_obj_clean(iList);
  lv_label_set_text(iCount, n ? (String(n) + (n == 1 ? " aviso" : " avisos")).c_str() : "");
  if (!n) { label(iList, &lv_font_montserrat_14, 0x666666, "Sin avisos por ahora."); return; }
  for (int i = n - 1; i >= 0; i--) {  // el más nuevo arriba
    const InfoView &v = snap[i];
    String k = v.kind;
    uint32_t col = k == "mail" ? 0xF5C418 : k == "granola" ? 0x7fd18b : k == "cursor" ? 0x78a6ff : 0x9a9a9a;
    const char *nm = k == "mail" ? "Mail" : k == "granola" ? "Granola" : k == "cursor" ? "Cursor" : "Nota";
    lv_obj_t *c = card(iList, 220);
    lv_obj_t *top = lv_obj_create(c);
    lv_obj_set_size(top, 200, 16); lv_obj_set_style_bg_opa(top, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(top, 0, 0);
    lv_obj_set_style_pad_all(top, 0, 0); lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *dot = lv_obj_create(top); lv_obj_set_size(dot, 8, 8); lv_obj_set_style_radius(dot, 4, 0);
    lv_obj_set_style_bg_color(dot, LVC(col), 0); lv_obj_set_style_border_width(dot, 0, 0); lv_obj_align(dot, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *kl = label(top, &lv_font_montserrat_12, 0x888888, nm); lv_obj_align(kl, LV_ALIGN_LEFT_MID, 14, 0);
    if (v.count > 0) { lv_obj_t *cl = label(top, &lv_font_montserrat_12, col, String(v.count).c_str()); lv_obj_align(cl, LV_ALIGN_RIGHT_MID, 0, 0); }
    lv_obj_t *tl = label(c, &lv_font_montserrat_14, 0xdddddd, fold(String(v.title)).c_str());
    lv_obj_set_width(tl, 200); lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP);
  }
}
void setInfo(bool open) {
  if (open == infoOpen) return;
  infoOpen = open;
  if (uiMode == UI_MESH && iPnl) {
    if (open) { rebuildInfo(); lv_obj_clear_flag(iPnl, LV_OBJ_FLAG_HIDDEN); lv_obj_scroll_to_y(iPnl, 0, LV_ANIM_OFF); }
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
    if (usageOpen) setUsage(false);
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
    if (panelOpen || usageOpen || infoOpen) return;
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
    if (panelOpen) {
      if (tSamples >= 3 && dy < -60 && ty0 > 120 && abs(dy) > 2 * abs(tx - tx0)) setPanel(false);  // deslizar hacia arriba desde abajo: cerrar
      return;
    }
    if (usageOpen) {
      if (tSamples >= 3 && dy > 60 && ty0 < 120 && abs(dy) > 2 * abs(tx - tx0)) setUsage(false);  // deslizar hacia abajo: cerrar
      return;
    }
    if (infoOpen) {
      if (dx < -60 && abs(dx) > 2 * abs(dy)) setInfo(false);
      else if (abs(dx) <= 40 && abs(dy) <= 40) setInfo(false);
      return;
    }
    if (longFired) { stopListen(); return; }
    if (ty0 < 90 && dy > 60 && abs(dy) > 2 * abs(dx) && dur < 900) { setPanel(true); return; }  // deslizar desde arriba: panel
    if (ty0 > 150 && dy < -60 && abs(dy) > 2 * abs(dx) && dur < 900) { setUsage(true); return; }  // deslizar desde abajo: uso de IA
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
  if (!imuOk || millis() - last < 10) return;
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
  if (!pet.asleep && now > wakeUntil && now - lastInteraction > (night ? 120000UL : 300000UL) && !speakingNow && !thinkingNow) pet.asleep = true;
  if (wasAsleep != pet.asleep) applyBrightness();
  baseExpr = pet.asleep ? E_SLEEP : E_IDLE;
  uint32_t mv = analogReadMilliVolts(BAT_ADC) * 3;
  charging = digitalRead(CHG_PIN) == LOW;
  batteryPct = mv > 2500 ? constrain(map(mv, 3400, 4150, 0, 100), 0, 100) : -1;
  char b[16];
  if (timeOk && getLocalTime(&t, 0)) { snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min); lv_label_set_text(lblTime, b); }
  if (batteryPct >= 0) { snprintf(b, sizeof b, "%s%d%%", charging ? LV_SYMBOL_CHARGE " " : "", batteryPct); lv_label_set_text(lblBatt, b); }
  if (panelOpen) updatePanel();
  static uint32_t lastU = 0; if (usageOpen && now - lastU > 30000) { lastU = now; usageWanted = true; }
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
  if (!panelOpen && !usageOpen && uiMode == UI_BOLSILLO) {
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
  } else if (!panelOpen && !usageOpen && !infoOpen) { drawSilhouette(e, now); drawOverlays(now); lv_obj_invalidate(faceCanvas); }
  if (infoOpen && uiMode == UI_MESH && infoN != infoShown) rebuildInfo();
  updateUsage();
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
  NimBLEDevice::init("Deskpet");
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->setScanResponse(true);
  adv->start();
  bleOn = true;
}
void bleStop() { if (!bleOn) return; NimBLEDevice::getAdvertising()->stop(); NimBLEDevice::deinit(true); bleOn = false; }

String fmt(const char *f, ...) {
  char b[600]; va_list ap; va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap); return String(b);
}

const char *HELP =
  "modo mouse|normal | mouse [sens <n>|invx|invy] | status | info | wifi | scan | wifilist | ble on|off | blescan [seg] | sensores | imu | bateria | temp | memoria |"
  " vol <0-100> | volup | voldown | brillo <0-100> | mic on|off | ui mesh|bolsillo | info abrir|cerrar | expr <idle|happy|curious|thinking|sleepy|sleep|sad|angry|surprised|love|dizzy> |"
  " say <texto> | panel abrir|cerrar | beep [hz] [ms] | uso abrir|cerrar | modelo [nombre] | dormir | despertar | suspender | fps | reiniciar";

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
    if (arg == "on") { bleStart(); return "Bluetooth activado (visible como Deskpet)"; }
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
    if (arg == "mesh" || arg == "bolsillo") { uiMode = arg == "mesh" ? UI_MESH : UI_BOLSILLO; prefs.putString("ui", arg); applyUiChrome(); return String("OK ui ") + arg; }
    return uiMode == UI_MESH ? String("ui mesh") : String("ui bolsillo");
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
  if (w == "uso") { setUsage(arg != "cerrar"); return usageOpen ? "uso abierto" : "uso cerrado"; }
  if (w == "scroll") { lv_obj_scroll_to_y(pnl, arg.toInt(), LV_ANIM_OFF); return "OK"; }
  if (w == "suspender") { suspendWanted = true; return "suspendiendo (se reactiva con el boton del medio)"; }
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
    if (ch != '\n') { if (serialLine.length() < 300) serialLine += ch; continue; }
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
void setup() {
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
    String uiPref = prefs.getString("ui", "mesh");
    uiMode = uiPref == "mesh" ? UI_MESH : UI_BOLSILLO;
  }
  applyUiChrome();
  applyBrightness();

  Wire.begin(I2C_SDA, I2C_SCL, 400000);
  tpInit(); imuInit();
  bool aok = audioInit();
  if (aok) audioSetVolume(volume);
  recBuf = (int16_t *)ps_malloc(REC_MAX * 2);
  Serial.printf("Touch %s, IMU %s, Audio %s, PSRAM %s\n", touchOk ? "OK" : "FAIL", imuOk ? "OK" : "FAIL", aok ? "OK" : "FAIL", recBuf ? "OK" : "FAIL");

  cfgBridge = prefs.getString("bridge", ""); cfgToken = prefs.getString("token", "");
  WiFi.mode(WIFI_STA); WiFi.setHostname("deskpet-pet");
  loadNets();
  xTaskCreatePinnedToCore(netTask, "net", 16384, nullptr, 1, nullptr, 0);
  lastInteraction = millis(); wakeUntil = millis() + 60000;
  react(E_SLEEP, 1200);
  if (aok) { audioBeep(660, 90, 0.12f); audioBeep(990, 120, 0.12f); }
}

void loop() {
  static uint32_t bootAt = millis(); static uint8_t stage = 0;
  if (stage == 0 && millis() - bootAt > 1200) { stage = 1; react(E_HAPPY, 1800); }
  if (suspendWanted) enterSuspend();
  handleSerial();
  handleApi();
  handleTouch();
  handleButtons();
  handleImu();
  hidTick();
  if (mouseMode) mouseUi(); else petTick();
  consumeBrain();
  static uint32_t lastFrame = 0;
  uint32_t now = millis();
  if (now - lastFrame >= 33) { lastFrame = now; renderFrame(); }
  uint32_t t1 = micros(); lv_timer_handler(); uint32_t dl = micros() - t1; if (dl > 2000) tLvgl = dl;
  delay(1);
}
