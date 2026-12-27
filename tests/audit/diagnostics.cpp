// Модель ответов ESP-IDF. Выполняем тот же код, что и на ESP32.
#include <cstdio>
using esp_err_t = int;
constexpr int ESP_OK = 0, ESP_ERR_INVALID_STATE = 2;
int scenario;
bool subscribed;
struct esp_task_wdt_config_t { int timeout_ms, idle_core_mask; bool trigger_panic; };
int esp_task_wdt_reconfigure(esp_task_wdt_config_t* c) {
    if (c->timeout_ms != 30000 || !c->trigger_panic) return 1;
    return scenario == 1 || scenario == 7 ? ESP_ERR_INVALID_STATE : scenario == 3;
}
int esp_task_wdt_init(esp_task_wdt_config_t*) { return scenario == 7; }
int esp_task_wdt_init(int seconds, bool panic) {
    return seconds != 30 || !panic || scenario == 3 || scenario == 7;
}
int esp_task_wdt_status(void*) { return !subscribed; }
int esp_task_wdt_add(void*) {
    if (subscribed || scenario == 4) return 1;
    subscribed = scenario != 5;
    return 0;
}
int esp_task_wdt_reset() { return scenario == 6; }
#include "RunDiagnostics.h"

int main() {
    for (scenario = 0; scenario < 8; ++scenario) {
        subscribed = scenario == 2;
        puts(startLoopWatchdog());
    }
    LoopStats stats;
    printf("%d ", stats.observe(10000, 0));
    for (unsigned i = 1; i <= 101; ++i) {
        bool report = stats.observe(i == 100 ? 900000 : 10001, i);
        if (i == 1 || i >= 100) printf("%d ", report);
        if (report) stats.pendingMax = 0;
    }
    printf("%u %u %u ", stats.slow, stats.peakUs, stats.pendingMax);
    printf("%d ", stats.observe(1, 10001));
}
