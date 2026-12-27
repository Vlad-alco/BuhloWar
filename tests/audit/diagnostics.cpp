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

// Для прежних граничных проверок вся задержка приходится на меню.
LoopTrace sample(uint32_t duration, uint32_t nowMs) {
    LoopTrace t{};
    t.end = int64_t(nowMs + 1000) * 1000;
    t.start = t.watchdog = t.rtc = t.commands = t.network = t.engine =
        t.cloud = t.lcd = t.sensors = t.buttons = t.end - duration;
    return t;
}

int main() {
    for (scenario = 0; scenario < 8; ++scenario) {
        subscribed = scenario == 2;
        puts(startLoopWatchdog());
    }
    LoopStats stats;
    printf("%d ", stats.observe(sample(10000, 0)));
    for (unsigned i = 1; i <= 101; ++i) {
        bool report = stats.observe(sample(i == 100 ? 900000 : 10001, i));
        if (i == 1 || i >= 100) printf("%d ", report);
        if (report) stats.pendingMax = 0;
    }
    printf("%u %u %u ", stats.slow, stats.peakUs, stats.pendingMax);
    printf("%d ", stats.observe(sample(1, 10001)));
    // Отчёт запрашивается позже на коротком проходе. Проверяем именно прежний пик.
    LoopStats timing;
    timing.observe(sample(11000, 0));
    timing.pendingMax = 0;
    const LoopTrace peak{2000000, 2000001, 2000003, 2000006, 2000010, 2000015,
                         2000021, 2000028, 4011798, 4011807, 4011817};
    timing.observe(peak);
    timing.observe(sample(50000, 4000));
    printf("%d ", timing.observe(sample(5, 10000)));
    const auto& t = timing.longest;
    printf("%llu %u %u %u %u %u %u %u %u %u %u %u ",
           (unsigned long long)t.startMs, t.wdt, t.rtc, t.cmd, t.net, t.engine,
           t.cloud, t.lcd, t.sensors, t.buttons, t.menu, timing.pendingMax);
    // В новом окне более короткая задержка заменяет прежнюю детализацию.
    timing.pendingMax = 0;
    timing.observe(sample(12000, 10020));
    printf("%u %u %u ", timing.longest.menu, timing.longest.sensors, timing.peakUs);
}
