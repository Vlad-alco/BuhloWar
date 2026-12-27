#pragma once
#include <stdint.h>

// Длительности не зависят от сетевой коррекции календарных часов.
struct LoopStats {
    uint32_t peakUs = 0, slow = 0, lastReport = 0, pendingMax = 0;
    bool observe(uint32_t duration, uint32_t nowMs) {
        if (duration > peakUs) peakUs = duration;
        if (duration > 10000) {
            ++slow;
            if (duration > pendingMax) pendingMax = duration;
        }
        // Первую задержку показываем сразу. Остальные объединяем за 10 секунд.
        if (!pendingMax || (reported && nowMs - lastReport < 10000)) return false;
        lastReport = nowMs;
        reported = true;
        return true;
    }
    bool reported = false;
};

// Не снимаем чужую подписку и не выключаем действующий таймер при ошибке.
inline const char* startLoopWatchdog() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    esp_task_wdt_config_t cfg = {};
    cfg.timeout_ms = 30000;
    cfg.idle_core_mask = 0;
    cfg.trigger_panic = true;
    esp_err_t configured = esp_task_wdt_reconfigure(&cfg);
    if (configured == ESP_ERR_INVALID_STATE) configured = esp_task_wdt_init(&cfg);
#else
    esp_err_t configured = esp_task_wdt_init(30, true);
#endif
    // При повторной регистрации сначала проверяем фактическую подписку.
    if (esp_task_wdt_status(nullptr) != ESP_OK) {
        const esp_err_t added = esp_task_wdt_add(nullptr);
        if (esp_task_wdt_status(nullptr) != ESP_OK)
            return added == ESP_OK ? "STATUS" : "ADD";
    }
    if (configured != ESP_OK) return "CONFIG";
    return esp_task_wdt_reset() == ESP_OK ? "OK" : "RESET";
}
