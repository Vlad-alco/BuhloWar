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

    // А08. Закрытая страница не оставляет бессрочного разрешения на запись.
    if ((pendingAddress || searchActive()) && (configManager.isProcessRunning() || expired())) {
        const char* reason = configManager.isProcessRunning() ? "process active" : "timeout";
        if (searchActive()) finishSearch(reason);
        else discardCandidate(reason);
    }
    if (verifyingAddress) {
        if (millis() - calibCheckRequestTime >= 800) {
            const bool saved = dsFresh(millis(), calibCheckRequestTime) && saveCandidate();
            finishSearch(saved ? "saved" : "verification failed");
        }
        return;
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
        // А18. Пусты только однородные 00 и FF. Отдельные байты FF допустимы.
        bool allZero = true, allErased = true;
        for (int j = 0; j < 8; ++j) {
            allZero &= addresses[i][j] == 0;
            allErased &= addresses[i][j] == 0xFF;
        }
        const bool hasAddress = !allZero && !allErased;
        
        if (hasAddress) {
            memcpy(sensorData[i].address, addresses[i], 8);
            sensorData[i].isCalibrated = true;
            Serial.print("Loaded address for "); Serial.print(sensorNames[i]); Serial.print(": ");
            for (int j = 0; j < 8; j++) { if (addresses[i][j] < 16) Serial.print("0"); Serial.print(addresses[i][j], HEX); if (j < 7) Serial.print(":"); }
            Serial.println();
        } else {
            sensorData[i] = SensorData{}; // Повторная загрузка не оставляет показание старого слота.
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
            sd.loseReading(raw == DEVICE_DISCONNECTED_C ? "NO LINK" : "INVALID");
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
    discardCandidate("superseded");
    lastWeb = fromWeb;
    result = SEARCH_FAILED;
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
    result = SEARCH_RUNNING;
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

// Срок отсчитывается от получения исходных измерений, как в А07.
bool SensorManager::expired() const {
    return !calibScanPending &&
        millis() - sensorData[calibScanTarget].calibrationStartTime >= CALIBRATION_TIMEOUT;
}

static String addressText(const uint8_t* addr) {
    char text[17];
    for (int i = 0; i < 8; ++i) snprintf(text + 2*i, 3, "%02X", unsigned(addr[i]));
    return String(text);
}

static bool goodReading(float t) {
    return t >= -55.0f && t <= 125.0f; // Также исключает NaN и код обрыва −127.
}

// При повторном чтении используем физический адрес, даже если изменился порядок на шине.
float SensorManager::scanReading(int i) {
    const float value = sensors.getTempC(calibInitialAddrs[i]);
    if (goodReading(value)) {
        if (missing[i]) {
            logger.log(String("DS18B20: scan restored ") + addressText(calibInitialAddrs[i]) +
                       " ms=" + String(millis() - lostAt[i]));
            missing[i] = false;
        }
    } else {
        if (!missing[i]) {
            missing[i] = true;
            lostAt[i] = millis();
            logger.log(String("DS18B20: scan lost ") + addressText(calibInitialAddrs[i]));
        }
        // Нельзя сравнивать температуру после обрыва с показанием до него.
        calibInitialTemps[i] = DEVICE_DISCONNECTED_C;
    }
    return value;
}

void SensorManager::finishCalibScan() {
    calibScanPending = false;
    sensorData[calibScanTarget].calibrationStartTime = millis();
    if (!dsFresh(millis(), calibScanRequestTime)) {
        finishSearch("stale scan");
        return;
    }
    for (int i = 0; i < calibDeviceCount; ++i) {
        missing[i] = false;
        addressKnown[i] = sensors.getAddress(calibInitialAddrs[i], i);
        if (!addressKnown[i]) {
            logger.log(String("DS18B20: scan address error index=") + String(i));
            continue;
        }
        // Один и тот же адрес не должен считаться двумя разными кандидатами.
        for (int j = 0; j < i; ++j)
            if (addressKnown[j] && !memcmp(calibInitialAddrs[i], calibInitialAddrs[j], 8))
                addressKnown[i] = false;
        if (addressKnown[i]) calibInitialTemps[i] = scanReading(i);
    }
    sensorData[calibScanTarget].calibrationInProgress = true;
}

bool SensorManager::freeAddress(const uint8_t* addr) const {
    const auto& cfg = configManager.getConfig();
    const uint8_t* assigned[] = {cfg.tsaAddress, cfg.aquaAddress, cfg.tsarAddress, cfg.tankAddress};
    for (int j = 0; j < SENSOR_COUNT; ++j) {
        if (j == calibScanTarget) continue;
        const auto& sd = sensorData[j];
        if ((sd.isCalibrated && !memcmp(sd.address, addr, 8)) ||
            !memcmp(assigned[j], addr, 8)) return false;
    }
    return true;
}

bool SensorManager::checkCalibrationDelta(SensorIndex index, DeviceAddress& foundAddr) {
    if (index >= SENSOR_COUNT || index != calibScanTarget ||
        !sensorData[index].calibrationInProgress) return false;
    if (configManager.isProcessRunning() || expired()) {
        finishSearch(configManager.isProcessRunning() ? "process active" : "timeout");
        return false;
    }
    if (!calibCheckPending) {
        sensors.requestTemperatures();
        calibCheckRequestTime = millis();
        calibCheckPending = true;
        return false;
    }
    if (millis() - calibCheckRequestTime < 800) return false;
    calibCheckPending = false;
    if (!dsFresh(millis(), calibCheckRequestTime)) return false;

    int match = -1;
    for (int i = 0; i < calibDeviceCount; ++i) {
        if (!addressKnown[i]) continue;
        const float t = scanReading(i);
        if (!goodReading(t)) continue;
        if (!goodReading(calibInitialTemps[i])) {
            calibInitialTemps[i] = t;
            continue;
        }
        if (t - calibInitialTemps[i] <= CALIBRATION_TEMP_INCREASE ||
            !freeAddress(calibInitialAddrs[i])) continue;
        if (match >= 0) {
            result = SEARCH_MULTIPLE;
            finishSearch("multiple candidates");
            return false;
        }
        match = i;
    }
    if (match < 0) return false;
    memcpy(candidate, calibInitialAddrs[match], 8);
    memcpy(foundAddr, candidate, 8);
    logger.log(String("DS18B20: detected ") + addressText(candidate));
    if (webSearch) {
        result = SEARCH_FOUND;
        pendingAddress = true;
        finishSearch("found");
        return true;
    }
    const bool saved = saveCandidate();
    finishSearch(saved ? "saved" : "verification failed");
    return saved;
}

bool SensorManager::checkCalibration(SensorIndex index, DeviceAddress& foundAddr) {
    return webSearch && checkCalibrationDelta(index, foundAddr);
}

// Снимаем блокировку шины. Привязка в вебе остаётся прежней до отдельного ответа.
void SensorManager::finishSearch(const char* reason) {
    if (result == SEARCH_RUNNING || result == SEARCH_VERIFY) result = SEARCH_FAILED;
    if (result != SEARCH_FOUND) pendingAddress = false;
    sensorData[calibScanTarget].calibrationInProgress = false;
    calibScanPending = calibCheckPending = verifyingAddress = false;
    calibDeviceCount = 0;
    webSearch = false;
    logger.log(String("DS18B20: search ") + reason + ", polling resumed");
}

void SensorManager::discardCandidate(const char* reason) {
    if (!pendingAddress) return;
    pendingAddress = false;
    result = SEARCH_FAILED;
    logger.log(String("DS18B20: candidate discarded, ") + reason);
}

void SensorManager::cancelCalibration(SensorIndex index) {
    if (index != calibScanTarget) return;
    if (searchActive()) finishSearch("cancelled");
    else discardCandidate("cancelled");
}

bool SensorManager::confirmCalibrationSave(SensorIndex index) {
    if (index != calibScanTarget || !pendingAddress || searchActive()) return false;
    if (configManager.isProcessRunning() || expired()) {
        discardCandidate("confirmation expired");
        return false;
    }
    // Пока оператор выбирал, датчик могли отключить. Запрашиваем новый замер без задержки loop.
    logger.log(String("DS18B20: confirmed ") + addressText(candidate));
    pendingAddress = false;
    verifyingAddress = true;
    webSearch = true;
    result = SEARCH_VERIFY;
    awaitSensorPoll = true;
    conversionInProgress = false;
    sensors.requestTemperatures();
    calibCheckRequestTime = millis();
    return true;
}

bool SensorManager::saveCandidate() {
    if (!goodReading(sensors.getTempC(candidate)) || !freeAddress(candidate) ||
        configManager.isProcessRunning() || expired()) return false;
    auto& cfg = configManager.getConfig();
    uint8_t* fields[] = {cfg.tsaAddress, cfg.aquaAddress, cfg.tsarAddress, cfg.tankAddress};
    const int offsets[] = {ADDR_TSA_ADDRESS, ADDR_AQUA_ADDRESS, ADDR_TSAR_ADDRESS, ADDR_TANK_ADDRESS};
    const int i = calibScanTarget;
    if (!configManager.commitSensorAddress(offsets[i], candidate)) {
        result = SEARCH_WRITE_ERROR;
        logger.log(String("DS18B20: write failed ") + addressText(candidate));
        return false;
    }
    auto& sd = sensorData[i];
    const String previous = addressText(fields[i]);
    if (!sd.isCalibrated || memcmp(sd.address, candidate, 8)) {
        sd = SensorData(); // Новому адресу не передаём историю, время и признак связи прежнего.
        memcpy(sd.address, candidate, 8);
        sd.isCalibrated = true;
    }
    { // А16. Снимок для веба должен содержать целый адрес.
        SettingsLock ram(configMutex);
        if (!ram) return false;
        memcpy(fields[i], candidate, 8);
    }
    result = SEARCH_SAVED;
    logger.log(String("DS18B20: saved slot=") + String(i) + " " + previous + " -> " + addressText(candidate));
    return true;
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

// Короткие подписи помещаются вместе с именем в строку дисплея.
const char* SensorManager::startProblem(SensorIndex index) const {
    if (index >= SENSOR_COUNT || !sensorData[index].isCalibrated) return "NO ADDRESS";
    const auto& sd = sensorData[index];
    if (!sd.isConnected) return sd.unavailable;
    if (!sd.received) return "NO DATA";
    if (!dsFresh(millis(), sd.lastValidRead)) return "STALE";
    return "RECOVERING";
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