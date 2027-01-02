#ifndef PROCESS_COMMON_H
#define PROCESS_COMMON_H

#include <Arduino.h>
#include <atomic>
#include "common.h"

// ==================== СТАТУСЫ ДАТЧИКОВ ====================
enum class SensorStatus {
    OK,         // Данные валидны
    OFF,        // Датчик не отвечает (потеря связи)
    NOT_FOUND,  // Датчик не обнаружен при инициализации
    N_USE       // Не используется в текущем процессе
};

// ==================== СОСТОЯНИЯ БЕЗОПАСНОСТИ ====================
enum class SafetyState {
    NORMAL,             // Все в норме
    WARNING_TSA,        // TSA > tsaLimit, идет отсчет vreac
    WARNING_BOX,        // boxTemp > boxMaxTemp
    EMERGENCY           // Авария (истек vreac, TSA все еще превышена)
};

// ==================== ТИПЫ АВАРИЙ ====================
enum class AlarmType {
    NONE,
    ALARM_TSA,          // 3 коротких сигнала каждые 30 сек
    ATTENTION_BOX       // 2 коротких сигнала каждые 30 сек
};

// ==================== СТРУКТУРА ДАННЫХ ДАТЧИКОВ ====================
// Возраст проверяем по времени чтения каждого DS18B20, а не публикации экрана.
constexpr uint32_t DS_MAX_AGE_MS = 4000;
inline bool dsFresh(uint32_t now, uint32_t readAt) {
    return uint32_t(now - readAt) < DS_MAX_AGE_MS;
}

struct SensorData {
    struct TempSensor {
        float value = -127.0f;         // Фильтрованное значение температуры
        SensorStatus status = SensorStatus::NOT_FOUND;
        String name = "";
        uint32_t readAt = 0;
        bool received = false;
        bool confirmed = false;
        uint8_t consecutive = 0; // новые чтения после ошибки, отдельно для каждого канала
        // Свежий ответ доступен для обнаружения перегрева уже во время восстановления.
        bool fresh() const {
            return received && status == SensorStatus::OK && dsFresh(millis(), readAt)
                && value >= -55.0f && value <= 125.0f;
        }
        bool ready() const { return confirmed && fresh(); }
    };
    
    // DS18B20 датчики
    TempSensor tsa;     // Температура в царге (верх)
    TempSensor aqua;    // Температура дистиллята/воды
    TempSensor tsar;    // Температура в царге (для ректификации)
    TempSensor tank;    // Температура в кубе
    
    // BME280 данные
    float boxTemp = -127.0f;    // Температура окружающей среды
    float pressure = 0.0f;      // Атмосферное давление (гПа)
    float humidity = 0.0f;      // Влажность (%)
    uint32_t bmeReadAt = 0; // А12. Время последнего полного чтения, не обновляется при ошибке.
    SensorStatus bmeStatus = SensorStatus::NOT_FOUND;
    
    unsigned long timestamp = 0; // Время считывания (мс)
    
    // Методы валидации
    bool isTsaValid() const { return tsa.ready(); }
    bool isTsarValid() const { return tsar.ready(); }
    bool isTankValid() const { return tank.ready(); }
    bool isAquaValid() const { return aqua.ready(); }
    bool isBmeValid() const { return bmeStatus == SensorStatus::OK; }
    
    // Возвращает давление в мм рт.ст. с fallback на 760 при неработающем датчике
    float getPressureMmHg() const {
        return isBmeValid() ? pressure * 0.75006f : 760.0f;
    }
};

// ==================== СТАТУС СИСТЕМЫ ДЛЯ UI ====================
// А06. Один бит на датчик. Порядок первых четырёх совпадает с monitorTemperatures.
struct SensorLossState {
    int questionId = 0;  // Ноль означает, что ответ сейчас не ожидается.
    enum : uint8_t { TSA = 1, AQUA = 2, TSAR = 4, TANK = 8, BME = 16 };
    uint8_t active = 0;   // Сейчас нет достоверных данных.
    uint8_t pending = 0;  // Ещё нужен ответ оператора, даже если данные вернулись.
};

// Значения используются также на двух страницах управления.
enum SearchResult {
    SEARCH_IDLE = 0, SEARCH_RUNNING = 1, SEARCH_FOUND = 2, SEARCH_FAILED = 3,
    SEARCH_SAVED = 4, SEARCH_MULTIPLE = 5, SEARCH_WRITE_ERROR = 6, SEARCH_VERIFY = 7
};

struct SystemStatus {
    // Текущий процесс
    ProcessType activeProcess = PROCESS_NONE;
    bool isRunning = false;
    bool isPaused = false;
    
    // Этап процесса
    String stageName = "IDLE";         // "RAZGON", "WAITING", "OTBOR", "TELO" и т.д.
    String stageInfo = "";             // Доп. информация: "ST", "1", "1.33", "300"
    
    // Отформатированные строки для LCD (20 символов каждая)
    String line0 = ""; // Пример: "36.19 DIST  -     40"
    String line1 = ""; // Пример: "23.81 OTBOR       85"
    String line2 = ""; // Пример: "34.06 NORMA       "
    String line3 = ""; // Пример: "23.81 00:56       98"
    
    // Безопасность
    SafetyState safety = SafetyState::NORMAL;
    AlarmType alarm = AlarmType::NONE;
    int alarmTimerSec = 0;             // Остаток времени vreac (секунды)
    
     // === НОВОЕ: Флаг доступности BME280 ===
    bool bmeAvailable = false;
    // ====================================
    
    // Сеть
    bool isOnline = false;
    String networkSymbol = "X";        // 'W' = роутер, 'A' = AP, 'X' = офлайн

    // Блокировка запуска процесса (заполняется при отказе checkSensorsReady)
    SensorLossState sensorLoss;
    String sensorErrorMsg = "";
    // Разделитель есть только у списка отказов. Поиск и прочие сообщения остаются целыми.
    template<class Display> void showStartError(Display& lcd) const {
        const char* next = sensorErrorMsg.c_str();
        for (int row = 0; row < 4; ++row) {
            const char* end = strstr(next, " | ");
            char line[21];
            snprintf(line, sizeof(line), "%-20.*s", end ? int(end-next) : 20, next);
            lcd.setCursor(0, row);
            lcd.print(line);
            if (!end) {
                // На свободной нижней строке напоминаем о возврате.
                while (++row < 4) {
                    lcd.setCursor(0, row);
                    lcd.print(row == 3 ? "BACK - return       " : "                    ");
                }
                break;
            }
            next = end + 3;
        }
    }
        // === Статус калибровки датчиков (для Web) ===
    bool sensorSearch = false;   // Единый поиск с корпуса или веба
    int webCalibStatus = SEARCH_IDLE;
    int webSearchId = 0;  // Ответ действителен только для этого поиска.
    String webCalibSensorName = ""; // Имя датчика

    // === НОВЫЕ ПОЛЯ ДЛЯ ИНФОРМАЦИИ О ПРОЦЕССЕ (WEB) ===
    String rectMethodName = "";      // "KSS" или "STANDARD"
    String rectSubStage = "";        // "Spit", "Standard", "AkaTelo"
    int rectTimeRemaining = 0;       // Секунды до конца этапа
    int rectVolumeTarget = 0;        // Объем текущего под-этапа (мл)

    String bodyMethodName = "";      // "Шпора" или "Стандарт"
    float pressureCorrection = 0.0f; // Поправка, применённая движком к порогам царги, °C
    // А24. 0 — штатно, 1/2 — нижний/верхний предел, 3/4 — нет скорости/BCAP.
    int bodyLimit = 0;
    float bodySpeedCalc = 0.0f;   // По настройкам до снижений, мл/ч
    float bodySpeed = 0.0f;          // Текущая скорость тела (мл/час)
    float bodyVolDone = 0.0f;        // Накопленный объём тела (мл)
    bool extraHeadsActive=false; // Действует цикл доотбора во время тела, включая паузу между импульсами.
    float primaryHeadsTarget=-1; // Цель на момент окончания основного отбора, мл.
    int headsLimit = 0; // Те же коды, что у тела. 4 — нет данных рабочего клапана.
    float headsSpeed = 0.0f;         // Реальная скорость голов (мл/час) - по capacity клапана
    float headsSpeedCalc = 0.0f;     // Расчётная скорость голов (мл/час) - эмпирическая для времени
    float headsVolDone = 0.0f;       // Накопленный объём голов (мл) - общий за все подэтапы
    float headsVolSub = 0.0f;        // Накопленный объём голов в текущем подэтапе (мл)
    int headsVolTarget = 0;          // Целевой объём для текущего подэтапа (мл) - расчётный
    int bodyCycle = 0;               // Номер цикла (для Стандарта)
    // ================================================
    // Завершение процесса
    unsigned long stabilizationRemainSec = 0; // А11. Остаток текущего захода «На себя», секунды.
    unsigned long finishingRemainSec = 0; // Остаток таймера охлаждения (сек)
    // Время
    unsigned long processTimeSec = 0;  // COUNTALL (общее время процесса)
    unsigned long stageTimeSec = 0;    // Время текущего этапа
    
    // Текущие значения (для расчетов в UI)
    float currentTsa = 0.0f;
    float currentAqua = 0.0f;
    float currentTsar = 0.0f;
    float currentTank = 0.0f;
    float currentStrength = 0.0f;      // Текущая крепость
    float currentStrengthBak = 0.0f;   // Крепость в баке
    bool strengthOutValid = false;    // Крепость в струе определена (температура >= 78.5°C)
    bool strengthBakValid = false;    // Крепость в баке определена (температура >= 78.5°C)

    // === СОСТОЯНИЕ МАСТЕРА КАЛИБРОВКИ КЛАПАНОВ ===
    struct CalibWizard {
        int valve = 0;           // 0=none, 1=heads, 2=body_nc, 3=body_no
        int measurementId = 0;
        int step = 0;            // 0=idle, 1=dry_run, 2=flush(Этап 2.2), 3=capacity, 4=input_volume, 5=result
        bool isRunning = false;  // true = идёт таймер (пролив / слив / capacity)
        int remainingSec = 0;    // Оставшиеся секунды
        int totalSec = 0;        // Общее время теста
        float volume = 0.0f;     // Введённый объём (мл)
        float capacity = 0.0f;   // Рассчитанный capacity (мл/мин)
        const char* rejection=""; // Только постоянные подписи отказа мастера.
        bool active=false, writeError=false;
        uint32_t openedMs=0, measuredMs=0;
        float averageMlHour=0;
        int original[3]={}, pending[3]={};
        bool invalidMeasure = false;
        bool sanityWarn = false; // Этап 2.2: замер не прошёл sanity, ждём решения оператора
    } calibWizard;
    // ==============================================
};

// ==================== КОМАНДЫ ОТ UI ====================
enum class UiCommand {
    // Нет команды
    NONE,
    UP,
    DOWN,
    // Запуск процессов
    START_DIST,
    START_RECT,
    
    // Управление процессами
    STOP_PROCESS,
    PAUSE_PROCESS,
    RESUME_PROCESS,
    
    // Ответы на диалоги
    DIALOG_YES,         // Общий ответ "ДА"
    DIALOG_NO,          // Общий ответ "НЕТ"
    NEXT_STAGE,
    // Специальные меню (RECT)
    ENTER_VALVE_CAL,
    ENTER_SET_PW_AS,
    SAVE_VALVE_CAL,
    SAVE_SET_PW_AS,
    
    // Ручное управление (только когда процесс не запущен)
    MANUAL_HEATER_ON,
    MANUAL_HEATER_OFF,
    MANUAL_VALVE_WATER_OPEN,
    MANUAL_VALVE_WATER_CLOSE,
    MANUAL_VALVE_HEAD_OPEN,
    MANUAL_VALVE_HEAD_CLOSE,
    MANUAL_VALVE_BODY_OPEN,
    MANUAL_VALVE_BODY_CLOSE,
    MANUAL_MIXER_ON,
    MANUAL_MIXER_OFF,
    
    // Команды для Web калибровки
    IDENTIFY_TSA,
    IDENTIFY_AQUA,
    IDENTIFY_TSAR,
    IDENTIFY_TANK,
    CANCEL_CALIBRATION,
    FINISH_CALIBRATION,
    
    // Команды мастера калибровки клапанов
    CALIB_START_DRY,           // Начать пролив (10 сек)
    CALIB_START_FLUSH,         // Этап 2.2: слив линии (цикл 1с/1с, жидкость НЕ в мерную ёмкость)
    CALIB_START_CAPACITY,      // Начать измерение capacity (60 сек, цикл 1с/1с)
    CALIB_SAVE_ANYWAY,         // Этап 2.2: сохранить недостоверный замер по решению оператора
    CALIB_REDOMEASURE,         // Этап 2.2: повторить замер после sanity-предупреждения
    CALIB_SET_VOLUME,          // Ввести измеренный объём
    CALIB_CANCEL,              // Отмена калибровки
    // А06. Передаём номер показанного вопроса в param. Другие диалоги не затрагиваем.
    SENSOR_CONTINUE,
    SENSOR_FINISH,
    SENSOR_SAVE_ADDRESS, SENSOR_CANCEL_SEARCH,
    CALIB_COMMIT, CALIB_DISCARD  // Только с итоговой таблицы
};

// ==================== ОТВЕТЫ PROCESSENGINE ====================
enum class EngineResponse {
    // Результат выполнения
    OK,
    ERROR_BUSY,             // Уже запущен другой процесс
    ERROR_NO_PROCESS,       // Нет активного процесса для команды
    ERROR_INVALID_STATE,    // Команда недопустима в текущем состоянии
    ERROR_EMERGENCY,        // Система в аварийном состоянии
    
    // Требуется показать UI-состояние
    SHOW_WATER_TEST,
    SHOW_REPLACEMENT,
    SHOW_GOLOVY_OK,
    SHOW_VALVE_CAL,
    SHOW_SET_PW_AS,
    
    // Навигация
    SHOW_PROCESS_SCREEN,
    SHOW_PROCESS_MENU,      // НОВОЕ: Возврат в меню процесса
    SHOW_MAIN_MENU,
    
    // Аварии
    SHOW_EMERGENCY_SCREEN,
    
    // Ручное управление
    MANUAL_MODE_ENABLED,
    MANUAL_MODE_DISABLED
};

// ==================== КОНФИГУРАЦИОННЫЕ СТРУКТУРЫ ====================

// Общая глобальная конфигурация (меню SETTINGS)
// ПРИМЕЧАНИЕ (аудит): рабочая структура — SystemConfig (preferences.h). Эта
// структура в коде не используется. Дефолт tsaLimit согласован с рабочим
// диапазоном 40-55 °C (решение автора по Q1).
struct GlobalConfig {
    float tsaLimit = 45.0f;          // Макс. температура TSA (рабочий диапазон 40-55 °C)
    float boxMaxTemp = 45.0f;        // Макс. температура бокса
    int vreacDelay = 300;            // Время аварийной задержки (сек)
    float razgonTemp = 60.0f;        // Температура разгона
    int checkWifiInterval = 5;       // Интервал проверки WiFi (мин)
    bool wifiEnabled = true;         // Включить WiFi
    bool telegramEnabled = true;     // Включить уведомления
    bool soundEnabled = true;        // Включить звук
    int timezoneOffset = 3;          // Часовой пояс (UTC+3)
    bool use24hFormat = true;        // 24-часовой формат времени
    bool autoSyncTime = true;        // Автосинхронизация времени
    float pressureCorrection = 0.0f; // Коррекция давления
};

// Конфигурация процесса DIST (меню DIST_SETUP)
struct DistConfig {
    float bakStopTemp = 98.0f;       // Температура остановки бака
    float midtermTemp = 92.0f;       // Температура смены посуды
    bool useValve = true;            // Использовать клапан отбора
    bool fullPower = false;          // Полная мощность ТЭНа
    bool mixerEnabled = false;       // Включить мешалку
    int mixerOnTime = 60;            // Время работы мешалки (сек)
    int mixerOffTime = 180;          // Время паузы мешалки (сек)
    bool useHeadValve = false;       // Использовать клапан голов
    int headCollectTime = 10;        // Время сбора голов (мин)
    bool autoStop = false;           // Автоостановка при достижении крепости
    float stopStrength = 40.0f;      // Крепость для автоостановки
};

// ПРИМЕЧАНИЕ (аудит, этап 3): мёртвая структура RectConfig удалена.
// Рабочая конфигурация — SystemConfig (preferences.h): в ней хранились
// те же поля с ДРУГИМИ дефолтами и единицами — «ловушка для будущих правок».
// ==================== МЕЖЗАДАЧНАЯ ОЧЕРЕДЬ КОМАНД ====================
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

// Результат меняет только движок, запись принадлежит веб-задаче до освобождения.
struct CommandReceipt {
    char id[33]{};
    uint32_t receivedMs = 0;
    std::atomic<int> result{-1};
};

// А33. Данные не копируются как String через FreeRTOS. Запись принадлежит
// облачной задаче до публикации результата движком, местные команды её не используют.
struct CloudOrder {
    CommandReceipt reply;
    char boot[17]{}, run[28]{}, startId[25]{}, name[65]{};
    uint32_t visit = 0;
    uint32_t requestMs = 0; // До запроса к серверу, включая время обратного пути.
    uint32_t remainingMs = 0;
    static constexpr int EXPIRED = 101, STALE = 102, FULL = 103;
};

struct CommandMessage {
    CloudOrder* cloudOrder = nullptr;
    CommandReceipt* receipt = nullptr;
    uint32_t cloudVersion = 0; // 0 — местная команда, не зависит от обмена с сервером.
    uint32_t queuedMs = 0;
    uint32_t generation = 0;
    UiCommand command;
    int param = 0;
    int measurementId = 0;
    int measuredValve = 0; // Номер клапана передаём вместе с объёмом до исполнения.
    
    CommandMessage() : command(UiCommand::NONE), param(0) {}
    CommandMessage(UiCommand cmd, int p) : command(cmd), param(p) {}
};

// Глобальная очередь: AppNetwork (Core 0) → loop() (Core 1)
// Объявляем extern, определяем в .ino
extern QueueHandle_t commandQueue;
bool enqueueCommand(CommandMessage msg);
void commandDequeued(const CommandMessage& msg);
void invalidateQueuedStarts();
bool outdatedStart(const CommandMessage& msg);
#endif // PROCESS_COMMON_H