/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <apps/common/key_manager/key_manager.h>
#include <mooncake.h>
#include <lvgl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <memory>
#include <string>

class AppAIQuota : public mooncake::AppAbility {
public:
    struct ProviderQuota {
        bool stale = true;
        float remaining5h = -1.0f;
        float remaining7d = -1.0f;
        std::string reset5h;
        std::string source;
        std::string updatedAt;
    };

    AppAIQuota();

    void onCreate() override;
    void onOpen() override;
    void onRunning() override;
    void onClose() override;

private:
    void createView();
    void updateView();
    void requestRefresh();
    void workerLoop();
    static void workerEntry(void* context);
    bool fetchQuotaJson(std::string& body, std::string& status);
    void parseQuotaJson(const std::string& body);
    bool parseQuotaJson(const std::string& body, ProviderQuota& claude, ProviderQuota& codex, std::string& status);
    void applyWorkerResult(const ProviderQuota& claude, const ProviderQuota& codex, const std::string& status);
    static const char* safeResetText(const std::string& value);
    static std::string shortSourceText(const std::string& value);
    static std::string shortUpdatedAtText(const std::string& value);
    static bool hasLiveQuota(const ProviderQuota& quota);
    static std::string providerStateText(const ProviderQuota& quota);
    static std::string formatProviderLine(const char* name, const ProviderQuota& quota);

    std::unique_ptr<input::KeyManager> _key_manager;
    TaskHandle_t _worker_task = nullptr;
    SemaphoreHandle_t _state_mutex = nullptr;
    ProviderQuota _claude;
    ProviderQuota _codex;
    uint32_t _last_refresh_tick = 0;
    uint32_t _last_render_tick = 0;
    volatile bool _worker_stop = false;
    volatile bool _refresh_pending = false;
    volatile bool _refreshing = false;
    std::string _status = "Waiting for quota bridge";

    lv_obj_t* _root = nullptr;
    lv_obj_t* _title = nullptr;
    lv_obj_t* _claude_label = nullptr;
    lv_obj_t* _codex_label = nullptr;
    lv_obj_t* _status_label = nullptr;
};
