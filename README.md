# M5Stack AI Quota Panel

Development add-on for the M5Stack StopWatch factory demo. It adds an `AI Quota DEV` app that reads a local `quota.json` bridge over Wi-Fi and displays a truthful quota panel skeleton.

The panel is intentionally conservative:

- Live percentages are shown only for fresh, trusted real-time sources.
- `manual`, `stale`, and `no_limits` sources are shown as status text instead of pretending to be live quota.
- The original StopWatch demo app list is preserved; this is an additive app.

## Contents

- `firmware/app_ai_quota/` - ESP-IDF app files to add to the official StopWatch UserDemo project.
- `bridge/` - local Node.js bridge that serves `/quota.json` to the watch.
- `docs/integration.md` - integration notes for the official firmware project.

## Local Bridge

```bash
cd bridge
node server.mjs
```

Device endpoint:

```text
http://<your-mac-lan-ip>:8765/quota.json
```

## Wi-Fi Credentials

Create a local credentials header in the firmware app directory:

```cpp
#pragma once

#define AI_QUOTA_WIFI_SSID "your-2.4ghz-wifi"
#define AI_QUOTA_WIFI_PASSWORD "your-password"
#define AI_QUOTA_BRIDGE_URL "http://<your-mac-lan-ip>:8765/quota.json"
```

Do not commit real Wi-Fi credentials.

## Status

Current state: stable panel skeleton. Wi-Fi, bridge fetch, source labels, freshness labels, and safe stale/manual/no-limits display are implemented.

Real Claude/Codex quota sources are not assumed unless their tools expose machine-readable quota fields.
