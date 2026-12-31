#ifndef VALVE_CAL_MENU_H
#define VALVE_CAL_MENU_H

#include <LiquidCrystal_I2C.h>
#include "config.h"
#include "preferences.h"
#include "common.h"
#include "OutputManager.h"
#include <cstring>

// === КОНСТАНТЫ КАЛИБРОВКИ ===
// Фиксированный цикл для замера: 1 сек открыт / 1 сек закрыт
// За 60 сек = 30 импульсов, клапан открыт суммарно 30 сек
// duty = 0.5, capacity = volume * 60 / (0.5 * 60) = volume * 2
const int CALIB_CYCLE_OPEN_MS = 1000;   // 1 сек открыт
const int CALIB_CYCLE_CLOSE_MS = 1000;  // 1 сек закрыт
// Этап 2.2: слив линии перед замером и sanity-пороги достоверности замера
const int CALIB_FLUSH_DEFAULT_SEC = 15;          // дефолт длительности слива (calibFlushSec)
const float CALIB_SANITY_MIN_VOLUME_ML = 5.0f;   // объём меньше 5 мл — замер недостоверен
const float CALIB_SANITY_MIN_CAPACITY = 20.0f;   // capacity меньше 20 мл/мин — замер недостоверен
// =====================================

// === ЭТАПЫ МАСТЕРА КАЛИБРОВКИ ===
enum class CalibState {
  MENU_MAIN,           // Выбор клапана: HEADS / BODY NC / BODY NO / EXIT
  WIZARD_DRY_RUN,      // Шаг 1/3: Пролив системы (100% open)
  WIZARD_FLUSH,        // Шаг 2/3: Слив линии (цикл 1с/1с) — Этап 2.2
  WIZARD_CAPACITY,     // Шаг 3/3: Замер (цикл 1с/1с, 60 сек) — старт после «ПОДСТАВЬ МЕРНУЮ ЁМКОСТЬ»
  WIZARD_INPUT,        // Ввод измеренного объёма
  WIZARD_SANITY,       // Предупреждение «замер недостоверен» — Этап 2.2
  WIZARD_RESULT        // Результат калибровки
};

enum class CalibValve {
  HEADS,
  BODY_NC,
  BODY_NO
};

enum class CalibStep {
  IDLE,           // 0
  DRY_RUN,        // 1
  FLUSH,          // 2 — Этап 2.2: слив линии (цикл 1с/1с)
  CAPACITY,       // 3
  INPUT_VOLUME,   // 4
  RESULT          // 5
};

// === СОСТОЯНИЕ МАСТЕРА КАЛИБРОВКИ ===
struct CalibWizardState {
  int measurementId = 0; // Ноль до первого завершённого замера.
  CalibValve valve = CalibValve::HEADS;    // HEADS / BODY_NC / BODY_NO
  CalibStep step = CalibStep::IDLE;
  bool launchedByProcess = false;           // true = авто (LCD+Web sync), false = ручной Web only
  bool isTestRunning = false;
  unsigned long testStartTime = 0;
  int testDurationSec = 0;                  // 10 или 60
  bool invalidMeasure = false;              // Для повторного ввода после отказа
  float enteredVolume = 0.0f;               // мл (введённый пользователем)
  float calculatedCapacity = 0.0f;          // мл/мин (рассчитанный результат)
  int testOpenMs = 0;                       // openMs использованный в тесте
  int testCloseMs = 0;                      // closeMs использованный в тесте
  bool testIsCycling = false;               // true = тест в импульсном режиме
  bool sanityWarn = false;                  // Этап 2.2: true = замер не прошёл sanity, ждём решения оператора
  float pendingVolume = 0.0f;               // Этап 2.2: объём, ожидающий решения sanity
};
// ====================================

class ValveCalMenu {
private:
  LiquidCrystal_I2C* lcd;
  ConfigManager* config;
  OutputManager* output;
  
  CalibState currentState = CalibState::MENU_MAIN;
  int selectedItem = 0;
  
  // Состояние мастера
  CalibWizardState wizard;
  int lastMeasurementId = 0; // Не сбрасывать при отмене или смене клапана.
  
  bool exitConfirmed = false;
  
  // === ВСПОМОГАТЕЛЬНЫЕ МЕТОДЫ ===
  
  const char* getValveName(CalibValve v) {
    switch(v) {
      case CalibValve::HEADS: return "HEADS";
      case CalibValve::BODY_NC: return "BODY NC";
      case CalibValve::BODY_NO: return "BODY NO";
      default: return "???";
    }
  }
  
  void startWizard(CalibValve valve) {
    wizard.valve = valve;
    wizard.step = CalibStep::DRY_RUN;
    wizard.launchedByProcess = true;
    wizard.isTestRunning = false;
    wizard.enteredVolume = 0.0f;
    wizard.calculatedCapacity = 0.0f;
    wizard.testOpenMs = 0;
    wizard.testCloseMs = 0;
    wizard.testIsCycling = false;
    wizard.sanityWarn = false;    // Этап 2.2
    wizard.pendingVolume = 0.0f;  // Этап 2.2
    currentState = CalibState::WIZARD_DRY_RUN;
    display();
  }
  
  // Открыть клапан на 100% (для dry run)
  void openValveForTest() {
    switch(wizard.valve) {
      case CalibValve::HEADS:
        output->openHeadValve();
        break;
      case CalibValve::BODY_NC:
      case CalibValve::BODY_NO:
        output->openBodyValve();
        break;
    }
  }
  
  // Закрыть клапан и остановить cycling
  void closeValveForTest() {
    switch(wizard.valve) {
      case CalibValve::HEADS:
        output->stopHeadValveTest();
        output->closeHeadValve();
        break;
      case CalibValve::BODY_NC:
      case CalibValve::BODY_NO:
        output->stopBodyValveTest();
        output->closeBodyValve();
        break;
    }
  }
  
  // Запустить циклический тест: фиксированный 1с open / 1с close
  // duty = 0.5, за 60 сек клапан открыт 30 сек
  void startCyclingForTest() {
    wizard.testOpenMs = CALIB_CYCLE_OPEN_MS;
    wizard.testCloseMs = CALIB_CYCLE_CLOSE_MS;
    wizard.testIsCycling = true;
    
    switch(wizard.valve) {
      case CalibValve::HEADS:
        output->startHeadValveCycling(CALIB_CYCLE_OPEN_MS, CALIB_CYCLE_CLOSE_MS);
        Serial.printf("[Calib] Heads cycling: %dms/%dms (duty=0.5)\n", CALIB_CYCLE_OPEN_MS, CALIB_CYCLE_CLOSE_MS);
        break;
      case CalibValve::BODY_NC:
      case CalibValve::BODY_NO:
        output->startBodyValveCycling(CALIB_CYCLE_OPEN_MS, CALIB_CYCLE_CLOSE_MS);
        Serial.printf("[Calib] Body cycling: %dms/%dms (duty=0.5)\n", CALIB_CYCLE_OPEN_MS, CALIB_CYCLE_CLOSE_MS);
        break;
    }
  }
  
  // Расчёт capacity по измеренному объёму
  // Для cycling: capacity = volume * 60 / (duty * duration)
  // При duty=0.5, duration=60: capacity = volume * 2
  float calculateCapacity(float volumeMl, int durationSec) {
    if (durationSec <= 0 || volumeMl <= 0) return 0.0f;
    
    if (wizard.testIsCycling && wizard.testOpenMs > 0 && wizard.testCloseMs > 0) {
      float dutyCycle = (float)wizard.testOpenMs / (float)(wizard.testOpenMs + wizard.testCloseMs);
      return volumeMl * 60.0f / (dutyCycle * (float)durationSec);
    } else {
      // 100% open (не используется при калибровке, но оставлен для совместимости)
      return volumeMl / ((float)durationSec / 60.0f);
    }
  }
  
  // === Этап 2.2: единая точка приёма объёма (LCD и Web) ===
  // Считает capacity, проверяет достоверность (sanity) и либо сохраняет
  // результат, либо при первом недостоверном замере показывает предупреждение
  // и ждёт решения оператора (forceSave = «сохранить всё равно»).
  void applyVolume(float volume, bool forceSave) {
    // Только завершённый замер. Повторное сохранение и пропуск предупреждения запрещены.
    if (wizard.isTestRunning || wizard.step != CalibStep::INPUT_VOLUME ||
        currentState != (forceSave ? CalibState::WIZARD_SANITY : CalibState::WIZARD_INPUT) ||
        forceSave != wizard.sanityWarn) return;
    wizard.calculatedCapacity = calculateCapacity(volume, wizard.testDurationSec);
    // Ноль допустим только при ручном сбросе. Проверяем до округления.
    wizard.invalidMeasure = !std::isfinite(wizard.calculatedCapacity) ||
        wizard.calculatedCapacity <= 0 || wizard.calculatedCapacity > SettingRanges::capacity.high;
    if (wizard.invalidMeasure) {
      wizard.calculatedCapacity = 0;
      wizard.sanityWarn = false;
      wizard.pendingVolume = 0;
      currentState = CalibState::WIZARD_INPUT;
      return;
    }
    Serial.printf("[Calib] %s capacity: %.1f ml/min (vol=%.0f ml, %d sec)\n",
      getValveName(wizard.valve), wizard.calculatedCapacity, volume, wizard.testDurationSec);

    // Sanity: слишком маленький объём или capacity — линия не заполнилась,
    // клапан не открылся или мерили не то. Молча сохранить такое нельзя.
    bool badMeasure = (volume < CALIB_SANITY_MIN_VOLUME_ML) ||
                      (wizard.calculatedCapacity < CALIB_SANITY_MIN_CAPACITY);
    if (badMeasure && !forceSave) {
      wizard.pendingVolume = volume;              // объём ждёт решения оператора
      wizard.sanityWarn = true;
      wizard.step = CalibStep::INPUT_VOLUME;      // шаг остаётся «ввод объёма»
      currentState = CalibState::WIZARD_SANITY;
      Serial.println("[Calib] Sanity FAIL -> warning, operator decision pending");
      return;   // НЕ сохраняем
    }

    wizard.sanityWarn = false;
    wizard.enteredVolume = volume;
    saveCapacity();
    wizard.step = CalibStep::RESULT;
    currentState = CalibState::WIZARD_RESULT;
  }
  
  // Сохранить результат калибровки в config
  void saveCapacity() {
    SystemConfig& cfg = config->getConfig();
    
    switch(wizard.valve) {
      case CalibValve::HEADS: {
        int cap = (int)(wizard.calculatedCapacity + 0.5f);
        { // А16. Освобождаем настройки до печати и записи EEPROM.
          SettingsLock ram(configMutex);
          if (!ram) return;
          cfg.valve_head_capacity = cap;
        }
        Serial.printf("[Calib] Save HEADS capacity: %d ml/min\n", cap);
        break;
      }
      case CalibValve::BODY_NC: {
        int cap = (int)(wizard.calculatedCapacity + 0.5f);
        { // А16. Освобождаем настройки до печати и записи EEPROM.
          SettingsLock ram(configMutex);
          if (!ram) return;
          cfg.valve_body_capacity = cap;
        }
        Serial.printf("[Calib] Save BODY NC capacity: %d ml/min\n", cap);
        break;
      }
      case CalibValve::BODY_NO: {
        int cap = (int)(wizard.calculatedCapacity + 0.5f);
        { // А16. Освобождаем настройки до печати и записи EEPROM.
          SettingsLock ram(configMutex);
          if (!ram) return;
          cfg.valve0_body_capacity = cap;
        }
        Serial.printf("[Calib] Save BODY NO capacity: %d ml/min\n", cap);
        break;
      }
    }
    config->saveRectConfig();
  }
  
public:
  ValveCalMenu(LiquidCrystal_I2C* lcdPtr, ConfigManager* cfg, OutputManager* out) {
    lcd = lcdPtr;
    config = cfg;
    output = out;
  }
  
  // === ГЕТТЕРЫ ДЛЯ WEB ===
  CalibWizardState& getWizardState() { return wizard; }
  bool isTestRunning() { return wizard.isTestRunning; }
  int getTestRemaining() {
    if (!wizard.isTestRunning) return 0;
    unsigned long elapsed = (millis() - wizard.testStartTime) / 1000;
    return (elapsed < (unsigned long)wizard.testDurationSec) ? (wizard.testDurationSec - (int)elapsed) : 0;
  }
  // ========================
  
  bool lcdCovered = false;
  void display() {
    exitConfirmed = false;
    redraw();
  }

  void redraw() {
    if (lcdCovered) return;
    // Этап 2.2: экран обновляется и ВО ВРЕМЯ теста — раньше здесь был early-return,
    // из-за которого после SET оставался текст «подставьте ёмкость», а update()
    // рисовал таймер поверх строки 3 (хвост старого текста не стирался).
    // Периодических вызовов display() во время теста нет — мерцания не будет.
    lcd->clear();
    
    switch(currentState) {
      case CalibState::MENU_MAIN: displayMainMenu(); break;
      case CalibState::WIZARD_DRY_RUN: displayDryRun(); break;
      case CalibState::WIZARD_FLUSH: displayFlush(); break;
      case CalibState::WIZARD_CAPACITY: displayCapacity(); break;
      case CalibState::WIZARD_INPUT: displayInput(); break;
      case CalibState::WIZARD_SANITY: displaySanity(); break;
      case CalibState::WIZARD_RESULT: displayResult(); break;
    }
  }
  
  void displayMainMenu() {
    lcd->setCursor(4, 0);
    lcd->print("VALVE CALIBRATION");
    
    const char* items[] = {"HEADS", "BODY NC", "BODY NO", "EXIT"};
    SystemConfig& cfg = config->getConfig();
    
    for (int i = 0; i < 4; i++) {
      lcd->setCursor(0, i);
      lcd->print(i == selectedItem ? ">" : " ");
      lcd->print(items[i]);
      
      if (i < 3) {
        lcd->print(" ");
        if (i == 0) {
          lcd->print(cfg.valve_head_capacity);
          lcd->print("ml/m");
        } else if (i == 1) {
          lcd->print(cfg.valve_body_capacity);
          lcd->print("ml/m");
        } else {
          lcd->print(cfg.valve0_body_capacity);
          lcd->print("ml/m");
        }
      }
    }
  }
  
  void displayDryRun() {
    lcd->setCursor(0, 0);
    lcd->print("VALVE CALIBRATION");
    
    lcd->setCursor(0, 1);
    lcd->print(getValveName(wizard.valve));
    lcd->print(" Step 1/3: Flush");
    
    if (wizard.isTestRunning) {
      lcd->setCursor(0, 2);
      lcd->print("Valve OPEN 100%");
      
      lcd->setCursor(0, 3);
      unsigned long elapsed = (millis() - wizard.testStartTime) / 1000;
      char buf[16];
      sprintf(buf, "%03d / %03d sec", (int)elapsed, wizard.testDurationSec);
      lcd->print(buf);
    } else {
      lcd->setCursor(0, 2);
      lcd->print("Place container");
      
      lcd->setCursor(0, 3);
      lcd->print("SET-start BACK-exit");
    }
  }
  
  // Этап 2.2: шаг «СЛИВ» — клапан циклится 1с/1с (как при работе),
  // жидкость из линии уходит в приёмник, НЕ в мерную ёмкость
  void displayFlush() {
    lcd->setCursor(0, 0);
    lcd->print("VALVE CALIBRATION");
    
    lcd->setCursor(0, 1);
    lcd->print(getValveName(wizard.valve));
    lcd->print(" Step 2/3: Drain");
    
    if (wizard.isTestRunning) {
      lcd->setCursor(0, 2);
      lcd->print("Pulse: 1s/1s (waste)");
      // Строку 3 с таймером обновляет update()
    } else {
      lcd->setCursor(0, 2);
      lcd->print("Drain NOT to cup");
      
      lcd->setCursor(0, 3);
      lcd->print("SET-start BACK-exit");
    }
  }
  
  void displayCapacity() {
    lcd->setCursor(0, 0);
    lcd->print("VALVE CALIBRATION");
    
    lcd->setCursor(0, 1);
    lcd->print(getValveName(wizard.valve));
    lcd->print(" Step 3/3: Meas");
    
    if (wizard.isTestRunning) {
      lcd->setCursor(0, 2);
      lcd->print("Pulse: 1s/1s");
      
      lcd->setCursor(0, 3);
      unsigned long elapsed = (millis() - wizard.testStartTime) / 1000;
      char buf[16];
      sprintf(buf, "%03d / %03d sec", (int)elapsed, wizard.testDurationSec);
      lcd->print(buf);
    } else {
      // Этап 2.2: пауза-подтверждение перед замером — отсчёт 60 с
      // стартует только после SET оператора
      lcd->setCursor(0, 2);
      lcd->print("PLACE MEASURING CUP");
      
      lcd->setCursor(0, 3);
      lcd->print("SET-start BACK-exit");
    }
  }
  
  void displayInput() {
    lcd->setCursor(0, 0);
    lcd->print("ENTER VOLUME");
    
    lcd->setCursor(0, 1);
    lcd->print("[");
    if (wizard.enteredVolume > 0) lcd->print((int)wizard.enteredVolume);
    else lcd->print("--");
    lcd->print("]");
    lcd->print(" ml");
    
    lcd->setCursor(0, 2);
    lcd->print(wizard.invalidMeasure ? "INVALID! BACK=redo" : "UP/DOWN +/-1");
    
    lcd->setCursor(0, 3);
    lcd->print("SET-confirm");
  }
  
  // Этап 2.2: предупреждение о недостоверном замере (sanity-контроль)
  void displaySanity() {
    lcd->setCursor(0, 0);
    lcd->print("CALIB WARNING");
    
    lcd->setCursor(0, 1);
    lcd->print("Cap: ");
    lcd->print(wizard.calculatedCapacity, 1);
    lcd->print(" ml/min");
    
    lcd->setCursor(0, 2);
    lcd->print("UNRELIABLE! Repeat?");
    
    lcd->setCursor(0, 3);
    lcd->print("SET=save BACK=redo");
  }
  
  void displayResult() {
    lcd->setCursor(0, 0);
    lcd->print("CALIBRATION DONE");
    
    lcd->setCursor(0, 1);
    lcd->print("Cap: ");
    lcd->print(wizard.calculatedCapacity, 1);
    lcd->print(" ml/min");
    
    lcd->setCursor(0, 2);
    lcd->print("Cycle: 1s/1s (0.5)");
    
    lcd->setCursor(0, 3);
    lcd->print("SET-next BACK-exit");
  }
  
  // === ОБРАБОТЧИКИ КНОПОК ===
  
  void handleUpButton() {
    if (wizard.isTestRunning) return;
    
    switch(currentState) {
      case CalibState::MENU_MAIN:
        selectedItem--;
        if (selectedItem < 0) selectedItem = 3;
        display();
        break;
        
      case CalibState::WIZARD_INPUT:
        wizard.invalidMeasure = false;
        wizard.enteredVolume += 1.0f;
        if (wizard.enteredVolume > 9999.0f) wizard.enteredVolume = 9999.0f;
        display();
        break;
        
      default:
        break;
    }
  }
  
  void handleDownButton() {
    if (wizard.isTestRunning) return;
    
    switch(currentState) {
      case CalibState::MENU_MAIN:
        selectedItem++;
        if (selectedItem > 3) selectedItem = 0;
        display();
        break;
        
      case CalibState::WIZARD_INPUT:
        wizard.invalidMeasure = false;
        wizard.enteredVolume -= 1.0f;
        if (wizard.enteredVolume < 0.0f) wizard.enteredVolume = 0.0f;
        display();
        break;
        
      default:
        break;
    }
  }
  
  void handleSetButton() {
    if (wizard.isTestRunning) return;
    
    switch(currentState) {
      case CalibState::MENU_MAIN:
        if (selectedItem < 3) {
          startWizard((CalibValve)selectedItem);
        } else {
          exitConfirmed = true;  // EXIT
        }
        break;
        
      case CalibState::WIZARD_DRY_RUN: {
        // Начинаем dry run — клапан 100% open
        SystemConfig& cfgDry = config->getConfig();
        wizard.testDurationSec = cfgDry.calibDrySec > 0 ? cfgDry.calibDrySec : 10;
        wizard.testIsCycling = false;
        wizard.testOpenMs = 0;
        wizard.testCloseMs = 0;
        wizard.isTestRunning = true;
        wizard.testStartTime = millis();
        openValveForTest();
        display();
        break;
      }
      
      case CalibState::WIZARD_FLUSH: {
        // Этап 2.2: слив линии — цикл 1с/1с (как при работе),
        // жидкость уходит в приёмник, НЕ в мерную ёмкость
        SystemConfig& cfgFl = config->getConfig();
        wizard.testDurationSec = cfgFl.calibFlushSec > 0 ? cfgFl.calibFlushSec : CALIB_FLUSH_DEFAULT_SEC;
        wizard.isTestRunning = true;
        wizard.testStartTime = millis();
        startCyclingForTest();
        display();
        break;
      }
      
      case CalibState::WIZARD_CAPACITY: {
        // Начинаем замер — цикл 1с/1с
        SystemConfig& cfgCap = config->getConfig();
        wizard.testDurationSec = cfgCap.calibCapacitySec > 0 ? cfgCap.calibCapacitySec : 60;
        wizard.isTestRunning = true;
        wizard.testStartTime = millis();
        startCyclingForTest();
        display();
        break;
      }
      
      case CalibState::WIZARD_INPUT: {
        // Этап 2.2: расчёт + sanity-контроль + сохранение (единая функция с Web).
        // При недостоверном замере applyVolume сам переключит экран на предупреждение.
        applyVolume(wizard.enteredVolume, false);
        display();
        break;
      }
      
      case CalibState::WIZARD_SANITY: {
        // Этап 2.2: оператор выбрал «сохранить всё равно» на предупреждении
        applyVolume(wizard.pendingVolume, true);
        display();
        break;
      }
      
      case CalibState::WIZARD_RESULT:
        wizard.step = CalibStep::IDLE;
        currentState = CalibState::MENU_MAIN;
        selectedItem = 0;
        display();
        break;
    }
  }
  
  void handleBackButton() {
    if (wizard.isTestRunning) {
      // Останавливаем тест
      closeValveForTest();
      wizard.isTestRunning = false;
      display();
      return;
    }
    
    switch(currentState) {
      case CalibState::WIZARD_RESULT:
        // Повторная запись завершённого замера запрещена.
        wizard.step = CalibStep::IDLE;
        currentState = CalibState::MENU_MAIN;
        display();
        break;
        
      case CalibState::WIZARD_INPUT:
        wizard.step = CalibStep::CAPACITY;
        currentState = CalibState::WIZARD_CAPACITY;
        display();
        break;
        
      case CalibState::WIZARD_CAPACITY:
      case CalibState::WIZARD_FLUSH:
      case CalibState::WIZARD_DRY_RUN:
        currentState = CalibState::MENU_MAIN;
        display();
        break;
        
      case CalibState::WIZARD_SANITY:
        // Этап 2.2: «повторить замер» — назад к экрану замера
        // (шаг 3/3, отсчёт стартует после SET)
        wizard.sanityWarn = false;
        wizard.step = CalibStep::CAPACITY;
        currentState = CalibState::WIZARD_CAPACITY;
        display();
        break;
        
      case CalibState::MENU_MAIN:
        exitConfirmed = true;
        break;
        
      default:
        currentState = CalibState::MENU_MAIN;
        display();
        break;
    }
  }
  
  bool isReadyToExit() {
    return exitConfirmed;
  }
  
  void resetExitFlag() {
    exitConfirmed = false;
  }
  
  // === ОБНОВЛЕНИЕ (вызывается из loop) ===
  void update() {
    if (wizard.isTestRunning) {
      unsigned long elapsed = (millis() - wizard.testStartTime) / 1000;
      
      if (elapsed >= (unsigned long)wizard.testDurationSec) {
        // Тест завершён
        closeValveForTest();
        wizard.isTestRunning = false;
        
        switch(wizard.step) {
          case CalibStep::DRY_RUN: {
            // Пролив завершён → слив линии (Этап 2.2, цикл 1с/1с)
            wizard.step = CalibStep::FLUSH;
            currentState = CalibState::WIZARD_FLUSH;
            break;
          }
          
          case CalibStep::FLUSH: {
            // Слив завершён → пауза «ПОДСТАВЬ МЕРНУЮ ЁМКОСТЬ»:
            // отсчёт замера стартует только после подтверждения SET
            wizard.step = CalibStep::CAPACITY;
            currentState = CalibState::WIZARD_CAPACITY;
            break;
          }
          
          case CalibStep::CAPACITY: {
            // Замер завершён → ввод объёма
            // Случайное начало после перезагрузки, затем новый номер на каждую попытку.
            if (!lastMeasurementId) lastMeasurementId = esp_random() % 2147483647u;
            lastMeasurementId = lastMeasurementId == 2147483647 ? 1 : lastMeasurementId + 1;
            wizard.measurementId = lastMeasurementId;
            wizard.step = CalibStep::INPUT_VOLUME;
            currentState = CalibState::WIZARD_INPUT;
            // Мерная ёмкость даёт мл, прежняя производительность хранится в мл/мин.
            wizard.enteredVolume = 0;
            wizard.calculatedCapacity = 0;
            wizard.pendingVolume = 0;
            wizard.invalidMeasure = wizard.sanityWarn = false;
            break;
          }
          
          default:
            break;
        }
        display();
      } else {
        if (lcdCovered) return;  // Таймер работает, строка принадлежит вопросу А06.
        // Обновляем таймер на экране
        char buf[16];
        sprintf(buf, "%03d / %03d sec", (int)elapsed, wizard.testDurationSec);
        lcd->setCursor(0, 3);
        lcd->print(buf);
      }
    }
  }
  
  // === МЕТОД ДЛЯ ЗАПУСКА ИЗ ПРОЦЕССА ===
  void startFromProcess(CalibValve valve) {
    selectedItem = (int)valve;
    startWizard(valve);
    wizard.launchedByProcess = true;
  }
  
  // === МЕТОД ДЛЯ ВВОДА ОБЪЁМА ИЗ WEB ===
  // Вызывается при CALIB_SET_VOLUME — единый для всех клапанов.
  // Этап 2.2: sanity-контроль внутри applyVolume — недостоверный замер
  // НЕ сохраняется, флаг sanityWarn уходит в веб для диалога.
  void setVolumeFromWeb(float volume) {
    applyVolume(volume, false);
  }
  
  // Этап 2.2: оператор в вебе выбрал «сохранить всё равно» на предупреждении
  void saveAnywayFromWeb() {
    if (wizard.sanityWarn) applyVolume(wizard.pendingVolume, true);
  }
  
  // Этап 2.2: оператор в вебе выбрал «повторить замер» на предупреждении
  void redoMeasureFromWeb() {
    // Повтор начинаем без данных предыдущей попытки.
    wizard.invalidMeasure = false;
    wizard.pendingVolume = wizard.enteredVolume = 0;
    wizard.sanityWarn = false;
    wizard.step = CalibStep::CAPACITY;
    currentState = CalibState::WIZARD_CAPACITY;
    Serial.println("[Calib] Web REDOMEASURE -> capacity step");
  }
  
  // === МЕТОДЫ ДЛЯ ЗАПУСКА ТЕСТА ИЗ WEB ===
  
  // Начать dry run (100% open) из Web
  // valveNum: 1=heads, 2=body_nc, 3=body_no
  bool startDryRunFromWeb(int valveNum) {
    if (wizard.isTestRunning) return false;
    
    // Сброс состояния
    wizard.isTestRunning = false;
    wizard.enteredVolume = 0.0f;
    wizard.calculatedCapacity = 0.0f;
    wizard.testDurationSec = 0;
    wizard.testStartTime = 0;
    wizard.testOpenMs = 0;
    wizard.testCloseMs = 0;
    wizard.testIsCycling = false;
    wizard.launchedByProcess = false;
    wizard.sanityWarn = false;    // Этап 2.2
    wizard.pendingVolume = 0.0f;  // Этап 2.2
    
    wizard.valve = (valveNum == 1) ? CalibValve::HEADS : 
                   (valveNum == 2) ? CalibValve::BODY_NC : CalibValve::BODY_NO;
    
    SystemConfig& cfg = config->getConfig();
    int drySec = cfg.calibDrySec > 0 ? cfg.calibDrySec : 10;
    
    wizard.step = CalibStep::DRY_RUN;
    currentState = CalibState::WIZARD_DRY_RUN;
    wizard.testDurationSec = drySec;
    wizard.isTestRunning = true;
    wizard.testStartTime = millis();
    
    openValveForTest();
    Serial.printf("[Calib] Web DRY: valve=%d, %d sec\n", valveNum, drySec);
    return true;
  }
  
  // Начать capacity тест из Web (цикл 1с/1с для всех клапанов)
  bool startCapacityFromWeb(int valveNum) {
    if (wizard.isTestRunning) return false;
    
    SystemConfig& cfg = config->getConfig();
    int capSec = cfg.calibCapacitySec > 0 ? cfg.calibCapacitySec : 60;
    
    wizard.step = CalibStep::CAPACITY;
    currentState = CalibState::WIZARD_CAPACITY;
    wizard.testDurationSec = capSec;
    wizard.isTestRunning = true;
    wizard.testStartTime = millis();
    wizard.launchedByProcess = false;
    
    startCyclingForTest();
    Serial.printf("[Calib] Web CAPACITY (1s/1s): valve=%d, %d sec\n", valveNum, capSec);
    return true;
  }
  
  // Этап 2.2: слив линии из Web — цикл 1с/1с, жидкость уходит в приёмник НЕ в мерную ёмкость
  bool startFlushFromWeb(int valveNum) {
    if (wizard.isTestRunning) return false;
    
    SystemConfig& cfg = config->getConfig();
    int flushSec = cfg.calibFlushSec > 0 ? cfg.calibFlushSec : CALIB_FLUSH_DEFAULT_SEC;
    
    wizard.valve = (valveNum == 1) ? CalibValve::HEADS : 
                   (valveNum == 2) ? CalibValve::BODY_NC : CalibValve::BODY_NO;
    wizard.step = CalibStep::FLUSH;
    currentState = CalibState::WIZARD_FLUSH;
    wizard.testDurationSec = flushSec;
    wizard.isTestRunning = true;
    wizard.testStartTime = millis();
    wizard.launchedByProcess = false;
    wizard.sanityWarn = false;
    
    startCyclingForTest();
    Serial.printf("[Calib] Web FLUSH (1s/1s): valve=%d, %d sec\n", valveNum, flushSec);
    return true;
  }
  
  // === МЕТОД ДЛЯ ОТМЕНЫ ТЕСТА ИЗ WEB ===
  // Выходы уже переключены движком. Здесь сбрасываем только незавершённый замер.
  void abortForStop() {
    wizard = CalibWizardState{};
    exitConfirmed = false;
    selectedItem = 0;
    currentState = CalibState::MENU_MAIN;
  }

  void cancelCalibFromWeb() {
    if (wizard.isTestRunning) {
      closeValveForTest();
      wizard.isTestRunning = false;
    }
    wizard.step = CalibStep::IDLE;
    currentState = CalibState::MENU_MAIN;
    Serial.println("[Calib] Web cancelled");
  }
  
  // Совместимость со старым API
  bool startCalibFromWeb(int valveNum, int durationSec) {
    if (durationSec <= 15) {
      return startDryRunFromWeb(valveNum);
    } else {
      return startCapacityFromWeb(valveNum);
    }
  }
};

#endif
