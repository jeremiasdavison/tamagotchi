#include "audio.h"
#include <driver/i2s.h>
#include <math.h>
#include "es8311.h"
#include "es7210.h"

#define PIN_PA 7
#define PIN_MCLK 8
#define PIN_BCLK 9
#define PIN_WS 10
#define PIN_DIN 11
#define PIN_DOUT 12
#define RATE 16000

volatile float micLevel = 0, spkLevel = 0;
static bool ok = false;
static es8311_handle_t dac = nullptr;
static es7210_dev_handle_t adc = nullptr;

bool audioReady() { return ok; }

bool audioInit() {
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX);
  cfg.sample_rate = RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = 0;
  cfg.dma_buf_count = 8;
  cfg.dma_buf_len = 256;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true;
  cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  if (i2s_driver_install(I2S_NUM_0, &cfg, 0, nullptr) != ESP_OK) return false;
  i2s_pin_config_t pins = {};
  pins.mck_io_num = PIN_MCLK; pins.bck_io_num = PIN_BCLK; pins.ws_io_num = PIN_WS;
  pins.data_out_num = PIN_DOUT; pins.data_in_num = PIN_DIN;
  if (i2s_set_pin(I2S_NUM_0, &pins) != ESP_OK) return false;
  delay(20);  // MCLK corriendo antes de configurar los codecs

  dac = es8311_create(I2C_NUM_0, ES8311_ADDRRES_0);
  es8311_clock_config_t clk = {};
  clk.mclk_inverted = false; clk.sclk_inverted = false; clk.mclk_from_mclk_pin = true;
  clk.mclk_frequency = RATE * 256; clk.sample_frequency = RATE;
  if (!dac || es8311_init(dac, &clk, ES8311_RESOLUTION_16, ES8311_RESOLUTION_16) != ESP_OK) return false;
  es8311_sample_frequency_config(dac, RATE * 256, RATE);
  es8311_voice_volume_set(dac, 75, nullptr);
  es8311_microphone_config(dac, false);

  es7210_i2c_config_t ic = {};
  ic.i2c_addr = 0x40;
  if (es7210_new_codec(&ic, &adc) != ESP_OK) return false;
  es7210_codec_config_t cc = {};
  cc.i2s_format = ES7210_I2S_FMT_I2S; cc.mclk_ratio = 256; cc.sample_rate_hz = RATE;
  cc.bit_width = ES7210_I2S_BITS_16B; cc.mic_bias = ES7210_MIC_BIAS_2V87; cc.mic_gain = ES7210_MIC_GAIN_30DB;
  cc.flags.tdm_enable = false;
  if (es7210_config_codec(adc, &cc) != ESP_OK) return false;
  es7210_config_volume(adc, 40);

  pinMode(PIN_PA, OUTPUT); digitalWrite(PIN_PA, LOW);
  ok = true;
  return true;
}

// el parlante es chico: por encima de ~85 del codec distorsiona, así que 100% del usuario = 85
void audioSetVolume(int vol) { if (dac) es8311_voice_volume_set(dac, vol <= 0 ? 0 : map(constrain(vol, 0, 100), 0, 100, 45, 85), nullptr); }

static int curRate = RATE;
void audioSetRate(int rate) {
  if (!ok || rate == curRate || rate < 8000) return;
  i2s_set_clk(I2S_NUM_0, rate, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_STEREO);
  es8311_sample_frequency_config(dac, rate * 256, rate);
  curRate = rate;
}

volatile size_t audioRecN = 0;
size_t audioRecord(int16_t *buf, size_t maxSamples, bool (*keepGoing)()) {
  if (!ok) return 0;
  static int16_t frame[512];  // 256 cuadros estéreo
  size_t n = 0, br;
  audioRecN = 0;
  i2s_zero_dma_buffer(I2S_NUM_0);
  // descartar lo viejo que quedó en el DMA
  for (int i = 0; i < 4; i++) i2s_read(I2S_NUM_0, frame, sizeof frame, &br, 20);
  while (n < maxSamples && keepGoing()) {
    if (i2s_read(I2S_NUM_0, frame, sizeof frame, &br, 100) != ESP_OK) break;
    size_t frames = br / 4;
    float acc = 0;
    for (size_t i = 0; i < frames && n < maxSamples; i++) {
      int16_t s = frame[i * 2];  // micrófono 1 (canal izquierdo)
      buf[n++] = s; acc += (float)s * s;
    }
    audioRecN = n;
    if (frames) micLevel = min(1.0f, sqrtf(acc / frames) / 4000.0f);
  }
  micLevel = 0;
  return n;
}

void audioPlayStream(WiFiClient *s, int len) {
  if (!ok || !s) return;
  static uint8_t in[1024];
  static int16_t out[1024];
  digitalWrite(PIN_PA, HIGH);
  i2s_zero_dma_buffer(I2S_NUM_0);
  int left = len;
  uint32_t lastData = millis();
  uint8_t carry = 0; bool hasCarry = false;
  while ((len < 0 || left > 0) && (s->connected() || s->available())) {
    int avail = s->available();
    if (avail <= 0) { if (millis() - lastData > 4000) break; delay(2); continue; }
    int want = min((int)sizeof(in) - 1, avail);
    if (len >= 0) want = min(want, left);
    uint8_t *p = in; int got = 0;
    if (hasCarry) { in[0] = carry; p = in + 1; got = 1; hasCarry = false; }
    int r = s->read(p, want);
    if (r <= 0) continue;
    lastData = millis();
    got += r; if (len >= 0) left -= r;
    if (got & 1) { carry = in[got - 1]; hasCarry = true; got--; }
    int samples = got / 2;
    float acc = 0;
    for (int i = 0; i < samples; i++) {
      int16_t v = (int16_t)(in[i * 2] | (in[i * 2 + 1] << 8));
      out[i * 2] = v; out[i * 2 + 1] = v; acc += (float)v * v;
    }
    if (samples) spkLevel = min(1.0f, sqrtf(acc / samples) / 6000.0f);
    size_t bw;
    i2s_write(I2S_NUM_0, out, samples * 4, &bw, portMAX_DELAY);
  }
  delay(120);
  spkLevel = 0;
  digitalWrite(PIN_PA, LOW);
}

void audioBeep(int freq, int ms, float vol) {
  if (!ok) return;
  static int16_t out[512];
  digitalWrite(PIN_PA, HIGH);
  int total = RATE * ms / 1000, done = 0;
  while (done < total) {
    int n = min(256, total - done);
    for (int i = 0; i < n; i++) {
      float env = min(1.0f, min((done + i) / 200.0f, (total - done - i) / 400.0f));
      int16_t v = (int16_t)(sinf(2 * PI * freq * (done + i) / RATE) * 32767 * vol * env);
      out[i * 2] = v; out[i * 2 + 1] = v;
    }
    size_t bw; i2s_write(I2S_NUM_0, out, n * 4, &bw, portMAX_DELAY);
    done += n;
  }
  delay(40);
  digitalWrite(PIN_PA, LOW);
}
