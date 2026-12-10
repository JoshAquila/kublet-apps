#include <Arduino.h>
#include <Preferences.h>

namespace {
constexpr unsigned long kInputTimeoutMs = 120000;

String readLine(const char* prompt) {
  Serial.println(prompt);
  String value;
  const unsigned long deadline = millis() + kInputTimeoutMs;

  while (millis() < deadline) {
    while (Serial.available()) {
      const char next = static_cast<char>(Serial.read());
      if (next == '\n' || next == '\r') {
        if (!value.isEmpty()) return value;
      } else if (next >= 32 && next <= 126) {
        value += next;
      }
    }
    delay(5);
  }
  return "";
}
}  // namespace

void setup() {
  Serial.begin(460800);
  delay(300);
  Serial.println("NVS_PROVISIONER_READY");

  const String ssid = readLine("SEND_SSID");
  const String password = readLine("SEND_PASSWORD");

  if (ssid.isEmpty() || password.isEmpty()) {
    Serial.println("NVS_PROVISIONER_TIMEOUT");
    return;
  }

  Preferences preferences;
  if (!preferences.begin("core", false)) {
    Serial.println("NVS_PROVISIONER_OPEN_FAILED");
    return;
  }

  const size_t ssidWritten = preferences.putString("ssid", ssid);
  const size_t passwordWritten = preferences.putString("pw", password);
  preferences.end();

  if (ssidWritten != ssid.length() || passwordWritten != password.length()) {
    Serial.println("NVS_PROVISIONER_WRITE_FAILED");
    return;
  }

  Serial.println("NVS_PROVISIONER_OK");
  delay(250);
  ESP.restart();
}

void loop() { delay(1000); }
