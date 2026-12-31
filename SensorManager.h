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

// Одинаковые результаты разных измерений допустимы. Фильтр остаётся медианой трёх.
constexpr uint8_t DS_RECOVERY_READS = 3;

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

        // Первый замер при включении разрешён сразу. После отказа нужна серия из трёх.
        bool received = false;
        bool recovering = false;
        uint8_t goodReads = 0;
        // Причина для отказа пуска. Сам допуск по-прежнему определяет isReady().
        const char* unavailable = "NO DATA";
        void loseReading(const char* cause = "STALE") {
            unavailable = cause;
            isConnected = false;
            recovering = true;
            goodReads = 0;
        }

        // === Этап 1: счётчики диагностики (в веб через /api/status "sig") ===
        unsigned long rejectedTotal = 0;      // отбросы — всего. Гейт убран в Сессии 41,
                                              // счётчик сохранён для совместимости
                                              // /api/status и портретной страницы: теперь всегда 0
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
    void finishSearch(const char* reason);
    bool webSearch = false; // Владелец нужен, чтобы LCD не отменил чужой поиск.
    bool awaitSensorPoll = false; // Не запускать процесс по данным до поиска.
    
    void updateSensorData();
    float applySignalGuards(int index, float rawTemp);
    void loadAddressesFromConfig();
    // А08. Найденный адрес не меняет настройки до успешной записи.
    DeviceAddress candidate = {};
    bool pendingAddress = false;
    bool verifyingAddress = false;
    bool addressKnown[MAX_CALIBRATION_DEVICES] = {};
    bool missing[MAX_CALIBRATION_DEVICES] = {};
    uint32_t lostAt[MAX_CALIBRATION_DEVICES] = {};
    bool freeAddress(const uint8_t* addr) const;
    float scanReading(int slot);
    bool saveCandidate();
    bool expired() const;
    int result = SEARCH_IDLE;
    bool lastWeb = false;
    
    SensorManager() : oneWire(ONE_WIRE_BUS), sensors(&oneWire) {}
    
public:
    static SensorManager* getInstance();
    
    void begin();
    void update();
    
    unsigned long lastReadingMs(SensorIndex index) const { return sensorData[index].lastValidRead; }
    float getTemperature(SensorIndex index);
    bool isConnected(SensorIndex index);
    bool isReady(SensorIndex index) const;
    const char* startProblem(SensorIndex index) const;

    // === Этап 1: счётчики качества сигнала (для /api/status и мониторинга) ===
    unsigned long getRejectedTotal(SensorIndex index); // отбросов — всего (гейт убран в С41, всегда 0)
    // Данные измерения переносятся в снимок вместе с температурой.
    void copyReading(SensorIndex index, ::SensorData::TempSensor& dest) const;
    
    float getTSA();
    float getAQUA();
    float getTSAR();
    float getTANK();
    
    bool isTSAConnected();
    bool isAQUAConnected();
    bool isTSARConnected();
    bool isTANKConnected();
    
    // === НОВЫЙ МЕТОД ===
    // Для LCD успех означает запись, для веба — ожидание подтверждения.
    bool checkCalibrationDelta(SensorIndex index, DeviceAddress& foundAddr);
    // ===================
    
    bool startCalibration(SensorIndex index, bool fromWeb = false);
    bool searchActive() const { return verifyingAddress || calibScanPending || sensorData[calibScanTarget].calibrationInProgress; }
    bool waitingForPoll() const { return awaitSensorPoll; }
    bool searchFromWeb() const { return searchActive() && webSearch; }
    bool checkCalibration(SensorIndex index, DeviceAddress& foundAddr); // Оставим для Web
    void cancelCalibration(SensorIndex index);
    bool confirmCalibrationSave(SensorIndex index);
    int searchResult() const { return result; }
    int webResult() const { return lastWeb ? result : SEARCH_IDLE; }
    void discardCandidate(const char* reason);
    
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