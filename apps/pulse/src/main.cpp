#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <kgfx.h>
#include <otaserver.h>

namespace {
constexpr uint32_t kPollIntervalMs = 15 * 1000;
constexpr uint32_t kStaleAfterMs = 75 * 1000;
constexpr uint32_t kAnimationIntervalMs = 120;
constexpr int kScreenWidth = 240;

OTAServer ota;
KGFX ui;
Preferences preferences;
WiFiClientSecure tls;

String serverUrl;
String deviceKey;
String serverCa;
uint32_t lastPollAt = 0;
uint32_t lastSuccessAt = 0;
uint32_t lastAnimationAt = 0;
bool hasState = false;
bool stale = true;
bool otaReady = false;
bool wifiConfigured = false;
bool wifiFailureShown = false;
uint32_t wifiAttemptAt = 0;

struct Metric {
  String label;
  String value;
};

String state = "offline";
String headline = "Waiting for Pulse";
String displayDetail = "Device is not configured";
String templateName = "status";
Metric metrics[4];
uint8_t metricCount = 0;
int progress = -1;
bool celebration = false;

uint16_t colorForState(const String& value) {
  if (value == "thinking") return TFT_CYAN;
  if (value == "building") return TFT_BLUE;
  if (value == "success") return TFT_GREEN;
  if (value == "needs_attention") return TFT_ORANGE;
  if (value == "sleeping") return 0x7B9F;
  if (value == "error") return TFT_RED;
  if (value == "offline") return 0x8410;
  return TFT_WHITE;
}

const char* labelForState(const String& value) {
  if (value == "needs_attention") return "NEEDS ATTENTION";
  return value.c_str();
}

void drawCentered(const String& text, int y, const tftfont_t& font, uint16_t color) {
  ui.tft.TTFdestination(&ui.tft);
  ui.tft.setTTFFont(font);
  ui.tft.setTextColor(color, TFT_BLACK);
  const int width = ui.tft.TTFtextWidth(text.c_str());
  ui.tft.setCursor((kScreenWidth - width) / 2, y);
  ui.tft.print(text);
}

void drawCompanion(uint16_t color) {
  const int cx = 120;
  const int cy = 67 + ((state == "idle" || state == "thinking") ? static_cast<int>(sinf(millis() / 420.0f) * 2) : 0);
  const bool blink = (millis() % 4200) > 3920;
  const uint16_t shell = 0x5B9F;
  const uint16_t panel = 0x18C3;

  // An original desk companion: antenna, side bolts, steel shell, and expressive eyes.
  // It is deliberately not a copy of any game character.
  ui.tft.drawLine(cx, cy - 34, cx, cy - 25, color);
  ui.tft.fillCircle(cx, cy - 37, 3, color);
  ui.tft.fillCircle(cx - 35, cy - 3, 6, shell);
  ui.tft.fillCircle(cx + 35, cy - 3, 6, shell);
  ui.tft.fillRoundRect(cx - 32, cy - 25, 64, 51, 17, shell);
  ui.tft.drawRoundRect(cx - 32, cy - 25, 64, 51, 17, color);
  ui.tft.fillRoundRect(cx - 25, cy - 17, 50, 29, 11, panel);
  ui.tft.drawRoundRect(cx - 25, cy - 17, 50, 29, 11, 0x7BEF);

  if (state == "sleeping") {
    drawCentered("z z", cy - 5, Arial_16, color);
  } else if (state == "success") {
    ui.tft.drawLine(cx - 14, cy - 1, cx - 3, cy + 10, color);
    ui.tft.drawLine(cx - 3, cy + 10, cx + 17, cy - 12, color);
  } else if (state == "needs_attention" || state == "error") {
    ui.tft.fillRect(cx - 2, cy - 12, 4, 16, color);
    ui.tft.fillCircle(cx, cy + 10, 3, color);
  } else {
    const int pupilOffset = state == "thinking" ? static_cast<int>(sinf(millis() / 260.0f) * 3) : 0;
    const int eyeHeight = blink ? 2 : 10;
    ui.tft.fillRoundRect(cx - 17 + pupilOffset, cy - 7, 10, eyeHeight, 4, color);
    ui.tft.fillRoundRect(cx + 7 + pupilOffset, cy - 7, 10, eyeHeight, 4, color);
    if (state == "building") {
      const float phase = (millis() % 1200) / 1200.0f * 6.2831853f;
      ui.tft.fillCircle(cx + static_cast<int>(cosf(phase) * 37), cy + static_cast<int>(sinf(phase) * 26), 3, color);
    }
  }

  ui.tft.fillCircle(cx - 17, cy + 18, 2, color);
  ui.tft.fillCircle(cx, cy + 18, 2, color);
  ui.tft.fillCircle(cx + 17, cy + 18, 2, color);
}

String ellipsize(const String& value, size_t maxLength) {
  if (value.length() <= maxLength) return value;
  return value.substring(0, maxLength - 3) + "...";
}

void drawScreen() {
  const uint16_t accent = stale ? TFT_ORANGE : colorForState(state);
  ui.tft.fillScreen(TFT_BLACK);

  drawCentered("PROJECT PULSE", 10, Arial_11, 0x8410);
  drawCompanion(accent);
  String stateLabel = labelForState(state);
  stateLabel.toUpperCase();
  drawCentered(stateLabel, 108, Arial_11, accent);
  drawCentered(ellipsize(headline, 23), 127, Arial_20_Bold, TFT_WHITE);
  drawCentered(ellipsize(displayDetail, 34), 154, Arial_11, 0xBDF7);

  if (progress >= 0) {
    ui.tft.drawRoundRect(25, 176, 190, 10, 5, 0x4208);
    const int fill = map(constrain(progress, 0, 100), 0, 100, 0, 186);
    if (fill > 0) ui.tft.fillRoundRect(27, 178, fill, 6, 3, accent);
  }

  const int startY = progress >= 0 ? 198 : 181;
  for (uint8_t i = 0; i < metricCount && i < 2; i++) {
    const int y = startY + i * 19;
    ui.tft.setTextColor(0x8410, TFT_BLACK);
    ui.tft.setTTFFont(Arial_11);
    ui.tft.setCursor(20, y);
    ui.tft.print(ellipsize(metrics[i].label, 16));
    const String value = ellipsize(metrics[i].value, 13);
    const int valueWidth = ui.tft.TTFtextWidth(value.c_str());
    ui.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    ui.tft.setCursor(220 - valueWidth, y);
    ui.tft.print(value);
  }

  if (stale) drawCentered("STALE DATA", 226, Arial_11, TFT_ORANGE);
  if (celebration) drawCentered("* * *", 226, Arial_11, TFT_GREEN);
}

bool configured() {
  return serverUrl.length() > 0 && deviceKey.length() > 0 && serverCa.length() > 0;
}

void loadConfig() {
  preferences.begin("app", true);
  serverUrl = preferences.getString("server_url", "");
  deviceKey = preferences.getString("pulse_key", "");
  serverCa = preferences.getString("server_ca", "");
  preferences.end();

  while (serverUrl.endsWith("/")) serverUrl.remove(serverUrl.length() - 1);
}

void beginWiFi() {
  Preferences wifiPreferences;
  if (!wifiPreferences.begin("core", true)) {
    state = "error";
    headline = "Wi-Fi setup needed";
    displayDetail = "NVS is unavailable";
    stale = true;
    drawScreen();
    return;
  }

  const String ssid = wifiPreferences.getString("ssid", "");
  const String password = wifiPreferences.getString("pw", "");
  wifiPreferences.end();

  if (ssid.isEmpty() || password.isEmpty()) {
    state = "error";
    headline = "Wi-Fi setup needed";
    displayDetail = "Missing network config";
    stale = true;
    drawScreen();
    Serial.println("Pulse: Wi-Fi credentials missing from NVS");
    return;
  }

  wifiConfigured = true;
  wifiFailureShown = false;
  wifiAttemptAt = millis();
  state = "thinking";
  headline = "Connecting Wi-Fi";
  displayDetail = ssid;
  stale = true;
  drawScreen();
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), password.c_str());
  Serial.printf("Pulse: joining Wi-Fi (%s)\n", ssid.c_str());
}

void updateWiFi() {
  if (!wifiConfigured) return;

  if (WiFi.status() == WL_CONNECTED) {
    if (!otaReady) {
      ota.run();
      otaReady = true;
      Serial.printf("Pulse: Wi-Fi connected (%s)\n", WiFi.localIP().toString().c_str());
    }
    return;
  }

  constexpr uint32_t kWiFiTimeoutMs = 20 * 1000;
  constexpr uint32_t kWiFiRetryMs = 45 * 1000;
  const uint32_t elapsed = millis() - wifiAttemptAt;
  if (elapsed >= kWiFiTimeoutMs && !wifiFailureShown) {
    state = "needs_attention";
    headline = "Wi-Fi unavailable";
    displayDetail = "Check password or 2.4 GHz";
    stale = true;
    drawScreen();
    wifiFailureShown = true;
    Serial.printf("Pulse: Wi-Fi timeout (%d)\n", static_cast<int>(WiFi.status()));
  }
  if (elapsed >= kWiFiRetryMs) beginWiFi();
}

bool parseState(const String& payload) {
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, payload);
  if (error) {
    Serial.printf("Pulse: JSON error %s\n", error.c_str());
    return false;
  }

  JsonObject display = doc["state"]["display"];
  if (display.isNull()) {
    state = "idle";
    headline = "Clank is idle";
    displayDetail = "Standing by.";
    templateName = "companion";
    metricCount = 0;
    progress = -1;
    celebration = false;
    hasState = false;
    return true;
  }

  state = String(display["state"] | "offline");
  headline = String(display["headline"] | "Pulse");
  displayDetail = String(display["detail"] | "");
  templateName = String(display["template"] | "status");
  progress = display["progress"].is<int>() ? display["progress"].as<int>() : -1;
  celebration = display["celebration"] | false;

  metricCount = 0;
  for (JsonObject metric : display["metrics"].as<JsonArray>()) {
    if (metricCount >= 4) break;
    metrics[metricCount].label = String(metric["label"] | "");
    metrics[metricCount].value = metric["value"].is<const char*>()
      ? String(metric["value"].as<const char*>())
      : String(metric["value"] | 0);
    metricCount++;
  }

  hasState = true;
  return true;
}

bool pollPulse() {
  if (!configured()) {
    state = "offline";
    headline = "Pulse setup needed";
    displayDetail = "Set URL, key, and CA";
    stale = true;
    return false;
  }

  tls.setCACert(serverCa.c_str());
  HTTPClient client;
  const String endpoint = serverUrl + "/pulse/device/state";
  if (!client.begin(tls, endpoint)) {
    Serial.println("Pulse: HTTPS client setup failed");
    return false;
  }
  client.addHeader("x-pulse-device-key", deviceKey);
  const int status = client.GET();
  bool ok = false;
  if (status == HTTP_CODE_OK) {
    ok = parseState(client.getString());
  } else {
    Serial.printf("Pulse: HTTP %d\n", status);
  }
  client.end();

  if (ok) {
    lastSuccessAt = millis();
    stale = false;
  }
  return ok;
}
}  // namespace

void setup() {
  Serial.begin(460800);
  Serial.println("Starting Project Pulse");

  // Bring the panel up before Wi-Fi. connectWiFi() can block while a network
  // is unavailable, and a completely blank screen is a terrible diagnostic.
  ui.init();
  loadConfig();
  state = "thinking";
  headline = "Connecting Wi-Fi";
  displayDetail = "Starting Project Pulse";
  stale = true;
  drawScreen();

  beginWiFi();

  // Force the first poll on the first loop after Wi-Fi comes up.
  lastPollAt = 0;
}

void loop() {
  updateWiFi();
  if (WiFi.status() == WL_CONNECTED) {
    ota.handle();
    const uint32_t now = millis();
    if (lastPollAt == 0 || now - lastPollAt >= kPollIntervalMs) {
      lastPollAt = now;
      pollPulse();
      drawScreen();
    }
    const bool nextStale = lastSuccessAt == 0 || now - lastSuccessAt > kStaleAfterMs;
    if (nextStale != stale) {
      stale = nextStale;
      drawScreen();
    }
    if (templateName == "companion" && now - lastAnimationAt >= kAnimationIntervalMs) {
      lastAnimationAt = now;
      drawScreen();
    }
  }
  delay(16);
}
