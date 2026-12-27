#ifndef SENSOR_MANAGER_H
#define SENSOR_MANAGER_H

#include <OneWire.h>
#include <DallasTemperature.h>
#include "config.h"
#include "preferences.h"  
#include "ProcessCommon.h" 

enum SensorIndex {
    SENSOR_TSA = 0,
    SENSOR_AQUA,
    SENSOR_TSAR,
    SENSOR_TANK,
    SENSOR_COUNT
};

// Окно медианы — из скольких последних замеров берём середину.
// 3 (Сессия 41, решение автора): одиночный сбой отбрасывается целиком,
// устойчивое изменение видно на 2-м замере (~3.6 с при цикле опроса 1.8 с).
#define MEDIAN_WINDOW 3
#define CALIBRATION_TEMP_INCREASE 5.0f  // ИЗМЕНЕНО: 5 градусов по вашему ТЗ
#define CALIBRATION_TIMEOUT 30000

// === Этап 1 (сигнальные гарды): анти-выброс и диагностика шины ===
// История: до Сессии 41 рядом со stale-детектором стоял «гейт
// правдоподобия» (|кандидат − фильтр| > SIGNAL_MAX_JUMP_C 3.0 C →
// отброс). Убран решением автора: гейт отказывался принимать УСТОЙЧИВЫЙ
// реальный сдвиг (прогрев датчика рукой +7 C — плашка замерзала на
// старом значении ~80 с, визуал и контур управления слепы), а серий
// мусорных отсчётов, от которых он должен был защищать, за весь прогон
// system5.log не было ни одной. Продолжение Сессии 41 (решение автора):
// скользящее среднее-5 убрано совсем — система и плашки читали ОДНО
// значение, а среднее растягивало устойчивое изменение до ~13 с. Итог
// для всех читателей (движок, LCD, веб) — медиана-3: одиночный выброс
// исчезает целиком, устойчивое изменение видно на 2-м замере (~3.6 с).
// stale-детектор (ниже) — только диагностика в лог/веб.
// «Подвисание» (stale): сырое значение 1-Wire не изменилось бит-в-бит
// дольше этого времени. Порог 120 с (Сессия 41, решение автора — В3):
// датчик в спокойной комнате законно показывает одно и то же дольше
// минуты (шаг точности DS18B20 — 0.0625 C, при ровной температуре он
// честно «не дрожит»). В system5.log при пороге 60 с все 16 эпизодов
// были ложными, 12 из 16 короче 120 с — теперь они в журнал не пишутся.
#define STALE_UNCHANGED_MS     120000UL

// Максимальное количество устройств на шине для сканирования
#define MAX_CALIBRATION_DEVICES 15

class SensorManager {
private:
    unsigned long lastConversionStart = 0;
    bool conversionInProgress = false;
    static SensorManager* instance;
    OneWire oneWire;
    DallasTemperature sensors;
    
    struct SensorData {
        // Итоговое значение датчика = медиана-3 (буфер ниже). Его читают
        // ВСЕ потребители: ProcessEngine (охрана, этапы, клапан), LCD и
        // веб-плашки — единый источник, система и плашки всегда показывают
        // одно и то же число.
        float filteredTemperature = -127.0f;
        bool isConnected = false;
        bool isCalibrated = false;
        DeviceAddress address;
        unsigned long lastValidRead = 0;

        // === Этап 1: буфер медианы-3 (анти-выброс) ===
        // Пайплайн отсчёта: сырой DS18B20 -> медиана-3 -> итоговое
        // значение (filteredTemperature выше). Скользящее среднее-5 и
        // гейт правдоподобия убраны в Сессии 41 (история — в шапке файла).
        float medianBuffer[MEDIAN_WINDOW];
        int medianIndex = 0;
        bool medianFilled = false;

        // === Этап 1: детектор подвисания (stale) ===
        // Сырое значение сравнивается бит-в-бит: живой датчик хотя бы
        // изредка «дрожит» на младший бит (0.0625 C) из-за шума.
        float lastRawTemp = -127.0f;          // последнее сырое значение
        unsigned long lastRawChangeMs = 0;    // millis() последнего изменения сырого
        unsigned long staleStartMs = 0;       // начало текущего эпизода (для длительности в логе)
        bool staleLogged = false;             // событие STALE записано (1 раз на эпизод)

        // === Этап 1: счётчики диагностики (в веб через /api/status "sig") ===
        unsigned long rejectedTotal = 0;      // отбросы — всего. Гейт убран в Сессии 41,
                                              // счётчик сохранён для совместимости
                                              // /api/status и портретной страницы: теперь всегда 0
        unsigned long staleEpisodes = 0;      // зафиксировано эпизодов подвисания
        
        // Для калибровки (индивидуальная логика остается для совместимости с Web)
        float calibrationInitialTemp = -127.0f;
        bool calibrationInProgress = false;
        unsigned long calibrationStartTime = 0;
        
        SensorData() {
            memset(address, 0, 8);
            memset(medianBuffer, 0, sizeof(medianBuffer));
        }
        // Полный сброс фильтра (медианы).
        // Вызывается при признании датчика отключённым (>5 с без валидных
        // данных): иначе после переподключения медиана 1-2 цикла показывала
        // бы СТАРЫЕ температуры (например 92C) вместо новых — показания
        // «сходили бы с ума» после каждого обрыва шины.
        void resetFilter();
    };
    
    SensorData sensorData[SENSOR_COUNT];
    unsigned long lastUpdateTime = 0;
    const unsigned long UPDATE_INTERVAL = 1000; 
    bool sensorsInitialized = false;

    // === НОВОЕ: Данные для сканирования всей шины при калибровке ===
    // Запоминаем начальную температуру всех найденных устройств
    float calibInitialTemps[MAX_CALIBRATION_DEVICES];
    DeviceAddress calibInitialAddrs[MAX_CALIBRATION_DEVICES];
    int calibDeviceCount = 0;
    // ==============================================================

    // === Этап 6: НЕБЛОКИРУЮЩАЯ калибровка (скан шины и проверка дельты) ===
    // Как было: startCalibration() и checkCalibrationDelta() делали блокирующую
    // конвертацию (~750 мс каждый вызов) — ядро 1 замирало, меню и процесс
    // подвисали. Теперь конвертация запускается асинхронно, а результаты
    // читаются в update()/следующем опросе, когда она гарантированно готова.
    bool calibScanPending = false;            // true = ждём окончания конвертации скана шины
    unsigned long calibScanRequestTime = 0;   // millis() запроса конвертации скана
    SensorIndex calibScanTarget = SENSOR_TSA; // какой слот калибруем
    bool calibCheckPending = false;           // true = ждём окончания конвертации проверки дельты
    unsigned long calibCheckRequestTime = 0;  // millis() запроса конвертации дельты
    // =====================================================================
    void finishCalibScan();
    
    void updateSensorData();
    // === Этап 1: сигнальные гарды одного сырого отсчёта ===
    // На входе — сырой DS18B20, на выходе — итоговое значение (медиана-3,
    // пишется в filteredTemperature). Параллельно ведёт stale-детектор
    // и счётчики диагностики. Гейт правдоподобия и скользящее среднее
    // убраны в Сессии 41 (решение автора — см. шапку).
    float applySignalGuards(int index, float rawTemp, unsigned long now);
    void loadAddressesFromConfig();
    void saveAddressToConfig(SensorIndex index);
    
    SensorManager() : oneWire(ONE_WIRE_BUS), sensors(&oneWire) {}
    
public:
    static SensorManager* getInstance();
    
    void begin();
    void update();
    
    unsigned long lastReadingMs(SensorIndex index) const { return sensorData[index].lastValidRead; }
    float getTemperature(SensorIndex index);
    bool isConnected(SensorIndex index);

    // === Этап 1: счётчики качества сигнала (для /api/status и мониторинга) ===
    unsigned long getRejectedTotal(SensorIndex index); // отбросов — всего (гейт убран в С41, всегда 0)
    unsigned long getStaleEpisodes(SensorIndex index); // эпизодов подвисания
    
    float getTSA();
    float getAQUA();
    float getTSAR();
    float getTANK();
    
    bool isTSAConnected();
    bool isAQUAConnected();
    bool isTSARConnected();
    bool isTANKConnected();
    
    // === НОВЫЙ МЕТОД ===
    // Возвращает true если найден нагретый датчик > 5 градусов
    bool checkCalibrationDelta(SensorIndex index, DeviceAddress& foundAddr);
    // ===================
    
    bool startCalibration(SensorIndex index);
    bool checkCalibration(SensorIndex index, DeviceAddress& foundAddr); // Оставим для Web
    void cancelCalibration(SensorIndex index);
    void confirmCalibrationSave(SensorIndex index);
    
    bool isCalibrated(SensorIndex index);
    bool isCalibrating(SensorIndex index);
    float getCalibrationInitialTemp(SensorIndex index);
    unsigned long getCalibrationElapsed(SensorIndex index);
    
    float getCurrentRawTemperature();
    int getDiscoveredCount();
    bool getDiscoveredAddress(int deviceIndex, DeviceAddress& addr);
    
    void resetCalibration(SensorIndex index);
};

#endif