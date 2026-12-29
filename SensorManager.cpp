#include "SensorManager.h"
#include "SDLogger.h"

SensorManager* SensorManager::instance = nullptr;

SensorManager* SensorManager::getInstance() {
    if (!instance) instance = new SensorManager();
    return instance;
}

// === Этап 1: полный сброс фильтра (медианы) после потери датчика ===
// Без сброса после переподключения медиана 1-2 цикла показывала бы
// СТАРЫЕ температуры (например 92C) вместо новых (20C) — показания
// «сходили бы с ума» после каждого обрыва шины. resetFilter даёт
// фильтру собраться заново с чистого листа.
void SensorManager::SensorData::resetFilter() {
    filteredTemperature = -127.0f;
    medianIndex = 0;
    medianFilled = false;
    memset(medianBuffer, 0, sizeof(medianBuffer));
}

// === Этап 1: сигнальные гарды одного сырого отсчёта ===
// Пайплайн: сырой DS18B20 -> медиана-3 (анти-выброс) -> итоговое
// значение (filteredTemperature). Каждый валидный отсчёт принимается
// всегда (гейт правдоподобия убран в Сессии 41: вешал визуал и
// управление на устойчивых реальных сдвигах — история в шапке
// SensorManager.h; скользящее среднее убрано там же, решение автора).
float SensorManager::applySignalGuards(int index, float rawTemp) {
    SensorData& sd = sensorData[index];

    // --- 1) МЕДИАНА-3: сырой отсчёт в кольцевой буфер, берём середину окна ---
    // Одиночный выброс исчезает полностью: из трёх последних замеров он
    // один, середина отсортированного окна остаётся корректной. Устойчивое
    // изменение проходит целиком на 2-м замере (два новых из трёх).
    sd.medianBuffer[sd.medianIndex] = rawTemp;
    sd.medianIndex = (sd.medianIndex + 1) % MEDIAN_WINDOW;
    if (!sd.medianFilled && sd.medianIndex == 0) sd.medianFilled = true;
    float window[MEDIAN_WINDOW];
    int n = sd.medianFilled ? MEDIAN_WINDOW : sd.medianIndex;
    if (n < 1) n = 1;  // первый отсчёт после сброса
    for (int i = 0; i < n; i++) window[i] = sd.medianBuffer[i];
    // Сортировка вставками: n <= 3, стоимость копеечная даже на ядре 1
    for (int i = 1; i < n; i++) {
        float key = window[i];
        int j = i - 1;
        while (j >= 0 && window[j] > key) { window[j + 1] = window[j]; j--; }
        window[j + 1] = key;
    }
    float candidate = window[n / 2];
    // Итоговое значение пишем сразу — его в один и тот же момент читают
    // движок (охрана/этапы/клапан), LCD и веб-плашки.
    sd.filteredTemperature = candidate;

    return candidate;
}

void SensorManager::begin() {
    sensors.begin();
    sensors.setWaitForConversion(false);
    loadAddressesFromConfig();
    sensorsInitialized = true;
    Serial.println("SensorManager initialized");
}

void SensorManager::update() {
    if (!sensorsInitialized) return;

    // Обнаруживаем просрочку даже при приостановке обычного опроса.
    const uint32_t checkAt = millis();
    for (auto& sd : sensorData) {
        if (sd.isConnected && !dsFresh(checkAt, sd.lastValidRead)) sd.loseReading();
    }

    // А07. Срок проверяет сам контроллер, даже если меню или браузер закрыты.
    if (searchActive() && (configManager.isProcessRunning() ||
        (!calibScanPending && checkAt - sensorData[calibScanTarget].calibrationStartTime >= CALIBRATION_TIMEOUT))) {
        finishSearch(configManager.isProcessRunning() ? "process active" : "timeout");
    }

    // === Этап 6: ожидание завершения асинхронного скана калибровки ===
    // Пока идёт конвертация скана (~800 мс), обычный опрос приостановлен:
    // его requestTemperatures() перезапустил бы нашу конвертацию.
    if (calibScanPending) {
        if (millis() - calibScanRequestTime >= 800) {
            finishCalibScan();  // Конвертация готова — читаем результаты шины
        }
        return;
    }
    
    // Не обновляем обычные данные пока идёт калибровка (чтобы не сбивать тайминги)
    for (int i = 0; i < SENSOR_COUNT; i++) {
        if (sensorData[i].calibrationInProgress) return;
    }
    
    unsigned long currentTime = millis();
    if (currentTime - lastUpdateTime < UPDATE_INTERVAL) return;  
    
    if (!conversionInProgress) {
        sensors.requestTemperatures();
        lastConversionStart = currentTime;
        conversionInProgress = true;
    } else if (currentTime - lastConversionStart >= 800) { 
        updateSensorData();
        // Только новый обычный опрос снимает запрет. Готовность каждого
        // канала (включая три замера после обрыва) проверяется отдельно.
        awaitSensorPoll = false;
        conversionInProgress = false;
        lastUpdateTime = currentTime;
    }
}

void SensorManager::loadAddressesFromConfig() {
    SystemConfig& cfg = configManager.getConfig();
    uint8_t* addresses[] = { cfg.tsaAddress, cfg.aquaAddress, cfg.tsarAddress, cfg.tankAddress };
    const char* sensorNames[] = {"TSA", "AQUA", "TSAR", "TANK"};
    
    for (int i = 0; i < SENSOR_COUNT; i++) {
        bool hasAddress = false;
        for (int j = 0; j < 8; j++) { if (addresses[i][j] != 0) { hasAddress = true; break; } }
        
        if (hasAddress) {
            memcpy(sensorData[i].address, addresses[i], 8);
            sensorData[i].isCalibrated = true;
            Serial.print("Loaded address for "); Serial.print(sensorNames[i]); Serial.print(": ");
            for (int j = 0; j < 8; j++) { if (addresses[i][j] < 16) Serial.print("0"); Serial.print(addresses[i][j], HEX); if (j < 7) Serial.print(":"); }
            Serial.println();
        } else {
            Serial.print(sensorNames[i]); Serial.println(": no address stored");
        }
    }
}

void SensorManager::updateSensorData() {
    for (int i = 0; i < SENSOR_COUNT; i++) {
        auto& sd = sensorData[i];
        if (!sd.isCalibrated) continue;
        const float raw = sensors.getTempC(sd.address);
        const uint32_t now = millis();
        // Запоздалый результат не должен скрывать пропущенный интервал.
        if (sd.received && !dsFresh(now, sd.lastValidRead)) sd.loseReading();
        if (!dsFresh(now, lastConversionStart)) {
            sd.loseReading();
            continue;
        }
        if (raw != DEVICE_DISCONNECTED_C && raw >= -55.0f && raw <= 125.0f) {
            sd.isConnected = true;
            sd.received = true;
            sd.lastValidRead = now;
            applySignalGuards(i, raw);
            // Считаем только новые чтения. Повторный вывод снимка сюда не попадает.
            if (sd.recovering && ++sd.goodReads >= DS_RECOVERY_READS) sd.recovering = false;
        } else {
            sd.loseReading();
            if (uint32_t(now - sd.lastValidRead) > 5000) {
                // Этап 1: сбрасываем фильтр (медиану), чтобы после
                // переподключения он не показывал старые температуры.
                sensorData[i].resetFilter();
            }
        }
    }
}

// Оба интерфейса используют одну шину. Второй запрос не трогает первый.
bool SensorManager::startCalibration(SensorIndex index, bool fromWeb) {
    if (index >= SENSOR_COUNT) return false;
    if (configManager.isProcessRunning() || searchActive()) {
        logger.log(configManager.isProcessRunning() ? "LCD: search rejected, process active" :
                                                      "LCD: search rejected, search active");
        return false;
    }

    // 2. Этап 6: скан шины теперь НЕ блокирует ядро 1 на ~750 мс.
    // Как было: setWaitForConversion(true) + requestTemperatures()
    // останавливали loop() на время конвертации всех датчиков. Теперь
    // запрос асинхронный, а чтение результатов происходит в update()
    // через 800 мс (finishCalibScan). Счётчик устройств берём из
    // последнего сканирования адресов — он не требует конвертации.
    calibDeviceCount = sensors.getDeviceCount();
    if (calibDeviceCount == 0) {
        logger.log("DS18B20: search rejected, no devices");
        return false;
    }
    if (calibDeviceCount > MAX_CALIBRATION_DEVICES) calibDeviceCount = MAX_CALIBRATION_DEVICES;

    // Запускаем конвертацию асинхронно и выходим сразу
    sensors.setWaitForConversion(false);
    sensors.requestTemperatures();
    calibScanRequestTime = millis();
    calibScanPending = true;
    calibScanTarget = index;
    webSearch = fromWeb;
    conversionInProgress = false; // Скан заменил обычную конвертацию.
    awaitSensorPoll = true;
    const char* names[] = {"TSA", "AQUA", "TSAR", "TANK"};
    logger.log(String("DS18B20: search ") + names[index] +
               (fromWeb ? " WEB" : " LCD") + ", polling suspended");

    Serial.println("[Calibration] Async bus scan started...");
    Serial.print("Calibration started for slot "); Serial.println(index);
    return true;
}

// === Этап 6: чтение результатов скана шины (вызывается из update()) ===
void SensorManager::finishCalibScan() {
    calibScanPending = false;

    // Конвертация завершена — чтение адресов и температур мгновенное
    for (int i = 0; i < calibDeviceCount; i++) {
        sensors.getAddress(calibInitialAddrs[i], i);
        calibInitialTemps[i] = sensors.getTempCByIndex(i);
        
        Serial.print("  Dev "); Serial.print(i); 
        Serial.print(" Addr: ");
        for(int j=0; j<8; j++) { Serial.print(calibInitialAddrs[i][j], HEX); Serial.print(":"); }
        Serial.print(" T: "); Serial.println(calibInitialTemps[i]);
    }

    // Запускаем таймер калибровки (дальше — обычный поток проверки дельты)
    sensorData[calibScanTarget].calibrationInProgress = true;
    sensorData[calibScanTarget].calibrationStartTime = millis();
}

// === НОВЫЙ МЕТОД: Проверка дельты для LCD (без диалогов) ===
bool SensorManager::checkCalibrationDelta(SensorIndex index, DeviceAddress& foundAddr) {
    if (index >= SENSOR_COUNT || index != calibScanTarget || !sensorData[index].calibrationInProgress) return false;

    // Не сохранять после истечения срока, в том числе между опросами шины.
    if (configManager.isProcessRunning() ||
        millis() - sensorData[index].calibrationStartTime >= CALIBRATION_TIMEOUT) {
        finishSearch(configManager.isProcessRunning() ? "process active" : "timeout");
        return false;
    }

    // === Этап 6: неблокирующая проверка дельты ===
    // Как было: каждый вызов делал БЛОКИРУЮЩУЮ конвертацию (~750 мс),
    // замораживая интерфейс на каждую проверку. Теперь: первый вызов
    // запускает конвертацию асинхронно и возвращает false; результаты
    // читаем вызовами позже (опрос идёт раз в секунду — к тому моменту
    // конвертация гарантированно готова).
    if (!calibCheckPending) {
        sensors.setWaitForConversion(false);
        sensors.requestTemperatures();
        calibCheckRequestTime = millis();
        calibCheckPending = true;
        return false;  // Результат будет готов на следующем опросе
    }
    if (millis() - calibCheckRequestTime < 800) {
        return false;  // Конвертация ещё идёт — опрос без блокировки
    }
    calibCheckPending = false;  // Конвертация готова, читаем ниже

    Serial.print("[CalibCheck] ");
    
    float maxDelta = 0;
    int maxDeltaIdx = -1;

    for (int i = 0; i < calibDeviceCount; i++) {
        float currentTemp = sensors.getTempCByIndex(i);
        float delta = currentTemp - calibInitialTemps[i];
        
        Serial.print("D"); Serial.print(i); Serial.print("="); Serial.print(delta, 1); Serial.print(" ");

        if (delta > CALIBRATION_TEMP_INCREASE) {
            // Нашли нагретый. Проверим, не занят ли он уже другим слотом
            bool alreadyUsed = false;
            for (int j = 0; j < SENSOR_COUNT; j++) {
                if (j != index && sensorData[j].isCalibrated && 
                    memcmp(sensorData[j].address, calibInitialAddrs[i], 8) == 0) {
                    alreadyUsed = true;
                    break;
                }
            }
            
            if (!alreadyUsed && delta > maxDelta) {
                maxDelta = delta;
                maxDeltaIdx = i;
            }
        }
    }
    Serial.println();

    if (maxDeltaIdx != -1) {
        // НАЙДЕН!
        memcpy(foundAddr, calibInitialAddrs[maxDeltaIdx], 8);
        
        // Сохраняем сразу в слот
        memcpy(sensorData[index].address, foundAddr, 8);
        sensorData[index].isCalibrated = true;
        // Данные старого адреса не должны участвовать в фильтре нового.
        sensorData[index].resetFilter();

        // И сохраняем в EEPROM
        saveAddressToConfig(index);
        finishSearch("found");
        
        Serial.print("FOUND! Slot "); Serial.print(index); 
        Serial.print(" Delta: "); Serial.println(maxDelta);
        return true;
    }

    return false;
}

// Старый метод для Web (оставляем как есть или адаптируем)
bool SensorManager::checkCalibration(SensorIndex index, DeviceAddress& foundAddr) {
    // Для Web используем ту же логику, что и для LCD
    return checkCalibrationDelta(index, foundAddr);
}

// Один выход из поиска на любой фазе. Обычный опрос начнёт новую конвертацию.
void SensorManager::finishSearch(const char* reason) {
    sensorData[calibScanTarget].calibrationInProgress = false;
    calibScanPending = false;
    calibCheckPending = false;
    calibDeviceCount = 0;
    webSearch = false;
    logger.log(String("DS18B20: search ") + reason + ", polling resumed");
}

void SensorManager::cancelCalibration(SensorIndex index) {
    if (isCalibrating(index)) finishSearch("cancelled");
}

void SensorManager::confirmCalibrationSave(SensorIndex index) {
    // Не давать позднему подтверждению вмешаться в другой поиск или процесс.
    if (!searchActive() && !configManager.isProcessRunning()) saveAddressToConfig(index);
}

void SensorManager::saveAddressToConfig(SensorIndex index) {
    if (index >= SENSOR_COUNT || configManager.isProcessRunning() || !sensorData[index].isCalibrated) return;
    
    SystemConfig& cfg = configManager.getConfig();
    uint8_t* targetAddr = nullptr;
    int eepromAddr = 0;
    
    switch(index) {
        case SENSOR_TSA: targetAddr = cfg.tsaAddress; eepromAddr = ADDR_TSA_ADDRESS; break;
        case SENSOR_AQUA: targetAddr = cfg.aquaAddress; eepromAddr = ADDR_AQUA_ADDRESS; break;
        case SENSOR_TSAR: targetAddr = cfg.tsarAddress; eepromAddr = ADDR_TSAR_ADDRESS; break;
        case SENSOR_TANK: targetAddr = cfg.tankAddress; eepromAddr = ADDR_TANK_ADDRESS; break;
        default: return;
    }
    
    memcpy(targetAddr, sensorData[index].address, 8);
    configManager.saveSensorAddress(eepromAddr, sensorData[index].address);
    configManager.saveConfig();
    
    Serial.print("Saved address for sensor "); Serial.print(index); Serial.println(" to EEPROM");
}

// Геттеры
float SensorManager::getTemperature(SensorIndex index) { return (index < SENSOR_COUNT) ? sensorData[index].filteredTemperature : -127.0f; }
bool SensorManager::isConnected(SensorIndex index) { return (index < SENSOR_COUNT) ? sensorData[index].isConnected : false; }

// === Этап 1: счётчики качества сигнала для /api/status ===
unsigned long SensorManager::getRejectedTotal(SensorIndex index) { return (index < SENSOR_COUNT) ? sensorData[index].rejectedTotal : 0; }
bool SensorManager::isReady(SensorIndex index) const {
    if (index >= SENSOR_COUNT || awaitSensorPoll) return false;
    const auto& sd = sensorData[index];
    return sd.isCalibrated && sd.isConnected && !sd.recovering && sd.received
        && dsFresh(millis(), sd.lastValidRead);
}

void SensorManager::copyReading(SensorIndex index, ::SensorData::TempSensor& dest) const {
    const auto& sd = sensorData[index];
    dest.value = sd.filteredTemperature;
    dest.readAt = sd.lastValidRead;
    dest.received = sd.received;
    dest.confirmed = !sd.recovering;
    dest.consecutive = sd.recovering ? sd.goodReads : 0;
    dest.status = !sd.isCalibrated ? SensorStatus::NOT_FOUND :
        (sd.isConnected ? SensorStatus::OK : SensorStatus::OFF);
}

float SensorManager::getTSA() { return getTemperature(SENSOR_TSA); }
float SensorManager::getAQUA() { return getTemperature(SENSOR_AQUA); }
float SensorManager::getTSAR() { return getTemperature(SENSOR_TSAR); }
float SensorManager::getTANK() { return getTemperature(SENSOR_TANK); }
bool SensorManager::isTSAConnected() { return isConnected(SENSOR_TSA); }
bool SensorManager::isAQUAConnected() { return isConnected(SENSOR_AQUA); }
bool SensorManager::isTSARConnected() { return isConnected(SENSOR_TSAR); }
bool SensorManager::isTANKConnected() { return isConnected(SENSOR_TANK); }
bool SensorManager::isCalibrated(SensorIndex index) { return (index < SENSOR_COUNT) ? sensorData[index].isCalibrated : false; }
// Этап 6: во время асинхронного скана шины слот уже «калибруется» для меню —
// иначе меню показало бы NOT FND раньше, чем скан завершится
bool SensorManager::isCalibrating(SensorIndex index) {
    if (index >= SENSOR_COUNT) return false;
    if (calibScanPending && index == calibScanTarget) return true;
    return sensorData[index].calibrationInProgress;
}
float SensorManager::getCalibrationInitialTemp(SensorIndex index) { return (index < SENSOR_COUNT) ? sensorData[index].calibrationInitialTemp : -127.0f; }
unsigned long SensorManager::getCalibrationElapsed(SensorIndex index) { if (index >= SENSOR_COUNT || !sensorData[index].calibrationInProgress) return 0; return millis() - sensorData[index].calibrationStartTime; }
float SensorManager::getCurrentRawTemperature() { sensors.requestTemperatures(); if (sensors.getDeviceCount() > 0) return sensors.getTempCByIndex(0); return -127.0f; }
int SensorManager::getDiscoveredCount() { return sensors.getDeviceCount(); }
bool SensorManager::getDiscoveredAddress(int deviceIndex, DeviceAddress& addr) { if (deviceIndex < sensors.getDeviceCount()) return sensors.getAddress(addr, deviceIndex); return false; }
void SensorManager::resetCalibration(SensorIndex index) { if (index < SENSOR_COUNT) { sensorData[index].isCalibrated = false; memset(sensorData[index].address, 0, 8); } }