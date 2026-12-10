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
constexpr int kCompanionTop = 12;
constexpr int kCompanionHeight = 158;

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
  const int cy = 92 + ((state == "idle" || state == "thinking") ? static_cast<int>(sinf(millis() / 420.0f) * 3) : 0);
  const bool blink = (millis() % 4200) > 3920;
  const uint16_t shell = 0x5B9F;
  const uint16_t panel = 0x18C3;

  // An original desk companion: antenna, side bolts, steel shell, and expressive eyes.
  // It is deliberately not a copy of any game character.
  ui.tft.drawLine(cx, cy - 60, cx, cy - 44, color);
  ui.tft.fillCircle(cx, cy - 64, 5, color);
  ui.tft.fillCircle(cx - 58, cy - 3, 9, shell);
  ui.tft.fillCircle(cx + 58, cy - 3, 9, shell);
  // Squarer faceplate: enough room for eyes and a mouth without losing the
  // companion's existing antenna, shell, side bolts, or status light row.
  ui.tft.fillRoundRect(cx - 54, cy - 43, 108, 86, 17, shell);
  ui.tft.drawRoundRect(cx - 54, cy - 43, 108, 86, 17, color);
  ui.tft.fillRoundRect(cx - 43, cy - 30, 86, 55, 10, panel);
  ui.tft.drawRoundRect(cx - 43, cy - 30, 86, 55, 10, 0x7BEF);

  if (state == "sleeping") {
    drawCentered("z z", cy - 5, Arial_20_Bold, color);
  } else if (state == "success") {
    ui.tft.drawLine(cx - 22, cy, cx - 5, cy + 17, color);
    ui.tft.drawLine(cx - 5, cy + 17, cx + 27, cy - 18, color);
  } else if (state == "needs_attention" || state == "error") {
    ui.tft.fillRect(cx - 3, cy - 18, 6, 25, color);
    ui.tft.fillCircle(cx, cy + 17, 4, color);
  } else {
    const bool building = state == "building";
    const int pupilOffset = state == "thinking" ? static_cast<int>(sinf(millis() / 260.0f) * 5) : 0;
    const int eyeHeight = blink ? 3 : (building ? 10 : 15);
    const int leftEyeX = cx - 30 + pupilOffset + (building ? 4 : 0);
    const int rightEyeX = cx + 12 + pupilOffset - (building ? 4 : 0);
    ui.tft.fillRoundRect(leftEyeX, cy - 13, 18, eyeHeight, 6, color);
    ui.tft.fillRoundRect(rightEyeX, cy - 13, 18, eyeHeight, 6, color);
    if (state == "building") {
      // A focused work face: narrowed eyes, inward brows, and three rotating
      // work lights. It reads differently from thinking without borrowing a
      // specific character design.
      ui.tft.drawLine(cx - 31, cy - 19, cx - 13, cy - 15, color);
      ui.tft.drawLine(cx + 31, cy - 19, cx + 13, cy - 15, color);
      const float phase = (millis() % 1200) / 1200.0f * 6.2831853f;
      for (int i = 0; i < 3; i++) {
        const float dotPhase = phase + i * 2.0943951f;
        const int dotX = cx + static_cast<int>(cosf(dotPhase) * 53);
        const int dotY = cy + static_cast<int>(sinf(dotPhase) * 34);
        ui.tft.fillCircle(dotX, dotY, i == 0 ? 4 : 3, color);
      }
    }
  }

  // Keep the original companion intact; this small mouth only gives its
  // existing face more expression.
  if (state == "success") {
    ui.tft.drawLine(cx - 14, cy + 8, cx - 7, cy + 14, color);
    ui.tft.drawLine(cx - 7, cy + 14, cx + 7, cy + 14, color);
    ui.tft.drawLine(cx + 7, cy + 14, cx + 14, cy + 8, color);
  } else if (state == "needs_attention" || state == "error") {
    ui.tft.drawLine(cx - 11, cy + 15, cx, cy + 9, color);
    ui.tft.drawLine(cx, cy + 9, cx + 11, cy + 15, color);
  } else if (state == "building") {
    ui.tft.drawLine(cx - 13, cy + 12, cx + 13, cy + 12, color);
  } else if (state != "sleeping") {
    ui.tft.drawLine(cx - 12, cy + 11, cx + 12, cy + 11, color);
  }

  ui.tft.fillCircle(cx - 28, cy + 33, 3, color);
  ui.tft.fillCircle(cx, cy + 33, 3, color);
  ui.tft.fillCircle(cx + 28, cy + 33, 3, color);
}

void redrawCompanion() {
  // Only repaint this canvas during animation. Full-screen redraws made eye
  // movement flash and briefly exposed stale accent colors.
  ui.tft.fillRect(0, kCompanionTop, kScreenWidth, kCompanionHeight, TFT_BLACK);
  drawCompanion(colorForState(state));
}

String ellipsize(const String& value, size_t maxLength) {
  if (value.length() <= maxLength) return value;
  return value.substring(0, maxLength - 3) + "...";
}

void drawScreen() {
  const uint16_t accent = colorForState(state);
  ui.tft.fillScreen(TFT_BLACK);

  drawCompanion(accent);
  String stateLabel = labelForState(state);
  stateLabel.toUpperCase();
  drawCentered(stateLabel, 178, Arial_20_Bold, accent);

  const int startY = 205;
  uint8_t visibleMetricCount = 0;
  for (uint8_t i = 0; i < metricCount && visibleMetricCount < 2; i++) {
    // Runtime reachability will become its own future UI treatment; don't
    // consume companion space with a redundant uptime metric today.
    if (metrics[i].label.equalsIgnoreCase("uptime")) continue;
    const int y = startY + visibleMetricCount * 19;
    ui.tft.setTextColor(0x8410, TFT_BLACK);
    ui.tft.setTTFFont(Arial_11);
    ui.tft.setCursor(20, y);
    ui.tft.print(ellipsize(metrics[i].label, 16));
    const String value = ellipsize(metrics[i].value, 13);
    const int valueWidth = ui.tft.TTFtextWidth(value.c_str());
    ui.tft.setTextColor(TFT_WHITE, TFT_BLACK);
    ui.tft.setCursor(220 - valueWidth, y);
    ui.tft.print(value);
    visibleMetricCount++;
  }

  if (stale) drawCentered("OFFLINE", 226, Arial_11, 0x8410);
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
      redrawCompanion();
    }
  }
  delay(16);
}
