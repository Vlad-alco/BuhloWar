#ifndef SET_PW_AS_MENU_H
#define SET_PW_AS_MENU_H

#include <LiquidCrystal_I2C.h>
#include "config.h"
#include "preferences.h"
#include "common.h"
#include <cstring>

class SetPwAsMenu {
private:
  LiquidCrystal_I2C* lcd;
  ConfigManager* config;
  
  int selectedItem = 0;
  EditMode editMode = EDIT_NONE;
  int tempEditValue = 0;
  // Выбор до входа в мастер. Отдельное подтверждение требуется для отбора.
  enum class Choice { NONE, WIZARD, MANUAL, EDIT, OPEN };
  Choice choice=Choice::NONE;
  const char* field=nullptr;
  bool saveError=false;
  bool moveChoice(int direction) {
    if (!field) return false;
    if (choice==Choice::EDIT)
      tempEditValue=SettingRanges::capacity.bounded(tempEditValue+direction*SettingRanges::capacity.step);
    else choice=choice==Choice::WIZARD ? Choice::MANUAL : Choice::WIZARD;
    display();
    return true;
  }
  bool runConfirmed = false; // Флаг подтверждения запуска

  // Пункты меню: 0=POWER, 1=AS_VOL, 2=GOLOVYRUN
  // Используем float* для связи с конфигом, но отображаем как int
  
public:
  SetPwAsMenu(LiquidCrystal_I2C* lcdPtr, ConfigManager* cfg) {
    lcd = lcdPtr;
    config = cfg;
  }

  bool lcdCovered = false;
  void display() {
    runConfirmed = false;
    redraw();
  }

  void redraw() {
    if (lcdCovered) return;
    lcd->clear();
    
    if (field) {
      lcd->setCursor(0,0); lcd->print(field); lcd->print(" HEADS BLOCKED");
      if (choice==Choice::EDIT) {
        lcd->setCursor(0,1); lcd->print(tempEditValue); lcd->print(" ml/min");
        lcd->setCursor(0,2); lcd->print(saveError?"SAVE ERROR":"5-1000 ml/min");
        lcd->setCursor(0,3); lcd->print("SET-save BACK-cancel");
      } else {
        lcd->setCursor(0,1); lcd->print(choice==Choice::WIZARD?">CALIBRATE":" CALIBRATE");
        lcd->setCursor(0,2); lcd->print(choice==Choice::MANUAL?">ENTER ml/min":" ENTER ml/min");
        lcd->setCursor(0,3); lcd->print("SET-select BACK-exit");
      }
      return;
    }
    const char* title = "SET PW & AS";
    lcd->setCursor((20 - strlen(title))/2, 0);
    lcd->print(title);
    
    SystemConfig& cfg = config->getConfig();
    
    displayItem(1, "POWER", (int)cfg.power, "W", 0);
    displayItem(2, "AS_VOL", (int)cfg.asVolume, "ml", 1);
    displayAction(3, "GOLOVYRUN", 2);
  }

  void displayItem(int row, const char* label, int value, const char* unit, int index) {
    // Курсор
    lcd->setCursor(0, row);
    lcd->print(selectedItem == index ? ">" : " ");
    
    // Название
    lcd->print(label);
    
    // Значение (справа)
    char buf[12];
    if (editMode == EDIT_VALUE && selectedItem == index) {
      snprintf(buf, sizeof(buf), "<%d %s", tempEditValue, unit);
    } else {
      snprintf(buf, sizeof(buf), "%d %s", value, unit);
    }
    
    int len = strlen(buf);
    lcd->setCursor(20 - len, row);
    lcd->print(buf);
  }

  void displayAction(int row, const char* label, int index) {
    lcd->setCursor(0, row);
    lcd->print(selectedItem == index ? ">" : " ");
    lcd->print(label);
  }

  void handleUpButton() {
    if (moveChoice(1)) return;
    if (editMode == EDIT_NONE) {
      selectedItem--;
      if (selectedItem < 0) selectedItem = 2;
      display();
    } else {
      // Редактирование
      SystemConfig& cfg = config->getConfig();
      if (selectedItem == 0) { // Power
        tempEditValue += 100;
        // А17. Верхний предел тот же, что в общем меню POWER.
        if (tempEditValue > SettingRanges::power.high) tempEditValue = SettingRanges::power.high;
      } else if (selectedItem == 1) { // AS_VOL
        tempEditValue += 100;
        if (tempEditValue > 10000) tempEditValue = 10000;
      }
      display();
    }
  }
  
  void handleDownButton() {
    if (moveChoice(-1)) return;
    if (editMode == EDIT_NONE) {
      selectedItem++;
      if (selectedItem > 2) selectedItem = 0;
      display();
    } else {
      // Редактирование
       if (selectedItem == 0) { // Power
        tempEditValue -= 100;
        if (tempEditValue < 100) tempEditValue = 100;
      } else if (selectedItem == 1) { // AS_VOL
        tempEditValue -= 100;
        if (tempEditValue < 1000) tempEditValue = 1000;
      }
      display();
    }
  }
  
   void handleSetButton() {
    if (field) {
      if (choice==Choice::WIZARD) { choice=Choice::OPEN; return; }
      if (choice==Choice::MANUAL) { tempEditValue=0; choice=Choice::EDIT; display(); return; }
      if (!editingCapacity() || tempEditValue<=0) return;
      // По А19 записываем только выбранное поле, соседние не перезаписываем.
      const auto& cfg=config->getConfig();
      const auto slot=cfg.missingCapacitySlot();
      const char* missing=SystemConfig::capacityName(slot);
      if (!missing || strcmp(field,missing)) { resetChoice(); display(); return; }
      if (cfg.calibrationActive) return;
      int values[3]={};
      // При исправном HCAP не перезаписываем его вместо недостающего BCAP.
      values[slot]=tempEditValue;
      if (!config->saveCalibration(values)) { saveError=true; display(); return; }
      resetChoice(); display(); return;
    }
    if (editMode == EDIT_NONE) {
      if (selectedItem == 2) {
        // Нажали SET на GOLOVYRUN
        runConfirmed = true;
      } else {
        // Вход в редактирование
        SystemConfig& cfg = config->getConfig();
        if (selectedItem == 0) tempEditValue = (int)cfg.power;
        if (selectedItem == 1) tempEditValue = (int)cfg.asVolume;
        editMode = EDIT_VALUE;
        display();
      }
    } else {
      // Сохранение
      {
        // А16. Меню и веб меняют общие поля по очереди.
        SettingsLock ram(configMutex);
        if (!ram) return;
        SystemConfig& cfg = config->getConfig();
        if (selectedItem == 0) cfg.power = (float)tempEditValue;
        if (selectedItem == 1) cfg.asVolume = (float)tempEditValue;
      }
      
      config->saveConfig();       // Сохраняем power, asVolume (основные настройки)
      config->saveRectConfig();    // Сохраняем RECT-специфичные настройки
      editMode = EDIT_NONE;
      display();
    }
  }
  
  void handleBackButton() {
    if (field) {
      if (editingCapacity()) { choice=Choice::MANUAL; saveError=false; }
      else resetChoice();
      display(); return;
    }
    if (editMode != EDIT_NONE) {
      editMode = EDIT_NONE;
      display();
    }
  }
  
  // Сигнал готовности к переходу (выбран GOLOVYRUN и нажат SET)
  // Отказ снимает старое подтверждение. После исправления нужен новый SET.
  void resetChoice() { field=nullptr; choice=Choice::NONE; runConfirmed=saveError=false; }
  bool wantsWizard() const { return choice==Choice::OPEN; }
  bool editingCapacity() const { return choice==Choice::EDIT; }
  void offerCapacity(const char* missing) {
    resetChoice(); editMode=EDIT_NONE; field=missing; choice=Choice::WIZARD; display();
  }
  // Значение могли исправить с локальной страницы.
  void refreshChoice() {
    if (!field) return;
    const char* missing=config->getConfig().missingRectCapacity();
    if (!missing || strcmp(field,missing)) { resetChoice(); display(); }
  }

  bool isReadyToRun() {
    return runConfirmed;
  }
};

#endif