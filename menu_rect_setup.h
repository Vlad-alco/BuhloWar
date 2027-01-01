#ifndef MENU_RECT_SETUP_H
#define MENU_RECT_SETUP_H

#include <LiquidCrystal_I2C.h>
#include "config.h"
#include "preferences.h"
#include "SDLogger.h"
#include "common.h"

class ConfigManager;

class RectSetupMenu {
private:
  LiquidCrystal_I2C* lcd;
  ConfigManager* config;
  
  int selectedItem = 0;
  int scrollOffset = 0;
  bool editing = false;
  
  int tempEditValue = 0;
  float tempEditFloat = 0.0f;
  
  bool configChanged = false;

  struct SettingsItem {
    const char* name;
    float minVal;
    float maxVal;
    float step;
    const char* unit;
    bool isBool;   // Флаг: это bool
    bool isFloat;  // Флаг: это float
  };
  
  // Три ручные производительности идут сразу после переключателя калибровки.
  static constexpr int itemCount = 13;
  SettingsItem settingsItems[itemCount] = {
    {"TSALIMIT", 40, 55, 1, "C", false, false},    // 0
    {"RAZGON", 30, 80, 1, "C", false, false},      // 1
    {"CYCLE", 1, 3, 1, "", false, false},          // 2
    {"HISTER", 0.18, 5.00, 0.06, "", false, true}, // 3 (Float)
    {"DELTA", 0.06, 0.18, 0.06, "", false, true},  // 4 (Float)
    {"NAGREV", 0, 1, 1, "", true, false},          // 5 (Bool: IND/TEN)
    {"HEADVALVE", 0, 1, 1, "", true, false},       // 6 (Bool: YES/NO)
    {"VALVEBODY", 0, 1, 1, "", true, false},       // 7 (Bool: NC/NO) - ИСПРАВЛЕНО
    {"HEADTYPE", 0, 1, 1, "", true, false},        // 8 (Bool: KSS/ST) - ИСПРАВЛЕНО
    {"CALIBRATE", 0, 1, 1, "", true, false},       // 9 (Bool)
    {"HCAP", 0, 1000, 5, "m", false, false},        // 10
    {"BCAP", 0, 1000, 5, "m", false, false},        // 11
    {"B0CAP", 0, 1000, 5, "m", false, false}        // 12
  };

  int getCurrentValueInt(int itemIndex) {
    SystemConfig& cfg = config->getConfig();
    switch(itemIndex) {
      case 0: return cfg.tsaLimit;
      case 1: return cfg.razgonTemp;
      case 2: return cfg.cycleLim;
      case 5: return cfg.heaterType;
      case 6: return cfg.useHeadValve ? 1 : 0;
      case 7: return cfg.bodyValveNC ? 1 : 0; // 1=NC, 0=NO
      case 8: return cfg.headsTypeKSS ? 1 : 0; // 1=KSS, 0=ST
      case 9: return cfg.calibration ? 1 : 0;
      case 10: return cfg.valve_head_capacity;
      case 11: return cfg.valve_body_capacity;
      case 12: return cfg.valve0_body_capacity;
      default: return 0;
    }
  }

  float getCurrentValueFloat(int itemIndex) {
    SystemConfig& cfg = config->getConfig();
    switch(itemIndex) {
      case 3: return cfg.histeresis;
      case 4: return cfg.delta;
      default: return 0.0f;
    }
  }

  bool setCurrentValue(int itemIndex, int value) {
    // А16. Меню и веб меняют общие поля по очереди.
    SettingsLock ram(configMutex);
    if (!ram) return false;
    SystemConfig& cfg = config->getConfig();
    // Индексы 10..12 повторяют порядок полей в таблице мастера.
    if (itemIndex>=10 && itemIndex<=12 &&
        cfg.blocksCapacityReset(static_cast<SystemConfig::CapacitySlot>(itemIndex-10),value)) return false;
    // Мастер владеет всеми тремя значениями до подтверждения или отмены.
    if (cfg.calibrationActive && itemIndex>=10 && itemIndex<=12 && value!=getCurrentValueInt(itemIndex)) return false;
    // Те же ограничения для клавиш, что и для веба.
    if (cfg.processRunning && value != getCurrentValueInt(itemIndex)) {
      if (itemIndex == 5 || itemIndex == 6 || itemIndex == 8 || itemIndex == 9) return false;
      // В1 включает паузу и охлаждение. Повтор того же значения разрешён.
      if (itemIndex == 7) return false;
    }
    switch(itemIndex) {
      case 0: cfg.tsaLimit = SettingRanges::tsaLimit.bounded(value); break;
      case 1: cfg.razgonTemp = SettingRanges::razgon.bounded(value); break;
      case 2: cfg.cycleLim = SettingRanges::cycle.bounded(value); break;
      case 5: cfg.heaterType = value; break;
      case 6: cfg.useHeadValve = (value == 1); break;
      case 7: cfg.bodyValveNC = (value == 1); break; // Сохраняем NC/NO
      case 8: cfg.headsTypeKSS = (value == 1); break;
      case 9: cfg.calibration = (value == 1); break;
      case 10: cfg.valve_head_capacity = SettingRanges::capacity.bounded(value); break;
      case 11: cfg.valve_body_capacity = SettingRanges::capacity.bounded(value); break;
      case 12: cfg.valve0_body_capacity = SettingRanges::capacity.bounded(value); break;
    }
    return true;
  }

  void setCurrentValueFloat(int itemIndex, float value) {
    // А16. Меню и веб меняют общие поля по очереди.
    SettingsLock ram(configMutex);
    if (!ram) return;
    SystemConfig& cfg = config->getConfig();
    switch(itemIndex) {
      case 3: cfg.histeresis = SettingRanges::boundHister(value, cfg.delta); break;
      case 4: cfg.delta = SettingRanges::boundDelta(value, cfg.histeresis); break;
    }
  }

public:
  RectSetupMenu(LiquidCrystal_I2C* lcdPtr, ConfigManager* cfg) {
    lcd = lcdPtr;
    config = cfg;
  }
  
  void display() {
    lcd->clear();
    
    for (int i = 0; i < 4; i++) {
      int itemIndex = scrollOffset + i;
      
      if (itemIndex < itemCount) {
        lcd->setCursor(0, i);
        
        if (itemIndex == selectedItem) {
          lcd->print(">");
        } else {
          lcd->print(" ");
        }
        
        lcd->print(settingsItems[itemIndex].name);
        lcd->print(":");
        
        if (editing && itemIndex == selectedItem) {
          lcd->print("[");
          printValue(itemIndex, true);
          lcd->print("]");
        } else {
          printValue(itemIndex, false);
        }
      }
    }
  }

  void printValue(int itemIndex, bool isEditing) {
    SettingsItem& item = settingsItems[itemIndex];
    
    if (item.isBool) {
      int val = isEditing ? tempEditValue : getCurrentValueInt(itemIndex);
      // Специфичные надписи
      if (itemIndex == 5) lcd->print(val == 1 ? "IND" : "TEN");      // NAGREV
      else if (itemIndex == 7) lcd->print(val == 1 ? "NC" : "NO");   // VALVEBODY
      else if (itemIndex == 8) lcd->print(val == 1 ? "KSS" : "ST");  // HEADTYPE
      else lcd->print(val == 1 ? "YES" : "NO");
    } 
    else if (item.isFloat) {
      float val = isEditing ? tempEditFloat : getCurrentValueFloat(itemIndex);
      lcd->print(val, 2);
      if (!isEditing) {
        lcd->print(" ");
        lcd->print(item.unit);
      }
    } 
    else {
      int val = isEditing ? tempEditValue : getCurrentValueInt(itemIndex);
      lcd->print(val);
      if (!isEditing) {
        lcd->print(" ");
        lcd->print(item.unit);
      }
    }
  }
  
  void handleUpButton() {
    if (editing) {
      SettingsItem& item = settingsItems[selectedItem];
      if (item.isBool) {
        tempEditValue = (tempEditValue == 0) ? 1 : 0;
      } else if (item.isFloat) {
        // А17. Берём соседний порог заново при каждом нажатии.
        const float next = tempEditFloat + item.step;
        tempEditFloat = selectedItem == 3
            ? SettingRanges::boundHister(next, getCurrentValueFloat(4))
            : SettingRanges::boundDelta(next, getCurrentValueFloat(3));
      } else {
        tempEditValue += (int)item.step;
        // А17. Учитываем и старые значения за пределами диапазона.
        if (selectedItem >= 10 && selectedItem <= 12) tempEditValue = SettingRanges::capacity.bounded(tempEditValue);
        if (selectedItem == 0) tempEditValue = SettingRanges::tsaLimit.bounded(tempEditValue);
        if (selectedItem == 2) tempEditValue = SettingRanges::cycle.bounded(tempEditValue);
        if (tempEditValue > (int)item.maxVal) tempEditValue = (int)item.maxVal;
        // А17. Первое нажатие возвращает старую уставку в допустимые границы.
        if (selectedItem == 1) tempEditValue = SettingRanges::razgon.bounded(tempEditValue);
      }
      display();
    } else {
      selectedItem--;
      if (selectedItem < 0) selectedItem = itemCount - 1;
      updateScroll();
      display();
    }
  }
  
  void handleDownButton() {
    if (editing) {
      SettingsItem& item = settingsItems[selectedItem];
      if (item.isBool) {
        tempEditValue = (tempEditValue == 0) ? 1 : 0;
      } else if (item.isFloat) {
        // А17. Берём соседний порог заново при каждом нажатии.
        const float next = tempEditFloat - item.step;
        tempEditFloat = selectedItem == 3
            ? SettingRanges::boundHister(next, getCurrentValueFloat(4))
            : SettingRanges::boundDelta(next, getCurrentValueFloat(3));
      } else {
        tempEditValue -= (int)item.step;
        // А17. Учитываем и старые значения за пределами диапазона.
        if (selectedItem >= 10 && selectedItem <= 12) tempEditValue = SettingRanges::capacity.bounded(tempEditValue);
        if (selectedItem == 0) tempEditValue = SettingRanges::tsaLimit.bounded(tempEditValue);
        if (selectedItem == 2) tempEditValue = SettingRanges::cycle.bounded(tempEditValue);
        if (tempEditValue < (int)item.minVal) tempEditValue = (int)item.minVal;
        // А17. Первое нажатие возвращает старую уставку в допустимые границы.
        if (selectedItem == 1) tempEditValue = SettingRanges::razgon.bounded(tempEditValue);
      }
      display();
    } else {
      selectedItem++;
      if (selectedItem >= itemCount) selectedItem = 0;
      updateScroll();
      display();
    }
  }
  
  void handleSetButton() {
    if (editing) {
      SettingsItem& item = settingsItems[selectedItem];
      if (item.isFloat) setCurrentValueFloat(selectedItem, tempEditFloat);
      else if (!setCurrentValue(selectedItem, tempEditValue)) {
        // Сообщаем об отказе уже после освобождения настроек.
        lcd->clear();
        lcd->print(selectedItem==7?"VALVEBODY: wait END":selectedItem==10?"HCAP blocked":selectedItem==11?"BCAP blocked":selectedItem==12?"B0CAP blocked":"Change blocked");
        if (selectedItem==7) logger.log("[LCD] VALVEBODY доступен после завершения процесса");
        else logger.log(String("[LCD] Правка отклонена: RECT ") + String(selectedItem));
        return;
      }
      
      configChanged = true;
      editing = false;
    } else {
      SettingsItem& item = settingsItems[selectedItem];
      if (item.isFloat) tempEditFloat = getCurrentValueFloat(selectedItem);
      else tempEditValue = getCurrentValueInt(selectedItem);
      
      editing = true;
    }
    display();
  }
  
  void handleBackButton() {
    if (editing) {
      editing = false;
      display();
    } else {
      if (configChanged) {
        config->saveRectConfig();
        configChanged = false;
      }
    }
  }
  
  EditMode getEditMode() { return editing ? EDIT_VALUE : EDIT_NONE; }
  
private:
  void updateScroll() {
    if (selectedItem < scrollOffset) scrollOffset = selectedItem;
    else if (selectedItem >= scrollOffset + 4) scrollOffset = selectedItem - 3;
    
    if (scrollOffset > itemCount - 4) scrollOffset = itemCount - 4;
    if (scrollOffset < 0) scrollOffset = 0;
  }
};

#endif