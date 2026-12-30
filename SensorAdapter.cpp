#include "SensorAdapter.h"
#include "config.h"
#include "common.h"
#include <Arduino.h>
#include "SDLogger.h" // Подключаем заголовок логера

extern SDLogger logger; // Объявляем, что переменная logger существует глобально где-то в другом месте

// ==================== ИНИЦИАЛИЗАЦИЯ ====================

bool SensorAdapter::begin(SensorManager* dsManager, TwoWire* wire) {
    if (!dsManager) {
        Serial.println("[SensorAdapter] ERROR: DS18B20 manager is null!");
        logger.log("[SensorAdapter] ERROR: DS18B20 manager is null!");
        return false;
    }
    
    this->dsManager = dsManager;
    
    // DS18B20 manager уже должен быть инициализирован
    Serial.println("[SensorAdapter] DS18B20 manager initialized");
    logger.log("[SensorAdapter] DS18B20 manager initialized");
    
    // Инициализация BME280 (этап 6: вынесена в initBME() для повторных попыток)
    bmeWire = wire;            // Запоминаем шину — понадобится при восстановлении
    lastBmeAddress = 0x77;
    bmeInitialized = initBME();
    // При запуске сообщаем адрес найденного датчика отдельно от готовности данных.
    if (bmeInitialized) {
        logger.log(lastBmeAddress == 0x77 ? "BME280 found at 0x77, waiting for data" :
                                           "BME280 found at 0x76, waiting for data");
    }
    bmeFault = bmeInitialized ? 0 : ABSENT_AT_BOOT;
    currentData.bmeReadAt = 0;
    
    
    // Инициализация структуры данных
    currentData.tsa.name = "TSA";
    currentData.aqua.name = "AQUA";
    currentData.tsar.name = "TSAR";
    currentData.tank.name = "TANK";
    
    // Начальные значения
    lastDS18B20Update = 0;
    lastBME280Update = 0;
    
    // Инициализируем значения
    currentData.tsa.value = -127.0f;
    currentData.aqua.value = -127.0f;
    currentData.tsar.value = -127.0f;
    currentData.tank.value = -127.0f;
    boxSample = false;
    currentData.boxTemp = -127.0f;
    currentData.pressure = 0.0f;
    currentData.humidity = 0.0f;
    currentData.bmeStatus = SensorStatus::NOT_FOUND;
    
    Serial.println("[SensorAdapter] Initialization complete");
    Serial.print("  - DS18B20 sensors found: ");
    logger.log("[SensorAdapter] Initialization complete");
    
    Serial.println(dsManager->getDiscoveredCount());
    Serial.print("  - BME280: ");
    Serial.println(bmeInitialized ? "FOUND, waiting for data" : "NOT FOUND");
    
    return true;
}

// ==================== BME280: ИНИЦИАЛИЗАЦИЯ/ВОССТАНОВЛЕНИЕ (этап 6) ====
// В Adafruit BME280 2.3.0 после ответа на адрес библиотека записывает в
// _sensorID один байт. Метка -1 отличает пропуск чтения от старого ID и от 0xFF.
// Возвращаем ровно результат begin(). Вывод идёт только в USB, без записи на SD.
bool SensorAdapter::DiagnosticBME280::beginWithTrace(uint8_t address, TwoWire* wire) {
    _sensorID = -1;
    const bool ready = Adafruit_BME280::begin(address, wire);
    // Ошибка чтения ID тоже может дать неверный байт. Причину по нему не угадываем.
    const char* result = ready ? "INIT_OK" : (_sensorID == -1 ? "NO_ACK" : "ID_CHECK_FAILED");
    Serial.printf("[BME280] ms=%lu addr=0x%02X %s\n", millis(), static_cast<unsigned>(address), result);
    return ready;
}

// Выделено из begin(), чтобы вызывать ПОВТОРНО при отвале датчика
// (ретрай раз в 30 секунд из update()). Возвращает true при успехе.
bool SensorAdapter::initBME() {
    // А12. Если знакомый адрес не ответил, проверяем второй. Повторы не дублируют журнал.
    if (!bme.beginWithTrace(lastBmeAddress, bmeWire)) {
        const uint8_t other = lastBmeAddress == 0x77 ? 0x76 : 0x77;
        if (!bme.beginWithTrace(other, bmeWire)) return false;
        lastBmeAddress = other;
    }
    // Настройка BME280
    bme.setSampling(
        Adafruit_BME280::MODE_NORMAL,
        Adafruit_BME280::SAMPLING_X1,
        Adafruit_BME280::SAMPLING_X1,
        Adafruit_BME280::SAMPLING_X1,
        Adafruit_BME280::FILTER_OFF,
        Adafruit_BME280::STANDBY_MS_1000
    );
    Serial.println("[SensorAdapter] BME280 initialized successfully");
    // Обнаружение ещё не подтверждает восстановление показаний.
    return true;
}

// ==================== ОСНОВНОЙ ЦИКЛ ====================

void SensorAdapter::update() {
    unsigned long currentTime = millis();
    
    // Обновление DS18B20 (каждую секунду)
    if (currentTime - lastDS18B20Update >= DS18B20_UPDATE_INTERVAL) {
        updateDS18B20Data();
        lastDS18B20Update = currentTime;
    }
    
    // Обновление BME280 (каждые 2 секунды)
    if (bmeInitialized && (currentTime - lastBME280Update >= BME280_UPDATE_INTERVAL)) {
        updateBME280Data();
        lastBME280Update = currentTime;
    }
    // === Этап 6: автоматическое ВОССТАНОВЛЕНИЕ BME280 ===
    // Как было: если BME отсутствовал при старте или отвалился после ошибки
    // чтения (bmeInitialized=false), он никогда не проверялся снова —
    // давление/влажность оставались «замороженными» до перезагрузки.
    // Теперь: раз в 30 сек пробуем инициализировать заново. При успехе
    // датчик сам вернётся в работу без перезагрузки устройства.
    if (!bmeInitialized && (currentTime - lastBmeRetryMs >= 30000)) {
        lastBmeRetryMs = currentTime;
        // Возобновляем опрос. До следующего чтения старый комплект остаётся недостоверным.
        bmeInitialized = initBME();
        if (bmeInitialized) lastBME280Update = millis();
    }
    
    // Обновление общей структуры данных
    updateCurrentDataStruct();
}

// ==================== МЕТОДЫ ЧТЕНИЯ ДАТЧИКОВ ====================

float SensorAdapter::getBME280Temperature() {
    if (!bmeInitialized) return -127.0f;
    float temp = bme.readTemperature();
    return isnan(temp) ? -127.0f : temp;
}

float SensorAdapter::getBME280Pressure() {
    if (!bmeInitialized) return 0.0f;
    float pressure = bme.readPressure();
    return isnan(pressure) ? 0.0f : pressure / 100.0F; // Па -> гПа
}

float SensorAdapter::getBME280Humidity() {
    if (!bmeInitialized) return 0.0f;
    float humidity = bme.readHumidity();
    return isnan(humidity) ? 0.0f : humidity;
}

float SensorAdapter::getDS18B20Temperature(SensorIndex index) {
    if (!dsManager) return -127.0f;
    
    switch (index) {
        case SENSOR_TSA:
            return dsManager->getTSA();
        case SENSOR_AQUA:
            return dsManager->getAQUA();
        case SENSOR_TSAR:
            return dsManager->getTSAR();
        case SENSOR_TANK:
            return dsManager->getTANK();
        default:
            return -127.0f;
    }
}

// ==================== ОБНОВЛЕНИЕ ДАННЫХ ====================

void SensorAdapter::updateDS18B20Data() {
    if (!dsManager) return;
    
    // Обновление данных в менеджере
    dsManager->update();
}

void SensorAdapter::updateBME280Data() {
    if (!bmeInitialized) return;
    
    // А12. Библиотека не возвращает признак ошибки передачи при чтении регистров.
    // При отсутствии ответа не подставляем случайные числа вместо измерений.
    bmeWire->beginTransmission(lastBmeAddress);
    if (bmeWire->endTransmission() != 0) {
        bmeFault = NO_REPLY;
        boxSample = bmeInitialized = false;
        return;
    }
    const float temp = bme.readTemperature();
    const float pressure = bme.readPressure();
    const float humidity = bme.readHumidity();

    // Рабочие диапазоны Bosch BME280. Порог перегрева BOX проверяет отдельно движок.
    bmeFault = 0;
    if (!isfinite(temp) || temp < -40 || temp > 85) bmeFault |= BAD_BOX;
    if (!isfinite(pressure) || pressure < 30000 || pressure > 110000) bmeFault |= BAD_PRESSURE;
    if (!isfinite(humidity) || humidity < 0 || humidity > 100) bmeFault |= BAD_HUMIDITY;
    boxSample = bmeFault == 0;
    if (!boxSample) {
        // Для ранее принятой поправки сохраняем последний полный комплект без изменения даты.
        bmeInitialized = false;
        return;
    }

    currentData.bmeReadAt = millis();
    currentData.boxTemp = temp;
    currentData.pressure = pressure / 100.0F; // Па -> гПа
    currentData.humidity = humidity;
}

void SensorAdapter::updateCurrentDataStruct() {
    currentData.timestamp = millis();
    
    if (dsManager) {
        // Число, время и состояние относятся к одному чтению конкретного датчика.
        dsManager->copyReading(SENSOR_TSA, currentData.tsa);
        dsManager->copyReading(SENSOR_AQUA, currentData.aqua);
        dsManager->copyReading(SENSOR_TSAR, currentData.tsar);
        dsManager->copyReading(SENSOR_TANK, currentData.tank);
    } else {
        currentData.tsa.status = SensorStatus::NOT_FOUND;
        currentData.aqua.status = SensorStatus::NOT_FOUND;
        currentData.tsar.status = SensorStatus::NOT_FOUND;
        currentData.tank.status = SensorStatus::NOT_FOUND;
    }
    
    if (boxSample) {
        currentData.bmeStatus = SensorStatus::OK;
    } else {
        currentData.bmeStatus = SensorStatus::NOT_FOUND;
    }
}

// ==================== СТАТУС СИСТЕМЫ ====================

bool SensorAdapter::isAnySensorFailed() const {
    // Проверка DS18B20
    bool dsFailed = (currentData.tsa.status == SensorStatus::OFF ||
                    currentData.aqua.status == SensorStatus::OFF ||
                    currentData.tsar.status == SensorStatus::OFF ||
                    currentData.tank.status == SensorStatus::OFF);
    
    // Проверка BME280
    bool bmeFailed = bmeFault != 0;
    
    return dsFailed || bmeFailed;
}

String SensorAdapter::getSensorStatusString() const {
    String status = "Sensors: ";
    
    status += "DS[";
    status += sensorStatusToString(currentData.tsa.status) + " ";
    status += sensorStatusToString(currentData.aqua.status) + " ";
    status += sensorStatusToString(currentData.tsar.status) + " ";
    status += sensorStatusToString(currentData.tank.status);
    status += "] ";
    
    status += "BME[";
    status += sensorStatusToString(currentData.bmeStatus);
    status += "]";
    
    return status;
}

String SensorAdapter::sensorStatusToString(SensorStatus status) const {
    switch (status) {
        case SensorStatus::OK: return "OK";
        case SensorStatus::OFF: return "OFF";
        case SensorStatus::NOT_FOUND: return "NF";
        case SensorStatus::N_USE: return "NU";
        default: return "??";
    }
}

// ==================== УТИЛИТЫ ====================

float SensorAdapter::calculateDewPoint(float temp, float humidity) const {
    if (temp < 0.1 || humidity < 0.1) return 0.0;
    
    float a = 17.27;
    float b = 237.7;
    float gamma = (a * temp) / (b + temp) + log(humidity / 100.0);
    return (b * gamma) / (a - gamma);
}

float SensorAdapter::calculateHeatIndex(float temp, float humidity) const {
    if (temp < 20.0) return temp;
    
    float c1 = -8.78469475556;
    float c2 = 1.61139411;
    float c3 = 2.33854883889;
    float c4 = -0.14611605;
    float c5 = -0.012308094;
    float c6 = -0.0164248277778;
    float c7 = 0.002211732;
    float c8 = 0.00072546;
    float c9 = -0.000003582;
    
    float T = temp;
    float R = humidity;
    
    return c1 + c2*T + c3*R + c4*T*R + c5*T*T + c6*R*R + c7*T*T*R + c8*T*R*R + c9*T*T*R*R;
}

float SensorAdapter::pressureToAltitude(float pressure, float seaLevelPressure) const {
    if (pressure <= 0) return 0.0;
    
    return 44330.0 * (1.0 - pow(pressure / seaLevelPressure, 0.1903));
}