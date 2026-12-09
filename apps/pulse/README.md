# Project Pulse display

The Project Pulse app turns a recoverable Kublet into a tenant-bound Agent
Control display. It only polls outward over HTTPS and renders the bounded,
display-safe payload returned by `GET /pulse/device/state`.

## Device configuration

Provision these values through the Kublet's local `/config` endpoint after USB
flashing. Do not commit a device key or certificate to this repository.

- `server_url` — Agent Control base URL, for example `https://agent-control.example.com`
- `pulse_key` — this device's unique, revocable `pulse_...` credential
- `server_ca` — PEM root certificate that validates the configured HTTPS host

The app refuses to poll if any of those are missing. It intentionally does not
fall back to insecure TLS.

## Display contract

The app handles the bounded `counter`, `status`, `companion`, `notification`,
and `celebration` templates, plus the states `idle`, `thinking`, `building`,
`success`, `needs_attention`, `sleeping`, `offline`, and `error`.

## Build

```sh
cd apps/pulse
pio run
```

Use the encrypted USB/OTA workflow documented in `firmware/README.md` for
physical Kublets with flash encryption enabled.
