/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "app_ai_quota.h"

#include <assets/assets.h>
#include <hal/hal.h>
#include <mooncake.h>
#include <mooncake_log.h>
#include <cJSON.h>
#include <esp_event.h>
#include <esp_http_client.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <freertos/event_groups.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "dev_wifi_credentials.h"

#ifndef AI_QUOTA_WIFI_SSID
#define AI_QUOTA_WIFI_SSID ""
#endif

#ifndef AI_QUOTA_WIFI_PASSWORD
#define AI_QUOTA_WIFI_PASSWORD ""
#endif

#ifndef AI_QUOTA_BRIDGE_URL
#define AI_QUOTA_BRIDGE_URL "http://192.168.1.24:8765/quota.json"
#endif

using namespace mooncake;

namespace {
// First version: read the bridge service running on this Mac.
// Later this can be moved into Settings or NVS.
constexpr const char* kQuotaUrl = AI_QUOTA_BRIDGE_URL;
constexpr uint32_t kRefreshIntervalMs = 10000;
constexpr uint32_t kRenderIntervalMs = 500;
constexpr uint32_t kInitialRefreshDelayMs = 1500;
constexpr TickType_t kWorkerPollDelay = pdMS_TO_TICKS(200);
constexpr EventBits_t kWifiConnectedBit = BIT0;
constexpr EventBits_t kWifiFailedBit = BIT1;

struct DevWifiRuntime {
    EventGroupHandle_t events = nullptr;
    esp_netif_t* netif = nullptr;
    bool initialized = false;
    bool handlers_registered = false;
    bool connected = false;
    std::string ip;
    std::string disconnect_reason;
};

DevWifiRuntime& wifi_runtime()
{
    static DevWifiRuntime runtime;
    return runtime;
}

float read_number(cJSON* object, const char* key)
{
    auto item = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsNumber(item) ? static_cast<float>(item->valuedouble) : -1.0f;
}

std::string read_string(cJSON* object, const char* key)
{
    auto item = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

bool read_bool(cJSON* object, const char* key, bool fallback)
{
    auto item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (cJSON_IsBool(item)) {
        return cJSON_IsTrue(item);
    }
    return fallback;
}

bool ensure_network_stack_ready()
{
    auto& wifi = wifi_runtime();
    if (wifi.initialized) {
        return true;
    }

    esp_err_t ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        mclog::tagError("AI Quota", "esp_netif_init failed: {}", esp_err_to_name(ret));
        return false;
    }

    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        mclog::tagError("AI Quota", "event loop init failed: {}", esp_err_to_name(ret));
        return false;
    }

    if (!wifi.events) {
        wifi.events = xEventGroupCreate();
    }
    if (!wifi.events) {
        mclog::tagError("AI Quota", "wifi event group failed");
        return false;
    }

    if (!wifi.netif) {
        wifi.netif = esp_netif_create_default_wifi_sta();
        if (!wifi.netif) {
            mclog::tagError("AI Quota", "wifi sta netif failed");
            return false;
        }
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = false;
    ret = esp_wifi_init(&cfg);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        mclog::tagError("AI Quota", "esp_wifi_init failed: {}", esp_err_to_name(ret));
        return false;
    }

    wifi.initialized = true;
    return true;
}

const char* wifi_disconnect_reason_text(uint8_t reason)
{
    switch (reason) {
        case WIFI_REASON_NO_AP_FOUND:
            return "SSID not found";
        case WIFI_REASON_AUTH_FAIL:
            return "auth failed";
        case WIFI_REASON_ASSOC_FAIL:
            return "assoc failed";
        case WIFI_REASON_HANDSHAKE_TIMEOUT:
            return "handshake timeout";
        case WIFI_REASON_BEACON_TIMEOUT:
            return "beacon timeout";
        default:
            return "offline";
    }
}

void dev_wifi_event_handler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data)
{
    auto& wifi = wifi_runtime();
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        auto* event = static_cast<wifi_event_sta_disconnected_t*>(event_data);
        wifi.disconnect_reason = event ? wifi_disconnect_reason_text(event->reason) : "offline";
        mclog::tagWarn("AI Quota", "wifi disconnected: {}", wifi.disconnect_reason);
        wifi.connected = false;
        xEventGroupClearBits(wifi.events, kWifiConnectedBit);
        xEventGroupSetBits(wifi.events, kWifiFailedBit);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        auto* event = static_cast<ip_event_got_ip_t*>(event_data);
        char ip[16] = {};
        esp_ip4addr_ntoa(&event->ip_info.ip, ip, sizeof(ip));
        wifi.ip = ip;
        wifi.connected = true;
        xEventGroupClearBits(wifi.events, kWifiFailedBit);
        xEventGroupSetBits(wifi.events, kWifiConnectedBit);
    }
}

bool ensure_dev_wifi_connected(std::string& status)
{
    if (std::strlen(AI_QUOTA_WIFI_SSID) == 0) {
        status = "Dev WiFi missing";
        return false;
    }

    if (!ensure_network_stack_ready()) {
        status = "Network init failed";
        return false;
    }

    auto& wifi = wifi_runtime();
    if (wifi.connected) {
        status = "WiFi " + wifi.ip;
        return true;
    }

    if (!wifi.handlers_registered) {
        esp_err_t ret = esp_event_handler_instance_register(
            WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, dev_wifi_event_handler, nullptr, nullptr);
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            status = "WiFi handler failed";
            return false;
        }

        ret = esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, dev_wifi_event_handler, nullptr, nullptr);
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            status = "IP handler failed";
            return false;
        }
        wifi.handlers_registered = true;
    }

    wifi_config_t config = {};
    std::strncpy(reinterpret_cast<char*>(config.sta.ssid), AI_QUOTA_WIFI_SSID, sizeof(config.sta.ssid) - 1);
    std::strncpy(
        reinterpret_cast<char*>(config.sta.password), AI_QUOTA_WIFI_PASSWORD, sizeof(config.sta.password) - 1);
    config.sta.threshold.authmode = WIFI_AUTH_WPA_PSK;
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    wifi.disconnect_reason.clear();
    xEventGroupClearBits(wifi.events, kWifiConnectedBit | kWifiFailedBit);

    esp_err_t ret = esp_wifi_set_mode(WIFI_MODE_STA);
    if (ret != ESP_OK) {
        status = "WiFi mode failed";
        return false;
    }

    ret = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (ret != ESP_OK) {
        status = "WiFi config failed";
        return false;
    }

    esp_wifi_set_ps(WIFI_PS_NONE);

    ret = esp_wifi_start();
    if (ret != ESP_OK && ret != ESP_ERR_WIFI_CONN) {
        status = "WiFi start failed";
        return false;
    }

    ret = esp_wifi_connect();
    if (ret != ESP_OK && ret != ESP_ERR_WIFI_CONN) {
        status = "WiFi connect failed";
        return false;
    }

    status = "WiFi connecting";
    EventBits_t bits = xEventGroupWaitBits(
        wifi.events, kWifiConnectedBit | kWifiFailedBit, pdFALSE, pdFALSE, pdMS_TO_TICKS(12000));
    if ((bits & kWifiConnectedBit) != 0) {
        status = "WiFi " + wifi.ip;
        return true;
    }

    status = wifi.disconnect_reason.empty() ? "WiFi timeout" : "WiFi " + wifi.disconnect_reason;
    return false;
}

void parse_provider(cJSON* root, const char* key, AppAIQuota::ProviderQuota& quota)
{
    auto object = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsObject(object)) {
        quota.stale = true;
        return;
    }

    quota.remaining5h = read_number(object, "remaining_5h_pct");
    quota.remaining7d = read_number(object, "remaining_7d_pct");
    quota.reset5h = read_string(object, "reset_5h_at");
    quota.source = read_string(object, "source");
    quota.updatedAt = read_string(object, "updated_at");
    quota.stale = read_bool(object, "stale", false);
}
}  // namespace

AppAIQuota::AppAIQuota()
{
    setAppInfo().name = "AI Quota";
    setAppInfo().icon = (void*)&icon_fft;
}

void AppAIQuota::onCreate()
{
    mclog::tagInfo(getAppInfo().name, "on create");
}

void AppAIQuota::onOpen()
{
    mclog::tagInfo(getAppInfo().name, "on open");

    _key_manager = std::make_unique<input::KeyManager>();
    _last_refresh_tick = GetHAL().millis() - (kRefreshIntervalMs - kInitialRefreshDelayMs);
    _last_render_tick = 0;
    _worker_stop = false;
    _refresh_pending = false;
    _refreshing = false;
    _status = "Opening quota bridge";

    if (!_state_mutex) {
        _state_mutex = xSemaphoreCreateMutex();
    }

    LvglLockGuard lock;
    createView();
    updateView();

    if (!_worker_task) {
        auto created = xTaskCreate(workerEntry, "ai_quota", 14 * 1024, this, 1, &_worker_task);
        if (created != pdPASS) {
            _worker_task = nullptr;
            _status = "Worker start failed";
        }
    }
}

void AppAIQuota::onRunning()
{
    if (_key_manager && _key_manager->update() == input::KeyEvent::GoHome) {
        close();
        return;
    }

    const uint32_t now = GetHAL().millis();
    if (!_refresh_pending && !_refreshing && (now - _last_refresh_tick > kRefreshIntervalMs)) {
        requestRefresh();
        _last_refresh_tick = now;
    }

    if (now - _last_render_tick > kRenderIntervalMs) {
        _last_render_tick = now;
        LvglLockGuard lock;
        updateView();
    }
}

void AppAIQuota::onClose()
{
    mclog::tagInfo(getAppInfo().name, "on close");

    _key_manager.reset();
    _worker_stop = true;
    _refresh_pending = false;

    LvglLockGuard lock;
    if (_root) {
        lv_obj_delete(_root);
    }
    _root = nullptr;
    _title = nullptr;
    _claude_label = nullptr;
    _codex_label = nullptr;
    _status_label = nullptr;
}

void AppAIQuota::createView()
{
    _root = lv_obj_create(lv_screen_active());
    lv_obj_set_size(_root, 466, 466);
    lv_obj_center(_root);
    lv_obj_clear_flag(_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(_root, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(_root, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_border_width(_root, 0, 0);

    _title = lv_label_create(_root);
    lv_label_set_text(_title, "AI Quota DEV");
    lv_obj_set_style_text_color(_title, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_text_font(_title, LV_FONT_DEFAULT, 0);
    lv_obj_align(_title, LV_ALIGN_TOP_MID, 0, 58);

    _claude_label = lv_label_create(_root);
    lv_obj_set_width(_claude_label, 360);
    lv_label_set_long_mode(_claude_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(_claude_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(_claude_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(_claude_label, LV_FONT_DEFAULT, 0);
    lv_obj_align(_claude_label, LV_ALIGN_TOP_MID, 0, 130);

    _codex_label = lv_label_create(_root);
    lv_obj_set_width(_codex_label, 360);
    lv_label_set_long_mode(_codex_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(_codex_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(_codex_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(_codex_label, LV_FONT_DEFAULT, 0);
    lv_obj_align(_codex_label, LV_ALIGN_TOP_MID, 0, 220);

    _status_label = lv_label_create(_root);
    lv_obj_set_width(_status_label, 360);
    lv_label_set_long_mode(_status_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(_status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(_status_label, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_font(_status_label, LV_FONT_DEFAULT, 0);
    lv_obj_align(_status_label, LV_ALIGN_BOTTOM_MID, 0, -70);
}

void AppAIQuota::updateView()
{
    if (!_root) {
        return;
    }

    ProviderQuota claude;
    ProviderQuota codex;
    std::string status;

    if (_state_mutex) {
        xSemaphoreTake(_state_mutex, portMAX_DELAY);
    }
    claude = _claude;
    codex = _codex;
    status = _status;
    if (_state_mutex) {
        xSemaphoreGive(_state_mutex);
    }

    if (_refreshing && status.empty()) {
        status = "Refreshing quota";
    }

    auto claude_line = formatProviderLine("Claude", claude);
    auto codex_line = formatProviderLine("Codex", codex);

    lv_obj_set_style_text_color(_claude_label, hasLiveQuota(claude) ? lv_color_hex(0xFFFFFF) : lv_color_hex(0xCBD5E1), 0);
    lv_obj_set_style_text_color(_codex_label, hasLiveQuota(codex) ? lv_color_hex(0xFFFFFF) : lv_color_hex(0xCBD5E1), 0);
    lv_label_set_text(_claude_label, claude_line.c_str());
    lv_label_set_text(_codex_label, codex_line.c_str());
    lv_label_set_text(_status_label, status.c_str());
}

void AppAIQuota::requestRefresh()
{
    _refresh_pending = true;
}

void AppAIQuota::workerEntry(void* context)
{
    static_cast<AppAIQuota*>(context)->workerLoop();
}

void AppAIQuota::workerLoop()
{
    while (!_worker_stop) {
        if (!_refresh_pending) {
            vTaskDelay(kWorkerPollDelay);
            continue;
        }

        _refresh_pending = false;
        _refreshing = true;

        std::string body;
        ProviderQuota claude;
        ProviderQuota codex;
        std::string status;

        if (!fetchQuotaJson(body, status)) {
            if (status.empty()) {
                status = "Bridge offline";
            }
        } else if (!parseQuotaJson(body, claude, codex, status)) {
            status = "Bad quota JSON";
        }

        applyWorkerResult(claude, codex, status);
        _refreshing = false;
    }

    _worker_task = nullptr;
    vTaskDelete(nullptr);
}

bool AppAIQuota::fetchQuotaJson(std::string& body, std::string& status)
{
    if (!ensure_dev_wifi_connected(status)) {
        return false;
    }
    status = "Fetching quota";

    esp_http_client_config_t config = {};
    config.url = kQuotaUrl;
    config.timeout_ms = 2500;
    config.method = HTTP_METHOD_GET;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        status = "HTTP init failed";
        return false;
    }

    bool ok = false;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        esp_http_client_fetch_headers(client);
        char buffer[256];
        int read_len = 0;
        while ((read_len = esp_http_client_read(client, buffer, sizeof(buffer) - 1)) > 0) {
            buffer[read_len] = 0;
            body.append(buffer, read_len);
            if (body.size() > 4096) {
                break;
            }
        }
        ok = esp_http_client_get_status_code(client) == 200 && !body.empty();
    }
    if (!ok) {
        status = "Bridge offline";
    }

    esp_http_client_cleanup(client);
    return ok;
}

void AppAIQuota::parseQuotaJson(const std::string& body)
{
    ProviderQuota claude;
    ProviderQuota codex;
    std::string status;
    if (parseQuotaJson(body, claude, codex, status)) {
        applyWorkerResult(claude, codex, status);
    } else {
        applyWorkerResult(claude, codex, "Bad quota JSON");
    }
}

bool AppAIQuota::parseQuotaJson(const std::string& body, ProviderQuota& claude, ProviderQuota& codex, std::string& status)
{
    cJSON* root = cJSON_Parse(body.c_str());
    if (!root) {
        return false;
    }

    parse_provider(root, "claude", claude);
    parse_provider(root, "codex", codex);
    cJSON_Delete(root);

    status = "Updated from quota bridge";
    return true;
}

void AppAIQuota::applyWorkerResult(const ProviderQuota& claude, const ProviderQuota& codex, const std::string& status)
{
    if (_state_mutex) {
        xSemaphoreTake(_state_mutex, portMAX_DELAY);
    }
    _claude = claude;
    _codex = codex;
    _status = status;
    if (_state_mutex) {
        xSemaphoreGive(_state_mutex);
    }
}

const char* AppAIQuota::safeResetText(const std::string& value)
{
    return value.empty() ? "--" : value.c_str();
}

std::string AppAIQuota::shortSourceText(const std::string& value)
{
    if (value.empty()) {
        return "unknown";
    }
    if (value == "claude_statusline") {
        return "claude";
    }
    if (value == "no_limits") {
        return "no limits";
    }
    if (value == "not_configured") {
        return "not set";
    }
    return value;
}

std::string AppAIQuota::shortUpdatedAtText(const std::string& value)
{
    if (value.size() >= 16 && value[10] == 'T') {
        return value.substr(5, 5) + " " + value.substr(11, 5);
    }
    return value.empty() ? "--" : value;
}

bool AppAIQuota::hasLiveQuota(const ProviderQuota& quota)
{
    if (quota.stale || quota.remaining5h < 0.0f) {
        return false;
    }
    return quota.source == "claude_statusline";
}

std::string AppAIQuota::providerStateText(const ProviderQuota& quota)
{
    if (hasLiveQuota(quota)) {
        return "live";
    }
    if (quota.source == "manual") {
        return "manual sample";
    }
    if (quota.source == "no_limits") {
        return "no quota feed";
    }
    if (quota.source == "not_configured" || quota.source.empty()) {
        return "not connected";
    }
    return quota.stale ? "stale" : "waiting";
}

std::string AppAIQuota::formatProviderLine(const char* name, const ProviderQuota& quota)
{
    char line[224];
    const auto source = shortSourceText(quota.source);
    const auto updated = shortUpdatedAtText(quota.updatedAt);
    const auto state = providerStateText(quota);

    if (!hasLiveQuota(quota)) {
        std::snprintf(line,
                      sizeof(line),
                      "%s\n%s\n%s  %s",
                      name,
                      state.c_str(),
                      source.c_str(),
                      updated.c_str());
        return line;
    }

    if (quota.remaining7d >= 0.0f) {
        std::snprintf(line,
                      sizeof(line),
                      "%s\n5h %.1f%%  7d %.1f%%\n%s  %s",
                      name,
                      quota.remaining5h,
                      quota.remaining7d,
                      source.c_str(),
                      updated.c_str());
    } else {
        std::snprintf(line,
                      sizeof(line),
                      "%s\n5h %.1f%% reset %s\n%s  %s",
                      name,
                      quota.remaining5h,
                      safeResetText(quota.reset5h),
                      source.c_str(),
                      updated.c_str());
    }
    return line;
}
