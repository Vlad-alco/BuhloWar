#include "ProcessEngine.h"
#include <math.h>
#include <limits.h>
#include "SDLogger.h" 
// === КОНСТАНТЫ ===
const float MAX_CYCLE_TIME_MS = 10000.0f; // Максимальное время цикла (мс)

// ==================== ИНИЦИАЛИЗАЦИЯ ====================

void ProcessEngine::begin(LiquidCrystal_I2C* lcd, SensorAdapter* sensors, OutputManager* outputs, ConfigManager* cfgMgr) {
    // Случайная метка включения не требует исправных часов и карты.
    char boot[17];
    snprintf(boot, sizeof(boot), "%08x%08x", unsigned(esp_random()), unsigned(esp_random()));
    bootId = boot;
    this->sensorAdapter = sensors;
    this->outputManager = outputs;
    this->configManager = cfgMgr;

    // +++ ПЕРЕДАЕМ ПАРАМЕТР ТИПА КЛАПАНА +++
    // getConfig() возвращает ссылку на SystemConfig
    outputManager->begin(configManager->getConfig().bodyValveNC); 

    valveCalMenu = new ValveCalMenu(lcd, configManager, outputs);
    setPwAsMenu = new SetPwAsMenu(lcd, configManager);
    
  
    
    currentStatus.activeProcess = PROCESS_NONE;
    currentStatus.isRunning = false;
    currentStatus.stageName = "IDLE";
    Serial.println("[ProcessEngine] Initialized");
    logger.log("[ProcessEngine] Initialized");
    printStartupInfo();
}

void ProcessEngine::syncConfig() {}
void ProcessEngine::updateNetworkStatus(char networkSymbol) {
    currentStatus.networkSymbol = String(networkSymbol);
}
void ProcessEngine::handleUiUp() {
    if (currentStage == Stage::VALVE_CAL) valveCalMenu->handleUpButton();
    else if (currentStage == Stage::SET_PW_AS) setPwAsMenu->handleUpButton();
}
void ProcessEngine::handleUiDown() {
    if (currentStage == Stage::VALVE_CAL) valveCalMenu->handleDownButton();
    else if (currentStage == Stage::SET_PW_AS) setPwAsMenu->handleDownButton();
}
void ProcessEngine::handleUiSet() {
    if (currentStage == Stage::VALVE_CAL) valveCalMenu->handleSetButton();
    else if (currentStage == Stage::SET_PW_AS) setPwAsMenu->handleSetButton();
    
    else if (currentStage == Stage::WATER_TEST) handleCommand(UiCommand::DIALOG_YES);
    else if (currentStage == Stage::REPLACEMENT) handleCommand(UiCommand::DIALOG_YES);
    else if (currentStage == Stage::GOLOVY_OK) confirmHeads("SET");
    // =====================
}
void ProcessEngine::handleUiBack() {
    if (currentStage == Stage::VALVE_CAL) valveCalMenu->handleBackButton();
    else if (currentStage == Stage::SET_PW_AS) setPwAsMenu->handleBackButton();
    // === ДОБАВИТЬ ЭТО ===
    else if (currentStage == Stage::WATER_TEST) handleCommand(UiCommand::DIALOG_NO); // Это остановит процесс
    else if (currentStage == Stage::REPLACEMENT) handleCommand(UiCommand::DIALOG_NO); // Это перейдет в BAKSTOP
    // =====================
}

// === ВСПОМОГАТЕЛЬНАЯ: имя датчика → индекс ===
static SensorIndex sensorNameToIndex(const String& name) {
    if (name == "AQUA") return SENSOR_AQUA;
    if (name == "TSAR") return SENSOR_TSAR;
    if (name == "TANK") return SENSOR_TANK;
    return SENSOR_TSA;
}
// =============================================

// ==================== ОСНОВНОЙ ЦИКЛ ====================

// Публикуем готовую строку только после заполнения. Не блокируем СТОП мьютексом SD.
void ProcessEngine::postSensorEvent(const String& line) {
    const unsigned pos = eventWrite.load();
    if (pos - eventRead.load() >= SENSOR_EVENTS) {
        ++missedEvents;
        return;
    }
    sensorEvents[pos % SENSOR_EVENTS] = line;
    eventWrite.store(pos + 1);
}

void ProcessEngine::flushSensorEvent() {
    const unsigned pos = eventRead.load();
    if (pos == eventWrite.load()) {
        const unsigned missed = missedEvents.exchange(0);
        if (missed) logger.log(String("DS18B20: пропущено событий: ") + String(missed));
        return;
    }
    const String line = sensorEvents[pos % SENSOR_EVENTS];
    eventRead.store(pos + 1);
    logger.log(line);
}

// Не считаем кадры измерениями. У каждой потери своё начало, включая совместные ошибки.
void ProcessEngine::monitorTemperatures() {
    const auto& d = sensorAdapter->getData();
    const SensorData::TempSensor* channels[] = {&d.tsa, &d.aqua, &d.tsar, &d.tank};
    // BME280 имеет собственный критерий доступности, без серии 3/3.
    uint8_t unavailable = d.isBmeValid() ? 0 : SensorLossState::BME;
    const uint32_t now = millis();
    String missing;
    for (int i = 0; i < SENSOR_COUNT; ++i) {
        const auto& reading = *channels[i];
        auto& episode = episodes[i];
        if (!reading.received) continue; // отсутствие до первого замера проверяется на СТАРТ
        const bool ready = reading.ready();
        if (!ready && processRunning) {
            unavailable |= uint8_t(1u << i);
            if (missing.length()) missing += " ";
            missing += reading.name;
        }
        // Возврат после паузы опроса может быть замечен сразу на первом новом чтении.
        const uint8_t count = reading.fresh() ? reading.consecutive : 0;
        if (ready && !episode.lost) continue;
        if (!ready && episode.lost && count >= episode.consecutive) {
            episode.consecutive = count;
            continue;
        }
        String info = String("DS18B20 ") + reading.name + " " +
            (processRunning ? getProcessName() : String("IDLE")) + "/" +
            getStageName(currentStage) + " ms=" + String(now);
        if (ready) {
            postSensorEvent(info + " восстановлен 3/3, C=" + String(reading.value, 2)
                + ", длительность мс=" + String(uint32_t(now - episode.since)));
            episode = SensorEpisode{};
        } else if (!episode.lost) {
            episode.lost = true;
            episode.since = now;
            episode.consecutive = count;
            const char* cause = reading.status == SensorStatus::OK ? "просрочка" : "ошибка чтения";
            postSensorEvent(info + " потеря: " + cause + ", данные недостоверны");
        } else {
            postSensorEvent(info + " сброс серии " + String(episode.consecutive) + "/3");
            episode.consecutive = count;
        }
    }
    // Учитываем только начало отказа. Возврат показаний не отвечает за оператора.
    // Завершение не должно создавать новый вопрос во время охлаждения.
    if (processRunning && currentStage != Stage::FINISHING_WORK) {
        auto& loss = currentStatus.sensorLoss;
        // Новый отказ меняет вопрос даже при повторной потере того же датчика.
        // Восстановление состав вопроса не меняет.
        const uint8_t added = unavailable & ~loss.active;
        if (added) {
            loss.pending |= added;
            if (sensorQuestionSerial == INT_MAX) sensorQuestionSerial = 0;
            loss.questionId = ++sensorQuestionSerial;
        }
        loss.active = unavailable;
    }
    if (processRunning && currentStatus.sensorErrorMsg != missing)
        currentStatus.sensorErrorMsg = missing;
}

// Не останавливаем мастер или пролив. Скрываем только вывод на общий LCD.
// После ответа восстанавливаем текущий шаг без сброса подтверждений.
void ProcessEngine::coverSensorMenus(bool covered) {
    if (valveCalMenu) {
        valveCalMenu->lcdCovered = covered;
        if (!covered && currentStage == Stage::VALVE_CAL) valveCalMenu->redraw();
    }
    if (setPwAsMenu) {
        setPwAsMenu->lcdCovered = covered;
        if (!covered && currentStage == Stage::SET_PW_AS) setPwAsMenu->redraw();
    }
}

// BACK сохраняет возможность немедленно прервать проверку воды или пролив.
// Не передаём его в диалог замены тары, где он мог бы сменить этап.
void ProcessEngine::sensorScreenBack() {
    if (currentStage == Stage::WATER_TEST ||
        (currentStage == Stage::VALVE_CAL && valveCalMenu && valveCalMenu->isTestRunning()))
        handleUiBack();
}

void ProcessEngine::update() {
    outputManager->update();
    checkSafety();
    monitorTemperatures();
    // Только веб-поиск обслуживается здесь. Поиском с корпуса управляет его меню.
    if (!processRunning && currentStatus.webCalibStatus != SEARCH_IDLE) {
        auto* sm = SensorManager::getInstance();
        if (sm->webResult() == SEARCH_RUNNING) {
            DeviceAddress addr;
            sm->checkCalibration(sensorNameToIndex(currentStatus.webCalibSensorName), addr);
        }
        // Также передаём истечение срока, результат записи и смену владельца поиска.
        currentStatus.webCalibStatus = sm->webResult();
    }
    // === СИНХРОНИЗАЦИЯ СОСТОЯНИЯ КАЛИБРОВКИ КЛАПАНОВ ===
    if (valveCalMenu) {
        // Обновляем состояние мастера (таймеры, переходы)
        valveCalMenu->update();
        
        // Копируем состояние в статус для Web
        CalibWizardState& ws = valveCalMenu->getWizardState();
        currentStatus.calibWizard.valve = (int)ws.valve + 1;  // 0-based to 1-based
        currentStatus.calibWizard.measurementId = ws.measurementId;
        auto& table = currentStatus.calibWizard;
        table.openedMs=ws.openedMs;
        table.measuredMs=ws.measuredMs;
        table.averageMlHour=ws.averageMlHour;
        table.active=ws.active;
        table.writeError=ws.writeError;
        for(int i=0;i<3;i++) {
            table.original[i]=ws.original[i];
            table.pending[i]=ws.pending[i];
        }
        // До первого пролива выбор предварительный.
        table.step = ws.active ? (int)ws.step : 0;
        currentStatus.calibWizard.isRunning = ws.isTestRunning;
        currentStatus.calibWizard.totalSec = ws.testDurationSec;
        currentStatus.calibWizard.remainingSec = valveCalMenu->getTestRemaining();
        currentStatus.calibWizard.volume = ws.enteredVolume;
        currentStatus.calibWizard.capacity = ws.calculatedCapacity;
        currentStatus.calibWizard.invalidMeasure = ws.invalidMeasure;
        currentStatus.calibWizard.sanityWarn = ws.sanityWarn;  // Этап 2.2: sanity-предупреждение для веба

    }
    // ====================================================
        
    if (emergencyState) return;
    const auto drawnStage = currentStage;
    updateDisplayData();

    switch (currentStage) {
        case Stage::IDLE: handleIdleState(); break;
        case Stage::WATER_TEST: handleWaterTest(); break;
        case Stage::RAZGON: handleRazgon(); break;
        case Stage::WAITING: handleWaiting(); break;
        case Stage::OTBOR: handleDistOtbor(); break;
        case Stage::REPLACEMENT: handleDistReplacement(); break;
        case Stage::BAKSTOP: handleDistBakstop(); break;
        case Stage::NASEBYA: handleNasebya(); break;
        case Stage::VALVE_CAL:
        case Stage::SET_PW_AS:
        case Stage::GOLOVY:
        case Stage::GOLOVY_OK:
        case Stage::TELO: handleRectProcess(); break;
        case Stage::FINISHING_WORK: handleFinishingWork(); break;
        default: break;
    }
    
    if (activeProcess == PROCESS_RECT) {
        // При смене этапа внутри этого такта сразу отдаём строки нового экрана.
        if (drawnStage != currentStage) updateDisplayData();
        updateRectWebInfo();
    }
    if (processRunning) {
        currentStatus.processTimeSec = (millis() - processStartTime) / 1000;
        currentStatus.stageTimeSec = (millis() - stageStartTime) / 1000;
    }

    // === Л1 (С43): периодический снимок температур в SD-лог ===
    // Только пока идёт процесс (в IDLE — тишина). Период — SNAPSHOT_LOG_INTERVAL_SEC
    // (config.h). Сама строка собирается в logSnapshot(); это только наблюдение —
    // на логику процесса не влияет. Математика на unsigned long: безопасна при
    // переполнении millis() (~49 суток).
    if (processRunning && SNAPSHOT_LOG_INTERVAL_SEC > 0 &&
        millis() - lastSnapshotMs >= (unsigned long)SNAPSHOT_LOG_INTERVAL_SEC * 1000UL) {
        logSnapshot();
        lastSnapshotMs = millis();
    }

    // === Этап 6 (С44): периодическая строка CSV-телеметрии ===
    // Те же условия, что у Л1-снимка: только пока идёт процесс. Период —
    // CSV_INTERVAL_SEC (config.h). Сборка значений — writeCsvRow(); на логику
    // не влияет. Математика на unsigned long — безопасна при переполнении.
    if (processRunning && telemetry.isOpen() && CSV_INTERVAL_SEC > 0 &&
        millis() - lastCsvRowMs >= (unsigned long)CSV_INTERVAL_SEC * 1000UL) {
        writeCsvRow();
        lastCsvRowMs = millis();
    }

    // === Этап 4 (C2): публикация снимка статуса для другого ядра ===
    // В конце каждого update() статус ЦЕЛИКОМ копируется в «задний» буфер
    // (вне мьютекса — копирование небыстрое), затем указатель «переднего»
    // буфера атомарно переключается под мьютексом. Читатель на ядре 0
    // (getStatusCopy) всегда видит только ЦЕЛИКОМ готовый снимок.
    publishStatus();
}

// ==================== ПУБЛИКАЦИЯ СТАТУСА (этап 4, C2) ====================

// Копирует текущий статус в задний буфер и переключает front-указатель.
// Вызывается ТОЛЬКО из ProcessEngine::update() (ядро 1, писатель).
void ProcessEngine::publishStatus() {
    // Один писатель (loop). Читатели берут только передний буфер под защитой.
    if (!statusMutex || !configMutex || !xSemaphoreTake(configMutex, 0)) return;
    ProcessFrame& back = publishFront == &publishA ? publishB : publishA;
    back.config = configManager->getConfig();
    xSemaphoreGive(configMutex);
    currentStatus.activeProcess = activeProcess;
    currentStatus.isRunning = processRunning;
    currentStatus.sensorSearch = SensorManager::getInstance()->searchActive();
    currentStatus.isPaused = processPaused;
    back.status = currentStatus;
    // А11. Только для отображения. Повторный заход использует ту же подмену, что и движок.
    if (currentStage == Stage::NASEBYA) {
        const unsigned long target = (nasebTimeOverride > 0 ? nasebTimeOverride : back.config.nasebTime) * 60UL;
        back.status.stabilizationRemainSec = target > currentStatus.stageTimeSec
            ? target - currentStatus.stageTimeSec : 0;
    }
    back.status.bodyVolDone = bodyVolDone;
    back.status.headsVolDone = headsVolDone;
    back.status.headsVolSub = headsVolSub;
    back.sensors = sensorAdapter->getData();
    back.boxValid = sensorAdapter->hasBoxSample();
    back.status.currentTsa = back.sensors.tsa.value;
    back.status.currentAqua = back.sensors.aqua.value;
    back.status.currentTank = back.sensors.tank.value;
    back.status.currentTsar = back.sensors.tsar.value;
    back.heat = outputManager->isHeaterOn();
    back.mixer = outputManager->isMixerOn();
    back.water = outputManager->isWaterValveOpen();
    back.head = outputManager->isHeadValveOpen();
    back.body = outputManager->isBodyValveOpen();
    // Для схемы сохраняем режим вместе с положением выходов этого прохода.
    back.headCycling = outputManager->isHeadValveCycling();
    back.bodyCycling = outputManager->isBodyValveCycling();
    back.referenceTemp = rtsarM;
    // А12. Не выдаём условные 760 мм рт. ст. за измеренную опору на страницах.
    back.referencePressure = teloBmeReferenceCaptured ? adPressM : 0.0f;
    back.bootId = bootId;
    back.runId = runId;
    // После завершения мастера остаёмся на VALVE_CAL. Для перехода к мощности
    // требуется новое нажатие, а не команда, задержавшаяся во время замера.
    const bool wizard = currentStage == Stage::VALVE_CAL && valveCalMenu &&
        valveCalMenu->getWizardState().active;
    if (wizard != publishedWizardActive) {
        publishedWizardActive = wizard;
        ++stageVisit;
    }
    back.stageVisit = stageVisit;
    back.rectVolumes = rectVolumes;
    SensorManager* manager = SensorManager::getInstance();
    for (int i = 0; i < SENSOR_COUNT; ++i) {
        const SensorIndex index = SensorIndex(i);
        back.rejected[i] = manager->getRejectedTotal(index);
        back.measuredMs[i] = manager->lastReadingMs(index);
    }
    back.atMs = millis();
    back.number = ++snapshotNumber;
    // Не задерживаем управление из-за занятого веб-читателя.
    if (xSemaphoreTake(statusMutex, 0)) {
        publishFront = &back;
        xSemaphoreGive(statusMutex);
    }
}

bool ProcessEngine::getFrame(ProcessFrame& out) const {
    if (!statusMutex || !xSemaphoreTake(statusMutex, pdMS_TO_TICKS(10))) return false;
    const bool ready = publishFront->number != 0;
    if (ready) out = *publishFront;
    xSemaphoreGive(statusMutex);
    return ready;
}

// Облако передаёт только строку команды. Сверяем её целиком с показанным
// вопросом этого включения. При выполнении движок ещё раз проверит номер.
bool ProcessEngine::decodeSensorAnswer(const String& text, UiCommand& action, int& question, bool localWeb) const {
    if (!statusMutex || !xSemaphoreTake(statusMutex, pdMS_TO_TICKS(10))) return false;
    const auto& loss = publishFront->status.sensorLoss;
    const int id = loss.pending ? loss.questionId : 0;
    const auto& status = publishFront->status;
    const int search = status.webCalibStatus == SEARCH_IDLE ? 0 : status.webSearchId;
    const String boot = publishFront->bootId;
    xSemaphoreGive(statusMutex);
    // Подтверждение относится к одному поиску и одному включению контроллера.
    // Обе облачные ветки могут отвечать на потерю показаний, но не менять привязку.
    if (search && localWeb && boot.length()) {
        const String key = boot + ":" + String(search);
        if (text == String("SENSOR_SAVE:") + key) action = UiCommand::SENSOR_SAVE_ADDRESS;
        else if (text == String("SENSOR_CANCEL:") + key) action = UiCommand::SENSOR_CANCEL_SEARCH;
        else return false;
        question = search;
        return true;
    }
    if (!id || !boot.length()) return false;
    const String suffix = boot + ":" + String(id);
    if (text == String("SENSOR_CONTINUE:") + suffix) action = UiCommand::SENSOR_CONTINUE;
    else if (text == String("SENSOR_FINISH:") + suffix) action = UiCommand::SENSOR_FINISH;
    else return false;
    question = id;
    return true;
}

bool ProcessEngine::getStatusCopy(SystemStatus& out) const {
    if (!statusMutex || !xSemaphoreTake(statusMutex, pdMS_TO_TICKS(10))) return false;
    const bool ready = publishFront->number != 0;
    if (ready) out = publishFront->status;
    xSemaphoreGive(statusMutex);
    return ready;
}

// ==================== SAFETY ====================

void ProcessEngine::checkSafety() {
    const SensorData& data = sensorAdapter->getData();
    SystemConfig& cfg = configManager->getConfig();
    
    // А09. Сначала определяем причину TSA и исходный срок VREAC.
    // BOX проверяем независимо, даже когда его звук уступает место TSA.
    // Превышение после обрыва учитываем сразу. Для снятия тревоги нужны три ответа.
    if (data.tsa.fresh() && data.tsa.value > cfg.tsaLimit) {  // если датчик не валиден — тревога не срабатывает
        if (!alarmTSA_Active) {
            alarmTSA_Active = true;
            alarmStartTime = millis();  // Этап 2.1: аварийный таймер в сим-времени (полный разгон)
            currentStatus.safety = SafetyState::WARNING_TSA;
            currentStatus.alarm = AlarmType::ALARM_TSA;
            outputManager->alarmBeep(AlarmType::ALARM_TSA);
            Serial.println("[Safety] TSA LIMIT EXCEEDED! Countdown started.");
             // === ЛОГИРОВАНИЕ ===
            logger.log("ALARM! TSA LIMIT > " + String(cfg.tsaLimit) + "C");
            // ==================
        }
        
        // Обратный отсчет
        unsigned long limitSec = (unsigned long)cfg.emergencyTime * 60;
        unsigned long elapsedSec = (millis() - alarmStartTime) / 1000;
        currentStatus.alarmTimerSec = (elapsedSec < limitSec) ? (limitSec - elapsedSec) : 0;
        
        // Если время вышло -> FINISHING WORK (ТЗ: переход к процедуре завершения)
        // FIX А1 (эмуляция 17.12, сценарий T5a): процесс уже завершился (IDLE,
        // processRunning=false), а TSA всё ещё выше лимита — охрана заново
        // запускала штатный ФИНИШ с охлаждением, циклом, пока TSA не остынет
        // («VREAC time elapsed» сразу после «Process Finished»). Гвард
        // processRunning: аварийный переход в ФИНИШ возможен только при
        // идущем процессе. Тревога после конца процесса сохраняется как была:
        // сигнал и статус АВАРИЯ держатся, сброс — «ALARM CLEARED» при
        // нормализации TSA (ветка ниже). На новый старт процесса это не влияет:
        // startProcess() сбрасывает тревогу (строки 740-741), отсчёт начинается
        // заново с полным emergencyTime.
        if (currentStatus.alarmTimerSec == 0 && currentStage != Stage::FINISHING_WORK && processRunning) {
            currentStatus.safety = SafetyState::EMERGENCY;
            changeStage(Stage::FINISHING_WORK);
            Serial.println("[Safety] VREAC time elapsed! -> FINISHING WORK");

            logger.log("[Safety] VREAC time elapsed! -> FINISHING WORK");
        }
    } else if (alarmTSA_Active && (!data.isTsaValid() ||
            (processRunning && currentStage != Stage::FINISHING_WORK &&
             uint32_t(millis() - alarmStartTime) >= uint32_t(cfg.emergencyTime) * 60000UL))) {
        // При совпадении срока с подтверждением нормализации не продлеваем отсчёт.
        // === Этап 6: УДЕРЖАНИЕ ТРЕВОГИ при пропаже датчика TSA ===
        // Как было: если во время аварии датчик кратковременно пропадал
        // (isTsaValid() == false), ветка «температура в норме» мгновенно
        // сбрасывала тревогу и ОБУНУЛЯЛА отсчёт VREAC. Дребезг контакта
        // мог бесконечно откладывать аварийное завершение.
        // Теперь: пока датчик не вернётся — тревога и отсчёт СОХРАНЯЮТСЯ,
        // таймер продолжает тикать от исходной точки (alarmStartTime).
        unsigned long limitSec = (unsigned long)cfg.emergencyTime * 60;
        unsigned long elapsedSec = (millis() - alarmStartTime) / 1000;
        currentStatus.alarmTimerSec = (elapsedSec < limitSec) ? (limitSec - elapsedSec) : 0;
        
        // Если время вышло, пока датчик пропал — завершаем по правилу VREAC
        // (тот же гвард processRunning, что и выше: FIX А1 — после конца
        // процесса пропавший датчик не должен «возрождать» ФИНИШ из IDLE)
        if (currentStatus.alarmTimerSec == 0 && currentStage != Stage::FINISHING_WORK && processRunning) {
            currentStatus.safety = SafetyState::EMERGENCY;
            changeStage(Stage::FINISHING_WORK);
            Serial.println("[Safety] VREAC time elapsed before confirmed recovery! -> FINISHING WORK");

            logger.log("[Safety] VREAC time elapsed before confirmed recovery! -> FINISHING WORK");
        }
    } else {
        if (alarmTSA_Active) {
            alarmTSA_Active = false;
            currentStatus.alarmTimerSec = 0;
            Serial.println("[Safety] TSA normalized.");
            logger.log("ALARM CLEARED: TSA Normal");
        }
    }

    // Не используем признак из предыдущего кадра дисплея. При обрыве
    // последнее состояние BOX сохраняется до достоверного измерения.
    const bool boxAvailable = sensorAdapter->hasBoxSample();
    // А12. Один эпизод для BOX, давления и влажности, в том числе при отсутствии с запуска.
    // До первого опроса найденного датчика нет ни потери, ни восстановления.
    const uint8_t fault = sensorAdapter->getBmeFault();
    if ((!boxAvailable && fault && !boxEpisode.lost) || (boxAvailable && boxEpisode.lost)) {
        const uint32_t now = millis();
        const String context = String(" ") + (processRunning ? getProcessName() : String("IDLE")) +
            "/" + getStageName(currentStage) + " ms=" + String(now);
        if (!boxAvailable) {
            boxEpisode.lost = true;
            boxEpisode.since = now;
            String cause = "BME280 read error:";
            if (fault == SensorAdapter::ABSENT_AT_BOOT) cause = "BME280 absent at startup";
            if (fault == SensorAdapter::NO_REPLY) cause = "BME280 no I2C reply";
            if (fault & SensorAdapter::BAD_BOX) cause += " BOX";
            if (fault & SensorAdapter::BAD_PRESSURE) cause += " pressure";
            if (fault & SensorAdapter::BAD_HUMIDITY) cause += " humidity";
            postSensorEvent(cause + context + (alarmBOX_Active ? " BOX: data lost, warning held" :
                " BOX: data lost, monitoring suspended") + ", no fresh pressure/humidity");
        } else {
            postSensorEvent(String("BME280 restored") + context + " BOX: monitoring resumed, ms=" +
                String(uint32_t(now - boxEpisode.since)) + " BOX=" + String(data.boxTemp, 1) +
                " C P=" + String(data.pressure, 1) + " hPa RH=" + String(data.humidity, 1) + "%");
            boxEpisode.lost = false;
        }
    }
    if (boxAvailable) {
        const bool hot = data.boxTemp > cfg.boxMaxTemp;
        if (hot != alarmBOX_Active) {
            alarmBOX_Active = hot;
            if (hot) {
                Serial.println("[Safety] BOX OVERHEAT!");
                logger.log("WARNING: BOX OVERHEAT > " + String(cfg.boxMaxTemp) + "C");
            } else {
                Serial.println("[Safety] BOX Temp normalized.");
                logger.log("WARNING CLEARED: BOX Normal");
            }
        }
    }

    // Приоритет TSA относится только к индикации и звуку. Его включение
    // и аварийный переход уже обработаны выше. Возвращаем BOX без второй
    // записи о перегреве и без перезапуска зуммера на каждом проходе.
    if (!alarmTSA_Active) {
        const auto nextAlarm = alarmBOX_Active ? AlarmType::ATTENTION_BOX : AlarmType::NONE;
        currentStatus.safety = alarmBOX_Active ? SafetyState::WARNING_BOX : SafetyState::NORMAL;
        if (currentStatus.alarm != nextAlarm) {
            currentStatus.alarm = nextAlarm;
            if (alarmBOX_Active) outputManager->alarmBeep(nextAlarm);
            else outputManager->stopAlarm();
        }
    }
}

// ==================== COMMANDS ====================

// -----------------------------------------------------------------------------
// checkSensorsReady() — проверка готовности датчиков перед запуском процесса.
//
// Логика проверки для каждого из 4 датчиков (TSA, TANK, TSAR, AQUA):
//   1. isCalibrated()  — адрес датчика сохранён в EEPROM (оператор провёл калибровку)
//   2. isConnected()   — датчик отвечает на шине 1-Wire в данный момент
//
// Если хотя бы один датчик не прошёл проверку — возвращает false.
// В errorMsg записываются имена проблемных датчиков через пробел (для LCD, 20 символов).
// Причина также пишется в Serial и на SD-карту через logger.
// -----------------------------------------------------------------------------
bool ProcessEngine::checkSensorsReady(String& errorMsg) {
    SensorManager* sm = SensorManager::getInstance();

    // А07. Даже короткий поиск требует нового опроса перед пуском.
    if (sm->searchActive() || sm->waitingForPoll()) {
        errorMsg = sm->searchActive() ? "SENSOR SEARCH" : "WAIT FOR SENSORS";
        if (!checkingStart) postSensorEvent(String("START BLOCKED: ") + errorMsg);
        return false;
    }

    // Таблица проверяемых датчиков: индекс и отображаемое имя
    struct SensorCheck {
        SensorIndex index;
        const char* name;
    };
    const SensorCheck checks[4] = {
        { SENSOR_TSA,  "TSA"  },
        { SENSOR_TANK, "TANK" },
        { SENSOR_TSAR, "TSAR" },
        { SENSOR_AQUA, "AQUA" }
    };

    errorMsg = "";
    bool allReady = true;

    for (int i = 0; i < 4; i++) {
        bool calibrated = sm->isCalibrated(checks[i].index);
        bool connected  = sm->isReady(checks[i].index);

        if (!calibrated || !connected) {
            // Одна причина для экрана, ответа вебу и журнала. По одной строке на датчик.
            const String detail = String(checks[i].name) + " " + sm->startProblem(checks[i].index);
            if (errorMsg.length()) errorMsg += " | ";
            errorMsg += detail;
            if (!checkingStart) postSensorEvent(String(currentStage == Stage::WATER_TEST ? "WATER_TEST CANCELLED: " : "START BLOCKED: ") + detail);
            allReady = false;
        }
    }
    return allReady;
}



// Обычный результат возвращается после обработки. СТОП подтверждается
// внутри changeStage после переключения выходов, до работы с SD.
// А33. Сверяем состояние в момент исполнения. Срок отсчитываем от начала
// опроса, поэтому сеть и обе очереди только уменьшают оставшееся время.
int ProcessEngine::checkCloudOrder(UiCommand cmd, const CloudOrder& order) const {
    if (!order.boot[0] || bootId != order.boot) return CloudOrder::STALE;
    if (cmd == UiCommand::STOP_PROCESS) {
        if (!processRunning) return int(EngineResponse::ERROR_NO_PROCESS);
        // Когда ещё не было номера прогона, сравниваем номер именно его запуска.
        if (order.startId[0])
            return !strcmp(order.startId, cloudStartId) ? 0 : CloudOrder::STALE;
        return order.run[0] && runId == order.run ? 0 : CloudOrder::STALE;
    }
    if (!order.remainingMs || order.remainingMs > 15000 ||
        uint32_t(millis() - order.requestMs) >= order.remainingMs) return CloudOrder::EXPIRED;
    if (!order.visit || stageVisit != order.visit || runId != order.run)
        return CloudOrder::STALE;
    if (cmd == UiCommand::START_DIST || cmd == UiCommand::START_RECT)
        return !processRunning && currentStage == Stage::IDLE ? 0 : int(EngineResponse::ERROR_BUSY);
    if (!processRunning) return int(EngineResponse::ERROR_NO_PROCESS);
    if (cmd == UiCommand::SENSOR_CONTINUE || cmd == UiCommand::SENSOR_FINISH)
        return 0; // Проверка номера конкретного вопроса в answerSensorLoss.
    if (cmd == UiCommand::NEXT_STAGE && currentStage == Stage::VALVE_CAL) {
        // Сам действующий мастер также проверяется обработчиком А20.
        if (publishedWizardActive || !valveCalMenu || valveCalMenu->getWizardState().active)
            return int(EngineResponse::ERROR_INVALID_STATE);
        return 0;
    }
    if (cmd == UiCommand::NEXT_STAGE &&
        currentStage != Stage::WATER_TEST && currentStage != Stage::REPLACEMENT) return 0;
    if (cmd == UiCommand::DIALOG_YES || cmd == UiCommand::DIALOG_NO) {
        if ((currentStage == Stage::WATER_TEST && dialogPending) ||
            currentStage == Stage::REPLACEMENT ||
            (currentStage == Stage::GOLOVY_OK && cmd == UiCommand::DIALOG_YES)) return 0;
    }
    return int(EngineResponse::ERROR_INVALID_STATE);
}

// А04. Только главный цикл публикует событие, запись SD остаётся фоновой.
void ProcessEngine::rejectCloud(CloudOrder& order,const String& command,int reason) {
    const char* cause=reason==CloudOrder::FULL ? "queue full" :
        reason==CloudOrder::STALE ? "context changed" :
        reason==CloudOrder::EXPIRED ? "expired" :
        reason==int(EngineResponse::ERROR_BUSY) ? "busy" :
        reason==int(EngineResponse::ERROR_NO_PROCESS) ? "no process" :
        reason==int(EngineResponse::ERROR_EMERGENCY) ? "emergency" : "invalid state";
    String line=String("A04 ")+order.reply.id+" "+command+" rejected: "+cause;
    if ((command=="START_RECT" || command=="START_DIST") &&
        reason==int(EngineResponse::ERROR_INVALID_STATE) && currentStatus.sensorErrorMsg.length())
        line+=String(" START BLOCKED: ")+currentStatus.sensorErrorMsg;
    postSensorEvent(line);
    order.reply.result.store(reason);
}

void ProcessEngine::executeQueued(const CommandMessage& msg) {
    if (msg.cloudOrder) {
        const int reason = checkCloudOrder(msg.command, *msg.cloudOrder);
        if (reason) {
            rejectCloud(*msg.cloudOrder,msg.cloudOrder->name,reason);
            return;
        }
    }
    // А33. Облачные ответы на вопросы процесса не могут имитировать кнопки мастера.
    if (msg.cloudVersion && currentStage == Stage::VALVE_CAL &&
        (msg.command == UiCommand::DIALOG_YES || msg.command == UiCommand::DIALOG_NO)) {
        if (msg.receipt) msg.receipt->result.store(int(EngineResponse::ERROR_INVALID_STATE));
        return;
    }
    if (outdatedStart(msg)) {
        if (msg.cloudOrder) {
            rejectCloud(*msg.cloudOrder,msg.cloudOrder->name,CloudOrder::STALE);
            return;
        }
        if (msg.receipt) msg.receipt->result.store(int(EngineResponse::ERROR_INVALID_STATE));
        return;
    }
    const bool stop = msg.command == UiCommand::STOP_PROCESS;
    const bool cooling = stop && currentStage == Stage::FINISHING_WORK;
    // Для принятого завершения подтверждаем переключение выходов до записи на SD.
    // Для отклонённого ответа вызывающий получит обычный код ошибки.
    const bool finishRequest = stop || msg.command == UiCommand::SENSOR_FINISH;
    if (finishRequest) stopReceipt = msg.receipt;
    const bool start = msg.command==UiCommand::START_DIST || msg.command==UiCommand::START_RECT;
    checkingStart=start ? msg.cloudOrder : nullptr;
    const EngineResponse result = handleCommand(msg.command, msg.param, msg.measuredValve, msg.measurementId);
    checkingStart=nullptr;
    // До публикации ответа сохраняем источник только успешного нового пуска.
    if (msg.cloudOrder && processRunning &&
        (msg.command == UiCommand::START_DIST || msg.command == UiCommand::START_RECT)) {
        memcpy(cloudStartId, msg.cloudOrder->reply.id, sizeof(cloudStartId)-1);
        cloudStartId[sizeof(cloudStartId)-1] = 0;
    }
    if (msg.receipt && (!finishRequest || stopReceipt)) {
        if (msg.cloudOrder && result>=EngineResponse::ERROR_BUSY && result<=EngineResponse::ERROR_EMERGENCY)
            rejectCloud(*msg.cloudOrder,msg.cloudOrder->name,int(result));
        else msg.receipt->result.store(cooling ? 100 : int(result));
    }
    stopReceipt = nullptr;
}

// А06. Обычные ДА/НЕТ и ДАЛЕЕ сюда не попадают. Проверяем вопрос в момент
// исполнения, поскольку между показом и обработкой мог измениться список потерь.
EngineResponse ProcessEngine::answerSensorLoss(UiCommand command, int questionId) {
    auto& loss = currentStatus.sensorLoss;
    const bool finish = command == UiCommand::SENSOR_FINISH;
    const char* choice = finish ? "Завершить" : "Продолжить";
    EngineResponse result = EngineResponse::OK;
    if (!processRunning) result = EngineResponse::ERROR_NO_PROCESS;
    else if (currentStage == Stage::FINISHING_WORK) result = EngineResponse::ERROR_BUSY;
    else if (!loss.pending || !questionId || questionId != loss.questionId)
        result = EngineResponse::ERROR_INVALID_STATE;

    // Не приписываем старый ответ датчикам из нового вопроса.
    if (result != EngineResponse::OK) {
        postSensorEvent(String("A06 #") + String(questionId) + " " + choice +
                        " отклонено, код=" + String(int(result)));
        return result;
    }

    const uint8_t answered = loss.pending;
    const auto stage = currentStage;
    if (finish) {
        // Тот же путь, что у СТОП: отмена отложенных стартов и штатное охлаждение.
        invalidateQueuedStarts();
        changeStage(Stage::FINISHING_WORK);
        result = EngineResponse::SHOW_PROCESS_SCREEN;
    } else {
        // Подтверждаем только получение сообщения. Отказ, тревоги и этап сохраняются.
        loss.pending = 0;
        loss.questionId = 0;
    }

    // Пишем после переключения выходов. Фиксируем ответ и результат по каждому
    // датчику, в том числе восстановившемуся до ответа.
    const char* const names[] = {"TSA", "AQUA", "TSAR", "TANK", "BME280"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (!(answered & (1u << i))) continue;
        const String info = String("A06 #") + String(questionId) + " " + names[i] +
            " " + getProcessName() + "/" + getStageName(stage);
        postSensorEvent(info + " выбор: " + choice);
        postSensorEvent(info + (finish ? " результат: начато охлаждение" :
                                         " результат: сообщение подтверждено, этап сохранён"));
    }
    return result;
}

EngineResponse ProcessEngine::handleCommand(UiCommand command, int param, int measuredValve, int measurementId) {
    // А18. Оба источника пуска получают отказ до проверки воды. STOP не затрагиваем.
    if ((command == UiCommand::START_DIST || command == UiCommand::START_RECT) &&
        configManager && configManager->needsInitialReview()) {
        currentStatus.sensorErrorMsg = "CHECK LOCAL WEB";
        postSensorEvent("START BLOCKED: initial settings require local web confirmation");
        return EngineResponse::ERROR_INVALID_STATE;
    }
    // СТОП имеет приоритет над диалогами, включая любой экран мастера.
    if (processRunning && (command == UiCommand::START_DIST || command == UiCommand::START_RECT))
        return EngineResponse::ERROR_BUSY;
    if (command == UiCommand::STOP_PROCESS) {
        invalidateQueuedStarts();
        if (!processRunning) {
            logger.log("STOP: ERROR_NO_PROCESS");
            return EngineResponse::ERROR_NO_PROCESS;
        }
        if (currentStage != Stage::FINISHING_WORK) {
            changeStage(Stage::FINISHING_WORK);
            logger.log("Command: STOP PROCESS (Manual Stop)");
        }
        return EngineResponse::SHOW_PROCESS_SCREEN;
    }
    // Ответ о датчиках не передаём мастеру клапанов и штатным диалогам.
    if (command == UiCommand::SENSOR_CONTINUE || command == UiCommand::SENSOR_FINISH)
        return answerSensorLoss(command, param);
    // До исполнения ответа в очереди могли начать другой поиск или процесс.
    if (command == UiCommand::SENSOR_SAVE_ADDRESS || command == UiCommand::SENSOR_CANCEL_SEARCH) {
        auto* sm = SensorManager::getInstance();
        if (processRunning || param <= 0 || currentStatus.webSearchId != param ||
            currentStatus.webCalibStatus == SEARCH_IDLE || sm->webResult() == SEARCH_IDLE)
            return EngineResponse::ERROR_INVALID_STATE;
        const auto idx = sensorNameToIndex(currentStatus.webCalibSensorName);
        if (command == UiCommand::SENSOR_SAVE_ADDRESS) {
            if (currentStatus.webCalibStatus != SEARCH_FOUND || !sm->confirmCalibrationSave(idx))
                return EngineResponse::ERROR_INVALID_STATE;
            currentStatus.webCalibStatus = SEARCH_VERIFY;
        } else {
            if (sm->webResult() == SEARCH_VERIFY) return EngineResponse::ERROR_BUSY;
            sm->cancelCalibration(idx);
            currentStatus.webCalibStatus = SEARCH_IDLE;
            currentStatus.webCalibSensorName = "";
        }
        return EngineResponse::OK;
    }
    // Проверяем при исполнении команды, даже если при отправке страница была в IDLE.
    if (command == UiCommand::IDENTIFY_TSA || command == UiCommand::IDENTIFY_AQUA ||
        command == UiCommand::IDENTIFY_TSAR || command == UiCommand::IDENTIFY_TANK) {
        auto* sm = SensorManager::getInstance();
        if (processRunning || sm->searchActive()) {
            postSensorEvent(processRunning ? "WEB: search rejected, process active" :
                                             "WEB: search rejected, search active");
            return EngineResponse::ERROR_BUSY;
        }
        const String name = command == UiCommand::IDENTIFY_TSA ? "TSA" :
                            command == UiCommand::IDENTIFY_AQUA ? "AQUA" :
                            command == UiCommand::IDENTIFY_TSAR ? "TSAR" : "TANK";
        if (!sm->startCalibration(sensorNameToIndex(name), true))
            return EngineResponse::ERROR_INVALID_STATE;
        currentStatus.webCalibSensorName = name;
        currentStatus.webSearchId = currentStatus.webSearchId >= 0x7fffffff ? 1 :
                                    currentStatus.webSearchId + 1;
        currentStatus.webCalibStatus = SEARCH_RUNNING;
        return EngineResponse::OK;
    }
    // Запоздалые ответы и тесты не должны снова открыть отбор во время охлаждения.
    if (currentStage == Stage::FINISHING_WORK && command != UiCommand::NEXT_STAGE)
        return EngineResponse::ERROR_BUSY;
    // Проверяем при исполнении, в том числе для команд, задержавшихся в очереди.
    // Калибровка датчиков не входит в диапазон команд мастера клапанов.
    const bool reviewCommand = command==UiCommand::CALIB_COMMIT || command==UiCommand::CALIB_DISCARD;
    const bool valveCommand = reviewCommand || command == UiCommand::FINISH_CALIBRATION ||
        (command >= UiCommand::CALIB_START_DRY && command <= UiCommand::CALIB_CANCEL);
    if (valveCommand && (!processRunning || activeProcess != PROCESS_RECT ||
                         currentStage != Stage::VALVE_CAL))
        return EngineResponse::ERROR_BUSY;

    // А20. Подтверждение таблицы и переход к мощности — две разные команды.
    if (currentStage==Stage::VALVE_CAL && valveCalMenu) {
        const auto& w=valveCalMenu->getWizardState();
        if (valveCommand || command==UiCommand::NEXT_STAGE) currentStatus.calibWizard.rejection="";
        auto reject=[&](const char* reason) {
            logger.log(String("CALIB: ")+reason);
            currentStatus.calibWizard.rejection=reason;
            return EngineResponse::ERROR_INVALID_STATE;
        };
        if (w.active && (command==UiCommand::NEXT_STAGE || command==UiCommand::FINISH_CALIBRATION))
            return reject("Закончите или отмените калибровку");
        if (reviewCommand || command==UiCommand::CALIB_CANCEL) {
            if (!w.active || measurementId!=w.measurementId || measuredValve!=int(w.valve)+1)
                return reject("Клапан или попытка изменились");
            if (command==UiCommand::CALIB_CANCEL && w.step==CalibStep::RESULT)
                return reject("Попытка уже завершена");
            if (reviewCommand) {
                if (w.step!=CalibStep::RESULT) return reject("Нет итоговой таблицы");
                if (!valveCalMenu->finishReview(command==UiCommand::CALIB_COMMIT))
                    return reject("Нет замеров или ошибка записи");
                return EngineResponse::OK;
            }
        }
        if (command==UiCommand::CALIB_START_DRY || command==UiCommand::CALIB_START_FLUSH ||
            command==UiCommand::CALIB_START_CAPACITY) {
            if (param<1 || param>3 || (measuredValve && measurementId!=w.measurementId))
                return reject("Неверный клапан или устаревшая попытка");
            const bool started=command==UiCommand::CALIB_START_DRY ? valveCalMenu->startDryRunFromWeb(param) :
                command==UiCommand::CALIB_START_FLUSH ? valveCalMenu->startFlushFromWeb(param) :
                valveCalMenu->startCapacityFromWeb(param);
            if (!started) return reject("Проверьте клапан и порядок шагов");
            return EngineResponse::OK;
        }
    }

    // === КОМАНДА ЗАВЕРШИТЬ КАЛИБРОВКУ (ДО проверки VALVE_CAL) ===
    if (command == UiCommand::FINISH_CALIBRATION) {
        Serial.println("[WebCmd] Finish Calibration -> SET PW & AS");
        logger.log("[WebCmd] Finish Calibration -> SET PW & AS");
        // А09. Выход из мастера не снимает причины тревоги и не перезапускает VREAC.
        changeStage(Stage::SET_PW_AS);
        if (setPwAsMenu) setPwAsMenu->display();
        return EngineResponse::SHOW_PROCESS_SCREEN;
    }

    // Проверяем завершённый замер после очереди. Номер из запроса не выбирает клапан.
    if (command == UiCommand::CALIB_SET_VOLUME || command == UiCommand::CALIB_SAVE_ANYWAY ||
        command == UiCommand::CALIB_REDOMEASURE) {
        if (!valveCalMenu) return EngineResponse::ERROR_INVALID_STATE;
        const auto& w = valveCalMenu->getWizardState();
        if (measurementId <= 0 || measurementId != w.measurementId ||
            w.isTestRunning || measuredValve != int(w.valve)+1 ||
            (w.step != CalibStep::INPUT_VOLUME &&
             !(command==UiCommand::CALIB_REDOMEASURE && w.step==CalibStep::RESULT && w.calculatedCapacity>0)) ||
            (command == UiCommand::CALIB_SAVE_ANYWAY && !w.sanityWarn) ||
            (command == UiCommand::CALIB_SET_VOLUME && w.sanityWarn)) {
            currentStatus.calibWizard.rejection="Клапан, шаг или номер замера изменились";
            logger.log("CALIB: отказ, неверный клапан, шаг или номер замера");
            return EngineResponse::ERROR_INVALID_STATE;
        }
    }

    // === Этап 2.2: решения оператора на sanity-предупреждении ===
    if (command == UiCommand::CALIB_SAVE_ANYWAY) {
        if (valveCalMenu) {
            valveCalMenu->saveAnywayFromWeb();
            valveCalMenu->display();
            Serial.println("[WebCmd] Calib SAVE_ANYWAY");
        }
        return EngineResponse::OK;
    }
    
    if (command == UiCommand::CALIB_REDOMEASURE) {
        if (valveCalMenu) {
            valveCalMenu->redoMeasureFromWeb();
            valveCalMenu->display();
            Serial.println("[WebCmd] Calib REDOMEASURE");
        }
        return EngineResponse::OK;
    }
    
    if (command == UiCommand::CALIB_CANCEL) {
        if (valveCalMenu) {
            valveCalMenu->cancelCalibFromWeb();
            Serial.println("[WebCmd] Calib CANCELLED");
        }
        return EngineResponse::OK;
    }
    // === CALIB_SET_VOLUME: передать измеренный объём для расчёта capacity ===
    if (command == UiCommand::CALIB_SET_VOLUME) {
        if (valveCalMenu) {
            valveCalMenu->setVolumeFromWeb((float)param);
            valveCalMenu->display();
            if (valveCalMenu->getWizardState().invalidMeasure) {
                currentStatus.calibWizard.rejection=valveCalMenu->getWizardState().openedMs ?
                    "Неверный объём или производительность" : "Нет времени открытия, повторите замер";
            logger.log("CALIB: неверный объём или производительность вне пределов");
                return EngineResponse::ERROR_INVALID_STATE;
            }
            Serial.printf("[WebCmd] Calib SET_VOLUME: %d ml\n", param);
            logger.log("[WebCmd] Calib SET_VOLUME: " + String(param) + " ml");
        }
        return EngineResponse::OK;
    }
    // ================================================================

    // === НОВАЯ КОМАНДА ДЛЯ WEB (Кнопка "ДАЛЕЕ") — ДО проверки VALVE_CAL ===
    if (command == UiCommand::NEXT_STAGE) {
        Serial.printf("[WebCmd] NEXT_STAGE received, currentStage=%d\n", (int)currentStage);
        // === Сессия 20: гвард — ручной переход действует только при запущенном процессе
        // и вне аварии. В IDLE команда бессмысленна, в аварии безопаснее игнорировать. ===
        if (!processRunning || emergencyState || currentStage == Stage::IDLE) {
            Serial.println("[WebCmd] NEXT_STAGE ignored: no running process");
            return EngineResponse::ERROR_NO_PROCESS;
        }
        if (currentStage == Stage::VALVE_CAL) {
            Serial.println("[Web] VALVE CAL -> SET PW & AS");
            // === ЛОГИРОВАНИЕ ===
        logger.log("CMD: VALVE CAL -> SET PW & AS");
            changeStage(Stage::SET_PW_AS);
            // Инициализируем меню, чтобы LCD показал настройки
            if (setPwAsMenu) setPwAsMenu->display();
            return EngineResponse::SHOW_PROCESS_SCREEN;
        }
        else if (currentStage == Stage::SET_PW_AS) {
            if (setPwAsMenu && setPwAsMenu->editingCapacity()) return EngineResponse::ERROR_INVALID_STATE;
            if (!checkRectCapacity(false)) return EngineResponse::ERROR_INVALID_STATE;
            Serial.println("[Web] SET PW & AS -> GOLOVY");
            // === ЛОГИРОВАНИЕ ===
        logger.log("CMD:  SET PW & AS -> GOLOVY");
            // Сбрасываем стадию голов перед стартом
            currentGolovyStage = GolovyStage::IDLE;
            changeStage(Stage::GOLOVY);
            return EngineResponse::SHOW_PROCESS_SCREEN;
        }
        // === Сессия 20: ручной переход на следующий этап (одобрено автором) ===
        // Для этапов с «естественным условием завершения» ставим одноразовый флаг:
        // штатное условие на следующем цикле update() сработает раньше (|| skipStageRequested),
        // и переход выполнится РОВНО тем же кодом, что и естественное завершение.
        // RAZGON->WAITING; WAITING->OTBOR/NASEBYA; OTBOR->REPLACEMENT (или BAKSTOP после смены тары);
        // BAKSTOP->FINISHING; NASEBYA->CAL/SET_PW_AS (первый вход) или TELO (после Залёта);
        // FINISHING->досрочное завершение охлаждения (одобрено автором).
        else if (currentStage == Stage::RAZGON || currentStage == Stage::WAITING ||
                 currentStage == Stage::OTBOR  || currentStage == Stage::BAKSTOP  ||
                 currentStage == Stage::NASEBYA || currentStage == Stage::FINISHING_WORK) {
            // При повторной стабилизации не оставляем команду до восстановления.
            if (currentStage == Stage::NASEBYA && counter > 0 && !sensorAdapter->getData().isTsarValid()) {
                skipStageRequested = false;
                logger.log("NEXT_STAGE: NASEBYA -> TELO blocked: TSAR unavailable, stay NASEBYA");
                return EngineResponse::ERROR_INVALID_STATE;
            }
            skipStageRequested = true;
            logger.log(String("CMD: NEXT_STAGE (manual skip) at ") + getStageName(currentStage));
            return EngineResponse::SHOW_PROCESS_SCREEN;
        }
        else if (currentStage == Stage::GOLOVY) {
            // Головы завершены досрочно: штатная процедура finishGolovyStage() —
            // клапан продолжает импульсить до подтверждения (по дизайну GOLOVY_OK)
            logger.log("CMD: NEXT_STAGE (manual skip) at GOLOVY -> GOLOVY_OK");
            finishGolovyStage();
            return EngineResponse::SHOW_PROCESS_SCREEN;
        }
        else if (currentStage == Stage::TELO) {
            // Тело завершено досрочно: штатная процедура finishTelo() —
            // стоп импульсов, закрытие клапанов голов/тела, -> FINISHING_WORK
            finishTelo(configManager->getConfig());
            logger.log("CMD: NEXT_STAGE (manual skip) at TELO -> FINISHING_WORK");
            return EngineResponse::SHOW_PROCESS_SCREEN;
        }
        else if (currentStage == Stage::GOLOVY_OK) {
            // Эквивалент штатного подтверждения «ДА» в диалоге GOLOVY_OK
            return confirmHeads("NEXT_STAGE");
        }
    }
    // ================================================================

    if (currentStage == Stage::VALVE_CAL) {
        if (command == UiCommand::DIALOG_YES) valveCalMenu->handleSetButton();
        else if (command == UiCommand::DIALOG_NO) valveCalMenu->handleBackButton();
        return EngineResponse::OK;
    }
    // ==============================================================

    if (currentStage == Stage::GOLOVY_OK) {
        if (command == UiCommand::DIALOG_YES) {
            return confirmHeads("DIALOG_YES");
        }
    }

    if (currentStage == Stage::REPLACEMENT) {
        // Новый замер мог прийти после последнего update(), но до ответа оператора.
        if ((command == UiCommand::DIALOG_YES || command == UiCommand::DIALOG_NO) &&
            stopDistAtTankLimit()) {
            logger.log(command == UiCommand::DIALOG_YES ?
                "REPLACEMENT: YES ignored, BAKSTOP has priority" :
                "REPLACEMENT: NO received, BAKSTOP has priority");
            return EngineResponse::SHOW_PROCESS_SCREEN;
        }
        if (command == UiCommand::DIALOG_YES) {
            outputManager->openBodyValve();
            logger.log("REPLACEMENT: confirmed by operator. Resuming OTBOR.");
            changeStage(Stage::OTBOR);
            return EngineResponse::SHOW_PROCESS_SCREEN;
        } else if (command == UiCommand::DIALOG_NO) {
            outputManager->closeBodyValve();
            logger.log("REPLACEMENT: skipped by operator. -> BAKSTOP.");
            changeStage(Stage::BAKSTOP);
            return EngineResponse::SHOW_PROCESS_SCREEN;
        }
    }
    // Обычные ответы диалогов процесса не подтверждают и не отменяют поиск.
    if (dialogPending && currentStage == Stage::WATER_TEST) {
        if (command == UiCommand::DIALOG_YES) {
            outputManager->closeWaterValve();
            outputManager->stopMixer();
            dialogPending = false;
            // После диалога старый ответ о готовности уже может оказаться неверным.
            // Отменяем только попытку старта до разгона, без автоматического повтора.
            String missing;
            if (!checkSensorsReady(missing)) {
                currentStatus.sensorErrorMsg = missing;
                stopCurrentProcess();
                return EngineResponse::ERROR_INVALID_STATE;
            }
            // Повторная проверка перед нагревом, если после старта изменили настройку.
            if (activeProcess==PROCESS_RECT && !checkRectCapacity(true)) {
                stopCurrentProcess();
                return EngineResponse::ERROR_INVALID_STATE;
            }
            logger.log("WATER TEST: confirmed by operator");
            changeStage(Stage::RAZGON);
            currentStatus.stageName = "RAZGON"; 
            return EngineResponse::SHOW_PROCESS_SCREEN;
        } else if (command == UiCommand::DIALOG_NO) {
            outputManager->closeWaterValve();
            outputManager->stopMixer();
            dialogPending = false;
            // === ЛОГИРОВАНИЕ ===
            logger.log("Process CANCELLED by user (Water Test)");
            stopCurrentProcess(); 
            return EngineResponse::SHOW_PROCESS_MENU;
        }
    }



    // === Сессия 20: ручное управление клапаном ВОДА из веб-мониторинга ===
    // Доступно ТОЛЬКО когда процесс не запущен: после IND-финала вода остаётся
    // открытой (безопасность индукции) — оператор выключает индукцию вручную
    // и закрывает воду этой кнопкой. Во время процесса вода управляется
    // логикой этапов — ручные команды игнорируются (иначе логика этапа
    // тут же переоткрыла бы клапан, оператор вводился бы в заблуждение).
    if (command == UiCommand::MANUAL_VALVE_WATER_OPEN || command == UiCommand::MANUAL_VALVE_WATER_CLOSE) {
        if (processRunning) {
            Serial.println("[WebCmd] Manual WATER command ignored: process running");
            return EngineResponse::ERROR_BUSY;
        }
        if (command == UiCommand::MANUAL_VALVE_WATER_OPEN) {
            outputManager->openWaterValve();   // внутри гвард emergencyState — при аварии не откроет
            logger.log("CMD: Manual WATER valve OPEN (web)");
        } else {
            // Закрытие разрешено и в аварии (closeWaterValve без гвардов):
            // оператор должен иметь возможность закрыть воду в любой ситуации
            outputManager->closeWaterValve();
            logger.log("CMD: Manual WATER valve CLOSE (web)");
        }
        return EngineResponse::OK;
    }
    
    // --- Запуск DIST ---
    if (command == UiCommand::START_DIST && !processRunning) {
        String errMsg;
        if (!checkSensorsReady(errMsg)) {
            // Сохраняем текст ошибки в статус — меню прочитает его и покажет экран ошибки
            currentStatus.sensorErrorMsg = errMsg;
            Serial.println("[Process] START_DIST BLOCKED. Problem sensors: " + errMsg);
            return EngineResponse::ERROR_INVALID_STATE;
        }
        currentStatus.sensorErrorMsg = ""; // Сброс: датчики в норме
        if (!startProcess(PROCESS_DIST)) return EngineResponse::ERROR_BUSY;
        return EngineResponse::SHOW_WATER_TEST;
    }

    // --- Запуск RECT ---
    if (command == UiCommand::START_RECT && !processRunning) {
        String errMsg;
        if (!checkSensorsReady(errMsg)) {
            currentStatus.sensorErrorMsg = errMsg;
            Serial.println("[Process] START_RECT BLOCKED. Problem sensors: " + errMsg);
            return EngineResponse::ERROR_INVALID_STATE;
        }
        currentStatus.sensorErrorMsg = ""; // Сброс: датчики в норме
        const auto& startCfg = configManager->getConfig();
        if (startCfg.headsTypeKSS && !startCfg.useHeadValve && !startCfg.bodyValveNC) {
            currentStatus.sensorErrorMsg = "KSS: HEADS or NC";
            logger.log("RECT: КСС требует клапан голов или НЗ тела");
            return EngineResponse::ERROR_INVALID_STATE;
        }
        if (!checkRectCapacity(true)) return EngineResponse::ERROR_INVALID_STATE;
        if (!startProcess(PROCESS_RECT)) return EngineResponse::ERROR_BUSY;
        return EngineResponse::SHOW_WATER_TEST;
    }
    
    return EngineResponse::OK;
}

bool ProcessEngine::startProcess(ProcessType type) {
    // Проверка нужна и для прямого запуска, не только для команд меню.
    String reason;
    if (processRunning || !checkSensorsReady(reason)) return false;
    // Отклонённый запуск не стирает итог предыдущего прогона.
    if (!configManager->startProcess(type)) return false;
    // Закрыть устаревший результат поиска до первого диалога запуска.
    SensorManager::getInstance()->discardCandidate("process started");
    currentStatus.webCalibStatus = 0;
    currentStatus.webCalibSensorName = "";
    activeProcess = type;
    cloudStartId[0] = 0; // Новый пуск не наследует связь с прежним СТОП.
    runId = bootId + "-" + String(++runNumber);
    rectVolumes = type == PROCESS_RECT;
    // Обнуляем историю только при успешном старте, не при повторном входе в тело.
    shporaReductionCount=0;
    shporaFraction=1.0f;
    deltaReadSeen=false;
    deltaSamples=0;
    currentStatus.primaryHeadsTarget=-1;
    currentStatus.extraHeadsActive=false;
    bodyVolDone = headsVolSub = 0;
    currentStatus.bodyVolDone = currentStatus.headsVolDone = currentStatus.headsVolSub = 0;
    currentStatus.bodySpeedCalc = currentStatus.bodySpeed = currentStatus.headsSpeed = currentStatus.headsSpeedCalc = 0;
    currentStatus.bodyCycle = currentStatus.headsVolTarget = currentStatus.rectVolumeTarget = 0;
    currentStatus.processTimeSec = currentStatus.stageTimeSec = currentStatus.finishingRemainSec = 0;
    currentStatus.rectTimeRemaining = 0;
    currentGolovyStage = GolovyStage::IDLE;
    golovyTargetTime = 0;
    currentStatus.rectSubStage = currentStatus.rectMethodName = currentStatus.bodyMethodName = "";
    processPaused = false;
    processRunning = true;
    // Отсутствие BME280 до старта допустимо. Отмечаем его как исходное
    // состояние, чтобы отличить последующую потерю от запуска без датчика.
    currentStatus.sensorLoss = SensorLossState{};
    if (!sensorAdapter->getData().isBmeValid())
        currentStatus.sensorLoss.active = SensorLossState::BME;
    // А16: регистрация уже зафиксировала время до записи EEPROM.
    processStartTime = configManager->getConfig().processStartTime;
    counter = 0;
    nasebTimeOverride = 0;   // ФИКС L1: сброс одноразовой подмены от прошлого процесса
    
    emergencyState = false; alarmTSA_Active = false; alarmBOX_Active = false;
    currentStatus.alarm = AlarmType::NONE;
    currentStatus.alarmTimerSec = 0;
    outputManager->stopAlarm(); outputManager->resetEmergency();
    
    razgonMixerStarted = false;
    midtermHandled = false;
    // FIX Б1 (аудит 17.12, да автора): СТОП прямо на ТЕСТЕ ВОДЫ обходит диалог ДА/НЕТ,
    // и флаг dialogPending оставался поднятым. При следующем старте handleWaterTest()
    // видит флаг и пропускает «открыть воду» — оператор видел вопрос «Вода течёт?»
    // при физически закрытом клапане (эмуляция T7f: вода не открыта). Сброс при
    // каждом старте гарантирует: диалог и вода отрабатывают заново на каждом запуске.
    dialogPending = false;
    
    // Сброс переменных TELO при старте
    rtsarM = 0.0f;
    adPressM = 0.0f;
    currentStatus.pressureCorrection = 0.0f;
    teloBmeReferenceCaptured = false;
    teloBmeWasAvailable = true;
    teloLastOpenMs = -1;
    teloLastCloseMs = -1;
    // Сессия 16: сброс отложенного захвата опорных значений
    teloRefCaptured = false;
    teloRefTimerStart = 0;

    // === НОВОЕ: Сброс накопленного объема голов ===
    headsVolDone = 0.0f;
    lastVolCalcTime = millis();  // Этап 2.1: интегратор объёма — на сим-часы
    // ==============================================
    if (type == PROCESS_DIST) {
        outputManager->setBodyValveType(false); 
    } else {
        outputManager->setBodyValveType(configManager->getConfig().bodyValveNC);
    }
    

String procName = getProcessName();
    Serial.print("[Process] START: ");
    Serial.println(getProcessName()); // Вывод названия процесса (исправлено)
 // === ДОБАВИТЬ ЛОГИРОВАНИЕ ===
    logger.log("Process START: " + procName);
    // Ключевые параметры конфигурации
    SystemConfig& cfg = configManager->getConfig();
    if (type == PROCESS_DIST) {
        // Сессия 10: midterm в десятых долях — лог с одним знаком + крепость отбора.
        // Сессия 11: уставка приведена к 760 мм рт.ст. (указываем в логе для ясности)
        logger.log("  razgonTemp: " + String(cfg.razgonTemp) + "C"
                 + "  bakStopTemp: " + String(cfg.bakStopTemp) + "C"
                 + "  midterm: " + String(cfg.midterm * 0.1f, 1) + "C ref760"
                 + " (" + String(cfg.midterm_abv * 0.1f, 1) + "%)" );
    } else {
        logger.log("  razgonTemp: " + String(cfg.razgonTemp) + "C"
                 + "  asVolume: " + String(cfg.asVolume) + "L"
                 + "  nasebTime: " + String(cfg.nasebTime) + "min"
                 + "  reklapTime: " + String(cfg.reklapTime) + "min");
    }
    // ============================

    // === Этап 6 (С44): открываем CSV-телеметрию нового прогона ===
    // Файл /data/run_<DIST|RECT>_<дата>.csv создаётся ДО первого этапа,
    // чтобы строка первого этапа (WATER_TEST) уже попала в файл. Если SD
    // недоступна — телеметрия не пишется, процесс идёт как шёл.
    telemetry.beginProcess(getProcessName());

    changeStage(Stage::WATER_TEST);
    return true;
}

bool ProcessEngine::stopCurrentProcess() {
    if (!processRunning) return false;
    // === Этап 6 (С44): закрываем CSV до смены этапа. Этот путь — только
    // отмена на ТЕСТЕ ВОДЫ (DIALOG_NO): строка финала не нужна, файл закрываем
    // идемпотентно (если CSV уже закрыт — no-op).
    telemetry.endProcess();
    processRunning = false;
    activeProcess = PROCESS_NONE;
    configManager->stopProcess();
    changeStage(Stage::IDLE);
    return true;
}

void ProcessEngine::emergencyStop() {
    // Резервный вход не отключает охлаждение и не создаёт второй отчёт.
    if (!processRunning || currentStage == Stage::FINISHING_WORK) return;
    currentStatus.safety = SafetyState::EMERGENCY;
    changeStage(Stage::FINISHING_WORK);
    logger.log("Emergency stop: cooling started");
}

// ==================== STAGE HANDLERS ====================
void ProcessEngine::printStartupInfo() {
    Serial.println(F("\n========================================"));
    Serial.println(F("       SYSTEM STARTUP REPORT"));
    Serial.println(F("========================================"));
    
    // 1. Загрузка конфигурации
    SystemConfig cfg = configManager->getConfig();
    
    // 2. Прогрев датчиков
    Serial.println(F("Sensors warm-up..."));
    sensorAdapter->update(); 
    delay(1000);             
    sensorAdapter->update(); 
    
    const SensorData& data = sensorAdapter->getData();

    // --- БЛОК 1: СИСТЕМА ---
    Serial.println(F("--- SYSTEM CONFIG ---"));
    Serial.print(F("  Heater Type    : ")); Serial.println(cfg.heaterType);
    Serial.print(F("  Power (W)      : ")); Serial.println(cfg.power);
    Serial.print(F("  Full Power     : ")); Serial.println(cfg.fullPwr ? "YES" : "NO");

    // --- БЛОК 2: ДИСТИЛЛЯЦИЯ (DIST) ---
    Serial.println(F("\n--- DISTILLATION SETTINGS ---"));
    Serial.print(F("  Valve Use      : ")); Serial.println(cfg.valveuse ? "YES" : "NO");
    Serial.print(F("  Midterm Temp   : ")); Serial.print(cfg.midterm * 0.1f, 1); Serial.println(" C");
    Serial.print(F("  BakStop Temp   : ")); Serial.print(cfg.bakStopTemp); Serial.println(" C");
    Serial.print(F("  Mixer Enabled  : ")); Serial.println(cfg.mixerEnabled ? "YES" : "NO");
    if (cfg.mixerEnabled) {
        Serial.print(F("  Mixer On (s)   : ")); Serial.println(cfg.mixerOnTime);
        Serial.print(F("  Mixer Off (s)  : ")); Serial.println(cfg.mixerOffTime);
    }

    // --- БЛОК 3: РЕКТИФИКАЦИЯ (RECT) ---
    Serial.println(F("\n--- RECTIFICATION SETTINGS ---"));
    Serial.print(F("  AS_Volume      : ")); Serial.println(cfg.asVolume);
    Serial.print(F("  Cycle Limit    : ")); Serial.println(cfg.cycleLim);
    Serial.print(F("  Calibraton     : ")); Serial.println(cfg.calibration ? "YES" : "NO");
    Serial.print(F("  Razgon Temp    : ")); Serial.print(cfg.razgonTemp); Serial.println(" C");
    Serial.print(F("  Naseb Time(m)  : ")); Serial.println(cfg.nasebTime);
    Serial.print(F("  Reklap Time(m) : ")); Serial.println(cfg.reklapTime);
    
    // --- БЛОК 4: КЛАПАНА (VALVES) ---
    Serial.println(F("\n--- VALVE CAPACITY ---"));
    // Головы
    Serial.print(F("  Use Head Valve : ")); Serial.println(cfg.useHeadValve ? "YES" : "NO");
    Serial.print(F("  Heads Type KSS : ")); Serial.println(cfg.headsTypeKSS ? "YES" : "NO");
    Serial.print(F("  Head Cap (ml/m): ")); Serial.println(cfg.valve_head_capacity);
    // Тело
    Serial.print(F("  Body Valve NC  : ")); Serial.println(cfg.bodyValveNC ? "NC" : "NO");
    Serial.print(F("  Body Cap (ml/m): ")); Serial.println(cfg.valve_body_capacity);
    Serial.print(F("  Body Cap0(NO)  : ")); Serial.println(cfg.valve0_body_capacity);
    
    // Параметры TELO
    Serial.print(F("  Delta (C)      : ")); Serial.println(cfg.delta);
    Serial.print(F("  Histeresis (C) : ")); Serial.println(cfg.histeresis);
    // Correlation теперь константа, но выводим то, что в памяти для информации
    Serial.print(F("  Correlation(E) : ")); Serial.println(cfg.correlation); 

    // --- БЛОК 5: БЕЗОПАСНОСТЬ И СЕТЬ ---
    Serial.println(F("\n--- SAFETY & NETWORK ---"));
    Serial.print(F("  TSA Limit (C)  : ")); Serial.println(cfg.tsaLimit);
    Serial.print(F("  Box Max Temp(C): ")); Serial.println(cfg.boxMaxTemp);
    Serial.print(F("  Emergency (min): ")); Serial.println(cfg.emergencyTime);
    Serial.print(F("  WiFi Check(m)  : ")); Serial.println(cfg.chekwifi);     // ИСПРАВЛЕНО

    // --- БЛОК 6: ДАТЧИКИ ---
    Serial.println(F("\n--- SENSORS (CURRENT) ---"));
    Serial.print(F("  TSA (Column top): ")); Serial.print(data.tsa.value); Serial.println(" C");
    Serial.print(F("  TSAR (Tsarga)  : ")); Serial.print(data.tsar.value); Serial.println(" C");
    Serial.print(F("  AQUA (Water)   : ")); Serial.print(data.aqua.value); Serial.println(" C");
    Serial.print(F("  TANK (Cube)    : ")); Serial.print(data.tank.value); Serial.println(" C");
    Serial.print(F("  Pressure (hPa) : ")); Serial.println(data.pressure);
    Serial.print(F("  Box Temp       : ")); Serial.print(data.boxTemp); Serial.println(" C");
    
    Serial.println(F("========================================"));
    Serial.println(F("System Ready. Waiting for command..."));
    Serial.println();
    logger.log("System Ready. Waiting for command...");
}
void ProcessEngine::handleIdleState() {}

void ProcessEngine::handleWaterTest() {
    currentStatus.stageName = "WATER_TEST"; 
    if (!dialogPending) {
        outputManager->openWaterValve(); 
        // А06. Мешалку DIST запускает только разгон после подтверждения воды.
        dialogPending = true;
        
    }
}

void ProcessEngine::handleRazgon() {
    currentStatus.stageName = "RAZGON";
    const SensorData& data = sensorAdapter->getData();
    SystemConfig& cfg = configManager->getConfig(); 

    if (cfg.heaterType == 0) { 
        if (activeProcess == PROCESS_RECT) outputManager->setHeater(true, true); 
        else outputManager->setHeater(true, cfg.fullPwr);
    } else {
        outputManager->setHeater(false, false);
    }

    if (activeProcess == PROCESS_DIST && cfg.mixerEnabled) {
        if (!outputManager->isMixerCycling()) outputManager->startMixerCycling(cfg.mixerOnTime, cfg.mixerOffTime);
    } else if (outputManager->isMixerCycling()) outputManager->stopMixer();

    // === Сессия 20: || skipStageRequested — ручной переход «ДАЛЕЕ» (кнопка в веб).
    // Переход выполняется этим же кодом: нагрев на поддержание, вода, инициализация клапанов ===
    // Не откладывать «Далее» до случайного восстановления измерения.
    if (!data.isTankValid()) { skipStageRequested = false; return; }
    if (data.tank.value >= cfg.razgonTemp || skipStageRequested) {
        if (skipStageRequested && data.tank.value < cfg.razgonTemp) {
            logger.log("RAZGON: skipped by operator (TANK " + String(data.tank.value, 1) + "C < set " + String(cfg.razgonTemp) + "C)");
        }
        Serial.println("[Process] RAZGON complete.");
        logger.log("[Process] RAZGON complete."
                 + String("  TSA: ") + String(data.tsa.value, 1) + "C"
                 + "  time: " + String(millis() / 60000) + "min");
        if (cfg.heaterType == 0) outputManager->setHeater(true, false);
        outputManager->openWaterValve();

                if (activeProcess == PROCESS_RECT) {
            // Инициализация клапанов для RECT
            if (cfg.useHeadValve) outputManager->closeHeadValve(); // Головы всегда NC -> Close = LOW
            outputManager->closeBodyValve(); // Close учитывает тип (NC->LOW, NO->HIGH)
        } else {
            // Инициализация клапанов для DIST
            if (cfg.useHeadValve) outputManager->closeHeadValve();
            // В DIST используется только НО клапан.
            // "Открыть" для НО -> LOW. Функция openBodyValve сделает это, если в конфиге NO.
            if (cfg.valveuse) outputManager->openBodyValve(); 
        }
        changeStage(Stage::WAITING);
    }
}

void ProcessEngine::handleWaiting() {
    currentStatus.stageName = "WAITING";
    const SensorData& data = sensorAdapter->getData();
    SystemConfig& cfg = configManager->getConfig(); 

    outputManager->openWaterValve();

    if (activeProcess == PROCESS_DIST && cfg.mixerEnabled) {
        if (!outputManager->isMixerCycling()) outputManager->startMixerCycling(cfg.mixerOnTime, cfg.mixerOffTime);
    } else if (outputManager->isMixerCycling()) outputManager->stopMixer();

    if (activeProcess == PROCESS_RECT && !cfg.bodyValveNC) outputManager->closeBodyValve();

    if (previousStage != Stage::WAITING) { 
        waitingRefCaptured = false;   // Новый заход в этап: точку отсчёта берём заново
        if (data.isTsarValid()) {
            initialTsarTemp = data.tsar.value;   // Датчик исправен — точка отсчёта сразу
            waitingRefCaptured = true;
        } else {
            // ФИКС L2: НЕ ставим initialTsarTemp = 0.0f (старый код).
            // Порог выхода был бы 0 + 5 = 5 °C, и этап завершился бы сразу
            // после восстановления датчика: любая горячая колонна выше 5 °C,
            // реальный прогрев не проверялся бы вовсе.
            logger.log("WARNING: TSAR not valid at WAITING start! Waiting for sensor...");
            Serial.println("[WAITING] TSAR invalid at start, waiting for sensor recovery.");
        }
        logger.log("WAITING: start. TSAR: " + String(data.tsar.value, 1) + "C"
                 + "  TSA: " + String(data.tsa.value, 1) + "C");
        previousStage = Stage::WAITING; 
    }

    // Динамический захват точки отсчёта: если на входе датчик был не готов,
    // берём ПЕРВЫЙ валидный замер как точку отсчёта (выполняется один раз).
    if (!waitingRefCaptured && data.isTsarValid()) {
        initialTsarTemp = data.tsar.value;
        waitingRefCaptured = true;
        logger.log("WAITING: TSAR ready. Reference captured: " + String(initialTsarTemp, 1) + "C");
        Serial.println("[WAITING] TSAR ready, reference captured: " + String(initialTsarTemp, 1) + "C");
    }

    // Выход только если точка отсчёта захвачена, датчик валиден и прогрелся на 5°C
    // === Сессия 20: || skipStageRequested — ручной переход «ДАЛЕЕ» (кнопка в веб) ===
    if (skipStageRequested || (waitingRefCaptured && data.isTsarValid() && data.tsar.value >= (initialTsarTemp + 5.0f))) {
        if (skipStageRequested && !(waitingRefCaptured && data.tsar.value >= (initialTsarTemp + 5.0f))) {
            logger.log("WAITING: skipped by operator (TSAR " + String(data.tsar.value, 1) + "C)");
        }
        logger.log("WAITING: complete. TSAR: " + String(data.tsar.value, 1) + "C"
                 + "  time: " + String(currentStatus.stageTimeSec / 60) + "min");
        if (activeProcess == PROCESS_DIST) changeStage(Stage::OTBOR);
        else changeStage(Stage::NASEBYA);
    }
}

// ==================== DIST LOGIC ====================

// Статические переменные для Midterm (смена тары)
// Сессия 11: уставка cfg.midterm хранится как температура куба, ПРИВЕДЁННАЯ к 760 мм рт.ст.
// (эталон таблицы крепостей). Поэтому триггер использует ЖИВОЕ давление на всём протяжении
// этапа OTBOR: оно обновляется при каждом доступном опросе BME; при пропаче датчика
// остаётся последнее известное значение (data.pressure хранит последний корректный отсчёт);
// если BME не было доступно ни разу — используется 760 (коррекция отсутствует).
// Раньше давление замораживалось на старте OTBOR, а уставка в web считалась по давлению
// в момент сохранения настроек — при их рассогласовании сдвиг срабатывания доходил
// до 0.037*C на каждый мм рт.ст. (~1.1C при 30 мм рт.ст.).
static bool distBmeReferenceCaptured = false;   // BME был доступен хотя бы раз за этап
static bool distBmeWasAvailable = true;         // состояние на предыдущей итерации
static float distMidtermPressureMmHg = 760.0f;  // ЖИВОЕ (или последнее известное) давление, мм рт.ст.

// И в отборе, и при смене тары используем только подтверждённый свежий TANK.
// Для BAKSTOP берём измеренную температуру, без поправки MIDTERM на давление.
bool ProcessEngine::stopDistAtTankLimit() {
    const SensorData& data = sensorAdapter->getData();
    const SystemConfig& cfg = configManager->getConfig();
    if (!data.isTankValid() || data.tank.value < cfg.bakStopTemp) return false;

    // Сначала закрываем управляемый отбор и снимаем мощность. Контактор
    // остаётся включён до штатного перехода из BAKSTOP в охлаждение.
    if (cfg.valveuse) outputManager->closeBodyValve();
    outputManager->setHeaterPowerOff();
    logger.log(String(getStageName(currentStage)) + ": bakStop reached. TANK: " + String(data.tank.value, 1) + "C");
    changeStage(Stage::BAKSTOP);
    return true;
}

void ProcessEngine::handleDistOtbor() {
    currentStatus.stageName = "OTBOR";
    // При одновременном достижении двух порогов не ждём смены тары.
    if (stopDistAtTankLimit()) return;
    const SensorData& data = sensorAdapter->getData();
    SystemConfig& cfg = configManager->getConfig(); 

    if (previousStage != Stage::OTBOR) {
        logger.log(String("OTBOR: start. TANK: ") + (data.isTankValid() ? String(data.tank.value, 1) + "C" : String("--")));
        previousStage = Stage::OTBOR;
        
        // === СТАРТ ОТСЛЕЖИВАНИЯ ДАВЛЕНИЯ ДЛЯ MIDTERM (Сессия 11: живое давление) ===
        if (currentStatus.bmeAvailable) {
            distMidtermPressureMmHg = data.pressure * 0.75006f; // гПа -> мм рт.ст.
            distBmeReferenceCaptured = true;
            distBmeWasAvailable = true;
            logger.log("OTBOR: BME pressure tracking for Midterm. Pressure: " + String(distMidtermPressureMmHg, 1) + " mmHg");
        } else {
            distMidtermPressureMmHg = 760.0f; // коррекция без BME невозможна — считаем уставку эталонной
            distBmeReferenceCaptured = false;
            distBmeWasAvailable = false;
            logger.log("WARNING: BME280 not available at OTBOR start! Midterm correction DISABLED (P=760).");
        }
        // ===========================================================================
    }
    
    // Живое давление: обновляем на КАЖДОЙ итерации при доступном BME (Сессия 11).
    // При пропаче датчика просто перестаём обновлять — переменная хранит последнее
    // известное значение (заморозка). При восстановлении/первом появлении — продолжаем.
    if (currentStatus.bmeAvailable) {
        bool bmeJustCameOnline = !distBmeWasAvailable;
        distMidtermPressureMmHg = data.pressure * 0.75006f; // гПа -> мм рт.ст.
        distBmeReferenceCaptured = true;
        distBmeWasAvailable = true;
        if (bmeJustCameOnline) {
            logger.log("OTBOR: Midterm pressure tracking resumed: " + String(distMidtermPressureMmHg, 1) + " mmHg");
        }
    } else if (distBmeWasAvailable && distBmeReferenceCaptured) {
        logger.log("OTBOR: Midterm pressure frozen at: " + String(distMidtermPressureMmHg, 1) + " mmHg");
        distBmeWasAvailable = false;
    }

    if (cfg.mixerEnabled) {
        if (!outputManager->isMixerCycling()) outputManager->startMixerCycling(cfg.mixerOnTime, cfg.mixerOffTime);
    } else if (outputManager->isMixerCycling()) outputManager->stopMixer();

        // Логика Midterm (Смена посуды)
    if (!midtermHandled) {
        // Сессия 10: уставка хранится x10 — рабочий порог float без округления до целого.
        // Сессия 11: уставка — температура куба, приведённая к 760 мм рт.ст.; сравниваем
        // с ней ЖИВУЮ приведённую температуру. Поправка: T_прив = T_изм + (760 - P)*0.037,
        // т.е. при давлении ниже 760 срабатывание происходит при более НИЗКОЙ сырой
        // температуре куба (та же концентрация — кипение ниже). Предварительный фильтр
        // по сырой T убран: при P<760 он блокировал коррекцию (поправка положительная,
        // но фильтр не пропускал, пока сырая T не дойдёт до уставки — поправка инертна).
        float midtermSet = cfg.midterm * 0.1f;

        // Приведённая к 760 мм рт.ст. температура куба (живое/последнее известное давление)
        // Недостоверное значение не используем в температурной поправке.
        const bool tankReady = data.isTankValid();
        float tankCorrected = tankReady ? data.tank.value + (760.0 - distMidtermPressureMmHg) * 0.037 : 0;

        // === Сессия 20: || skipStageRequested — ручной переход «ДАЛЕЕ»: форс смены тары ===
        if ((tankReady && tankCorrected >= midtermSet) || skipStageRequested) {
            if (cfg.valveuse) outputManager->closeBodyValve();
            midtermHandled = true;
            // Ручная смена тары не подтверждает достижение температуры.
            if (!tankReady) {
                logger.log("OTBOR: midterm skipped by operator (TANK unavailable)");
            } else if (tankCorrected < midtermSet) {
                logger.log("OTBOR: midterm skipped by operator (T760 " + String(tankCorrected, 1) + "C < set " + String(midtermSet, 1) + "C)");
            } else {
                logger.log("OTBOR: midterm reached. T=" + String(data.tank.value, 1) + "C (Reduced to 760: " + String(tankCorrected, 1) + "C, set " + String(midtermSet, 1) + "C/" + String(cfg.midterm_abv * 0.1f, 1) + "%, P=" + String(distMidtermPressureMmHg, 0) + " mmHg)");
            }
            changeStage(Stage::REPLACEMENT);
            return;
        }
    }

    // После смены тары «Далее» вручную завершает отбор даже без показания.
    if (skipStageRequested && midtermHandled) {
        if (cfg.valveuse) outputManager->closeBodyValve();
        if (!data.isTankValid()) {
            logger.log("OTBOR: bakStop skipped by operator (TANK unavailable)");
        } else {
            logger.log("OTBOR: bakStop skipped by operator (TANK " + String(data.tank.value, 1) + "C < set " + String(cfg.bakStopTemp) + "C)");
        }
        changeStage(Stage::BAKSTOP);
    }
}

void ProcessEngine::handleDistReplacement() {
    currentStatus.stageName = "REPLACEMENT";
    // Пока оператор меняет тару, температура в кубе может продолжать расти.
    stopDistAtTankLimit();
}

void ProcessEngine::handleDistBakstop() {
    currentStatus.stageName = "BAKSTOP";

    if (previousStage != Stage::BAKSTOP) {
        const SensorData& data = sensorAdapter->getData();
        // По температуре мощность уже снята. При ручном переходе снимаем её здесь.
        if (outputManager->isHeaterOn()) outputManager->setHeaterPowerOff();
        logger.log(String("BAKSTOP: start. TANK: ") + (data.isTankValid() ? String(data.tank.value, 1) + "C" : String("--")));
        logger.log("BAKSTOP: Heater power OFF (contactor kept)");
        Serial.println("[BAKSTOP] Heater power pins OFF");
        previousStage = Stage::BAKSTOP;
    }

    // === Сессия 20: || skipStageRequested — ручной переход «ДАЛЕЕ»: форс выхода из БАКСТОП ===
    // При ответе из диалога статус ещё содержит время ожидания смены тары.
    // Задержку контактора отсчитываем только от фактического входа в BAKSTOP.
    const unsigned long elapsed = (millis() - stageStartTime) / 1000UL;
    if (elapsed >= activeBakstopSec || skipStageRequested)
        changeStage(Stage::FINISHING_WORK);
}

// ==================== RECT LOGIC ====================

void ProcessEngine::handleNasebya() {
    currentStatus.stageName = "NASEBYA";
    SystemConfig& cfg = configManager->getConfig();
    outputManager->openWaterValve();

    if (previousStage != Stage::NASEBYA) {
        const SensorData& data = sensorAdapter->getData();
        // ФИКС L1: показываем фактическую цель этапа (после залёта это reklapTime)
        int effNaseb = (nasebTimeOverride > 0) ? nasebTimeOverride : cfg.nasebTime;
        logger.log("NASEBYA: start. TSAR: " + String(data.tsar.value, 1) + "C"
                 + "  target: " + String(effNaseb) + "min");
        previousStage = Stage::NASEBYA;
    }
    
    // ФИКС L1: таймер этапа использует одноразовую подмену, если она активна
    unsigned long targetSeconds = (unsigned long)((nasebTimeOverride > 0) ? nasebTimeOverride : cfg.nasebTime) * 60;
    
    // === ЛОГИКА ЗАВЕРШЕНИЯ СТАБИЛИЗАЦИИ ===
    // === Сессия 20: || skipStageRequested — ручной переход «ДАЛЕЕ»: форс завершения стабилизации ===
    if (currentStatus.stageTimeSec >= targetSeconds || skipStageRequested) {
        const SensorData& data = sensorAdapter->getData();
        // Повторяем проверку в момент исполнения, до сообщения об успехе.
        if (counter > 0 && !data.isTsarValid()) {
            if (!returnBlocked || skipStageRequested)
                logger.log(String(skipStageRequested ? "NEXT_STAGE" : "AUTO") +
                           ": NASEBYA -> TELO blocked: TSAR unavailable, stay NASEBYA");
            skipStageRequested = false;
            returnBlocked = true;
            return;
        }
        Serial.println("[Process] NASEBYA complete.");
        logger.log("[Process] NASEBYA complete. TSAR: " + String(data.tsar.value, 1) + "C");

        // 1. Первый вход (counter == 0) -> переход к настройкам или калибровке
        if (counter == 0) {
            if (cfg.calibration) {
                changeStage(Stage::VALVE_CAL);
                valveCalMenu->display(); 
            } else {
                changeStage(Stage::SET_PW_AS);
                if (setPwAsMenu) setPwAsMenu->display();
            }
        } 
        // 2. Повторный вход (только для метода Стандарт)
        // Шпора сюда не попадает, она сразу финишит при Залёте.
        else {
            const SensorData& data = sensorAdapter->getData();
            
            // Пересчитываем поправку давления (актуальная на текущий момент)
            // А12. Без опоры при входе в «Тело» поправка отключена и при возврате.
            const float pCorr = teloBmeReferenceCaptured ? (data.pressure - adPressM) * cfg.pressureCoeff : 0.0f;
            
            // Порог возврата: должна упасть ниже уставки Залёта (rtsarM + Histeresis)
            currentStatus.pressureCorrection = pCorr;
            float threshold = rtsarM + cfg.histeresis + pCorr;

            logger.log("NASEBYA (zalyot): TSAR: " + String(data.tsar.value, 2) + "C"
                     + "  threshold: " + String(threshold, 2) + "C"
                     + "  time: " + String(currentStatus.stageTimeSec / 60) + "min");

            // === Сессия 20: || skipStageRequested — после Залёта «ДАЛЕЕ» форсирует возврат
            // в ТЕЛО даже если TSAR ещё не упала ниже порога (решение оператора, логируем) ===
            if (data.tsar.value < threshold || skipStageRequested) {
                if (skipStageRequested && data.tsar.value >= threshold) {
                    logger.log("NASEBYA: return to TELO forced by operator (TSAR " + String(data.tsar.value, 2) + "C still above threshold " + String(threshold, 2) + "C)");
                }
                // Принудительный переход при высокой температуре не означает нормализацию.
                if (data.tsar.value < threshold) logger.log("TSAR normalized. Resuming TELO.");
                // Принудительный возврат выше порога сохраняет прежний порядок новой фиксации.
                else teloRefCaptured = false;
                // Сброс таймера расчёта объёма: без этого первый dt_h
                // после NASEBYA охватит всё время "на себя" (клапан был закрыт),
                // и фантомный объём (скорость × время_NASEBYA) прибавится к bodyVolDone
                lastVolCalcTime = millis();  // Этап 2.1: тот же сим-базис, что у интегратора
                changeStage(Stage::TELO);
            } else {
                Serial.println("[Process] TSAR still high! Finishing process.");
                changeStage(Stage::FINISHING_WORK);
                logger.log("TSAR still high after stabilization! Finishing process.");
            }
        }
    }
}

// ==================== GOLOVY LOGIC ====================

// === РАСЧЁТ ТАЙМИНГОВ КЛАПАНА (с уменьшением износа) ===
// А24. Ограничиваем расчёт до округления миллисекунд, как в формуле импульсов.
static float pulseRate(float target, float capacity, int minOpen, int& limit) {
    if (capacity<=0) { limit=4; return 0; }
    if (target<=0) { limit=3; return 0; }
    if (minOpen<=0) minOpen=100;
    const float full=capacity*60.0f;
    const float low=full/1000.0f;
    const float high=full*(minOpen>=900 ? 0.9f : minOpen/(minOpen+100.0f));
    if (target<low) { limit=1; return low; }
    if (target>high) { limit=2; return high; }
    limit=0;
    return target;
}

// Предыдущий интервал уже начислен. Запоминаем скорость именно этой команды.
void ProcessEngine::applyBodyPulse(float target, const SystemConfig& cfg) {
    int limit;
    const float capacity=cfg.valve_body_capacity;
    currentStatus.bodySpeed=pulseRate(target,capacity,cfg.minOpenTime,limit);
    if (limit!=currentStatus.bodyLimit) {
        currentStatus.bodyLimit=limit;
        const char* cause=limit==1?"LOW":limit==2?"HIGH":limit==3?"ZERO SPEED":limit==4?"NO BCAP":"OK";
        logger.log(String("TELO: pulse ")+cause+" "+String(currentStatus.bodySpeed,1)+" ml/h");
    }
    // Не выдаём первый импульс при нуле. Независимый клапан голов не затрагиваем.
    if (limit>=3) {
        outputManager->stopBodyValveTest();
        if (outputManager->isBodyValveOpen()) outputManager->closeBodyValve();
        return;
    }
    int openMs, closeMs;
    calcValveTiming(target,capacity,openMs,closeMs);
    if (cfg.cycleLim==1 && (openMs!=teloLastOpenMs || closeMs!=teloLastCloseMs)) {
        Serial.printf("[TELO] Shpora: open=%ums, close=%ums, speed=%.1f ml/h\n",openMs,closeMs,currentStatus.bodySpeed);
        teloLastOpenMs=openMs;
        teloLastCloseMs=closeMs;
    }
    outputManager->startBodyValveCycling(openMs,closeMs);
}

void ProcessEngine::calcValveTiming(float targetSpeed, float capacity, int& openMs, int& closeMs) {
    SystemConfig& cfg = configManager->getConfig();
    int minOpen = cfg.minOpenTime > 0 ? cfg.minOpenTime : 100;
    
    // Ноль не должен превращаться в запасной импульс.
    if (capacity<=0 || targetSpeed<=0) {
        openMs=closeMs=0;
        return;
    }

    float dutyCycle = targetSpeed / (capacity * 60.0f);
    if (dutyCycle > 0.9f) dutyCycle = 0.9f;
    if (dutyCycle < 0.001f) dutyCycle = 0.001f;
    
    // === ОПТИМИЗАЦИЯ ИЗНОСА КЛАПАНА ===
    // Используем minOpen как базу для длины цикла
    // Если нужна большая скорость - увеличиваем время открытия (меньше срабатываний)
    // Если нужна маленькая скорость - используем minOpen как раньше
    
    float idealOpenMs = dutyCycle * minOpen;  // Идеальное время открытия для данного duty cycle
    
    if (idealOpenMs >= minOpen) {
        // Большая скорость: увеличиваем время открытия, уменьшаем износ
        openMs = (int)(idealOpenMs + 0.5f);
        closeMs = minOpen - openMs;  // closeMs теперь меньше
    } else {
        // Маленькая скорость: используем минимум
        openMs = minOpen;
    }
    
    // Рассчитываем closeMs для маленькой скорости
    float closeMsCalc = (float)openMs * (1.0f - dutyCycle) / dutyCycle;
    
    if (idealOpenMs < minOpen) {
        closeMs = (int)(closeMsCalc + 0.5f);
    }
    
    if (closeMs < 100) closeMs = 100;
}

// Предупреждение пишем только один раз при смене причины.
void ProcessEngine::setHeadsLimit(int code) {
    if (currentStatus.headsLimit==code) return;
    currentStatus.headsLimit=code;
    const char* cause=code==1?"LOW":code==2?"HIGH":code==3?"ZERO SPEED":code==4?"NO CAPACITY":"OK";
    logger.log(String("GOLOVY: pulse ")+cause);
}

// А24, А25. Выполняем после начисления старого интервала. На «Спите» импульсов нет.
void ProcessEngine::updateHeadsPulse(const SystemConfig& cfg, bool first) {
    if (currentGolovyStage==GolovyStage::IDLE || processPaused) return;
    const bool head=cfg.useHeadValve;
    const float cap=head ? cfg.valve_head_capacity : cfg.valve_body_capacity;
    if (currentGolovyStage==GolovyStage::KSS_SPIT) {
        currentStatus.headsSpeedCalc=currentStatus.headsSpeed=cap*60.0f;
        setHeadsLimit(0);
        return;
    }
    const bool aka=currentGolovyStage==GolovyStage::KSS_AKATELO;
    const float base=aka ? speedTelo : speedGolovy;
    const float target=base*((aka ? cfg.speedBodyCorr : cfg.speedHeadCorr)/100.0f);
    currentStatus.headsSpeedCalc=base;
    if (!head && !cfg.bodyValveNC) {
        // Ручной режим не подчиняется ограничениям импульсов.
        currentStatus.headsSpeed=target;
        if (first) outputManager->openBodyValve();
        return;
    }
    if (first && head) outputManager->closeBodyValve();
    int limit;
    const float rate=pulseRate(target,cap,cfg.minOpenTime,limit);
    const bool cycling=head ? outputManager->isHeadValveCycling() : outputManager->isBodyValveCycling();
    // Не возобновляем канал, остановленный защитой или при ожидании подтверждения.
    if (!first && !cycling && currentStatus.headsLimit<3) {
        currentStatus.headsSpeed=0;
        return;
    }
    setHeadsLimit(limit);
    currentStatus.headsSpeed=rate;
    if (limit>=3) {
        if (head) {
            outputManager->stopHeadValveTest();
            if (outputManager->isHeadValveOpen()) outputManager->closeHeadValve();
        } else {
            outputManager->stopBodyValveTest();
            if (outputManager->isBodyValveOpen()) outputManager->closeBodyValve();
        }
        return;
    }
    int openMs,closeMs;
    calcValveTiming(target,cap,openMs,closeMs);
    outputManager->setHeadsPulse(head,openMs,closeMs);
}

void ProcessEngine::countHeads() {
    SystemConfig& cfg = configManager->getConfig();
    // === Расчет накопленного объема голов (Вариант A) ===
    // Расчётный объём по режиму отбора. Измерителя фактического потока нет.
    unsigned long now = millis();  // Этап 2.1: объёмы интегрируются в сим-времени
    float dt_h = (float)(now - lastVolCalcTime) / 3600000.0f;
    lastVolCalcTime = now;

    // Закрытый промежуток импульсного цикла уже учтён в средней скорости.
    // При полной остановке обоих каналов не начисляем объём и не копим время.
    if (currentStage == Stage::GOLOVY_OK && (processPaused ||
        (!outputManager->isHeadValveCycling() && !outputManager->isBodyValveCycling() &&
         !outputManager->isHeadValveOpen() && !outputManager->isBodyValveOpen()))) {
        currentStatus.headsSpeed = 0;
        return;
    }
    // Весь истекший интервал относится к предыдущей команде.
    const float accumSpeed=currentGolovyStage==GolovyStage::IDLE ? 0 : currentStatus.headsSpeed;
    koff=cfg.power/1000.0f;
    speedGolovy=koff*cfg.speedGolovyBase;
    speedTelo=koff*cfg.speedTeloBase;
    headsVolDone += accumSpeed * dt_h;
    headsVolSub += accumSpeed * dt_h;  // Также считаем объём для текущего подэтапа

    // Обновляем статус для веба
    currentStatus.headsVolDone = headsVolDone;
    currentStatus.headsVolSub = headsVolSub;  // Добавлено: объём для подэтапа

}

void ProcessEngine::handleGolovy() {
    currentStatus.stageName = "GOLOVY";
    SystemConfig& cfg = configManager->getConfig();

    countHeads();
    // Обновление не должно выдать лишний импульс в момент достижения цели.
    if (currentGolovyStage!=GolovyStage::IDLE && headsVolSub<currentStatus.rectVolumeTarget)
        updateHeadsPulse(cfg,false);
    currentStatus.bodySpeed = 0.0f;
    // ==============================================
    
    if (currentGolovyStage == GolovyStage::IDLE) {
        const SensorData& data = sensorAdapter->getData();
        logger.log("GOLOVY: init. TSAR: " + String(data.tsar.value, 1) + "C"
                 + "  koff: " + String(koff, 2) + "  speed: " + String(speedGolovy, 1) + " ml/h");

        // Если настройка изменилась после «Далее», отбор ещё не начат.
        if (!checkRectCapacity(false)) return;
        if (cfg.headsTypeKSS) startKssSpit(cfg);
        else startStandardGolovy(cfg);
    }

    switch (currentGolovyStage) {
        case GolovyStage::ST_MAIN:
            if (headsVolSub >= currentStatus.rectVolumeTarget) {
                Serial.println("[GOLOVY] ST Main complete.");
                logger.log("GOLOVY: Standard Stage Complete");
                finishGolovyStage(); 
            }
            break;

        case GolovyStage::KSS_SPIT:
            if (headsVolSub >= currentStatus.rectVolumeTarget) {
                Serial.println("[GOLOVY] KSS Spit complete. Vol: " + String(headsVolSub, 1) + " ml");
                logger.log("[GOLOVY] KSS Spit complete. Vol: " + String(headsVolSub, 1) + " ml");
                if (cfg.useHeadValve) outputManager->closeHeadValve();
                else outputManager->closeBodyValve();
                
                startKssStandard(cfg);
            }
            break;

        case GolovyStage::KSS_STANDARD:
            if (headsVolSub >= currentStatus.rectVolumeTarget) {
                Serial.println("[GOLOVY] KSS Standard complete. Vol: " + String(headsVolSub, 1) + " ml");
                logger.log("[GOLOVY] KSS Standard complete. Vol: " + String(headsVolSub, 1) + " ml");
                outputManager->stopValveCycling();
                startKssAkaTelo(cfg);
            }
            break;

        case GolovyStage::KSS_AKATELO:
            if (headsVolSub >= currentStatus.rectVolumeTarget) {
                Serial.println("[GOLOVY] KSS AkaTelo complete. Vol: " + String(headsVolSub, 1) + " ml");
                logger.log("[GOLOVY] KSS AkaTelo complete. Vol: " + String(headsVolSub, 1) + " ml");
                finishGolovyStage();
            }
            break;
        default: break;
    }
}

EngineResponse ProcessEngine::confirmHeads(const char* source) {
    // Старое число, ошибка чтения или незавершённая серия восстановления запрещают вход.
    if (!sensorAdapter->getData().isTsarValid()) {
        logger.log(String(source) + ": GOLOVY_OK -> TELO blocked: TSAR unavailable, stay GOLOVY_OK");
        return EngineResponse::ERROR_INVALID_STATE;
    }
    countHeads(); // Последний интервал до команды не относится к объёму тела.
    currentGolovyStage = GolovyStage::IDLE;
    Serial.println("[Process] GOLOVY OK -> TELO");
    const SensorData& data = sensorAdapter->getData();
    logger.log(String(source) + ": GOLOVY OK -> TELO. TSAR: " + String(data.tsar.value, 1) + "C"
             + "  confirmed by operator");
    outputManager->stopValveCycling();
    outputManager->closeHeadValve();
    outputManager->closeBodyValve();
    changeStage(Stage::TELO);
    return EngineResponse::SHOW_PROCESS_SCREEN;
}

void ProcessEngine::handleGolovyOk() {
    countHeads();
    updateHeadsPulse(configManager->getConfig(),false);
    currentStatus.stageName = "GOLOVY_OK";  // Исправлено: было "GOLOVY OK?" (с пробелом)
    outputManager->openWaterValve();
}

// --- Вспомогательные функции GOLOVY ---

// --- Standard ---
void ProcessEngine::startStandardGolovy(SystemConfig& cfg) {
    // Сессия 14: явный объём голов (web «ГОЛОВЫ (ml)»). Если задан (>0) — отбираем
    // ровно его, без привязки к АС. Скорость прежняя (от мощности: speedGolovy = koff*base).
    // 0 = авто — прежний расчёт от АС. KSS этот параметр не использует (см. updateRectWebInfo).
    float headVol = (cfg.headsManualMl > 0) ? (float)cfg.headsManualMl
                                            : cfg.asVolume * cfg.headsShareStd;
    currentGolovyStage = GolovyStage::ST_MAIN;
    stageStartTime = millis();  // Этап 2.1: таймер этапа в сим-времени
    
    // Одна команда задаёт импульсы, расчётную скорость и исходный прогноз.
    updateHeadsPulse(cfg,true);
    const float vHeadMin=currentStatus.headsSpeed>0 ? headVol*60.0f/currentStatus.headsSpeed : 0;
    golovyTargetTime=(unsigned long)(vHeadMin*60.0f);
    // === СБРОС СЧЁТЧИКА ОБЪЁМА ПОДЭТАПА ===
    headsVolSub = currentStatus.headsVolSub = 0.0f;
    currentStatus.headsVolTarget = (int)headVol;
    currentStatus.rectVolumeTarget = (int)headVol;  // Используется для проверки завершения
    // =====================================

    // === ЛОГИРОВАНИЕ ===
    logger.log("GOLOVY: Standard Start");
    logger.log("  Target Vol: " + String(headVol, 1) + " ml");
    logger.log("  Duration: " + String(vHeadMin, 1) + " min");
    // ==================
    
    Serial.print("[GOLOVY] ST Method. Time: "); Serial.print(vHeadMin); Serial.println(" min");
    Serial.print("[GOLOVY] ST Method. Speed: "); Serial.print(speedGolovy, 1); Serial.println(" ml/h");

}

// --- KSS Spit ---
// Калибровка разрешает отложить проверку только до команды начала отбора.
bool ProcessEngine::checkRectCapacity(bool beforeHeat) {
    const char* missing=nullptr;
    {
        SettingsLock ram(configMutex);
        if (!ram) return false;
        auto& cfg=configManager->getConfig();
        if (beforeHeat && cfg.calibration) return true;
        // Перед головами нужны также данные для будущего импульсного отбора тела.
        missing=cfg.missingRectCapacity();
    }
    if (!missing) {
        if (currentStatus.sensorErrorMsg.indexOf("CALIBRATE ")==0) currentStatus.sensorErrorMsg="";
        return true;
    }
    currentStatus.sensorErrorMsg=String("CALIBRATE ")+missing;
    logger.log(String("GOLOVY: ")+missing+" = 0, откалибруйте клапан. Отбор запрещён");
    // Показываем выбор без пролива и без продолжения старой команды.
    if (!beforeHeat && setPwAsMenu) {
        if (currentStage!=Stage::SET_PW_AS) changeStage(Stage::SET_PW_AS);
        setPwAsMenu->offerCapacity(missing);
    }
    return false;
}

void ProcessEngine::startKssSpit(SystemConfig& cfg) {
    float headVol = cfg.asVolume * cfg.headsShareKssSpit;
    // Проверено при входе в отбор, сброс рабочего поля заблокирован до конца Спита.
    const float cap=cfg.useHeadValve?cfg.valve_head_capacity:cfg.valve_body_capacity;
    if (cap<=0) { checkRectCapacity(false); return; }
    const float vHeadMin=headVol/cap;

    golovyTargetTime = (unsigned long)(vHeadMin * 60.0f); 
    currentGolovyStage = GolovyStage::KSS_SPIT;
    updateHeadsPulse(cfg,true);
    stageStartTime = millis();  // Этап 2.1: таймер этапа в сим-времени
    
    // === СБРОС СЧЁТЧИКА ОБЪЁМА ПОДЭТАПА ===
    headsVolSub = currentStatus.headsVolSub = 0.0f;
    currentStatus.headsVolTarget = (int)headVol;
    currentStatus.rectVolumeTarget = (int)headVol;  // Используется для проверки завершения
    // =====================================

    Serial.print("[GOLOVY] KSS Spit. Time: "); Serial.print(vHeadMin); Serial.println(" min");
    Serial.print("[GOLOVY] KSS Spit. Speed: "); Serial.print(cap, 1); Serial.println(" ml/min (full flow)");
    // === ЛОГИРОВАНИЕ ===
    logger.log("GOLOVY: KSS Spit Start");
    logger.log("  Target Vol: " + String(headVol, 1) + " ml");
    logger.log("  Duration: " + String(vHeadMin, 1) + " min");
    // ==================

    if (cfg.useHeadValve) {
        outputManager->openHeadValve(); // Открыть Головы
        outputManager->closeBodyValve();
    } else {
        // Работаем через тело
        outputManager->openBodyValve(); // Открыть (учитывает NC/NO)
    }
}

// --- KSS Standard ---
void ProcessEngine::startKssStandard(SystemConfig& cfg) {
    float headVol = cfg.asVolume * cfg.headsShareKssStd;
    currentGolovyStage = GolovyStage::KSS_STANDARD;
    stageStartTime = millis();  // Этап 2.1: таймер этапа в сим-времени
    
    // Одна команда задаёт импульсы, расчётную скорость и исходный прогноз.
    updateHeadsPulse(cfg,true);
    const float vHeadMin=currentStatus.headsSpeed>0 ? headVol*60.0f/currentStatus.headsSpeed : 0;
    golovyTargetTime=(unsigned long)(vHeadMin*60.0f);
    // === СБРОС СЧЁТЧИКА ОБЪЁМА ПОДЭТАПА ===
    headsVolSub = currentStatus.headsVolSub = 0.0f;
    currentStatus.headsVolTarget = (int)headVol;
    currentStatus.rectVolumeTarget = (int)headVol;  // Используется для проверки завершения
    // =====================================

    Serial.print("[GOLOVY] KSS Standard. Time: "); Serial.print(vHeadMin); Serial.println(" min");
    Serial.print("[GOLOVY] KSS Standard. Speed: "); Serial.print(speedGolovy, 1); Serial.println(" ml/h");
    Serial.printf("[GOLOVY] DEBUG: headCap=%d, koff=%.2f, speedHeadCorr=%d\n",
        cfg.valve_head_capacity, koff, cfg.speedHeadCorr);
    // === ЛОГИРОВАНИЕ ===
    logger.log("GOLOVY: KSS Standard Start");
    logger.log("  Target Vol: " + String(headVol, 1) + " ml");
    logger.log("  Duration: " + String(vHeadMin, 1) + " min");
    // ==================

}

// --- KSS AkaTelo ---
void ProcessEngine::startKssAkaTelo(SystemConfig& cfg) {
    float headVol = cfg.asVolume * cfg.headsShareKssAkatelo;
    currentGolovyStage = GolovyStage::KSS_AKATELO;
    stageStartTime = millis();  // Этап 2.1: таймер этапа в сим-времени
    
    // Одна команда задаёт импульсы, расчётную скорость и исходный прогноз.
    updateHeadsPulse(cfg,true);
    const float vHeadMin=currentStatus.headsSpeed>0 ? headVol*60.0f/currentStatus.headsSpeed : 0;
    golovyTargetTime=(unsigned long)(vHeadMin*60.0f);
    // === СБРОС СЧЁТЧИКА ОБЪЁМА ПОДЭТАПА ===
    headsVolSub = currentStatus.headsVolSub = 0.0f;
    currentStatus.headsVolTarget = (int)headVol;
    currentStatus.rectVolumeTarget = (int)headVol;  // Используется для проверки завершения
    // =====================================

    Serial.print("[GOLOVY] KSS AkaTelo. Time: "); Serial.print(vHeadMin); Serial.println(" min");
    Serial.print("[GOLOVY] KSS AkaTelo. Speed: "); Serial.print(speedTelo, 1); Serial.println(" ml/h");
    // === ЛОГИРОВАНИЕ ===
    logger.log("GOLOVY: KSS AkaTelo Start");
    logger.log("  Target Vol: " + String(headVol, 1) + " ml");
    logger.log("  Duration: " + String(vHeadMin, 1) + " min");
    // ==================

}

void ProcessEngine::finishGolovyStage() {
    // Сохраняем подэтап для расчёта доотбора до фактической остановки клапана.
    countHeads();
    // Последующие правки настроек не меняют исходную цель в отчёте оператора.
    currentStatus.primaryHeadsTarget=configManager->getConfig().headsTargetMl();
    Serial.println("[Process] -> GOLOVY OK?");
    
    // Клапан (голова или тело) ПРОДОЛЖАЕТ работать в том же режиме до подтверждения
    // После подтверждения -> TELO, где будет доотбор голов (если есть клапан голов) и старт клапана тела
    
    // === ЛОГИРОВАНИЕ ===
    logger.log("GOLOVY: All Heads Stages Complete. Waiting for user confirmation.");
    // ==================
    changeStage(Stage::GOLOVY_OK);
}

// ==================== TELO LOGIC ====================

// А25. Прибавляем только прошедший интервал предыдущей команды.
// Считаем по циклу, а не по мгновенному уровню на реле. Мелкие прибавки
// суммируем с двойной точностью, чтобы они не терялись при большом объёме.
void ProcessEngine::countExtraHeads() {
    const unsigned long now=millis();
    if (currentStatus.extraHeadsActive && !processPaused && outputManager->isHeadValveCycling()) {
        extraHeadsTotal+=double(now-extraHeadsAt)*currentStatus.headsSpeed/3600000.0;
        currentStatus.headsVolDone=headsVolDone=float(extraHeadsTotal);
    }
    extraHeadsAt=now;
}

void ProcessEngine::handleTelo() {
    currentStatus.stageName = "TELO";
    
    SystemConfig& cfg = configManager->getConfig();
    const SensorData& data = sensorAdapter->getData();

    // До изменения скорости или остановки завершаем предыдущий интервал.
    countExtraHeads();
    // Согласуем тип канала перед первой командой изменённого метода.
    if (outputManager->bodyIsNC() != cfg.bodyValveNC)
        outputManager->setBodyValveType(cfg.bodyValveNC);

    // 1. Инициализация при входе в ТЕЛО (первичный вход или возврат из NASEBYA).
    // Сессия 16: условие упрощено до (previousStage != TELO) — прежний член
    // «rtsarM < 0.1f» при отложенном захвате был бы истинен ВСЁ время ожидания
    // (rtsarM=0) и перезапускал бы инициализацию каждый цикл loop, обнуляя
    // bodyVolDone/скорость. Теперь вход сюда — ровно один раз на заход в ТЕЛО.
    if (currentStage == Stage::TELO && previousStage != Stage::TELO) { 
        koff = cfg.power / 1000.0f; 
        
        // === ОТЛОЖЕННЫЙ ЗАХВАТ ОПОРНОЙ ТЕМПЕРАТУРЫ (Сессия 16) ===
        // Опорная температура царги (rtsarM) и опорное давление (adPressM)
        // фиксируются НЕ сразу, а через cfg.teloRefDelayMin минут (инженерное
        // меню): за это время колонка стабилизируется после перехода с голов
        // на тело. Отбор тела при этом идёт с начальной скоростью, объём
        // копится. teloRefDelayMin = 0 -> захват на первом же обороте ниже
        // (пройдёт проверка таймера мгновенно) — прежнее поведение.
        // А26. Обычный возврат сохраняет обе исходные опоры и время их фиксации.
        if (!teloRefCaptured) {
            teloRefTimerStart = stageStartTime;
            teloBmeReferenceCaptured = false;
            teloBmeWasAvailable = currentStatus.bmeAvailable;
        }
        // =========================================================
        
        bodyOpenCor = cfg.bodyOpenSec * koff;
        // В импульсном режиме оба метода начинают с одной базы. НО остаётся ручным.
        speedTelo = cfg.speedTeloBase * koff;
        speedShpora = cfg.bodyValveNC ? speedTelo*shporaFraction : 500.0f*koff;
        deltaSamples=0;
        lastShporaAdjustTime = millis();  // Этап 2.1: сим-время
        // Пункт 2 аудита (С48, «да» автора): объём тела сбрасываем ТОЛЬКО при
        // первичном входе в ТЕЛО — когда пришли из GOLOVY_OK (подтверждение
        // «ГОЛОВЫ ОК?»). При возврате из NASEBYA («на себя») накопленный объём
        // СОХРАНЯЕМ: залёт не отменяет уже отобранное тело. Других дверей в
        // ТЕЛО в коде нет (changeStage(TELO) вызывается ровно в двух местах:
        // из GOLOVY_OK и из NASEBYA). «Фантомному» объёму путь закрыт отдельно:
        // перед возвратом из NASEBYA сбрасывается lastVolCalcTime, поэтому за
        // время «на себя» в счётчик ничего лишнего не прибавится.
        if (previousStage == Stage::GOLOVY_OK) {
            bodyVolDone = 0.0f;  // Сброс накопленного объёма тела (первичный вход)
        }
        // После стабилизации сохраняем число и долю уже выполненных снижений.

        // === ЛОГИРОВАНИЕ СТАРТА ТЕЛО ===
        bool isShpora = (cfg.cycleLim == 1 && cfg.bodyValveNC);
        logger.log("TELO Start. Method: " + String(isShpora ? "SPORA" : "STANDARD")
                 + " (cycleLim=" + String(cfg.cycleLim)
                 + ", bodyValveNC=" + String(cfg.bodyValveNC ? "true" : "false") + ")");
        // rtsarM ещё не зафиксирован — покажем план захвата
        if (!teloRefCaptured) logger.log("  rtsarM: pending (capture in " + String(activeRefDelayMin) + " min)"
                 + "  BME: " + String(currentStatus.bmeAvailable ? "OK" : "NOT AVAILABLE"));
        logger.log("  bodyOpenCor: " + String(bodyOpenCor, 1) + "s"
                 + "  Initial Speed: " + String((isShpora || !cfg.bodyValveNC ? speedShpora : speedTelo) * (cfg.bodyValveNC ? cfg.speedBodyCorr / 100.0f : 1.0f), 1) + "ml/h");
        // ==============================

        // ФИКС C1: помечаем, что вход в этап ТЕЛО обработан.
        // Без этой строки условие ре-инициализации (previousStage != Stage::TELO)
        // было истинным на КАЖДОМ обороте loop(): инициализация (сброс rtsarM,
        // speedShpora, bodyVolDone) выполнялась сотни раз в секунду, из-за чего
        // адаптивная логика Шпора/Стандарт не работала, а объём тела не
        // накапливался. Остальные обработчики этапов (handleWaiting,
        // handleDistOtbor, handleDistBakstop, handleNasebya) делают то же самое.
        previousStage = Stage::TELO;
        
        
    }

    // А17/А23. При смене базы или мощности сохраняем долю уже выполненных
    // снижений. За предыдущий интервал ниже начисляется прежняя команда.
    if (cfg.bodyValveNC) {
        const float base = cfg.speedTeloBase * (cfg.power / 1000.0f);
        if (base != speedTelo) {
            speedShpora = base*shporaFraction;
            speedTelo = base;
        }
    }

    // 1b. Сессия 16: отложенный захват опорных значений ТЕЛО.
    // Срабатывает ОДИН раз, когда с момента входа в ТЕЛО прошло
    // cfg.teloRefDelayMin минут (0 = сразу, прежнее поведение).
    // Кламп локальной копии: отрицательное значение из EEPROM/профиля
    // не превратится в огромный unsigned-интервал (захват бы никогда не случился).
    int refDelayMin = activeRefDelayMin;
    if (refDelayMin < 0) refDelayMin = 0;
    if (!teloRefCaptured && data.isTsarValid() && millis() - teloRefTimerStart >= (unsigned long)refDelayMin * 60000UL) {
        teloRefCaptured = true;
        rtsarM = data.tsar.value;

        // === ЛОГИКА ЗАХВАТА РЕФЕРЕНСА ДАВЛЕНИЯ (перенесена из блока инициализации) ===
        if (currentStatus.bmeAvailable) {
            // BME работает - захватываем реальное давление
            adPressM = data.pressure;
            teloBmeReferenceCaptured = true;
            teloBmeWasAvailable = true;
            logger.log("TELO: BME reference captured. adPressM: " + String(adPressM, 1) + " hPa");
        } else {
            // BME НЕ работает - коррекция отключена на весь этап, давление = 760 мм рт.ст. (1013.25 гПа)
            adPressM = 1013.25f; // 760 мм рт.ст. в гПа
            teloBmeReferenceCaptured = false;
            teloBmeWasAvailable = false;
            logger.log("WARNING: BME280 not available at TELO reference capture! Pressure correction DISABLED for entire stage.");
            Serial.println("[TELO] BME missing! Correction disabled, using 760 mmHg.");
        }
        // ==========================================

        logger.log("TELO: Reference captured after " + String(refDelayMin) + " min stabilization. rtsarM: " + String(rtsarM, 2) + "C");
        Serial.printf("[TELO] Reference captured: rtsarM=%.2fC (delay %d min)\n", rtsarM, refDelayMin);
    }

    // 2. Расчет поправки давления
    float pressureCorrection = 0.0f;
    
    if (teloBmeReferenceCaptured) {
        // Референс был захвачен - работаем с коррекцией
        
        // Мониторинг потери/восстановления BME
        if (teloBmeWasAvailable && !currentStatus.bmeAvailable) {
            // BME пропал - используем последние данные
            logger.log("TELO: Using frozen pressure: " + String(data.pressure) + " hPa");
            Serial.println("[TELO] BME LOST! Pressure frozen at: " + String(data.pressure) + " hPa");
        }
        else if (!teloBmeWasAvailable && currentStatus.bmeAvailable) {
            // BME восстановился - обновляем референс и восстанавливаем динамическую коррекцию
            adPressM = data.pressure;
            logger.log("TELO: Dynamic pressure correction resumed. New adPressM: " + String(adPressM, 1) + " hPa");
            Serial.println("[TELO] BME Restored. Dynamic correction resumed.");
        }
        teloBmeWasAvailable = currentStatus.bmeAvailable;
        
        // Расчёт коррекции (при потере BME data.pressure = замороженное значение)
        pressureCorrection = (data.pressure - adPressM) * cfg.pressureCoeff;
    }
    // Иначе: референс НЕ был захвачен -> коррекция = 0 на весь этап
    
    // График получает результат расчёта вместе с показаниями этого цикла.
    currentStatus.pressureCorrection = pressureCorrection;

    // 3. Расчёт накопленного объёма тела
    unsigned long now = millis();  // Этап 2.1: объём тела интегрируется в сим-времени
    float dt_h = (float)(now - lastVolCalcTime) / 3600000.0f;
    lastVolCalcTime = now;
    
    float bodySpeedMlH = currentStatus.bodySpeed;
    bodyVolDone += bodySpeedMlH * dt_h;
    currentStatus.bodyVolDone = bodyVolDone;

    // 3. Логика тела
    // Метод Шпора доступен только для NC клапана! И если установлен 1 цикл в настройках Иначе работаем как Overhist
    bool isShpora = (cfg.cycleLim == 1 && cfg.bodyValveNC);

    // --- УПРАВЛЕНИЕ КЛАПАНОМ ТЕЛА ---
    if (isShpora) {
        // === МЕТОД 2: ШПОРА (Только NC) ===
        
        // А17. При скачке через оба порога завершаем отбор до счётчика и команды снижения.
        // Реакция на Залёт
        // Сессия 16: гвард teloRefCaptured — см. комментарий выше (референс ещё
        // не зафиксирован — Залёт определить невозможно, ложных срабатываний нет).
        if (teloRefCaptured && data.isTsarValid() && data.tsar.value >= (rtsarM + cfg.histeresis + pressureCorrection)) {
            // Вариант А: Закрываем всё при Залёте
            finishTelo(cfg);
            // === ЛОГИРОВАНИЕ ЗАЛЁТА ===
            logger.log("TELO: HYSTERESIS BREACH! T=" + String(data.tsar.value, 2) + "C");
            // =========================
            return;
        }

        // Реакция на Delta
        // Сессия 16: до захвата опорной температуры (первые teloRefDelayMin мин)
        // порог не имеет смысла — не от чего считать отклонение. Пока
        // teloRefCaptured == false, скорость остаётся начальной.
        // Метка TSAR обновляется только при новом измерении. Повтор loop не является замером.
        const bool valid=teloRefCaptured && data.isTsarValid();
        const bool above=valid && data.tsar.value >= (rtsarM + cfg.delta + pressureCorrection);
        if (!above) deltaSamples=0;
        if (!deltaReadSeen || lastDeltaRead!=data.tsar.readAt) {
            lastDeltaRead=data.tsar.readAt;
            deltaReadSeen=true;
            if (above && deltaSamples<2) ++deltaSamples;
        }
        // После паузы можно применить уже подтверждённое и ещё достоверное превышение.
        if (above && deltaSamples==2) {
            
            // ПРОВЕРКА ТАЙМЕРА: Прошло ли достаточно времени с прошлого снижения?
            if (millis() - lastShporaAdjustTime >= (unsigned long)SettingRanges::safePause(cfg.shporaStabMs)) {
                // Проверяем делитель до расчёта минимума, используем его и для журнала.
                const float reductionFactor = SettingRanges::safeShpora(cfg.shporaCorr);
                // === Л-1а (С49, «да» автора): проверка ДО применения снижения ===
                // Если НОВАЯ фактическая скорость (база × speedBodyCorr) уйдёт ниже
                // минимума (cfg.minBodySpeed — фактические мл/ч, см. Л-2 ниже),
                // финишим СРАЗУ, без применения снижения: в лог не попадает строка
                // снижения, после которой система тут же финишировала бы по минимуму
                // (прежде было «снизила и сразу финиш» — строка вводила в заблуждение).
                float nextBaseSpeed = speedShpora / reductionFactor;
                float nextActualSpeed = nextBaseSpeed * (cfg.speedBodyCorr / 100.0f);
                if (nextActualSpeed < (float)cfg.minBodySpeed) {
                    finishTelo(cfg);
                    logger.log("TELO: Next reduction would drop actual speed to " + String(nextActualSpeed, 0)
                             + " ml/h (min " + String((float)cfg.minBodySpeed, 0) + ")! Finishing without reduction.");
                    Serial.println("[TELO] Next reduction below min speed! Finishing TELO.");
                    return;
                }
                // ================================================================
                
                bodyOpenCor /= reductionFactor;
                speedShpora /= reductionFactor;
                shporaFraction /= reductionFactor;
                deltaSamples=0; // Следующее снижение требует двух новых показаний.
                shporaReductionCount++;
                
                lastShporaAdjustTime = millis(); // Запоминаем время корректировки (сим-время)
                
                Serial.print("[TELO] Shpora Delta! New Speed: "); 
                Serial.println(speedShpora);

                // === РАСШИРЕННОЕ ЛОГИРОВАНИЕ СНИЖЕНИЯ СКОРОСТИ ===
                float threshold = rtsarM + cfg.delta + pressureCorrection;
                unsigned long stageTimeSec = (millis() - stageStartTime) / 1000;
                unsigned long hours = stageTimeSec / 3600;
                unsigned long mins = (stageTimeSec % 3600) / 60;
                
                logger.log("TELO: Delta breach! TSAR=" + String(data.tsar.value, 2) + "C > threshold=" + String(threshold, 2) + 
                           "C (rtsarM=" + String(rtsarM, 2) + " + delta=" + String(cfg.delta, 2) + " + corr=" + String(pressureCorrection, 2) + ")");
                // Л-2 (С49): в логе — ФАКТИЧЕСКАЯ скорость (база × speedBodyCorr),
                // как её показывают СНИМК и веб. При коррекции 100% вывод совпадает
                // с прежним (база = фактическая).
                logger.log("TELO: Speed " + String(speedShpora * reductionFactor * cfg.speedBodyCorr / 100.0f, 1) + " -> " + String(speedShpora * cfg.speedBodyCorr / 100.0f, 1) +
                           " ml/h (reduction #" + String(shporaReductionCount) + ", time: " + String(hours) + "h " + String(mins) + "m)");
                // ========================================================
            }
        }

        // === ПРОВЕРКА МИНИМАЛЬНОЙ СКОРОСТИ ===
        // Л-2 (С49, «да» автора): порог cfg.minBodySpeed — это ФАКТИЧЕСКАЯ скорость
        // отбора (мл/ч на выходе). Фактическая скорость = базовая скорость Шпоры
        // (speedShpora) × коррекция отбора speedBodyCorr — именно с коррекцией
        // считается скорость клапана (targetSpeed ниже) и именно её показывают
        // СНИМК и веб. Раньше сравнение шло по базовой скорости БЕЗ коррекции:
        // при коррекции 80% порог «600» фактически срабатывал при 480 мл/ч.
        float minBodySpeed = (float)cfg.minBodySpeed;
        float actualBodySpeed = speedShpora * (cfg.speedBodyCorr / 100.0f);
        if (actualBodySpeed < minBodySpeed) {
            finishTelo(cfg);
            logger.log("TELO: Min actual speed " + String(minBodySpeed, 0) + " ml/h reached! Finishing. (actual " + String(actualBodySpeed, 1)
                     + " = base " + String(speedShpora, 1) + " x corr " + String(cfg.speedBodyCorr) + "%)");
            Serial.println("[TELO] Min speed reached! Finishing TELO.");
            return;
        }
        // ======================================

        // Минимум «Шпоры» проверен до применения пределов клапана.
        applyBodyPulse(actualBodySpeed,cfg);
    } else {
        // === МЕТОД 1: OVERHIST ===
        // Нельзя продолжать прерванную серию DELTA через другой метод.
        deltaSamples=0;
        lastDeltaRead=data.tsar.readAt;
        deltaReadSeen=true;
        
        if (cfg.bodyValveNC) {
            applyBodyPulse(speedTelo*(cfg.speedBodyCorr/100.0f),cfg);
        } else {
            // NO Клапан: Ручной режим (Просто Открыть)
            outputManager->openBodyValve();
        }

        // Реакция на Залёт
        // Сессия 16: гвард teloRefCaptured — референс ещё не зафиксирован,
        // ложных срабатываний в первые teloRefDelayMin минут нет.
        if (teloRefCaptured && data.isTsarValid() && data.tsar.value >= (rtsarM + cfg.histeresis + pressureCorrection)) {
            ++counter;
            if (counter >= cfg.cycleLim) {
                finishTelo(cfg);
                logger.log("TELO: HYSTERESIS BREACH! T=" + String(data.tsar.value, 2) + "C");
            } else {
                outputManager->stopValveCycling();
                if (cfg.useHeadValve) outputManager->closeHeadValve();
                outputManager->closeBodyValve();
                logger.log("TELO: HYSTERESIS BREACH! T=" + String(data.tsar.value, 2) + "C");
                // Повторная стабилизация
                
                // ФИКС L1: время повторной стабилизации берём из reklapTime,
                // но НЕ записываем его в общий конфиг (см. nasebTimeOverride):
                // искажённый cfg.nasebTime иначе попал бы в EEPROM при
                // любом последующем сохранении настроек.
                nasebTimeOverride = cfg.reklapTime;   // подмена только на этот заход
                changeStage(Stage::NASEBYA);
            }
            return;
        }
    }

    // === 4. ДООТБОР ГОЛОВ (Всегда в TELO) ===
    // Запускается каждый цикл loop, пока мы в TELO.
    // Если был Залёт -> мы ушли в return выше -> эта часть не выполняется -> клапан закрыт.
    // Если пришли из NASEBYA -> выполняется -> клапан открывается снова.
    // Скорость доотбора не зависит от мощности. Учитываем поправку и пределы.
    const bool wasActive=currentStatus.extraHeadsActive;
    currentStatus.extraHeadsActive=false;
    currentStatus.headsSpeed=0;
    if (cfg.useHeadValve) {
        const float target=cfg.distHeadsSpeed*(cfg.speedHeadCorr/100.0f);
        int limit;
        const float rate=pulseRate(target,cfg.valve_head_capacity,cfg.minOpenTime,limit);
        setHeadsLimit(limit);
        if (limit>=3) {
            outputManager->stopHeadValveTest();
            if (outputManager->isHeadValveOpen()) outputManager->closeHeadValve();
        } else {
            int openMs,closeMs;
            calcValveTiming(target,cfg.valve_head_capacity,openMs,closeMs);
            outputManager->setHeadsPulse(true,openMs,closeMs);
            if (!processPaused && outputManager->isHeadValveCycling()) {
                if (!wasActive) extraHeadsAt=millis();
                currentStatus.extraHeadsActive=true;
                currentStatus.headsSpeed=rate;
            }
        }
    }
}
void ProcessEngine::finishTelo(SystemConfig& cfg) {
    // Клапаны и нагрев переключаются вместе, без промежуточного журналирования.
    changeStage(Stage::FINISHING_WORK);
}

// ==================== RECT PROCESS ROUTER ====================
void ProcessEngine::handleRectProcess() {
    if (currentStage == Stage::VALVE_CAL) {
       // currentStatus.stageName = "VALVE CAL";
        // Таймер уже обновлён перед копированием шага мастера для веба.
        if (valveCalMenu->isReadyToExit()) {
             changeStage(Stage::SET_PW_AS);
             setPwAsMenu->display();
        }
    } 
    else if (currentStage == Stage::SET_PW_AS) {
        currentStatus.stageName = "SET_PW_AS";  // Добавлено для корректного отображения в web
        setPwAsMenu->refreshChoice();
        if (setPwAsMenu->wantsWizard()) {
            changeStage(Stage::VALVE_CAL);
            return;
        }
        if (setPwAsMenu->isReadyToRun()) {
            if (!checkRectCapacity(false)) return;
            currentGolovyStage = GolovyStage::IDLE; 
            changeStage(Stage::GOLOVY);
        }
    }
    else if (currentStage == Stage::GOLOVY) {
        handleGolovy();
    }
    else if (currentStage == Stage::GOLOVY_OK) {
        handleGolovyOk();
        // НЕ вызываем handleGolovy() - он запускает новые этапы!
    }
    else if (currentStage == Stage::TELO) {
        handleTelo();
    }
}

// ==================== FINISHING ====================

void ProcessEngine::handleFinishingWork() {
    currentStatus.stageName = "FINISHING";
    
    // Первый вход в этап
    // Отсчёт уже запущен после переключения выходов в changeStage.
    unsigned long elapsedSec = (millis() - stageStartTime) / 1000;  // Этап 2.1: задержка БАКСТОП в сим-времени
     // === НОВОЕ: Расчет остатка времени для веб-интерфейса ===
    // Если прошло меньше 300 сек, вычисляем разницу. Иначе 0.
    SystemConfig& cfgFin2 = configManager->getConfig();
    currentStatus.finishingRemainSec = (elapsedSec < activeCoolingSec) ? (activeCoolingSec - elapsedSec) : 0;
    // ======================================================
    if (elapsedSec >= activeCoolingSec || skipStageRequested) {
        if (skipStageRequested && elapsedSec < activeCoolingSec) {
            logger.log("FINISHING: cooling skipped by operator (elapsed " + String(elapsedSec) + "s of " + String(activeCoolingSec) + "s)");
        }
        // === Сессия 20: БЕЗОПАСНОСТЬ ИНДУКЦИИ (одобрено автором) ===
        // При нагреве индукцией (heaterType=1) система НЕ управляет нагревом —
        // индукцией управляет оператор вручную (см. handleRazgon: при IND команды
        // на нагрев не подаются). Поэтому после ФИНИША воду НЕ закрываем:
        // она продолжает охлаждать куб и колонну, пока оператор вручную не
        // выключит индукцию и не закроет воду кнопкой в веб-мониторинге.
        // Иначе было бы: вода закрыта, индукция греет -> «спиртовая баня».
        // Путь покрывает ВСЕ варианты конца работы: естественный финал,
        // СТОП (уходит сюда же) и аварию TSA/VREAC (тоже уходит сюда).
        // При ТЭН (heaterType=0) поведение прежнее — система гасит ТЭН сама.
        if (cfgFin2.heaterType == 0) {
            outputManager->closeWaterValve();
        } else {
            Serial.println("[Process] FINISHING_WORK complete. IND mode: WATER VALVE LEFT OPEN - turn off induction, then close water in web monitoring!");
            logger.log("FINISH: IND mode - water valve LEFT OPEN (safety). Turn off induction manually, then close water via web monitoring.");
        }
        outputManager->powerOffBodyValve();
        outputManager->stopMixer();
        processRunning = false;
        activeProcess = PROCESS_NONE;
        configManager->stopProcess();
        changeStage(Stage::IDLE);
        currentStatus.stageName = "ENDED";
        Serial.println("[Process] FINISHING_WORK complete.");
        logger.log("Process Finished");
    }
}

// ==================== Л1 (С43): СНИМОК ТЕМПЕРАТУР В SD-ЛОГ ====================

// Что это: строка вида
//   СНИМОК [TELO]: КУБ 92.4 ЦАРГА 78.25 TSA 45.1 ВОДА 22.4 ОТБОР 91.3% СКОР 648 мл/ч ГОЛ 0.15 л ТЕЛО 2.10 л P 745
// Зачем: раньше температуры попадали в /system.log только внутри разовых событий
// (старт этапа, залёт TSAR), и по логу нельзя было понять, ПОЧЕМУ снизилась
// скорость отбора. Снимок даёт рядом с каждым событием полную картину.
// Когда пишется: 1) при каждой смене этапа (changeStage) и 2) раз в
// SNAPSHOT_LOG_INTERVAL_SEC секунд во время процесса (update).
// Важно: функция ТОЛЬКО наблюдает и пишет в лог — на логику процесса не влияет.
// Невалидное значение (датчик не отвечает, крепость ещё не определена) → «--».
// Скорости/объёмы прошивка считает только на РЕКТ (ГОЛОВЫ/ТЕЛО) — на ДИСТ будет
// «--»/«0.00 л» (интегратора объёма в ДИСТ нет ни в прошивке, ни в вебе).
void ProcessEngine::logSnapshot() {
    const SensorData& data = sensorAdapter->getData();

    String s = "СНИМОК [" + currentStatus.stageName + "]: КУБ ";
    s += (data.isTankValid() ? String(data.tank.value, 1) : String("--"));
    s += " ЦАРГА ";
    // ЦАРГА — 2 знака после запятой: разбор «залёта» (Delta breach) идёт по сотым градуса
    s += (data.isTsarValid() ? String(data.tsar.value, 2) : String("--"));
    s += " TSA ";
    s += (data.isTsaValid() ? String(data.tsa.value, 1) : String("--"));
    s += " ВОДА ";
    s += (data.isAquaValid() ? String(data.aqua.value, 1) : String("--"));

    // Крепость в струе (появляется, когда куб/царга прогрелись выше 78.5C)
    if (currentStatus.strengthOutValid) {
        s += " ОТБОР " + String(currentStatus.currentStrength, 1) + "%";
    } else {
        s += " ОТБОР --";
    }

    // Скорость отбора: на ТЕЛО считается скорость тела, на ГОЛОВЫ — скорость голов
    if (currentStatus.bodySpeed > 0.5f) {
        s += " СКОР " + String(currentStatus.bodySpeed, 0) + " мл/ч";
    } else if (currentStatus.headsSpeed > 0.5f) {
        s += " СКОР " + String(currentStatus.headsSpeed, 0) + " мл/ч";
    } else {
        s += " СКОР --";
    }

    if (currentStatus.extraHeadsActive)
        s += " ДООТБОР " + String(currentStatus.headsSpeed,1) + " мл/ч";
    // Объёмы нарастающим итогом (в литрах) — берём ЧЛЕНЫ движка, а не копию
    // статуса: они всегда свежие независимо от порядка обновления статус-копии
    s += " ГОЛ " + String(headsVolDone / 1000.0f, 2) + " л";
    s += " ТЕЛО " + String(bodyVolDone / 1000.0f, 2) + " л";

    // Атмосферное давление (мм рт.ст.) — от него зависят поправки ТЕЛО/МИДТЕРМ
    if (data.isBmeValid()) {
        s += " P " + String(data.pressure * 0.75006f, 0);
    } else {
        s += " P --";
    }

    logger.log(s);  // SDLogger сам добавит «[дата время]» и продублирует в Serial
}

// ==================== Этап 6 (С44): СТРОКА CSV-ТЕЛЕМЕТРИИ ====================
// Собирает значения из ТЕХ ЖЕ источников, что и logSnapshot() (адаптер
// датчиков, члены движка, геттеры выходов) и передаёт их TelemetryLogger.
// Формат строки и колонок знает только TelemetryLogger — единый источник
// правды, чтобы заголовок файла и данные не разъехались при будущих правках.
// Метод только наблюдает — на логику процесса не влияет.
void ProcessEngine::writeCsvRow() {
    const SensorData& data = sensorAdapter->getData();

    TelemetrySample s;
    s.tSec  = currentStatus.processTimeSec;
    s.stage = currentStatus.stageName;

    // Температуры — валидность решает адаптер (датчик не отвечает -> пустая клетка)
    s.tTank = data.tank.value;  s.tankValid = data.isTankValid();
    s.tTsar = data.tsar.value;  s.tsarValid = data.isTsarValid();
    s.tTsa  = data.tsa.value;   s.tsaValid  = data.isTsaValid();
    s.tAqua = data.aqua.value;  s.aquaValid = data.isAquaValid();

    // Крепость в струе (появляется, когда куб/царга прогрелись выше 78.5C)
    s.strength      = currentStatus.currentStrength;
    s.strengthValid = currentStatus.strengthOutValid;
    // Давление в мм рт.ст. — тот же пересчёт, что в logSnapshot()
    s.pressureMm    = data.pressure * 0.75006f;
    s.pressureValid = data.isBmeValid();

    // Скорости (мл/ч) и объёмы (л) — члены движка, как в logSnapshot():
    // всегда свежие независимо от порядка обновления копии статуса
    s.speedBody  = currentStatus.bodySpeed;
    s.speedHeads = currentStatus.headsSpeed;
    s.volumesValid = rectVolumes;
    s.volHeads   = headsVolDone / 1000.0f;
    s.volBody    = bodyVolDone / 1000.0f;

    // Состояния команд выходам. Обратной связи о физическом положении нет.
    s.waterOpen     = outputManager->isWaterValveOpen();
    s.heaterOn      = outputManager->isHeaterOn();
    s.headValveOpen = outputManager->isHeadValveOpen();
    s.bodyValveOpen = outputManager->isBodyValveOpen();

    telemetry.writeRow(s);
}

// ==================== DISPLAY ====================

void ProcessEngine::changeStage(Stage newStage) {
    const bool finishing = newStage == Stage::FINISHING_WORK;
    if (finishing) {
        // Учесть последний интервал до закрытия клапанов при СТОП или защите.
        if (currentStage == Stage::GOLOVY_OK && processRunning) countHeads();
        // Единый вход для ручного СТОП, тревоги и штатного окончания.
        if (!processRunning || currentStage == Stage::FINISHING_WORK) return;
        // Последняя доля доотбора входит в итоговую строку до отключения выходов.
        if (currentStage==Stage::TELO) countExtraHeads();
        outputManager->switchToCooling();
        dialogPending = false;
        if (valveCalMenu) valveCalMenu->abortForStop();
        currentStatus.calibWizard = {};
    }
    // СТОП, штатный финиш и отмена проверки воды закрывают вопрос этого запуска.
    if (finishing || newStage == Stage::IDLE)
        currentStatus.sensorLoss = SensorLossState{};
    returnBlocked = false;
    // После перехода к телу HCAP остаётся нужен для доотбора. При охлаждении отбора нет.
    if (activeProcess==PROCESS_RECT && (newStage==Stage::TELO || finishing)) {
        SettingsLock ram(configMutex);
        if (ram) configManager->getConfig().capacityPhase=finishing ?
            SystemConfig::CapacityPhase::Idle : SystemConfig::CapacityPhase::Body;
    }
    if (currentStage==Stage::SET_PW_AS && setPwAsMenu) setPwAsMenu->resetChoice();
    // При возврате после стабилизации продолжаем с уже накопленной суммы.
    if (newStage==Stage::TELO || currentStage==Stage::TELO) {
        currentStatus.extraHeadsActive=false;
        currentStatus.headsSpeed=0;
        currentStatus.headsLimit=0;
        extraHeadsTotal=headsVolDone;
        extraHeadsAt=millis();
    }
    if (newStage!=Stage::TELO) currentStatus.bodyLimit=0;
    if (newStage!=Stage::GOLOVY && newStage!=Stage::GOLOVY_OK && newStage!=Stage::TELO)
        currentStatus.headsLimit=0;
    previousStage = currentStage;
    currentStage = newStage;
    // А33. При возврате на тот же этап прежний ответ уже не подходит.
    ++stageVisit;
    // Снимок делаем при переходе, до следующего прохода обработчика.
    if (newStage == Stage::BAKSTOP) activeBakstopSec = configManager->getConfig().bakstopDelaySec;
    if (newStage == Stage::TELO && !teloRefCaptured)
        activeRefDelayMin = configManager->getConfig().teloRefDelayMin;
    stageStartTime = millis();  // Этап 2.1: таймер этапа в сим-времени
    // === Сессия 20: флаг ручного перехода одноразовый — при смене этапа гасим,
    // чтобы он не «протёк» в следующий этап и не вызвал каскад пропусков ===
    skipStageRequested = false;
    if (newStage != Stage::RAZGON) razgonMixerStarted = false;
    currentStatus.stageName = getStageName(newStage);
    if (finishing) {
        activeCoolingSec = configManager->getConfig().coolingDurationSec;
        currentStatus.finishingRemainSec = activeCoolingSec;
        currentStatus.processTimeSec = (stageStartTime - processStartTime) / 1000;
        currentStatus.stageTimeSec = 0;
        if (stopReceipt) {
            stopReceipt->result.store(int(EngineResponse::SHOW_PROCESS_SCREEN));
            stopReceipt = nullptr; // запись теперь может использоваться повторно
        }
        // Публикуем начало охлаждения до возможной задержки записи отчёта.
        publishStatus();
        logger.log("[OutputMgr] Heater OFF, takeoff closed, water command: " +
                   String(outputManager->isWaterValveOpen() ? "OPEN" : "CLOSED"));
        logger.log("FINISHING: Start cooling " + String(currentStatus.finishingRemainSec) + "s");
    }
    
    // Вывод читаемого названия этапа
    Serial.print("[Engine] Stage: ");
    Serial.println(getStageName(newStage)); 
    // === ЛОГИРОВАНИЕ ===
  logger.log(String("Stage change: ") + getStageName(newStage));
    // === Л1 (С43): снимок сразу при смене этапа; таймер периодических
    // снимков перезапускается, чтобы после перехода не было дублей ===
    logSnapshot();
    lastSnapshotMs = millis();
    
    // === Этап 6 (С44): строка CSV при смене этапа ===
    // Гвард processRunning: отмена и окончание охлаждения сбрасывают
    // флаг ДО changeStage(IDLE) — в IDLE строка не пишется.
    if (processRunning && telemetry.isOpen()) {
        writeCsvRow();
        lastCsvRowMs = millis();
        // Переход в FINISHING_WORK = конец активной части перегонки (решение
        // автора: телеметрия закрывается В НАЧАЛЕ ФИНИША — охлаждение в CSV не
        // пишется). Сюда сходят ВСЕ пути: штатный финал, СТОП и авария TSA/
        // VREAC (ProcessEngine.cpp:694-699, 256-280, 1152, 1222, 1879) — одна
        // точка закрытия. Отчёт по файлу строится в шаге 6.2.
        if (newStage == Stage::FINISHING_WORK) {
            telemetry.endProcess();
            // === Этап 6 (С44-2): CSV закрыт — строим HTML-отчёт ===
            // Решение автора: отчёт В НАЧАЛЕ ФИНИША (охлаждение в CSV не
            // писалось — в отчёт не попадает). Генерация ~1-2 с: LCD замирает
            // на это время; активная фаза уже завершена, сторож (30 с) не
            // сработает. Не получилось — причина в /system.log, ФИНИШ идёт
            // как шёл. Генератор только пишет файл — на логику не влияет.
            reportGen.generateFromCsv(telemetry.filePath(),telemetry.written(),telemetry.loss());
        }
    }
    
    // === ИНИЦИАЛИЗАЦИЯ МЕНЮ ПРИ ПЕРЕХОДЕ НА НОВЫЕ ЭТАПЫ ===
    if (newStage == Stage::VALVE_CAL && valveCalMenu) {
        valveCalMenu->display();
        Serial.println("[Engine] Valve calibration menu displayed");
    }
    else if (newStage == Stage::SET_PW_AS && setPwAsMenu) {
        setPwAsMenu->display();   // Показать меню настройки мощности
    }
}

void ProcessEngine::updateDisplayData() {
    const SensorData& data = sensorAdapter->getData();
    SystemConfig& cfg = configManager->getConfig();

    // === НОВОЕ: Проверка доступности BME ===
    // Если статус не OK, считаем датчик недоступным
    currentStatus.bmeAvailable = (data.bmeStatus == SensorStatus::OK);
    // ======================================
    
    currentStatus.currentTsa = data.tsa.value;
    currentStatus.currentAqua = data.aqua.value;
    currentStatus.currentTsar = data.tsar.value;
    currentStatus.currentTank = data.tank.value;
    // Давление с fallback на 760 мм рт.ст. при неработающем BME
    float pressure = data.getPressureMmHg();
    
    // Расчет крепости (getABV возвращает -1 если температура ниже 78.5°C)
    float abvBak = data.isTankValid() ? configManager->getABV(data.tank.value, pressure, false) : -1;
    currentStatus.currentStrengthBak = (abvBak >= 0) ? abvBak : 0;
    currentStatus.strengthBakValid = (abvBak >= 0);
    
    float abvOut = 0;
    if (activeProcess == PROCESS_DIST) {
        abvOut = data.isTankValid() ? configManager->getABV(data.tank.value, pressure, true) : -1;
    } else {
        abvOut = data.isTsarValid() ? configManager->getABV(data.tsar.value, pressure, true) : -1;
    }
    currentStatus.currentStrength = (abvOut >= 0) ? abvOut : 0;
    currentStatus.strengthOutValid = (abvOut >= 0);
    
    static char buf[25]; // Буфер
    
    // === 1. DIST PROCESS ===
    if (activeProcess == PROCESS_DIST) {
        bool showStrength = (currentStage >= Stage::OTBOR);
        
        // --- Строка 0: TSA, DIST, Крепость куба ---
        char strAbvBak[8];
        if (showStrength && currentStatus.strengthBakValid) snprintf(strAbvBak, sizeof(strAbvBak), "%%%.1f", currentStatus.currentStrengthBak);
        else snprintf(strAbvBak, sizeof(strAbvBak), "%%--");
        
        // Используем символы W / A / X для статуса сети
        snprintf(buf, sizeof(buf), "%5.2f %-4s %s %7s", data.tsa.value, "DIST", currentStatus.networkSymbol.c_str(), strAbvBak);
        currentStatus.line0 = String(buf);
        
        // --- Строка 1: AQUA, Этап, Крепость в отборе ---
        char strAbvOut[8];
        if (showStrength && currentStatus.strengthOutValid) snprintf(strAbvOut, sizeof(strAbvOut), "%%%.1f", currentStatus.currentStrength);
        else snprintf(strAbvOut, sizeof(strAbvOut), "%%--");
        
        snprintf(buf, sizeof(buf), "%5.2f %-8.8s%6s", data.aqua.value, currentStatus.stageName.c_str(), strAbvOut);
        currentStatus.line1 = String(buf);

        // --- Строка 2: TSAR, Статус ---
        char statusBuf[15];
        if (currentStatus.safety == SafetyState::WARNING_TSA) {
            snprintf(statusBuf, sizeof(statusBuf), "ALARMTSA %s", formatTimeMMSS(currentStatus.alarmTimerSec).c_str());
        } else if (currentStatus.safety == SafetyState::WARNING_BOX) {
            if (data.isBmeValid()) snprintf(statusBuf, sizeof(statusBuf), "ATTENT %dC", (int)data.boxTemp);
            else strcpy(statusBuf, "ATTENT BOX --");
        } else if (currentStatus.safety == SafetyState::EMERGENCY) {
            strcpy(statusBuf, "EMERGENCY");
        } else {
            strcpy(statusBuf, "NORMA");
        }
        snprintf(buf, sizeof(buf), "%5.2f %-14s", data.tsar.value, statusBuf);
        currentStatus.line2 = String(buf);

        // --- Строка 3: TANK, Время, Стоп ---
        unsigned long t = currentStatus.processTimeSec;
        char timeStr[6];
        snprintf(timeStr, sizeof(timeStr), "%02d:%02d", (int)(t/3600), (int)((t%3600)/60));
        snprintf(buf, sizeof(buf), "%5.2f %s %7d", data.tank.value, timeStr, cfg.bakStopTemp);
        currentStatus.line3 = String(buf);
    } 
    // === 2. RECT PROCESS ===
    else if (activeProcess == PROCESS_RECT) {
        if (currentStage == Stage::GOLOVY_OK) {
            currentStatus.line0 = " GOLOVY OK?";
            currentStatus.line1 = data.isTsarValid() ? "> YES" : "TSAR: TELO BLOCKED";
            currentStatus.line2 = String("HEADS ~") + String(headsVolDone, 1) + " ml";
            const int limit=currentStatus.headsLimit;
            currentStatus.line3=limit==1?"HEAD MIN":limit==2?"HEAD MAX":limit==3?"HEAD SPEED 0":limit==4?"HEAD CAP 0":"";
        } else {
            const char* methodStr = "ST"; 
            if (cfg.headsTypeKSS) methodStr = "KSS";
            
            snprintf(buf, sizeof(buf), "%5.2f %-4s %s %s", data.tsa.value, "RECT", currentStatus.networkSymbol.c_str(), methodStr);
            currentStatus.line0 = String(buf);
            
            // Строка 1 (TELO / GOLOVY)
            if (currentStage == Stage::TELO) {
                 bool isShpora = (cfg.cycleLim == 1 && cfg.bodyValveNC);
                 if (isShpora) {
                     // Л-2 (С49): на LCD — фактическая скорость (база × speedBodyCorr),
                     // как в СНИМК/веб. При коррекции 100% вывод прежний.
                     float speedLh = currentStatus.bodySpeed / 1000.0f;
                     char teloBuf[15];
                     snprintf(teloBuf, sizeof(teloBuf), "TELO %.2f Sp", speedLh);
                     snprintf(buf, sizeof(buf), "%5.2f %-13s", data.aqua.value, teloBuf);
                     currentStatus.line1 = String(buf);
                 } else {
                     char teloBuf[15];
                     snprintf(teloBuf, sizeof(teloBuf), "TELO %d OV", counter);
                     snprintf(buf, sizeof(buf), "%5.2f %-13s", data.aqua.value, teloBuf);
                     currentStatus.line1 = String(buf);
                 }
            } 
            else if (currentStage == Stage::GOLOVY && golovyTargetTime > 0) {
                 const long remainSec=currentStatus.rectTimeRemaining;
                 int remainMin = (remainSec + 59) / 60; 
                 
                 const char* subName = "GOLOVY";
                 if (currentGolovyStage == GolovyStage::KSS_SPIT) subName = "GOLOVY Sp";
                 else if (currentGolovyStage == GolovyStage::KSS_STANDARD) subName = "GOLOVY St";
                 else if (currentGolovyStage == GolovyStage::KSS_AKATELO) subName = "GOLOVY Ak";
                 
                 snprintf(buf, sizeof(buf), "%5.2f %-10s %3d", data.aqua.value, subName, remainMin);
                 currentStatus.line1 = String(buf);
            } 
            else if (currentStage == Stage::NASEBYA) {
                 // ФИКС L1: остаток стабилизации считаем от фактической цели
                 int totalSec = ((nasebTimeOverride > 0) ? nasebTimeOverride : cfg.nasebTime) * 60;
                 int elapsedSec = currentStatus.stageTimeSec;
                 int remainSec = (elapsedSec < totalSec) ? (totalSec - elapsedSec) : 0;
                 int remainMinNas = (remainSec + 59) / 60;
                 snprintf(buf, sizeof(buf), "%5.2f %-10s %3d", data.aqua.value, "NASEBYA", remainMinNas);
                 currentStatus.line1 = String(buf);
            } else {
                 snprintf(buf, sizeof(buf), "%5.2f %-10s", data.aqua.value, currentStatus.stageName.c_str());
                 currentStatus.line1 = String(buf);
            }
            
            // Строка 2 (Статус)
            char statusBuf[15];
            if (currentStatus.safety == SafetyState::WARNING_TSA) snprintf(statusBuf, sizeof(statusBuf), "ALARMTSA %s", formatTimeMMSS(currentStatus.alarmTimerSec).c_str());
            else if (currentStatus.safety == SafetyState::WARNING_BOX) {
                if (data.isBmeValid()) snprintf(statusBuf, sizeof(statusBuf), "ATTENT %dC", (int)data.boxTemp);
                else strcpy(statusBuf, "ATTENT BOX --");
            }
            else if (currentStatus.safety == SafetyState::EMERGENCY) strcpy(statusBuf, "EMERGENCY");
            // Предупреждение о пределе не вытесняет тревоги.
            else if (currentStatus.headsLimit && (currentStage==Stage::GOLOVY || currentStage==Stage::GOLOVY_OK ||
                     (currentStage==Stage::TELO && !currentStatus.bodyLimit))) {
                const int code=currentStatus.headsLimit;
                strcpy(statusBuf,code==1?"HEAD MIN":code==2?"HEAD MAX":code==3?"HEAD SPEED 0":"HEAD CAP 0");
            }
            else if (currentStage==Stage::TELO && currentStatus.bodyLimit) {
                const int code=currentStatus.bodyLimit;
                strcpy(statusBuf,code==1?"BODY MIN":code==2?"BODY MAX":code==3?"BODY SPEED 0":"BCAP 0");
            }
            else strcpy(statusBuf, "NORMA");
            
            snprintf(buf, sizeof(buf), "%5.2f %-14s", data.tsar.value, statusBuf);
            currentStatus.line2 = String(buf);

            // Строка 3
            unsigned long t = currentStatus.processTimeSec;
            char timeStr[6];
            snprintf(timeStr, sizeof(timeStr), "%02d:%02d", (int)(t/3600), (int)((t%3600)/60));
            snprintf(buf, sizeof(buf), "%5.2f %s", data.tank.value, timeStr);
            currentStatus.line3 = String(buf);
        }
    } 
    else {
        currentStatus.line0 = "SYSTEM IDLE";
        currentStatus.line1 = "";
        currentStatus.line2 = "";
        currentStatus.line3 = "";
    }

}

String ProcessEngine::formatTimeMMSS(unsigned long seconds) const {
    int min = seconds / 60; int sec = seconds % 60;
    char buf[6]; snprintf(buf, sizeof(buf), "%02d:%02d", min, sec);
    return String(buf);
}

const SystemStatus& ProcessEngine::getStatus() const { return currentStatus; }
bool ProcessEngine::isProcessRunning() const { return processRunning; }
ProcessType ProcessEngine::getActiveProcessType() const { return activeProcess; }
String ProcessEngine::getProcessName() const { return (activeProcess == PROCESS_DIST ? "DIST" : "RECT"); }
String ProcessEngine::getStageName() const { return currentStatus.stageName; }

// Функция для получения названия этапа строкой
const char* ProcessEngine::getStageName(Stage stage) {
    switch (stage) {
        case Stage::IDLE: return "IDLE";
        case Stage::WATER_TEST: return "WATER_TEST";
        case Stage::RAZGON: return "RAZGON";
        case Stage::WAITING: return "WAITING";
        case Stage::OTBOR: return "OTBOR";
        case Stage::REPLACEMENT: return "REPLACEMENT";
        case Stage::BAKSTOP: return "BAKSTOP";
        case Stage::NASEBYA: return "NASEBYA";
        case Stage::VALVE_CAL: return "VALVE_CAL";
        case Stage::SET_PW_AS: return "SET_PW_AS";
        case Stage::GOLOVY: return "GOLOVY";
        case Stage::GOLOVY_OK: return "GOLOVY_OK";
        case Stage::TELO: return "TELO";
        case Stage::FINISHING_WORK: return "FINISHING_WORK";
        default: return "UNKNOWN";
    }
}

// === ОБНОВЛЕНИЕ ИНФОРМАЦИИ ДЛЯ WEB (RECT) ===
void ProcessEngine::updateRectWebInfo() {
    SystemConfig& cfg = configManager->getConfig();
    
    // 1. Информация о ГОЛОВАХ
    if (currentStage == Stage::GOLOVY) {
        // Метод
        currentStatus.rectMethodName = cfg.headsTypeKSS ? "KSS" : "STANDARD";
        
        // Расчет объема (AS Volume в мл)
        float asVol = (float)cfg.asVolume;
        float targetVol = 0;
        
        if (cfg.headsTypeKSS) {
            // KSS Logic
            switch (currentGolovyStage) {
                case GolovyStage::KSS_SPIT:
                    currentStatus.rectSubStage = "Spit";
                    targetVol = asVol * cfg.headsShareKssSpit; // KSS Spit
                    break;
                case GolovyStage::KSS_STANDARD:
                    currentStatus.rectSubStage = "Standard";
                    targetVol = asVol * cfg.headsShareKssStd; // KSS Standard
                    break;
                case GolovyStage::KSS_AKATELO:
                    currentStatus.rectSubStage = "AkaTelo";
                    targetVol = asVol * cfg.headsShareKssAkatelo; // KSS AkaTelo
                    break;
                default:
                    currentStatus.rectSubStage = "Wait";
                    break;
            }
        } else {
            // Standard Logic
            currentStatus.rectSubStage = "Main";
            // Сессия 14: явный объём голов (web). Должен совпадать с расчётом в
            // startStandardGolovy() — иначе цель на экране и реальная цель разойдутся.
            targetVol = (cfg.headsManualMl > 0) ? (float)cfg.headsManualMl
                                                : asVol * cfg.headsShareStd; // Standard
        }
        
        currentStatus.rectVolumeTarget = (int)targetVol;
        
        // А25. Остаток объёма текущего подэтапа по действующей команде.
        const float left=currentStatus.rectVolumeTarget-headsVolSub;
        const float rate=currentStatus.headsSpeed;
        currentStatus.rectTimeRemaining=left>0 && rate>0 ? (int)ceilf(left*3600.0f/rate) : 0;
        golovyTargetTime=currentStatus.rectTimeRemaining;
    }
    // Сброс при выходе из этапа
    else if (currentStage != Stage::GOLOVY_OK) {
        currentStatus.rectMethodName = "";
        if (currentStage!=Stage::TELO) currentStatus.headsSpeed = 0.0f;
        currentStatus.rectSubStage = "";
        currentStatus.rectTimeRemaining = 0;
        currentStatus.rectVolumeTarget = 0;
    }

    // 2. Информация о ТЕЛЕ
    if (currentStage == Stage::TELO) {
        // Метод
        bool isShpora = (cfg.cycleLim == 1 && cfg.bodyValveNC);
        currentStatus.bodyMethodName = isShpora ? "Шпора" : "Стандарт";
        
        // Публикуем обе скорости с той же коррекцией, что и у команды клапану.
        const float correction = cfg.speedBodyCorr / 100.0f;
        currentStatus.bodySpeedCalc = (cfg.bodyValveNC ? speedTelo : speedShpora) * correction;
        // Для НЗ значение уже записано при выдаче импульса. НО регулируется вручную.
        if (!cfg.bodyValveNC) currentStatus.bodySpeed=currentStatus.bodySpeedCalc;
        
        // headsSpeed уже задан командой доотбора, прогноз тела учитывает сумму голов.
        
        // Цикл
        currentStatus.bodyCycle = counter;
        
        // Расчёт оставшегося времени для TELO
        // Прогноз = AS - Heads - 15% tails
        float asVol = cfg.asVolume;
        float headsVol = headsVolDone;
        float tailsEst = asVol * 0.15f;
        float predictVol = asVol - headsVol - tailsEst;
        
        // Остаток = прогноз - уже отобрано, время при текущей скорости.
        // Л-2 (С49, «да» автора): прогноз считаем по ФАКТИЧЕСКОЙ скорости
        // (база × speedBodyCorr) — той же, по которой копится объём тела.
        // Раньше деление шло на базовую скорость без коррекции: при коррекции
        // 80% прогноз времени был занижен в 1.25 раза.
        float remainVol = predictVol - bodyVolDone;
        float actualSpeed = currentStatus.bodySpeed;
        if (actualSpeed > 0 && remainVol > 0) {
            float timeHours = remainVol / actualSpeed;
            currentStatus.rectTimeRemaining = (int)(timeHours * 3600.0f);
        } else {
            currentStatus.rectTimeRemaining = 0;
        }
    } else if (currentStage == Stage::NASEBYA) {
        // При "на себя" сохраняем последние данные тела (метод, скорость, цикл)
        // для отображения в WEB мониторинге. bodyVolDone тоже сохраняется (не обнуляется).
        // Это позволяет WEB показывать мониторинг тела даже во время стабилизации.
    } else {
        currentStatus.bodyMethodName = "";
        currentStatus.bodySpeedCalc = currentStatus.bodySpeed = 0;
        currentStatus.bodyCycle = 0;
    }
}
