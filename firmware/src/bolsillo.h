#pragma once
#include <stdint.h>
#include <stdbool.h>

struct InfoView {
  char kind[12];
  char title[48];
  int count;
};

struct BolsilloIn {
  int hour, minute, battery;
  bool bridge, listening, thinking, blink, info, unread;
  const InfoView *cards;
  int cardN;
};

struct Dirty {
  int x, y, w, h;
  bool any;
  bool full;
};

void bolsilloReset();
Dirty bolsilloPaint(uint16_t *fb, const BolsilloIn &in);
