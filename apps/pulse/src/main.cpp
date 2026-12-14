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
String renderedSignature;

uint16_t colorForState(const String& value) {
  if (value == "idle") return 0x9D3F;              // soft blue
  if (value == "thinking") return 0xB39F;          // lavender
  if (value == "building") return TFT_YELLOW;
  if (value == "success") return 0x9DF3;           // mint
  if (value == "needs_attention") return 0xFD69;   // warm orange
  if (value == "sleeping") return 0x9CD3;          // calm slate
  if (value == "error") return TFT_RED;
  if (value == "offline") return 0x8410;
  return 0x9D3F;
}

const char* labelForState(const String& value) {
  if (value == "needs_attention") return "Needs you";
  if (value == "offline") return "Offline";
  if (value == "idle") return "Idle";
  if (value == "thinking") return "Thinking";
  if (value == "building") return "Building";
  if (value == "success") return "Success";
  if (value == "sleeping") return "Sleeping";
  if (value == "error") return "Error";
  return "Idle";
}

const char* subtitleForState(const String& value) {
  if (value == "thinking") return "Planning a task";
  if (value == "building") return "Writing code";
  if (value == "success") return "Task complete";
  if (value == "needs_attention") return "Awaiting approval";
  if (value == "sleeping") return "Quiet hours";
  if (value == "offline") return "Reconnecting";
  if (value == "error") return "Something needs fixing";
  return "Ready to work";
}

void drawCentered(const String& text, int y, const tftfont_t& font, uint16_t color) {
  ui.tft.TTFdestination(&ui.tft);
  ui.tft.setTTFFont(font);
  ui.tft.setTextColor(color, TFT_BLACK);
  const int width = ui.tft.TTFtextWidth(text.c_str());
  ui.tft.setCursor((kScreenWidth - width) / 2, y);
  ui.tft.print(text);
}

void drawLeft(const String& text, int x, int y, const tftfont_t& font, uint16_t color) {
  ui.tft.TTFdestination(&ui.tft);
  ui.tft.setTTFFont(font);
  ui.tft.setTextColor(color, TFT_BLACK);
  ui.tft.setCursor(x, y);
  ui.tft.print(text);
}

String ellipsize(const String& value, size_t maxLength);

void drawCompanion(uint16_t color) {
  const int cx = 120;
  const int cy = 91;
  const uint16_t inner = 0x18C3;

  // A deliberately simple, original state card: the color, face, and title
  // all communicate the same status from across a desk.
  ui.tft.drawLine(cx, cy - 63, cx, cy - 43, color);
  ui.tft.fillRoundRect(cx - 15, cy - 68, 30, 7, 3, color);
  ui.tft.drawRoundRect(cx - 56, cy - 43, 112, 91, 24, color);
  ui.tft.drawRoundRect(cx - 55, cy - 42, 110, 89, 23, color);
  ui.tft.fillRoundRect(cx - 52, cy - 39, 104, 83, 20, inner);
  ui.tft.drawRoundRect(cx - 52, cy - 39, 104, 83, 20, color);
  ui.tft.fillRoundRect(cx - 77, cy - 14, 7, 32, 4, color);
  ui.tft.fillRoundRect(cx + 70, cy - 14, 7, 32, 4, color);

  if (state == "sleeping") {
    ui.tft.fillRoundRect(cx - 32, cy - 8, 20, 5, 3, color);
    ui.tft.fillRoundRect(cx + 12, cy - 8, 20, 5, 3, color);
    // Two small drifting sleep marks, kept off to the right so the face stays clean.
    ui.tft.TTFdestination(&ui.tft);
    ui.tft.setTTFFont(Arial_11);
    ui.tft.setTextColor(color, inner);
    ui.tft.setCursor(cx + 53, cy - 48);
    ui.tft.print("z");
    ui.tft.setCursor(cx + 67, cy - 63);
    ui.tft.print("z");
  } else if (state == "success") {
    // Closed happy eyes and an open smile.
    ui.tft.drawLine(cx - 34, cy - 9, cx - 25, cy - 17, color);
    ui.tft.drawLine(cx - 25, cy - 17, cx - 16, cy - 9, color);
    ui.tft.drawLine(cx + 16, cy - 9, cx + 25, cy - 17, color);
    ui.tft.drawLine(cx + 25, cy - 17, cx + 34, cy - 9, color);
    ui.tft.drawLine(cx - 34, cy - 8, cx - 25, cy - 16, color);
    ui.tft.drawLine(cx - 25, cy - 16, cx - 16, cy - 8, color);
    ui.tft.drawLine(cx + 16, cy - 8, cx + 25, cy - 16, color);
    ui.tft.drawLine(cx + 25, cy - 16, cx + 34, cy - 8, color);
  } else if (state == "needs_attention" || state == "error") {
    ui.tft.fillRoundRect(cx - 32, cy - 19, 18, 18, 5, color);
    ui.tft.fillRoundRect(cx + 14, cy - 19, 18, 18, 5, color);
  } else {
    const bool building = state == "building";
    const int pupilOffset = state == "thinking" ? static_cast<int>(sinf(millis() / 260.0f) * 5) : 0;
    const int eyeHeight = building ? 17 : 21;
    const int leftEyeX = cx - 34 + pupilOffset + (building ? 4 : 0);
    const int rightEyeX = cx + 14 + pupilOffset - (building ? 4 : 0);
    ui.tft.fillRoundRect(leftEyeX, cy - 21, 20, eyeHeight, 6, color);
    ui.tft.fillRoundRect(rightEyeX, cy - 21, 20, eyeHeight, 6, color);
    if (state == "building") {
      // A focused work face: narrowed eyes and inward brows. It reads
      // differently from thinking without borrowing a specific character
      // design—or adding visual clutter around the face.
      ui.tft.drawLine(cx - 34, cy - 28, cx - 14, cy - 23, color);
      ui.tft.drawLine(cx + 34, cy - 28, cx + 14, cy - 23, color);
    }
  }

  // Keep the original companion intact; this small mouth only gives its
  // existing face more expression.
  if (state == "success") {
    ui.tft.drawLine(cx - 23, cy + 8, cx - 12, cy + 19, color);
    ui.tft.drawLine(cx - 12, cy + 19, cx, cy + 23, color);
    ui.tft.drawLine(cx, cy + 23, cx + 12, cy + 19, color);
    ui.tft.drawLine(cx + 12, cy + 19, cx + 23, cy + 8, color);
    ui.tft.drawLine(cx - 22, cy + 9, cx - 11, cy + 20, color);
    ui.tft.drawLine(cx - 11, cy + 20, cx, cy + 24, color);
    ui.tft.drawLine(cx, cy + 24, cx + 11, cy + 20, color);
    ui.tft.drawLine(cx + 11, cy + 20, cx + 22, cy + 9, color);
  } else if (state == "needs_attention" || state == "error") {
    // Attention is deliberately neutral: waiting for a human, not panicking.
    ui.tft.fillRoundRect(cx - 21, cy + 18, 42, 7, 3, color);
  } else if (state == "building") {
    ui.tft.fillRoundRect(cx - 22, cy + 15, 44, 6, 3, color);
  } else if (state != "sleeping") {
    // Keep the friendly idle/thinking smile comfortably below the eyes,
    // with a little more visual weight at this display size.
    ui.tft.drawLine(cx - 20, cy + 14, cx - 9, cy + 22, color);
    ui.tft.drawLine(cx - 9, cy + 22, cx + 9, cy + 22, color);
    ui.tft.drawLine(cx + 9, cy + 22, cx + 20, cy + 14, color);
    ui.tft.drawLine(cx - 19, cy + 15, cx - 8, cy + 23, color);
    ui.tft.drawLine(cx - 8, cy + 23, cx + 8, cy + 23, color);
    ui.tft.drawLine(cx + 8, cy + 23, cx + 19, cy + 15, color);
  }
}

void drawCounter(uint16_t color) {
  const String primaryValue = metricCount > 0 ? metrics[0].value : "--";
  const String primaryLabel = metricCount > 0 ? metrics[0].label : "Products checked today";
  const String secondaryValue = metricCount > 1 ? metrics[1].value : "--";
  const String secondaryLabel = metricCount > 1 ? metrics[1].label : "Lifetime products checked";

  // Lifetime is the anchor metric. Today's count is intentionally quieter
  // and left-aligned so a quick glance reads the total first.
  drawCentered(headline.length() ? headline : "ChekIt", 29, Arial_20_Bold, color);
  drawCentered(primaryValue, 86, Arial_48_Bold, color);
  drawCentered(primaryLabel, 139, Arial_11, 0xCE79);
  drawLeft(secondaryLabel, 25, 175, Arial_11, 0xCE79);
  drawLeft(secondaryValue, 25, 198, Arial_18_Bold, TFT_WHITE);
}

void drawConfigur(uint16_t color) {
  // Configur deliberately gets a different visual hierarchy than ChekIt:
  // the lifetime total is the hero, today's activity is a quiet secondary,
  // and an optional third aggregate can sit at the bottom without crowding
  // the screen. Values remain entirely server-supplied; this firmware never
  // invents product/configuration counts.
  const String lifetimeValue = metricCount > 0 ? metrics[0].value : "--";
  const String lifetimeLabel = metricCount > 0 ? metrics[0].label : "Configured";
  const String todayValue = metricCount > 1 ? metrics[1].value : "--";
  const String todayLabel = metricCount > 1 ? metrics[1].label : "Today";
  const bool hasSupplement = metricCount > 2;

  drawCentered("CONFIGUR", 25, Arial_20_Bold, color);
  drawCentered(lifetimeValue, 80, Arial_48_Bold, color);
  drawCentered(lifetimeLabel, 132, Arial_11, 0xCE79);

  drawLeft(todayLabel, 25, 166, Arial_11, 0xCE79);
  drawLeft(todayValue, 25, 189, Arial_18_Bold, TFT_WHITE);

  if (hasSupplement) {
    const String supplemental = ellipsize(metrics[2].label + ": " + metrics[2].value, 30);
    drawLeft(supplemental, 25, 216, Arial_11, 0xCE79);
  } else if (displayDetail.length()) {
    drawLeft(ellipsize(displayDetail, 30), 25, 216, Arial_11, 0xCE79);
  }
}

String ellipsize(const String& value, size_t maxLength) {
  if (value.length() <= maxLength) return value;
  return value.substring(0, maxLength - 3) + "...";
}

void drawScreen() {
  // Fleet roles retain a stable visual identity at a glance. State colors
  // still belong to Clank's companion cards; metric boards get their own.
  const uint16_t accent = templateName == "counter" ? 0x9DF3   // ChekIt mint
    : templateName == "configur" ? 0xB39F                       // Configur violet
    : colorForState(state);
  ui.tft.fillScreen(TFT_BLACK);

  if (templateName == "counter") {
    drawCounter(accent);
  } else if (templateName == "configur") {
    drawConfigur(accent);
  } else {
    drawCompanion(accent);
    drawCentered(labelForState(state), 179, Arial_20_Bold, accent);
    drawCentered(subtitleForState(state), 208, Arial_11, 0xCE79);
  }
}

String screenSignature() {
  String signature = templateName + "|" + state + "|" + headline + "|" + displayDetail;
  for (uint8_t index = 0; index < metricCount; index++) {
    signature += "|" + metrics[index].label + "=" + metrics[index].value;
  }
  return signature;
}

void renderScreen() {
  drawScreen();
  renderedSignature = screenSignature();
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
  renderScreen();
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
      // State cards are intentionally static. Clearing/redrawing the panel
      // every poll (and every animation tick) causes visible TFT flashing.
      if (screenSignature() != renderedSignature) renderScreen();
    }
    const bool nextStale = lastSuccessAt == 0 || now - lastSuccessAt > kStaleAfterMs;
    stale = nextStale;
  }
  delay(16);
}
