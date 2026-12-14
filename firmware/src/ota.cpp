#include "ota.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>
#include <mbedtls/sha256.h>
#include "ota_roots.h"

#define OTA_REPO "jeremiasdavison/tamagotchi"
#define OTA_DEFAULT_MANIFEST "https://github.com/" OTA_REPO "/releases/latest/download/firmware.json"
#define OTA_TRIAL_MS 90000UL      // si no pasa la prueba en este tiempo, vuelve a la versión anterior
#define OTA_STABLE_MS 8000UL      // WiFi + pantalla + cerebro tienen que sostenerse este tiempo
#define OTA_WDT_S 20              // el loop principal tiene que respirar al menos cada 20 s durante la prueba
#define OTA_OFFER_MAX_AGE 900000UL

void (*otaNotify)(const char *) = nullptr;
volatile bool otaBusy = false;

// el bootloader marca la imagen nueva como "a prueba"; el core la validaría solo al arrancar: lo impedimos
extern "C" bool verifyRollbackLater() { return true; }

static Preferences op;
static String fwVer;
static bool trial = false, installing = false;
static uint32_t trialAt = 0, okSince = 0;
static String lastResult;

static bool oValid = false;
static String oVersion, oSha, oUrl, oNotes, oCommit;
static int oBuild = 0;
static uint32_t oSize = 0, oAt = 0;

static void say(const String &m) {
  Serial.println("[ota] " + m);
  if (otaNotify) otaNotify(m.c_str());
}

String otaVersion() { return fwVer + " b" + String(FW_BUILD) + " " + FW_COMMIT; }
bool otaInTrial() { return trial; }

static String shortSha(const String &s) { return s.substring(0, 8); }

void otaBegin(const char *fwVersion) {
  fwVer = fwVersion;
  op.begin("ota", false);
  const esp_partition_t *run = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  bool pending = esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
  int expBuild = op.getInt("exp_build", 0);
  String expVer = op.getString("exp_ver", "");
  if (pending) {
    trial = true; trialAt = millis();
    // el loop principal queda bajo vigilancia: si se cuelga, el watchdog reinicia y el bootloader vuelve atrás
    esp_task_wdt_init(OTA_WDT_S, true);
    esp_task_wdt_add(NULL);
    Serial.printf("[ota] periodo de prueba: %s (%lu s para pasarlo)\n", otaVersion().c_str(), OTA_TRIAL_MS / 1000);
  } else if (expVer.length()) {
    // veníamos de instalar algo y no estamos en prueba: o ya está validada, o el bootloader volvió atrás
    if (FW_BUILD != expBuild || String(FW_COMMIT) != op.getString("exp_commit", "")) {
      lastResult = "la version " + expVer + " no paso la prueba de arranque y volvi a la anterior (" + otaVersion() + ")";
      op.putString("bad_sha", op.getString("exp_sha", ""));
      op.putString("last", lastResult);
    }
    op.remove("exp_build"); op.remove("exp_ver"); op.remove("exp_commit"); op.remove("exp_sha");
  }
  if (!lastResult.length()) lastResult = op.getString("last", "");
#ifdef OTA_TEST_HANG
  // SOLO PARA PROBAR LA VUELTA ATRÁS: simula una versión que se cuelga al arrancar
  Serial.println("[ota] OTA_TEST_HANG: me cuelgo a proposito");
  for (;;) { delay(1000); }
#endif
}

static void validate() {
  esp_ota_mark_app_valid_cancel_rollback();
  trial = false;
  esp_task_wdt_delete(NULL);
  lastResult = "actualizada y validada: " + otaVersion();
  op.putString("last", lastResult);
  op.remove("exp_build"); op.remove("exp_ver"); op.remove("exp_commit"); op.remove("exp_sha");
  say("Actualizacion lista: " + fwVer);
}

void otaLoop(bool wifiOk, bool brainOk, bool screenOk) {
  if (!trial) return;
  esp_task_wdt_reset();
  if (wifiOk && brainOk && screenOk) {
    if (!okSince) okSince = millis();
    else if (millis() - okSince > OTA_STABLE_MS) { validate(); return; }
  } else okSince = 0;
  if (millis() - trialAt > OTA_TRIAL_MS) {
    Serial.printf("[ota] prueba fallida (wifi %d, cerebro %d, pantalla %d): vuelvo a la version anterior\n", wifiOk, brainOk, screenOk);
    delay(100);
    esp_ota_mark_app_invalid_rollback_and_reboot();
  }
}

// ------------------------------------------------------------------ red
static bool openUrl(HTTPClient &http, WiFiClient *&cli, const String &url) {
  if (url.startsWith("https://")) {
    WiFiClientSecure *s = new WiFiClientSecure();
    s->setCACert(OTA_CA_ROOTS);
    s->setHandshakeTimeout(15);
    cli = s;
  } else cli = new WiFiClient();   // http:// solo se puede configurar por USB (pruebas locales)
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  http.setUserAgent("deskpet-ota");
  http.setConnectTimeout(15000);
  http.setTimeout(20000);
  return http.begin(*cli, url);
}

static String manifestUrl() {
  String u = op.getString("url", "");
  return u.length() ? u : String(OTA_DEFAULT_MANIFEST);
}

static String check(bool force, bool &newer) {
  newer = false;
  if (!WiFi.isConnected()) return "ERR: sin WiFi";
  if (ESP.getMaxAllocHeap() < 55000) return "ERR: poca memoria libre para TLS, reintenta en un momento";
  otaBusy = true; delay(400);
  WiFiClient *cli = nullptr; HTTPClient http;
  String out;
  JsonDocument d;
  if (!openUrl(http, cli, manifestUrl())) out = "ERR: URL invalida";
  else {
    int code = http.GET();
    if (code != 200) out = "ERR: no pude bajar el manifiesto (HTTP " + String(code) + ")";
    else if (deserializeJson(d, http.getString())) out = "ERR: manifiesto ilegible";
  }
  http.end(); delete cli; otaBusy = false;
  if (out.length()) return out;
  if (String((const char *)(d["board"] | "")) != "deskpet") return "ERR: el manifiesto no es de esta placa";
  String sha = d["sha256"] | "";
  String url = d["url"] | "";
  if (sha.length() != 64 || !url.length()) return "ERR: manifiesto incompleto";
  oVersion = d["version"] | "?"; oBuild = d["build"] | 0; oCommit = d["commit"] | ""; oSha = sha; oUrl = url;
  oSize = d["size"] | 0; oNotes = d["notes"] | ""; oAt = millis(); oValid = true;
  newer = force || oBuild > FW_BUILD;
  if (!newer) return "Ya tengo la ultima version (" + otaVersion() + "). Disponible: b" + String(oBuild) + ".";
  if (op.getString("bad_sha", "") == oSha && !force)
    return "La version b" + String(oBuild) + " ya fallo la prueba en esta placa y la descarte. No la ofrezco de nuevo (se puede forzar por USB).";
  return "Hay una actualizacion: version " + oVersion + " (build " + String(oBuild) + ", " + oCommit + ", " + String(oSize / 1024) + " KB). Cambios: " +
         (oNotes.length() ? oNotes : "(sin descripcion)") + ". No instalo nada sin que Jeremias diga que si. Si dice que si: 'actualizar instalar " + shortSha(oSha) +
         "'. Arranca a prueba 90 s y si falla vuelve sola a la version actual.";
}

static void installTask(void *) {
  installing = true; otaBusy = true;
  vTaskDelay(pdMS_TO_TICKS(800));
  String err;
  WiFiClient *cli = nullptr; HTTPClient http;
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha); mbedtls_sha256_starts(&sha, 0);
  bool begun = false;
  do {
    if (ESP.getMaxAllocHeap() < 55000) { err = "poca memoria libre"; break; }
    if (!openUrl(http, cli, oUrl)) { err = "URL invalida"; break; }
    int code = http.GET();
    if (code != 200) { err = "descarga HTTP " + String(code); break; }
    int len = http.getSize();
    if (len <= 0) { err = "tamano desconocido"; break; }
    if (oSize && (uint32_t)len != oSize) { err = "el tamano no coincide con el manifiesto"; break; }
    if (!Update.begin(len)) { err = String("sin lugar en la particion OTA: ") + Update.errorString(); break; }
    begun = true;
    say("Descargando actualizacion " + oVersion + "...");
    WiFiClient *st = http.getStreamPtr();
    uint8_t *buf = (uint8_t *)malloc(4096);
    if (!buf) { err = "sin memoria"; break; }
    int left = len; uint32_t last = millis(), lastPct = 0;
    while (left > 0 && (http.connected() || st->available())) {
      size_t av = st->available();
      if (!av) { if (millis() - last > 20000) { err = "se corto la descarga"; break; } vTaskDelay(pdMS_TO_TICKS(5)); continue; }
      int n = st->readBytes(buf, min(av, (size_t)4096));
      if (n <= 0) continue;
      last = millis();
      mbedtls_sha256_update(&sha, buf, n);
      if (Update.write(buf, n) != (size_t)n) { err = String("error al escribir: ") + Update.errorString(); break; }
      left -= n;
      uint32_t pct = (len - left) * 100UL / len;
      if (pct >= lastPct + 20) { lastPct = pct; Serial.printf("[ota] %lu%%\n", pct); }
    }
    free(buf);
    if (err.length()) break;
    if (left > 0) { err = "descarga incompleta"; break; }
    uint8_t h[32]; mbedtls_sha256_finish(&sha, h);
    char hex[65]; for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", h[i]);
    if (!oSha.equalsIgnoreCase(hex)) { err = "el SHA-256 no coincide, descarto la descarga"; break; }
    // recién ahora se activa la partición: end() verifica la imagen y la deja como próximo arranque
    if (!Update.end(false)) { err = String("imagen invalida: ") + Update.errorString(); break; }
  } while (false);
  mbedtls_sha256_free(&sha);
  http.end(); delete cli;
  if (err.length()) {
    if (begun) Update.abort();
    lastResult = "fallo la actualizacion: " + err + " (sigo con " + otaVersion() + ")";
    op.putString("last", lastResult);
    say("No pude actualizar: " + err);
    otaBusy = false; installing = false;
    vTaskDelete(NULL);
  }
  op.putInt("exp_build", oBuild); op.putString("exp_ver", oVersion); op.putString("exp_commit", oCommit); op.putString("exp_sha", oSha);
  lastResult = "instalada " + oVersion + " b" + String(oBuild) + ", reiniciando a prueba";
  op.putString("last", lastResult);
  say("Instalada. Reinicio a prueba...");
  vTaskDelay(pdMS_TO_TICKS(1500));
  ESP.restart();
  vTaskDelete(NULL);
}

String otaCommand(String arg, bool remote) {
  arg.trim();
  String sub = arg, rest = "";
  int sp = arg.indexOf(' ');
  if (sp > 0) { sub = arg.substring(0, sp); rest = arg.substring(sp + 1); rest.trim(); }
  sub.toLowerCase();
  if (installing) return "Estoy descargando una actualizacion, esperá.";

  if (sub == "estado" || sub == "status") {
    const esp_partition_t *run = esp_ota_get_running_partition(), *nxt = esp_ota_get_next_update_partition(NULL);
    return "version " + otaVersion() + " | particion " + String(run ? run->label : "?") + " (libre para OTA: " + String(nxt ? nxt->label : "?") + ") | " +
           (trial ? "A PRUEBA: " + String((OTA_TRIAL_MS - (millis() - trialAt)) / 1000) + " s para pasarla" : String("validada")) +
           " | ultimo: " + (lastResult.length() ? lastResult : String("-")) + " | manifiesto " + manifestUrl();
  }
  if (sub == "url") {
    if (remote) return "ERR: ese comando solo se puede usar por USB";
    op.putString("url", rest); return "OK url " + (rest.length() ? rest : String("(por defecto)"));
  }
  if (sub == "revertir") {
    const esp_partition_t *prev = esp_ota_get_next_update_partition(NULL);
    esp_app_desc_t desc;
    if (!prev || esp_ota_get_partition_description(prev, &desc) != ESP_OK) return "ERR: no hay una version anterior valida";
    Serial.println("[ota] vuelvo a la version anterior"); delay(200);
    if (esp_ota_set_boot_partition(prev) != ESP_OK) return "ERR: no pude cambiar de particion";
    ESP.restart();
  }
  if (sub == "" || sub == "buscar" || sub == "check") {
    bool n; return check(false, n);
  }
  if (sub == "instalar") {
    bool force = false;
    if (rest.startsWith("forzar")) { if (remote) return "ERR: forzar solo se puede usar por USB"; force = true; rest = rest.substring(6); rest.trim(); }
    if (trial) return "ERR: todavia estoy en periodo de prueba, espera a que se valide";
    if (!oValid || millis() - oAt > OTA_OFFER_MAX_AGE) return "ERR: primero hay que buscar y anunciar la actualizacion con 'actualizar' (la oferta vence a los 15 min)";
    if (remote && !rest.equalsIgnoreCase(shortSha(oSha))) return "ERR: falta confirmar. Anuncia la version y los cambios a Jeremias, espera su si, y recien ahi 'actualizar instalar " + shortSha(oSha) + "'";
    if (op.getString("bad_sha", "") == oSha && !force) return "ERR: esa version ya fallo la prueba en esta placa";
    xTaskCreate(installTask, "ota", 10240, nullptr, 1, nullptr);
    return "Descargando " + oVersion + " (build " + String(oBuild) + "). Si todo sale bien, la placa se reinicia sola en un minuto y arranca a prueba 90 s; si falla, vuelve a la version anterior sin intervencion.";
  }
  return "Uso: actualizar [buscar] | actualizar instalar <codigo> | actualizar estado | actualizar revertir";
}
