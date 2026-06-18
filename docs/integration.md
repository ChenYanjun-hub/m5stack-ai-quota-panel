# Firmware Integration

Base project: M5Stack StopWatch UserDemo for StopWatch / CoreS3-class ESP32-S3 device.

## Add Files

Copy `firmware/app_ai_quota/` into:

```text
main/apps/app_ai_quota/
```

Create a local credentials file:

```text
main/apps/app_ai_quota/dev_wifi_credentials.h
```

Use `firmware/app_ai_quota/dev_wifi_credentials.example.h` as the template.

## Register App

In `main/apps/apps.h`, include:

```cpp
#include "apps/app_ai_quota/app_ai_quota.h"
```

In `main/main.cpp`, install the app before Settings:

```cpp
GetMooncake().installApp(std::make_unique<AppAIQuota>());
```

## Required ESP-IDF Components

The firmware component needs the network and JSON dependencies:

```cmake
esp_http_client
esp_http_server
esp_wifi
esp_netif
esp_event
json
```

Keep the official app dependencies already used by the StopWatch demo.

## Build Notes

This project was tested with ESP-IDF v5.5.4. The app initializes the ESP-IDF network stack lazily when `AI Quota DEV` is opened, to avoid impacting the official factory apps.
