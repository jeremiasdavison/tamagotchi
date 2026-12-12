#include "bolsillo.h"
#include <string.h>

static const int SW = 240, SH = 240;

static inline uint16_t rgb565(int r, int g, int b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static const uint16_t PAPER = rgb565(244, 241, 232);
static const uint16_t INK = rgb565(12, 12, 12);
static const uint16_t ORANGE = rgb565(255, 106, 0);
static const uint16_t HOLE = rgb565(20, 16, 12);

struct Gly { char ch; uint8_t w; uint8_t row[7]; };

// Misma fuente 5x7 que host/deskpet_sim/designs.py. Bit alto = pixel izquierdo.
static const Gly FONT[] = {
  {' ', 3, {0, 0, 0, 0, 0, 0, 0}},
  {'0', 5, {0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e}},
  {'1', 5, {0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e}},
  {'2', 5, {0x0e, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1f}},
  {'3', 5, {0x1e, 0x01, 0x01, 0x0e, 0x01, 0x01, 0x1e}},
  {'4', 5, {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02}},
  {'5', 5, {0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e}},
  {'6', 5, {0x0e, 0x10, 0x10, 0x1e, 0x11, 0x11, 0x0e}},
  {'7', 5, {0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
  {'8', 5, {0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e}},
  {'9', 5, {0x0e, 0x11, 0x11, 0x0f, 0x01, 0x01, 0x0e}},
  {'A', 5, {0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}},
  {'B', 5, {0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e}},
  {'C', 5, {0x0f, 0x10, 0x10, 0x10, 0x10, 0x10, 0x0f}},
  {'D', 5, {0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e}},
  {'E', 5, {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f}},
  {'F', 5, {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10}},
  {'G', 5, {0x0f, 0x10, 0x10, 0x17, 0x11, 0x11, 0x0f}},
  {'H', 5, {0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}},
  {'I', 3, {0x07, 0x02, 0x02, 0x02, 0x02, 0x02, 0x07}},
  {'J', 5, {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0c}},
  {'L', 5, {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f}},
  {'M', 5, {0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11}},
  {'N', 5, {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
  {'O', 5, {0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e}},
  {'P', 5, {0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10}},
  {'Q', 5, {0x0e, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0d}},
  {'R', 5, {0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11}},
  {'S', 5, {0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e}},
  {'T', 5, {0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
  {'U', 5, {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e}},
  {'V', 5, {0x11, 0x11, 0x11, 0x11, 0x0a, 0x0a, 0x04}},
  {':', 1, {0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00}},
  {'-', 5, {0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00}},
  {'.', 2, {0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x03}},
};

static Gly findGly(char ch) {
  if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
  for (const Gly &g : FONT) if (g.ch == ch) return g;
  return FONT[0];
}

static void fbRect(uint16_t *fb, int x, int y, int w, int h, uint16_t c) {
  if (w <= 0 || h <= 0) return;
  int x0 = x < 0 ? 0 : x;
  int y0 = y < 0 ? 0 : y;
  int x1 = x + w > SW ? SW : x + w;
  int y1 = y + h > SH ? SH : y + h;
  for (int yy = y0; yy < y1; yy++) {
    uint16_t *row = fb + yy * SW + x0;
    for (int xx = x0; xx < x1; xx++) *row++ = c;
  }
}

static void fbCircle(uint16_t *fb, int cx, int cy, int r, uint16_t c) {
  int r2 = r * r;
  for (int y = cy - r; y <= cy + r; y++) {
    if (y < 0 || y >= SH) continue;
    int dy = y - cy;
    int dx = 0;
    while ((dx + 1) * (dx + 1) + dy * dy <= r2) dx++;
    int x0 = cx - dx; if (x0 < 0) x0 = 0;
    int x1 = cx + dx; if (x1 >= SW) x1 = SW - 1;
    uint16_t *row = fb + y * SW;
    for (int x = x0; x <= x1; x++) row[x] = c;
  }
}

static int textWidth(const char *s, int scale) {
  int w = 0;
  for (const char *p = s; *p; p++) w += (findGly(*p).w + 1) * scale;
  return w > scale ? w - scale : 0;
}

static void text(uint16_t *fb, int x, int y, const char *s, uint16_t c, int scale) {
  int cursor = x;
  for (const char *p = s; *p; p++) {
    Gly g = findGly(*p);
    for (int row = 0; row < 7; row++) {
      for (int col = 0; col < g.w; col++) {
        if (g.row[row] & (1 << (g.w - 1 - col)))
          fbRect(fb, cursor + col * scale, y + row * scale, scale, scale, c);
      }
    }
    cursor += (g.w + 1) * scale;
  }
}

static void brackets(uint16_t *fb, uint16_t c) {
  const int inset = 6, arm = 14, t = 3;
  fbRect(fb, inset, inset, arm, t, c);
  fbRect(fb, inset, inset, t, arm, c);
  fbRect(fb, SW - inset - arm, inset, arm, t, c);
  fbRect(fb, SW - inset - t, inset, t, arm, c);
  fbRect(fb, inset, SH - inset - t, arm, t, c);
  fbRect(fb, inset, SH - inset - arm, t, arm, c);
  fbRect(fb, SW - inset - arm, SH - inset - t, arm, t, c);
  fbRect(fb, SW - inset - t, SH - inset - arm, t, arm, c);
}

static void paintFace(uint16_t *fb, const BolsilloIn &in) {
  fbRect(fb, 0, 0, SW, SH, PAPER);
  char clk[6];
  clk[0] = '0' + (in.hour / 10) % 10;
  clk[1] = '0' + in.hour % 10;
  clk[2] = ':';
  clk[3] = '0' + (in.minute / 10) % 10;
  clk[4] = '0' + in.minute % 10;
  clk[5] = 0;
  text(fb, 8, 8, clk, INK, 2);

  int bx = SW - 28;
  int batt = in.battery < 0 ? 0 : (in.battery > 100 ? 100 : in.battery);
  fbRect(fb, bx, 10, 16, 8, INK);
  fbRect(fb, bx + 1, 11, 14, 6, PAPER);
  fbRect(fb, bx + 16, 12, 2, 4, INK);
  int filled = (12 * batt + 50) / 100; if (filled < 1) filled = 1;
  fbRect(fb, bx + 2, 12, filled, 4, INK);
  fbRect(fb, bx - 10, 11, 6, 6, in.bridge ? ORANGE : INK);
  if (in.unread) fbRect(fb, 188, 10, 8, 8, ORANGE);

  const int cx = 120, cy = 122, r = 58;
  uint16_t body = in.listening ? ORANGE : INK;
  uint16_t hole = in.listening ? HOLE : PAPER;
  fbCircle(fb, cx, cy, r, body);
  fbCircle(fb, cx, cy, r - 3, hole);

  int eyeY = cy - 8;
  if (in.blink && !in.listening && !in.thinking) {
    fbRect(fb, cx - 28, eyeY, 16, 3, body);
    fbRect(fb, cx + 12, eyeY, 16, 3, body);
  } else if (in.thinking) {
    fbRect(fb, cx - 28, eyeY - 6, 16, 10, body);
    fbRect(fb, cx + 14, eyeY - 2, 14, 10, body);
  } else {
    fbRect(fb, cx - 28, eyeY - 8, 16, 18, body);
    fbRect(fb, cx + 12, eyeY - 8, 16, 18, body);
    if (!in.listening) {
      fbRect(fb, cx - 24, eyeY - 4, 6, 6, hole);
      fbRect(fb, cx + 16, eyeY - 4, 6, 6, hole);
    }
  }
  if (in.listening) fbCircle(fb, cx, cy + 18, 6, body);
  else fbRect(fb, cx - 14, cy + 18, 28, 4, body);

  if (in.thinking) {
    for (int i = 0; i < 3; i++) {
      int s = (i == (in.minute % 3)) ? 5 : 3;
      int dx = (i - 1) * 18;
      fbRect(fb, cx + dx - s / 2, cy + r + 12, s, s, INK);
    }
  }
  if (in.listening) brackets(fb, ORANGE);

  const char *label = in.listening ? "ESCUCHA" : (in.thinking ? "PIENSA" : "EN CALMA");
  int tw = textWidth(label, 2);
  text(fb, (SW - tw) / 2, 206, label, INK, 2);
}

static void paintInfo(uint16_t *fb, const BolsilloIn &in) {
  fbRect(fb, 0, 0, SW, SH, PAPER);
  text(fb, 8, 10, "AVISOS", INK, 2);
  if (in.unread) fbRect(fb, 188, 10, 8, 8, ORANGE);
  if (in.cardN <= 0) {
    int tw = textWidth("NADA NUEVO", 2);
    text(fb, (SW - tw) / 2, 100, "NADA NUEVO", INK, 2);
  } else {
    int y = 40;
    int n = in.cardN > 5 ? 5 : in.cardN;
    for (int i = 0; i < n; i++) {
      const InfoView &c = in.cards[i];
      char line[56];
      if (c.count > 0) {
        line[0] = '0' + (c.count > 9 ? 9 : c.count);
        line[1] = ' ';
        strncpy(line + 2, c.title[0] ? c.title : c.kind, sizeof(line) - 3);
      } else {
        strncpy(line, c.title[0] ? c.title : c.kind, sizeof(line) - 1);
      }
      line[sizeof(line) - 1] = 0;
      // una línea, recortada a lo que entra en 220 px a escala 1 (~26 glifos)
      line[26] = 0;
      text(fb, 10, y, line, INK, 1);
      y += 28;
    }
  }
  int tw = textWidth("TOQUE CIERRA", 1);
  text(fb, (SW - tw) / 2, 220, "TOQUE CIERRA", INK, 1);
}

static bool have = false;
static int pHour, pMin, pBatt;
static bool pBridge, pListen, pThink, pBlink, pInfo, pUnread;
static int pCards;
static uint32_t pHash;

static uint32_t hashCards(const BolsilloIn &in) {
  uint32_t h = (uint32_t)in.cardN;
  for (int i = 0; i < in.cardN; i++) {
    h = h * 33u + (uint32_t)in.cards[i].count;
    for (const char *p = in.cards[i].title; *p; p++) h = h * 33u + (uint8_t)*p;
  }
  return h;
}

void bolsilloReset() { have = false; }

static void add(Dirty &d, int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  if (!d.any) { d.x = x; d.y = y; d.w = w; d.h = h; d.any = true; return; }
  int x2 = d.x + d.w > x + w ? d.x + d.w : x + w;
  int y2 = d.y + d.h > y + h ? d.y + d.h : y + h;
  d.x = d.x < x ? d.x : x;
  d.y = d.y < y ? d.y : y;
  d.w = x2 - d.x;
  d.h = y2 - d.y;
}

Dirty bolsilloPaint(uint16_t *fb, const BolsilloIn &in) {
  Dirty d{0, 0, 0, 0, false, false};
  uint32_t hash = hashCards(in);
  bool structural = !have || in.info != pInfo || in.listening != pListen || in.thinking != pThink || in.cardN != pCards || hash != pHash;
  bool clock = !have || in.hour != pHour || in.minute != pMin;
  bool batt = !have || in.battery != pBatt || in.bridge != pBridge;
  bool eyes = !have || in.blink != pBlink;
  bool badge = !have || in.unread != pUnread;
  if (have && !structural && !clock && !batt && !eyes && !badge) return d;

  if (in.info) paintInfo(fb, in);
  else paintFace(fb, in);

  if (structural || in.info) {
    d.full = true;
    d.any = true;
    d.x = 0; d.y = 0; d.w = SW; d.h = SH;
  } else {
    if (clock) {
      add(d, 4, 6, 90, 22);
      if (in.thinking) add(d, 90, 180, 70, 28);
    }
    if (batt) add(d, 190, 8, 48, 16);
    if (eyes || in.listening || in.thinking) add(d, 70, 96, 100, 120);
    if (badge) add(d, 184, 8, 16, 14);
  }
  have = true;
  pHour = in.hour; pMin = in.minute; pBatt = in.battery;
  pBridge = in.bridge; pListen = in.listening; pThink = in.thinking;
  pBlink = in.blink; pInfo = in.info; pUnread = in.unread;
  pCards = in.cardN; pHash = hash;
  return d;
}
