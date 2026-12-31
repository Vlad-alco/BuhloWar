#ifndef MENU_DIST_SETUP_H
#define MENU_DIST_SETUP_H

#include <LiquidCrystal_I2C.h>
#include "config.h"
#include "preferences.h"
#include "SDLogger.h"
#include "common.h"

class ConfigManager;

class DistSetupMenu {
private:
  LiquidCrystal_I2C* lcd;
  ConfigManager* config;
  
  int selectedItem = 0;
  int scrollOffset = 0;
  bool editing = false;
  int tempEditValue = 0;
  bool configChanged = false;
  
  struct SettingsItem {
    const char* name;
    int minVal;
    int maxVal;
    int step;
    const char* unit;
  };
  
  // Всего 9 параметров
  // Сессия 10: MIDTERM хранится в десятых долях °C (x10) — диапазон 78.5..98.0,
  // шаг 1 = 0.1°C; вывод с одним знаком через printTenths (см. isTenthsItem)
  SettingsItem settingsItems[9] = {
    {"RAZGON", 30, 80, 1, "C"},       // 0
    {"BAKSTOP", 50, 100, 1, "C"},      // 1
    {"MIDTERM", 785, 980, 1, "C"},    // 2 (x10: 78.5..98.0°C, шаг 0.1°C)
    {"NAGREV", 0, 1, 1, ""},          // 3 (0=TEN, 1=GAS/Индукция)
    {"FULL PWR", 0, 1, 1, ""},        // 4 (Bool)
    {"VALVE USE", 0, 1, 1, ""},       // 5 (Bool)
    {"MIXER EN", 0, 1, 1, ""},        // 6 (Bool)
    {"MIXER ON", SettingRanges::mixerOn.low, SettingRanges::mixerOn.high,
                 SettingRanges::mixerOn.step, "s"},  // 7 (Секунды)
    {"MIXER OFF", SettingRanges::mixerOff.low, SettingRanges::mixerOff.high,
                  SettingRanges::mixerOff.step, "s"}  // 8 (Секунды)
  };
  
  int getCurrentValue(int itemIndex) {
    SystemConfig& cfg = config->getConfig();
    switch(itemIndex) {
      case 0: return cfg.razgonTemp;
      case 1: return cfg.bakStopTemp;
      case 2: return cfg.midterm;      // НОВЫЙ CASE
      case 3: return cfg.heaterType;
      case 4: return cfg.fullPwr ? 1 : 0;
      case 5: return cfg.valveuse ? 1 : 0;
      case 6: return cfg.mixerEnabled ? 1 : 0;
      case 7: return cfg.mixerOnTime;
      case 8: return cfg.mixerOffTime;
      default: return 0;
    }
  }
  
  bool setCurrentValue(int itemIndex, int value) {
    // А16. Меню и веб меняют общие поля по очереди.
    SettingsLock ram(configMutex);
    if (!ram) return false;
    SystemConfig& cfg = config->getConfig();
    // Те же ограничения для клавиш, что и для веба.
    if (cfg.processRunning && value != getCurrentValue(itemIndex)) {
      if (itemIndex == 3 || itemIndex == 5) return false;
    }
    switch(itemIndex) {
      case 0: cfg.razgonTemp = SettingRanges::razgon.bounded(value); break;
      case 1: cfg.bakStopTemp = SettingRanges::bakStop.bounded(value); break;
      // А15. При подтверждении обновляем обе уставки. «Назад» сюда не попадает.
      case 2: config->setMidtermTemperature(cfg, value); break;
      case 3: cfg.heaterType = value; break;
      case 4: cfg.fullPwr = (value == 1); break;
      case 5: cfg.valveuse = (value == 1); break;
      case 6: cfg.mixerEnabled = (value == 1); break;
      case 7: cfg.mixerOnTime = SettingRanges::mixerOn.bounded(value); break;
      case 8: cfg.mixerOffTime = SettingRanges::mixerOff.bounded(value); break;
    }
    return true;
  }
  
public:
  DistSetupMenu(LiquidCrystal_I2C* lcdPtr, ConfigManager* cfg) {
    lcd = lcdPtr;
    config = cfg;
  }
  
  void display() {
    lcd->clear();
    
    for (int i = 0; i < 4; i++) {
      int itemIndex = scrollOffset + i;
      
      if (itemIndex < 9) { // Всего 9 пунктов
        lcd->setCursor(0, i);
        
        if (itemIndex == selectedItem) {
          lcd->print(">");
        } else {
          lcd->print(" ");
        }
        
        lcd->print(settingsItems[itemIndex].name);
        lcd->print(":");
        
        if (editing && itemIndex == selectedItem) {
          // Режим редактирования: [ЗНАЧЕНИЕ]
          lcd->print("[");
          // Для булевых выводим YES/NO внутри скобок
          if (isBoolItem(itemIndex)) {
             lcd->print(tempEditValue == 1 ? "YES" : "NO");
          } else if (isTenthsItem(itemIndex)) {
             printTenths(tempEditValue);   // x10 -> "92.5" (Сессия 10)
          } else {
             lcd->print(tempEditValue);
          }
          lcd->print("]");
        } else {
          // Обычный режим: ЗНАЧЕНИЕ ЕДИНИЦА
          int currentValue = getCurrentValue(itemIndex);
          lcd->print(" ");
          if (isBoolItem(itemIndex)) {
             lcd->print(currentValue == 1 ? "YES" : "NO");
          } else {
             if (isTenthsItem(itemIndex)) printTenths(currentValue);   // x10 (Сессия 10)
             else lcd->print(currentValue);
             lcd->print(" ");
             lcd->print(settingsItems[itemIndex].unit);
          }
        }
      }
    }
  }
  
  // Вспомогательная функция определить булевый ли пункт
  bool isBoolItem(int index) {
    // item 4, 5, 6 - bool
    return (index == 4 || index == 5 || index == 6);
  }

  // Сессия 10: пункт хранится в десятых долях (x10) — вывод с одним знаком
  bool isTenthsItem(int index) {
    return (index == 2);   // MIDTERM
  }

  void printTenths(int v10) {
    // 925 -> "92.5" (значения всегда положительные: минимум 350)
    lcd->print(v10 / 10);
    lcd->print('.');
    lcd->print(v10 % 10);
  }
  
  void handleUpButton() {
    if (editing) {
      tempEditValue += settingsItems[selectedItem].step;
      if (tempEditValue > settingsItems[selectedItem].maxVal) {
        tempEditValue = settingsItems[selectedItem].maxVal;
      }
      // А17. Первое нажатие возвращает старую уставку в допустимые границы.
      if (selectedItem == 0) tempEditValue = SettingRanges::razgon.bounded(tempEditValue);
      if (selectedItem == 1) tempEditValue = SettingRanges::bakStop.bounded(tempEditValue);
      display();
    } else {
      selectedItem--;
      if (selectedItem < 0) selectedItem = 8; // Max index 8
      updateScroll();
      display();
    }
  }
  
  void handleDownButton() {
    if (editing) {
      tempEditValue -= settingsItems[selectedItem].step;
      if (tempEditValue < settingsItems[selectedItem].minVal) {
        tempEditValue = settingsItems[selectedItem].minVal;
      }
      // А17. Первое нажатие возвращает старую уставку в допустимые границы.
      if (selectedItem == 0) tempEditValue = SettingRanges::razgon.bounded(tempEditValue);
      if (selectedItem == 1) tempEditValue = SettingRanges::bakStop.bounded(tempEditValue);
      display();
    } else {
      selectedItem++;
      if (selectedItem > 8) selectedItem = 0; // Max index 8
      updateScroll();
      display();
    }
  }
  
  void handleSetButton() {
    if (editing) {
      if (!setCurrentValue(selectedItem, tempEditValue)) {
        // Сообщаем об отказе уже после освобождения настроек.
        lcd->clear();
        lcd->print("Change blocked");
        logger.log(String("[LCD] Правка отклонена: DIST ") + String(selectedItem));
        return;
      }
      configChanged = true;
      editing = false;
    } else {
      tempEditValue = getCurrentValue(selectedItem);
      // А17. Показываем предложение до SET. BACK оставляет старую пару без изменений.
      if (selectedItem == 2) tempEditValue = SettingRanges::midTemp.bounded(tempEditValue);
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
        config->saveDistConfig(); // Сохраняем при выходе
        configChanged = false;
      }
      // Сигнал родителю, что мы вышли (логика в menu_dist.h обработает)
    }
  }
  
  // Нужно для menu_dist.h чтобы знать режим
  EditMode getEditMode() { return editing ? EDIT_VALUE : EDIT_NONE; }

private:
  void updateScroll() {
    if (selectedItem < scrollOffset) {
      scrollOffset = selectedItem;
    } else if (selectedItem >= scrollOffset + 4) {
      scrollOffset = selectedItem - 3;
    }
    
    // Для 9 пунктов (индекс 8), макс смещение 9-4 = 5
    if (scrollOffset > 5) scrollOffset = 5;
    if (scrollOffset < 0) scrollOffset = 0;
  }
};

#endif
