# Runtime encrypted NVS provisioner

Use this one-shot ESP32 helper only for flash-encrypted Kublets when an
offline NVS image cannot be read by the device. It receives the Wi-Fi SSID and
password over USB serial, then writes `core/ssid` and `core/pw` through the
device's `Preferences` API. This lets the ESP32 apply its own flash-encryption
rules.

The helper contains no credentials. Build and flash it encrypted at `0x10000`,
send each value over a private local serial connection, then replace it with
the intended application firmware. Never pass credentials as command-line
arguments or commit them to source.
