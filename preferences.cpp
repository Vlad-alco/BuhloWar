#include "preferences.h"
#include "SettingsUpdate.h"
#include <math.h>

// Определение глобальной переменной
ConfigManager configManager;

// --- Таблица зависимости крепости от температуры (новая точная таблица) ---
const int ABV_TABLE_SIZE = 44;
const float abvTemp[ABV_TABLE_SIZE] = {
  78.5, 79.0, 79.5, 80.0, 80.5, 81.0, 81.5, 82.0, 82.5, 83.0, 
  83.5, 84.0, 84.5, 85.0, 85.5, 86.0, 86.5, 87.0, 87.5, 88.0, 
  88.5, 89.0, 89.5, 90.0, 90.5, 91.0, 91.5, 92.0, 92.5, 93.0, 
  93.5, 94.0, 94.5, 95.0, 95.5, 96.0, 96.5, 97.0, 97.5, 98.0, 
  98.5, 99.0, 99.5, 100.0
};
const float abvPot[ABV_TABLE_SIZE]  = {
  93.70, 89.06, 83.78, 77.48, 72.17, 67.27, 61.96, 55.75, 50.07, 45.50,
  42.09, 39.07, 35.81, 33.02, 30.39, 28.02, 25.79, 23.95, 22.17, 20.35,
  18.63, 17.16, 15.89, 14.49, 13.27, 12.11, 11.21, 10.39,  9.70,  9.06,
   8.49,  7.94,  7.34,  6.79,  6.21,  5.64,  5.08,  4.45,  3.88,  3.31,
   2.52,  1.69,  0.84,  0.00
};
const float abvOut[ABV_TABLE_SIZE]  = {
  94.35, 91.81, 89.37, 87.16, 85.83, 84.79, 83.69, 82.36, 81.28, 80.37,
  79.63, 78.87, 77.97, 76.94, 75.68, 74.34, 72.97, 71.68, 70.35, 68.88,
  67.37, 65.98, 64.49, 62.67, 60.97, 59.22, 57.58, 55.95, 54.31, 52.65,
  51.06, 49.21, 46.32, 45.27, 42.96, 40.52, 37.96, 35.07, 31.96, 28.69,
  23.54, 16.47,  8.78,  0.00
};

// Вспомогательная функция интерполяции
float interpolate(float x, float x0, float x1, float y0, float y1) {
  if (x1 == x0) return y0;
  return y0 + (x - x0) * (y1 - y0) / (x1 - x0);
}

// Расчет крепости с учетом атмосферного давления
// temp - измеренная температура, pressure - давление в мм рт.ст. (или hPa * 0.75006)
// Возвращает -1 если температура ниже первой точки таблицы (куб ещё не нагрелся)
float ConfigManager::getABV(float temp, float pressure_mmHg, bool isOutput) {
  // Корректировка температуры кипения на давление
  // Формула: T_correct = T_meas + (760 - P) * 0.037 (примерный коэффициент)
  float tempCorrected = temp + (760.0 - pressure_mmHg) * 0.037;

  // === ВАЖНО: Если температура ниже первой точки таблицы (78.5°C) ===
  // Куб ещё не нагрелся, крепость не определена
  if (tempCorrected < abvTemp[0]) return -1.0f;
  // ================================================================

  if (tempCorrected >= abvTemp[ABV_TABLE_SIZE - 1]) return isOutput ? abvOut[ABV_TABLE_SIZE - 1] : abvPot[ABV_TABLE_SIZE - 1];

  for (int i = 0; i < ABV_TABLE_SIZE - 1; i++) {
    if (tempCorrected >= abvTemp[i] && tempCorrected <= abvTemp[i+1]) {
      if (isOutput) {
        return interpolate(tempCorrected, abvTemp[i], abvTemp[i+1], abvOut[i], abvOut[i+1]);
      } else {
        return interpolate(tempCorrected, abvTemp[i], abvTemp[i+1], abvPot[i], abvPot[i+1]);
      }
    }
  }
  return 0.0;
}

// Вспомогательные методы для работы с EEPROM
// Формат: big-endian [31:24, 23:16, 15:8, 7:0]
void ConfigManager::writeInt(int address, int value) {
  EEPROM.write(address, (value >> 24) & 0xFF);
  EEPROM.write(address + 1, (value >> 16) & 0xFF);
  EEPROM.write(address + 2, (value >> 8) & 0xFF);
  EEPROM.write(address + 3, value & 0xFF);
}

int ConfigManager::readInt(int address, int defaultValue) {
  uint8_t b[4];
  b[0] = EEPROM.read(address);
  b[1] = EEPROM.read(address + 1);
  b[2] = EEPROM.read(address + 2);
  b[3] = EEPROM.read(address + 3);

  if (b[0] == 0xFF && b[1] == 0xFF && b[2] == 0xFF && b[3] == 0xFF) {
    return defaultValue;
  }

  // Миграция со старого формата [15:8, 7:0, 31:24, 23:16]:
  // для положительных значений < 2^24 bytes[2:3] == 0x00
  if (b[2] == 0x00 && b[3] == 0x00) {
    return (b[0] << 8) | b[1];
  }
  // Новый формат big-endian
  return (b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3];
}

void ConfigManager::writeFloat(int address, float value) {
  byte* p = (byte*)(void*)&value;
  for (int i = 0; i < sizeof(value); i++) {
    EEPROM.write(address + i, *p++);
  }
}

float ConfigManager::readFloat(int address, float defaultValue) {
  float value = 0.0;
  byte* p = (byte*)(void*)&value;
  
  bool isEmpty = true;
  for (int i = 0; i < sizeof(value); i++) {
    if (EEPROM.read(address + i) != 0xFF) {
      isEmpty = false;
      break;
    }
  }
  
  if (isEmpty) return defaultValue;
  
  for (int i = 0; i < sizeof(value); i++) {
    *p++ = EEPROM.read(address + i);
  }
  return value;
}

void ConfigManager::writeBool(int address, bool value) {
  EEPROM.write(address, value ? 1 : 0);
}

void ConfigManager::writeString(int address, const char* value, int maxLen) {
  int len = strlen(value);
  if (len > maxLen - 1) len = maxLen - 1;
  EEPROM.write(address, (uint8_t)len);
  for (int i = 0; i < len; i++) {
    EEPROM.write(address + 1 + i, value[i]);
  }
  // Первый байт хранит длину. При полной строке следующий байт уже принадлежит соседнему полю.
  // При чтении readString добавляет завершающий ноль в буфер независимо от записи в EEPROM.
  if (len < maxLen - 1) EEPROM.write(address + 1 + len, 0);
}

void ConfigManager::readString(int address, char* value, int maxLen) {
  uint8_t len = EEPROM.read(address);
  if (len == 0xFF || len >= maxLen) {
    value[0] = 0;
    return;
  }
  for (int i = 0; i < len; i++) {
    value[i] = EEPROM.read(address + 1 + i);
  }
  value[len] = 0;
}

bool ConfigManager::readBool(int address, bool defaultValue) {
  byte val = EEPROM.read(address);
  if (val == 0xFF) return defaultValue;
  return val == 1;
}

void ConfigManager::writeULong(int address, unsigned long value) {
  for (int i = 0; i < 4; i++) {
    EEPROM.write(address + i, (value >> (8 * i)) & 0xFF);
  }
}

unsigned long ConfigManager::readULong(int address, unsigned long defaultValue) {
  if (EEPROM.read(address) == 0xFF && EEPROM.read(address + 1) == 0xFF &&
      EEPROM.read(address + 2) == 0xFF && EEPROM.read(address + 3) == 0xFF) {
    return defaultValue;
  }
  
  unsigned long value = 0;
  for (int i = 0; i < 4; i++) {
    value |= ((unsigned long)EEPROM.read(address + i) << (8 * i));
  }
  return value;
}

// А13/А14. Выводим только названия и числа из проверяемых полей, без реквизитов облака.
void ConfigReview::add(const char* line, const String& explanation) {
  if (count < sizeof(rows) / sizeof(rows[0])) snprintf(rows[count++], sizeof(rows[0]), "%s", line);
  if (details.length()) details += ". ";
  details += explanation;
}

// Только для паузы. Младшее слово 0 бывает и у допустимых 65536, 131072,
// 196608 и 262144 мс. Сначала проверяем текущее расположение байтов.
static int readShporaPause() {
  const int a = ADDR_ENG_SHPORA_STAB_MS;
  const unsigned high = (EEPROM.read(a) << 8) | EEPROM.read(a + 1);
  const unsigned low = (EEPROM.read(a + 2) << 8) | EEPROM.read(a + 3);
  const auto& range = SettingRanges::shporaPause;
  if (high == 0xffff && low == 0xffff) return range.initial;
  const uint32_t ms = (high << 16) | low;
  if (ms >= (unsigned)range.low && ms <= (unsigned)range.high) return (int)ms;
  // Прежний признак старой записи — нулевое второе слово.
  if (low == 0 && high >= (unsigned)range.low) return (int)high;
  return 0;  // Ошибка, которую нужно исправить при включении.
}

// Повторно открываем записанный блок через отдельный объект. EEPROM.read()
// на исходном объекте прочитал бы только его собственный буфер.
static bool verifySettings() {
  EEPROMClass persisted;
  if (!persisted.begin(EEPROM_SIZE)) return false;
  for (int i = 0; i < EEPROM_SIZE; ++i) {
    if (persisted.read(i) != EEPROM.read(i)) return false;
  }
  return true;
}

// В старом формате интервалы свыше 60 были в миллисекундах.
// Это же правило нужно для рабочего значения, если запись не удалась.
static int legacyValveSeconds(int value) {
  if (value > 60) value /= 1000;
  return value < 1 ? 1 : value;
}

// А17. Возвращаем true, только если изменили буфер памяти при загрузке.
bool ConfigManager::reviewMidterm() {
  const int t = readInt(ADDR_MIDTERM, SettingRanges::midTemp.initial);
  const int a = readInt(ADDR_MIDTERM_ABV, SettingRanges::midAbv.initial);
  char line[32];
  // При сомнительной температуре оператор исправляет её через DIST и подтверждает SET.
  if (t != SettingRanges::midTemp.bounded(t)) {
    snprintf(line, sizeof(line), "MIDTERM %.1f C", t / 10.0);
    review.add(line, String("Смена тары ") + String(t / 10.0, 1) + " °C вне 78,5–98,0 °C");
    review.add("DIST: SET 78.5-98.0C", "Исправьте MIDTERM в DIST и подтвердите SET");
    return false;
  }
  if (a == SettingRanges::midAbv.bounded(a)) return false;
  // А14. Подозрительные единицы могли сохраниться при переходе с версии 2.
  if ((a > 0 && a <= 100) || a < 0 || a > 1000) {
    if (review.midtermOnly) {
      snprintf(line, sizeof(line), "ABV %.1f %%", a / 10.0);
      review.add(line, "Проверьте единицы крепости смены тары");
    }
    return false;
  }
  // Ноль означал незаданную крепость. Температуру и остальные поля не трогаем.
  writeInt(ADDR_MIDTERM_ABV, (int)round(getOutputABVForTemp(t * 0.1f, 760.0f) * 10.0f));
  return true;
}

// Один переход при загрузке, до запуска сетевой задачи. Все изменения и версия
// попадают в одну запись. Обычный loadConfig() больше ничего не сохраняет.
// Версия формата не означает, что оператор уже проверил новую плату.
static constexpr byte INITIAL_PENDING = 0xA5;
static constexpr byte INITIAL_DONE = 0x5A;

void ConfigManager::migrateSettings() {
  const byte version = EEPROM.read(ADDR_CONFIG_VERSION);
  const bool legacy = version == 0xFF || version == 0;
  if (!legacy && version > 3) {
    initialPending.store(false); // Чужой формат не является пустой памятью.
    return;
  }

  byte before[EEPROM_SIZE];
  bool empty = true;
  for (int i = 0; i < EEPROM_SIZE; ++i) {
    before[i] = EEPROM.read(i);
    if (before[i] != 0xFF) empty = false;
  }
  // А18. Смотрим все 512 исходных байтов до первой правки, включая адреса.
  initialPending.store(empty || ((version == 3 || version == 0xFF) && before[ADDR_INITIAL_REVIEW] == INITIAL_PENDING));
  if (empty) EEPROM.write(ADDR_INITIAL_REVIEW, INITIAL_PENDING);

  // А33.4. До первого переноса обмен зависел только от наличия адреса и ключа.
  // После переноса сохраняем выбор оператора даже при заполненных реквизитах.
  constexpr byte cloudMigrated = 0xC3;
  const bool migrateCloud = before[ADDR_CLOUD_MIGRATED] != cloudMigrated;
  if (migrateCloud) {
    char url[sizeof(currentConfig.cloudUrl)], key[sizeof(currentConfig.cloudApiKey)];
    readString(ADDR_CLOUD_URL, url, sizeof(url));
    readString(ADDR_CLOUD_API_KEY, key, sizeof(key));
    writeBool(ADDR_CLOUD_ENABLED, !empty && url[0] && key[0]);
    // Флаг и отметка попадут в одну общую запись с проверкой и откатом.
    EEPROM.write(ADDR_CLOUD_MIGRATED, cloudMigrated);
  }

  // А17. Исправление старой пары включаем в ту же запись, что MIDTERM и перенос формата.
  const float savedH = readFloat(ADDR_HISTERESIS, 0.24f);
  const float savedD = readFloat(ADDR_DELTA, 0.06f);
  float h = savedH, d = savedD;
  SettingRanges::boundRectPair(h, d);
  const bool rectChanged = h != savedH || d != savedD;
  if (h != savedH) writeFloat(ADDR_HISTERESIS, h);
  if (d != savedD) writeFloat(ADDR_DELTA, d);

  // Исправляем только неверные поля в общей записи при включении.
  const float corr = readFloat(ADDR_ENG_SHPORA_CORR, SettingRanges::shporaDefault);
  const int pauseMs = readShporaPause();
  const bool badCorr = corr != SettingRanges::safeShpora(corr);
  const bool badPause = pauseMs != SettingRanges::safePause(pauseMs);
  if (badCorr) writeFloat(ADDR_ENG_SHPORA_CORR, SettingRanges::shporaDefault);
  if (badPause) writeInt(ADDR_ENG_SHPORA_STAB_MS, SettingRanges::shporaPause.initial);

  // В формате 3 не трогаем старые ячейки слива. Без изменений запись не нужна.
  if (version == 3) {
    review.midtermOnly = true;
    if (!reviewMidterm() && !rectChanged && !badCorr && !badPause && !migrateCloud) return;
  } else {
    const int oldFlush = readInt(ADDR_ENG_CALIB_FLUSH_SEC, -1);
    // Старое число могло означать и секунды, и производительность клапана.
    // Даже попадание в диапазон 5–60 не позволяет надёжно выбрать единицы.
    writeInt(ADDR_ENG_CALIB_FLUSH_SEC, 15);
    char line[32];
    if (!empty) {
      if (oldFlush == -1) review.add("Flush: 15 s", "Слив не задан, установлен 15 с");
      else {
        snprintf(line, sizeof(line), "Old:%d", oldFlush);
        review.add(line, String("Старое значение ") + String(oldFlush) +
                   " имело два возможных назначения, слив установлен 15 с");
      }
    }

    const int times[] = {ADDR_HEAD_OPEN_SEC, ADDR_HEAD_CLOSE_SEC, ADDR_BODY_OPEN_SEC, ADDR_BODY_CLOSE_SEC};
    const int defaults[] = {1, 10, 2, 10};
    const char* labels[] = {"HEAD OPN", "HEAD CLS", "BODY OPN", "BODY CLS"};
    for (int i = 0; i < 4; ++i) {
      int value = readInt(times[i], defaults[i]);
      if (legacy) {
        // Сохраняем прежний способ перевода старых миллисекунд в целые секунды.
        writeInt(times[i], legacyValveSeconds(value));
      } else if (value < 1 || value > 60) {
        // В версиях 1 и 2 уже могли сохраниться секунды. Не угадываем единицы.
        snprintf(line, sizeof(line), "%s %d s", labels[i], value);
        review.add(line, String(labels[i]) + " " + String(value) + " с вне 1–60 с, проверьте единицы");
      }
    }

    const int thresholds[] = {ADDR_MIDTERM, ADDR_MIDTERM_ABV};
    for (int i = 0; i < 2; ++i) {
      // Для пустого поля версии 2 используем те же десятые доли, что при загрузке.
      // Отсутствие значения не означает, что оператор записал подозрительное число.
      const int fallback = version == 2 ? (i ? 560 : 920) : (empty ? (i ? 56 : 92) : (i ? 0 : 35));
      const int value = readInt(thresholds[i], fallback);
      if (version != 2 && value >= 0 && value <= 100) {
        // До версии 2 хранились целые градусы и проценты. Уже крупные числа не умножаем.
        writeInt(thresholds[i], value * 10);
      } else if ((version == 2 && value > 0 && value <= 100) || value < 0 || value > 1000) {
        // Например, 92 могло означать прежние 92 градуса или текущие 9,2.
        snprintf(line, sizeof(line), "%s %.1f %s", i ? "ABV" : "TEMP", value / 10.0, i ? "%" : "C");
        review.add(line, String(i ? "Крепость " : "Температура ") + String(value / 10.0, 1) +
                   (i ? " %" : " °C") + ", проверьте единицы смены тары");
      }
    }

    // А14 уже определил единицы. Исправление входит в ту же запись, что версия.
    reviewMidterm();
    EEPROM.write(ADDR_CONFIG_VERSION, 3);
  }
  const bool saved = EEPROM.commit();
  if (!saved || !verifySettings()) {
    // При ошибке оставляем исходный буфер, без ложной отметки об успешном переходе.
    for (int i = 0; i < EEPROM_SIZE; ++i) EEPROM.write(i, before[i]);
    // После ошибки первой миграции даже последующая запись адреса не снимает запрет.
    if (empty) EEPROM.write(ADDR_INITIAL_REVIEW, INITIAL_PENDING);
    review = ConfigReview{};
    review.failed = true;
    review.add(saved ? "Readback failed" : "Write failed",
               saved ? "Ошибка сверки настроек после записи" : "Ошибка записи настроек");
  }
}

// Основные методы
void ConfigManager::begin() {
  initialPending.store(true); // До чтения памяти запуск недоступен.
  review = ConfigReview{};
  if (!EEPROM.begin(EEPROM_SIZE)) {
    review.failed = true;
    review.add("EEPROM open failed", "Ошибка открытия памяти настроек");
    return;
  }
  // При загрузке сеть ещё не запущена. Используем общий порядок доступа и здесь.
  {
    SettingsLock storage(eepromMutex);
    if (!storage || !configMutex) {
      review.failed = true;
      review.add("Config lock failed", "Нет защиты настроек при загрузке");
      return;
    }
    migrateSettings();
  }
  loadConfig();
  Serial.println("ConfigManager initialized with EEPROM");
}

void ConfigManager::loadConfig(bool restoreProcess) {
  SettingsLock storage(eepromMutex);
  if (!storage) return;
  SettingsLock ram(configMutex);
  if (!ram) return;
  // Основные настройки
  currentConfig.heaterType = readInt(ADDR_HEATER_TYPE, 0);
  currentConfig.power = readInt(ADDR_POWER, SettingRanges::power.initial);
  currentConfig.asVolume = readInt(ADDR_AS_VOLUME, SettingRanges::asVolume.initial);
  currentConfig.tsaLimit = readInt(ADDR_TSA_LIMIT, 40);
  currentConfig.histeresis = readFloat(ADDR_HISTERESIS, 0.24);
  currentConfig.correlation = readFloat(ADDR_CORRELATION, 1.13);
  currentConfig.delta = readFloat(ADDR_DELTA, 0.06);
  // При отказе записи в памяти остаётся исходная пара, в работе соблюдаем зазор.
  SettingRanges::boundRectPair(currentConfig.histeresis, currentConfig.delta);
  
  // Настройки дистилляции/ректификации
  currentConfig.razgonTemp = readInt(ADDR_RAZGON_TEMP, 30);
  currentConfig.cycleLim = readInt(ADDR_CYCLE_LIM, SettingRanges::cycle.initial);
  currentConfig.useHeadValve = readBool(ADDR_USE_HEAD_VALVE, true);
  currentConfig.headsTypeKSS = readBool(ADDR_HEADS_TYPE_KSS, false);
  currentConfig.bodyValveNC = readBool(ADDR_BODY_VALVE_NC, false);
  currentConfig.bakStopTemp = readInt(ADDR_BAK_STOP_TEMP, 40);
  currentConfig.fullPwr = readBool(ADDR_FULL_PWR, true);
  
  // Настройки миксера
  currentConfig.mixerOnTime = readInt(ADDR_MIXER_ON_TIME, SettingRanges::mixerOn.initial);
  currentConfig.mixerOffTime = readInt(ADDR_MIXER_OFF_TIME, SettingRanges::mixerOff.initial);
  currentConfig.mixerEnabled = readBool(ADDR_MIXER_ENABLED, true);
  
  // Настройки клапанов (этап 3, план A: единицы — СЕКУНДЫ)
  currentConfig.headOpenSec = readInt(ADDR_HEAD_OPEN_SEC, 1);
  currentConfig.headCloseSec = readInt(ADDR_HEAD_CLOSE_SEC, 10);
  currentConfig.bodyOpenSec = readInt(ADDR_BODY_OPEN_SEC, 2);
  currentConfig.bodyCloseSec = readInt(ADDR_BODY_CLOSE_SEC, 10);
  
  // Безопасность
  currentConfig.emergencyTime = readInt(ADDR_EMERGENCY_TIME, SettingRanges::vreac.initial);
  currentConfig.nasebTime = readInt(ADDR_NASEB_TIME, SettingRanges::stabilization.initial);
  currentConfig.reklapTime = readInt(ADDR_REKLAP_TIME, SettingRanges::stabilization.initial);
  currentConfig.boxMaxTemp = readInt(ADDR_BOX_MAX_TEMP, 60);
  
  // Состояние процесса восстанавливаем только при загрузке платы.
  if (restoreProcess) {
    currentConfig.activeProcess = (ProcessType)readInt(ADDR_ACTIVE_PROCESS, PROCESS_NONE);
    currentConfig.processRunning = readBool(ADDR_PROCESS_RUNNING, false);
    currentConfig.processStartTime = readULong(ADDR_PROCESS_START_TIME, 0);
  }

  // Служебные переменные
  currentConfig.syncInProgress = readBool(ADDR_SYNC_IN_PROGRESS, false);

  // --- НОВЫЕ ПЕРЕМЕННЫЕ ---
  // А14. Для новой памяти оба значения уже в десятых долях.
  // Ограничиваем и старую запись при чтении, не записывая память при запуске.
  currentConfig.chekwifi = SettingRanges::wifiCheck.bounded(readInt(ADDR_CHEKWIFI, SettingRanges::wifiCheck.initial));
  savedWifiMinutes.store(currentConfig.chekwifi, std::memory_order_relaxed);
  currentConfig.valveuse = readBool(ADDR_VALVE_USE, true);
  currentConfig.midterm = readInt(ADDR_MIDTERM, SettingRanges::midTemp.initial);
  currentConfig.midterm_abv = readInt(ADDR_MIDTERM_ABV, SettingRanges::midAbv.initial);
  currentConfig.calibration = readBool(ADDR_CALIBRATION, true);
  // Сессия 14: явный объём голов (мл). Адрес новый — на старой/чистой EEPROM
  // readInt вернёт дефолт 0 (защита от 0xFF уже внутри readInt). Миграция версии
  // конфига не нужна: поле добавляется, существующие данные не переинтерпретируются.
  currentConfig.headsManualMl = readInt(ADDR_HEADS_MANUAL_ML, 0);

  currentConfig.valve_head_capacity = readInt(ADDR_VALVE_HEAD_CAP, 100);
  currentConfig.valve_body_capacity = readInt(ADDR_VALVE_BODY_CAP, 100);
  currentConfig.valve0_body_capacity = readInt(ADDR_VALVE0_BODY_CAP, 100);
  
  // === НОВЫЕ ПАРАМЕТРЫ КАЛИБРОВКИ КЛАПАНОВ ===
  currentConfig.minOpenTime = readInt(ADDR_MIN_OPEN_TIME, SettingRanges::minOpen.initial);
  currentConfig.speedHeadCorr = readInt(ADDR_SPEED_HEAD_CORR, SettingRanges::speedCorr.initial);
  currentConfig.speedBodyCorr = readInt(ADDR_SPEED_BODY_CORR, SettingRanges::speedCorr.initial);
  // ==========================================
  
  // === ОБЛАЧНЫЕ НАСТРОЙКИ ===
  currentConfig.cloudEnabled = readBool(ADDR_CLOUD_ENABLED, false);
  readString(ADDR_CLOUD_URL, currentConfig.cloudUrl, sizeof(currentConfig.cloudUrl));
  readString(ADDR_CLOUD_API_KEY, currentConfig.cloudApiKey, sizeof(currentConfig.cloudApiKey));
  // =========================

  // === ИНЖЕНЕРНОЕ МЕНЮ ===
  currentConfig.speedGolovyBase = readInt(ADDR_ENG_SPEED_GOL_base, 50);
  currentConfig.speedTeloBase = readInt(ADDR_ENG_SPEED_TELO_base, 500);
  currentConfig.distHeadsSpeed = readInt(ADDR_ENG_DIST_HEADS_SPEED, 50);
  currentConfig.shporaCorr = SettingRanges::safeShpora(readFloat(ADDR_ENG_SHPORA_CORR, SettingRanges::shporaDefault));
  currentConfig.shporaStabMs = SettingRanges::safePause(readShporaPause());
  currentConfig.minBodySpeed = readInt(ADDR_ENG_MIN_BODY_SPEED, 300);
  currentConfig.headsShareStd = readFloat(ADDR_ENG_HEADS_SHARE_STD, 0.10f);
  currentConfig.headsShareKssSpit = readFloat(ADDR_ENG_HEADS_SHARE_KSS_SPIT, 0.02f);
  currentConfig.headsShareKssStd = readFloat(ADDR_ENG_HEADS_SHARE_KSS_STD, 0.03f);
  currentConfig.headsShareKssAkatelo = readFloat(ADDR_ENG_HEADS_SHARE_KSS_AKATELO, 0.15f);
  currentConfig.pressureCoeff = readFloat(ADDR_ENG_PRESSURE_COEFF, 0.028f);
  currentConfig.coolingDurationSec = readInt(ADDR_ENG_COOLING_SEC, 300);
  currentConfig.bakstopDelaySec = readInt(ADDR_ENG_BAKSTOP_DELAY, 5);
  currentConfig.calibDrySec = readInt(ADDR_ENG_CALIB_DRY_SEC, 10);
  currentConfig.calibCapacitySec = readInt(ADDR_ENG_CALIB_CAP_SEC, 60);
  // А13. После перехода 482–485 используются только для слива,
  // в старом формате это поле не должно задавать длительность.
  currentConfig.calibFlushSec = readInt(ADDR_ENG_CALIB_FLUSH_SEC, 15);
  // При неудачной записи в буфере остаётся исходный формат. Не подставляем
  // старую производительность вместо секунд и не теряем перевод единиц в ОЗУ.
  if (review.failed && EEPROM.read(ADDR_CONFIG_VERSION) != 3) {
    currentConfig.calibFlushSec = 15;
    const byte version = EEPROM.read(ADDR_CONFIG_VERSION);
    if (version == 0xFF || version == 0) {
      currentConfig.headOpenSec = legacyValveSeconds(currentConfig.headOpenSec);
      currentConfig.headCloseSec = legacyValveSeconds(currentConfig.headCloseSec);
      currentConfig.bodyOpenSec = legacyValveSeconds(currentConfig.bodyOpenSec);
      currentConfig.bodyCloseSec = legacyValveSeconds(currentConfig.bodyCloseSec);
    }
    if (version == 0xFF || version < 2) {
      for (int* value : {&currentConfig.midterm, &currentConfig.midterm_abv}) {
        if (*value >= 0 && *value <= 100) *value *= 10;
      }
    }
  }
  // Сессия 16: задержка захвата опорной T царги в ТЕЛО (мин). На старой плате
  // в ячейке 491 чистый 0xFF — readInt вернёт дефолт 5, данные не искажаются.
  currentConfig.teloRefDelayMin = readInt(ADDR_ENG_TELO_REF_DELAY, 5);
  // =========================

  loadSensorAddress(ADDR_TSA_ADDRESS, currentConfig.tsaAddress);
  loadSensorAddress(ADDR_AQUA_ADDRESS, currentConfig.aquaAddress);
  loadSensorAddress(ADDR_TSAR_ADDRESS, currentConfig.tsarAddress);
  loadSensorAddress(ADDR_TANK_ADDRESS, currentConfig.tankAddress);
  
  Serial.println("Config loaded from EEPROM");
}

// Метка успешной записи не должна изменяться во время копирования настроек.
// А33. Не задерживаем цикл управления, если меню или сеть сейчас меняют настройки.
bool ConfigManager::readCloud(uint32_t& version, String& url, String& key) {
  SettingsLock ram(configMutex, 0);
  if (!ram) return false;
  version = cloudVersion();
  const bool ready = currentConfig.cloudEnabled && currentConfig.cloudUrl[0] && currentConfig.cloudApiKey[0];
  url = ready ? currentConfig.cloudUrl : "";
  key = ready ? currentConfig.cloudApiKey : "";
  return !ready || (url.length()==strlen(currentConfig.cloudUrl) && key.length()==strlen(currentConfig.cloudApiKey));
}

void ConfigManager::markSettingsSaved(const SettingsUpdate* cloud) {
  SettingsLock ram(configMutex);
  if (!ram) return;
  // Публикуем разрешение и реквизиты вместе под защитой текущих настроек.
  if (cloud) {
    // Повтор тех же значений не прерывает обмен и не теряет ожидающие команды.
    const bool changed = (cloud->cloudEnabled && *cloud->cloudEnabled != currentConfig.cloudEnabled) ||
        (cloud->cloudUrl && strcmp(cloud->cloudUrl->c_str(), currentConfig.cloudUrl)) ||
        (cloud->cloudApiKey && strcmp(cloud->cloudApiKey->c_str(), currentConfig.cloudApiKey));
    cloud->applyCloud(currentConfig);
    if (changed) cloudRevision.store(cloudVersion()==UINT32_MAX ? 1 : cloudVersion()+1);
  }
  currentConfig.localChangeTimestamp = millis();
  currentConfig.configChangedLocally = true;
}

void ConfigManager::saveConfig() {
  SettingsLock storage(eepromMutex);
  if (!storage) return;
  SystemConfig snapshot;
  if (!getConfigCopy(snapshot)) return;
  writeFullConfig(snapshot, true);
}

// А16. Одна запись охватывает все настройки DIST и RECT, кроме состояния процесса.
bool ConfigManager::writeFullConfig(SystemConfig& snapshot, bool saveAddresses, bool saveWifi,
                                    const SettingsUpdate* cloud) {
  // Основные настройки
  writeInt(ADDR_HEATER_TYPE, snapshot.heaterType);
  writeInt(ADDR_POWER, snapshot.power);
  writeInt(ADDR_AS_VOLUME, snapshot.asVolume);
  // Сессия 14: явный объём голов (мл), 0 = авто
  writeInt(ADDR_HEADS_MANUAL_ML, snapshot.headsManualMl);
  writeInt(ADDR_TSA_LIMIT, snapshot.tsaLimit);
  writeFloat(ADDR_HISTERESIS, snapshot.histeresis);
  writeFloat(ADDR_CORRELATION, snapshot.correlation);
  writeFloat(ADDR_DELTA, snapshot.delta);
  
  // Настройки дистилляции/ректификации
  writeInt(ADDR_RAZGON_TEMP, snapshot.razgonTemp);
  writeInt(ADDR_CYCLE_LIM, snapshot.cycleLim);
  writeBool(ADDR_USE_HEAD_VALVE, snapshot.useHeadValve);
  writeBool(ADDR_HEADS_TYPE_KSS, snapshot.headsTypeKSS);
  writeBool(ADDR_BODY_VALVE_NC, snapshot.bodyValveNC);
  writeInt(ADDR_BAK_STOP_TEMP, snapshot.bakStopTemp);
  writeBool(ADDR_FULL_PWR, snapshot.fullPwr);
  
  // Настройки миксера
  writeInt(ADDR_MIXER_ON_TIME, snapshot.mixerOnTime);
  writeInt(ADDR_MIXER_OFF_TIME, snapshot.mixerOffTime);
  writeBool(ADDR_MIXER_ENABLED, snapshot.mixerEnabled);
  
  // Сохраняем совместимость старых настроек при полной записи (А14).
  writeInt(ADDR_HEAD_OPEN_SEC, snapshot.headOpenSec);
  writeInt(ADDR_HEAD_CLOSE_SEC, snapshot.headCloseSec);
  writeInt(ADDR_BODY_OPEN_SEC, snapshot.bodyOpenSec);
  writeInt(ADDR_BODY_CLOSE_SEC, snapshot.bodyCloseSec);
  
  // Безопасность
  writeInt(ADDR_EMERGENCY_TIME, snapshot.emergencyTime);
  writeInt(ADDR_NASEB_TIME, snapshot.nasebTime);
  writeInt(ADDR_REKLAP_TIME, snapshot.reklapTime);
  writeInt(ADDR_BOX_MAX_TEMP, snapshot.boxMaxTemp);
  
  // А16: эти три поля сохраняют только startProcess и stopProcess.
  
  // Служебные переменные
  writeBool(ADDR_SYNC_IN_PROGRESS, snapshot.syncInProgress);

  // --- НОВЫЕ ПЕРЕМЕННЫЕ ---
  // Глобальный WIFI CHK не входит в профиль даже во время правки в меню.
  byte previousWifi[4];
  if (saveWifi) {
    for (int i = 0; i < 4; ++i) previousWifi[i] = EEPROM.read(ADDR_CHEKWIFI + i);
    writeInt(ADDR_CHEKWIFI, snapshot.chekwifi);
  }
  writeBool(ADDR_VALVE_USE, snapshot.valveuse);
  writeInt(ADDR_MIDTERM, snapshot.midterm);          // x10 (Сессия 10)
  writeInt(ADDR_MIDTERM_ABV, snapshot.midterm_abv);  // x10 (Сессия 10)
  writeBool(ADDR_CALIBRATION, snapshot.calibration);
  
  writeInt(ADDR_VALVE_HEAD_CAP, snapshot.valve_head_capacity);
  writeInt(ADDR_VALVE_BODY_CAP, snapshot.valve_body_capacity);
  writeInt(ADDR_VALVE0_BODY_CAP, snapshot.valve0_body_capacity);
  
  // === НОВЫЕ ПАРАМЕТРЫ КАЛИБРОВКИ КЛАПАНОВ ===
  writeInt(ADDR_MIN_OPEN_TIME, snapshot.minOpenTime);
  writeInt(ADDR_SPEED_HEAD_CORR, snapshot.speedHeadCorr);
  writeInt(ADDR_SPEED_BODY_CORR, snapshot.speedBodyCorr);
  // ==========================================
  
  // === ОБЛАЧНЫЕ НАСТРОЙКИ ===
  // А33.4. Сохраняем исходные байты, включая длины строк и промежуток 229.
  byte previousCloud[ADDR_CLOUD_API_KEY + sizeof(snapshot.cloudApiKey) - ADDR_CLOUD_ENABLED];
  if (cloud) {
    for (size_t i=0; i<sizeof(previousCloud); ++i)
      previousCloud[i] = EEPROM.read(ADDR_CLOUD_ENABLED + i);
  }
  writeBool(ADDR_CLOUD_ENABLED, snapshot.cloudEnabled);
  writeString(ADDR_CLOUD_URL, snapshot.cloudUrl, sizeof(snapshot.cloudUrl));
  writeString(ADDR_CLOUD_API_KEY, snapshot.cloudApiKey, sizeof(snapshot.cloudApiKey));
  // =========================

  // === ИНЖЕНЕРНОЕ МЕНЮ ===
  writeInt(ADDR_ENG_SPEED_GOL_base, snapshot.speedGolovyBase);
  writeInt(ADDR_ENG_SPEED_TELO_base, snapshot.speedTeloBase);
  writeInt(ADDR_ENG_DIST_HEADS_SPEED, snapshot.distHeadsSpeed);
  writeFloat(ADDR_ENG_SHPORA_CORR, snapshot.shporaCorr);
  writeInt(ADDR_ENG_SHPORA_STAB_MS, snapshot.shporaStabMs);
  writeInt(ADDR_ENG_MIN_BODY_SPEED, snapshot.minBodySpeed);
  writeFloat(ADDR_ENG_HEADS_SHARE_STD, snapshot.headsShareStd);
  writeFloat(ADDR_ENG_HEADS_SHARE_KSS_SPIT, snapshot.headsShareKssSpit);
  writeFloat(ADDR_ENG_HEADS_SHARE_KSS_STD, snapshot.headsShareKssStd);
  writeFloat(ADDR_ENG_HEADS_SHARE_KSS_AKATELO, snapshot.headsShareKssAkatelo);
  writeFloat(ADDR_ENG_PRESSURE_COEFF, snapshot.pressureCoeff);
  writeInt(ADDR_ENG_COOLING_SEC, snapshot.coolingDurationSec);
  writeInt(ADDR_ENG_BAKSTOP_DELAY, snapshot.bakstopDelaySec);
  writeInt(ADDR_ENG_CALIB_DRY_SEC, snapshot.calibDrySec);
  writeInt(ADDR_ENG_CALIB_CAP_SEC, snapshot.calibCapacitySec);
  writeInt(ADDR_ENG_CALIB_FLUSH_SEC, snapshot.calibFlushSec); // Этап 2.2: слив линии
  writeInt(ADDR_ENG_TELO_REF_DELAY, snapshot.teloRefDelayMin); // Сессия 16
  // =========================

  // Веб и профили не управляют привязкой датчиков. Не пишем их адреса из сети.
  if (saveAddresses) {
    saveSensorAddress(ADDR_TSA_ADDRESS, snapshot.tsaAddress);
    saveSensorAddress(ADDR_AQUA_ADDRESS, snapshot.aquaAddress);
    saveSensorAddress(ADDR_TSAR_ADDRESS, snapshot.tsarAddress);
    saveSensorAddress(ADDR_TANK_ADDRESS, snapshot.tankAddress);
  }
  if (!EEPROM.commit()) {
    // Следующая запись других настроек не должна закрепить отклонённую правку.
    if (cloud) {
      for (size_t i=0; i<sizeof(previousCloud); ++i)
        EEPROM.write(ADDR_CLOUD_ENABLED + i, previousCloud[i]);
    }
    // Не оставляем неудачную правку WIFI CHK в буфере для следующей записи профиля.
    if (saveWifi) for (int i = 0; i < 4; ++i) EEPROM.write(ADDR_CHEKWIFI + i, previousWifi[i]);
    return false;
  }
  // Публикуем интервал только после успешной записи, не сбрасывая время последней проверки.
  if (saveWifi) savedWifiMinutes.store(SettingRanges::wifiCheck.bounded(snapshot.chekwifi), std::memory_order_relaxed);
  markSettingsSaved(cloud);
  Serial.println("Full config saved to EEPROM");
  return true;
}

// А15. Уставка относится к 760 мм рт. ст. Фактическое давление учитывает движок.
// Повторное подтверждение прежнего числа не должно менять введённую вручную крепость.
void ConfigManager::setMidtermTemperature(SystemConfig& cfg, int tenths) {
  // Ограничиваем подтверждённый ввод, сохраняя точную крепость неизменённой пары.
  tenths = SettingRanges::midTemp.bounded(tenths);
  if (tenths == cfg.midterm) return;
  cfg.midterm = tenths;
  cfg.midterm_abv = (int)round(getOutputABVForTemp(tenths * 0.1f, 760.0f) * 10.0f);
}

void ConfigManager::saveDistConfig() {
  SettingsLock storage(eepromMutex);
  if (!storage) return;
  SystemConfig snapshot;
  if (!getConfigCopy(snapshot)) return;
  writeInt(ADDR_RAZGON_TEMP, snapshot.razgonTemp);
  writeInt(ADDR_BAK_STOP_TEMP, snapshot.bakStopTemp);
  // А15. Сохраняем подтверждённый выбор DIST вместе с остальными полями этого меню.
  writeBool(ADDR_FULL_PWR, snapshot.fullPwr);
  writeInt(ADDR_HEATER_TYPE, snapshot.heaterType);
  writeBool(ADDR_MIXER_ENABLED, snapshot.mixerEnabled);
  writeInt(ADDR_MIXER_ON_TIME, snapshot.mixerOnTime);
  writeInt(ADDR_MIXER_OFF_TIME, snapshot.mixerOffTime);
  
  // Сохраняем новые настройки DIST
  writeBool(ADDR_VALVE_USE, snapshot.valveuse);
  writeInt(ADDR_MIDTERM, snapshot.midterm);          // x10 (Сессия 10)
  writeInt(ADDR_MIDTERM_ABV, snapshot.midterm_abv);  // x10 (Сессия 10)
  if (!EEPROM.commit()) return;
  markSettingsSaved();
  Serial.println("Dist config saved to EEPROM");
}

void ConfigManager::saveRectConfig() {
  SettingsLock storage(eepromMutex);
  if (!storage) return;
  SystemConfig snapshot;
  if (!getConfigCopy(snapshot)) return;
  writeInt(ADDR_TSA_LIMIT, snapshot.tsaLimit);
  writeInt(ADDR_RAZGON_TEMP, snapshot.razgonTemp);
  writeInt(ADDR_CYCLE_LIM, snapshot.cycleLim);
  writeFloat(ADDR_HISTERESIS, snapshot.histeresis);
  writeFloat(ADDR_DELTA, snapshot.delta);
  writeInt(ADDR_HEATER_TYPE, snapshot.heaterType);
  writeBool(ADDR_USE_HEAD_VALVE, snapshot.useHeadValve);
  writeBool(ADDR_BODY_VALVE_NC, snapshot.bodyValveNC);
  writeBool(ADDR_SYNC_IN_PROGRESS, snapshot.syncInProgress);
  writeBool(ADDR_HEADS_TYPE_KSS, snapshot.headsTypeKSS);
  
  // Сохраняем новые настройки RECT
  writeBool(ADDR_CALIBRATION, snapshot.calibration);
  writeInt(ADDR_VALVE_HEAD_CAP, snapshot.valve_head_capacity);
  writeInt(ADDR_VALVE_BODY_CAP, snapshot.valve_body_capacity);
  writeInt(ADDR_VALVE0_BODY_CAP, snapshot.valve0_body_capacity);
  // Сохраняем интервалы старой EEPROM в секундах для повторного чтения (А14).
  writeInt(ADDR_HEAD_OPEN_SEC, snapshot.headOpenSec);
  writeInt(ADDR_HEAD_CLOSE_SEC, snapshot.headCloseSec);
  writeInt(ADDR_BODY_OPEN_SEC, snapshot.bodyOpenSec);
  writeInt(ADDR_BODY_CLOSE_SEC, snapshot.bodyCloseSec);
  
  if (!EEPROM.commit()) return;
  markSettingsSaved();
  Serial.println("Rect config saved to EEPROM");
}

SystemConfig& ConfigManager::getConfig() {
  return currentConfig;
}

// === Этап 4 (C2): потокобезопасная копия конфига ===
// Как это работает (для новичка): Web-сервер работает в задаче на ядре 0,
// а процесс — на ядре 1. Если ядро 0 читает конфиг прямо из общей памяти,
// оно может поймать «недописанное» значение. Здесь мы под мьютексом
// делаем ПОЛНУЮ копию конфига в буфер вызывающего — дальше ядро 0
// работает со своей личной копией, и никакая запись не помешает чтению.
// SystemConfig не содержит String — копия это быстрое побайтовое копирование.
bool ConfigManager::getConfigCopy(SystemConfig& out) {
  // При занятости не читаем частично обновлённые данные.
  if (!configMutex || !xSemaphoreTake(configMutex, pdMS_TO_TICKS(50))) return false;
  out = currentConfig;
  xSemaphoreGive(configMutex);
  return true;
}

// Разбор запроса завершён до входа. Применяем только его поля к последним данным.
// Во время записи на носитель configMutex свободен для движка и меню.
bool ConfigManager::saveChanges(const SettingsUpdate& changes, String* reason) {
  if (changes.error.length()) {
    if (reason) *reason = changes.error;
    return false;
  }
  SettingsLock storage(eepromMutex, pdMS_TO_TICKS(50));
  if (!storage) return false;
  SystemConfig snapshot;
  {
    SettingsLock ram(configMutex, pdMS_TO_TICKS(50));
    if (!ram) return false;
    // Пуск и запись не могут вклиниться между этой проверкой и применением.
    const String blocked = changes.blocked(currentConfig);
    if (blocked.length()) {
      if (reason) *reason = blocked;
      return false;
    }
    changes.apply(currentConfig, *this);
    snapshot = currentConfig;
  }
  // Не держим защиту оперативной памяти во время записи. Остальные поля остаются по А16.
  const bool cloud = changes.cloudEnabled || changes.cloudUrl || changes.cloudApiKey;
  if (cloud) changes.applyCloud(snapshot);
  return writeFullConfig(snapshot, false, !changes.profile && changes.chekwifi.has_value(),
                         cloud ? &changes : nullptr);
}

// А19. Ноль в таблице означает отсутствие замера. Записываем только выбранные поля.
bool ConfigManager::saveCalibration(const int values[3]) {
  SettingsLock storage(eepromMutex, 0);
  if (!storage) return false;
  const int addr[] = {ADDR_VALVE_HEAD_CAP, ADDR_VALVE_BODY_CAP, ADDR_VALVE0_BODY_CAP};
  byte before[3][4];
  for (int i=0;i<3;i++) {
    if (values[i]<0 || values[i]>SettingRanges::capacity.high) return false;
    for (int j=0;j<4;j++) before[i][j]=EEPROM.read(addr[i]+j);
  }
  for (int i=0;i<3;i++) if (values[i]) writeInt(addr[i],values[i]);
  const bool saved=EEPROM.commit();
  if (!saved || !verifySettings()) {
    // Не оставляем в буфере неподтверждённые значения для следующего сохранения.
    for (int i=0;i<3;i++) for (int j=0;j<4;j++) EEPROM.write(addr[i]+j,before[i][j]);
    if (saved) EEPROM.commit();
    return false;
  }
  SettingsLock ram(configMutex);
  if (!ram) return false;
  if (values[0]) currentConfig.valve_head_capacity=values[0];
  if (values[1]) currentConfig.valve_body_capacity=values[1];
  if (values[2]) currentConfig.valve0_body_capacity=values[2];
  return true;
}

// Только локальная страница. Не применяем присланные настройки: сверяем показанный снимок.
bool ConfigManager::confirmInitial(int razgon, bool nc, int stop, bool use, String& reason) {
  SettingsLock storage(eepromMutex);
  SystemConfig snapshot;
  if (!storage || !getConfigCopy(snapshot) || review.failed) {
    reason = "Память недоступна. Проверьте устройство и повторите после перезапуска";
    return false;
  }
  if (!needsInitialReview() || snapshot.processRunning) {
    reason = "Первичная проверка сейчас недоступна";
    return false;
  }
  if (snapshot.razgonTemp != razgon || snapshot.bodyValveNC != nc ||
      snapshot.bakStopTemp != stop || snapshot.valveuse != use) {
    reason = "Настройки изменились. Проверьте их заново";
    return false;
  }
  if (SettingRanges::razgon.bounded(razgon) != razgon || SettingRanges::bakStop.bounded(stop) != stop) {
    reason = "Проверьте RAZGON 30–80 и BAKSTOP 50–100 °C";
    return false;
  }
  // Значения и отметка записываются вместе. Остальной конфиг не перезаписываем.
  byte before[EEPROM_SIZE];
  for (int i=0; i<EEPROM_SIZE; ++i) before[i] = EEPROM.read(i);
  writeInt(ADDR_RAZGON_TEMP, razgon);
  writeBool(ADDR_BODY_VALVE_NC, nc);
  writeInt(ADDR_BAK_STOP_TEMP, stop);
  writeBool(ADDR_VALVE_USE, use);
  EEPROM.write(ADDR_INITIAL_REVIEW, INITIAL_DONE);
  const bool saved = EEPROM.commit();
  if (!saved || !verifySettings()) {
    for (int i=0; i<EEPROM_SIZE; ++i) EEPROM.write(i, before[i]);
    // При ошибке обратного чтения возвращаем прежнюю отметку и на носителе.
    if (saved) EEPROM.commit();
    reason = "Проверка записи не пройдена. Пуск заблокирован";
    return false;
  }
  initialPending.store(false);
  return true;
}

bool ConfigManager::startProcess(ProcessType process) {
  // Не запускаем процесс, если нельзя зарегистрировать его в памяти.
  SettingsLock storage(eepromMutex, 0);
  if (!storage || needsInitialReview()) return false;
  const unsigned long started = millis();
  {
    SettingsLock ram(configMutex, 0);
    if (!ram || currentConfig.processRunning) return false;
    // №9 FreeBuff. Повторяем проверку под той же блокировкой, что регистрация пуска.
    if (process == PROCESS_RECT && currentConfig.headsTypeKSS &&
        !currentConfig.useHeadValve && !currentConfig.bodyValveNC) return false;
    // Под тем же замком, что и регистрация старта, учитываем правку с другого ядра.
    if (process==PROCESS_RECT && !currentConfig.calibration && currentConfig.missingRectCapacity()) return false;
    currentConfig.capacityPhase=process==PROCESS_RECT ? SystemConfig::CapacityPhase::BeforeBody
                                                      : SystemConfig::CapacityPhase::Idle;

    currentConfig.activeProcess = process;
    currentConfig.processRunning = true;
    currentConfig.processStartTime = started;
  }
  writeInt(ADDR_ACTIVE_PROCESS, process);
  writeBool(ADDR_PROCESS_RUNNING, true);
  writeULong(ADDR_PROCESS_START_TIME, started);
  if (!EEPROM.commit()) {
    // Не оставляем в буфере признак пуска, который не состоялся.
    writeInt(ADDR_ACTIVE_PROCESS, PROCESS_NONE);
    writeBool(ADDR_PROCESS_RUNNING, false);
    writeULong(ADDR_PROCESS_START_TIME, 0);
    SettingsLock ram(configMutex);
    if (ram) {
      currentConfig.activeProcess = PROCESS_NONE;
      currentConfig.processRunning = false;
      currentConfig.processStartTime = 0;
    }
    return false;
  }
  stopWritePending = false;
  Serial.print("Process started: ");
  Serial.println(process);
  return true;
}

void ConfigManager::stopProcess() {
  {
    SettingsLock ram(configMutex);
    if (!ram) return;
    currentConfig.processRunning = false;
    currentConfig.capacityPhase=SystemConfig::CapacityPhase::Idle;
    currentConfig.activeProcess = PROCESS_NONE;
    currentConfig.processStartTime = 0;
  }
  stopWritePending = true;
  flushStoppedProcess();
  Serial.println("Process stopped");
}

// Состояние уже остановлено. Если веб пишет EEPROM, уступаем до следующего такта.
// Новый успешно зарегистрированный пуск отменяет старую отложенную запись.
void ConfigManager::flushStoppedProcess() {
  if (!stopWritePending) return;
  SettingsLock storage(eepromMutex, 0);
  if (!storage) return;
  stopWritePending = false;
  writeInt(ADDR_ACTIVE_PROCESS, PROCESS_NONE);
  writeBool(ADDR_PROCESS_RUNNING, false);
  writeULong(ADDR_PROCESS_START_TIME, 0);
  if (!EEPROM.commit()) Serial.println("[Config] Failed to store stopped state");
}

ProcessType ConfigManager::getActiveProcess() {
  return currentConfig.activeProcess;
}

bool ConfigManager::isProcessRunning() {
  return currentConfig.processRunning;
}

bool ConfigManager::isDistProcessRunning() {
  return currentConfig.processRunning && currentConfig.activeProcess == PROCESS_DIST;
}

bool ConfigManager::isRectProcessRunning() {
  return currentConfig.processRunning && currentConfig.activeProcess == PROCESS_RECT;
}

void ConfigManager::saveSensorAddress(int address, uint8_t* addr) {
  for (int i = 0; i < 8; i++) {
    EEPROM.write(address + i, addr[i]);
  }
}

// А08. Изменяем только восемь байтов. При отказе восстанавливаем буфер
// EEPROM, чтобы следующее сохранение настроек не записало отвергнутый адрес.
bool ConfigManager::commitSensorAddress(int address, uint8_t* addr) {
  SettingsLock storage(eepromMutex);
  if (!storage) return false;
  uint8_t previous[8];
  loadSensorAddress(address, previous);
  saveSensorAddress(address, addr);
  if (EEPROM.commit()) return true;
  saveSensorAddress(address, previous);
  return false;
}

void ConfigManager::loadSensorAddress(int address, uint8_t* addr) {
  for (int i = 0; i < 8; i++) {
    addr[i] = EEPROM.read(address + i);
  }
}

// Обратный расчет: Крепость в струе -> Температура куба (с поправкой на давление)
float ConfigManager::getTempForOutputABV(float targetAbv, float pressure_mmHg) {
  // 1. Проверка границ
  // Если крепость выше максимальной в таблице (это почти спирт)
  if (targetAbv >= abvOut[0]) return abvTemp[0];
  // Если крепость ниже минимальной (вода)
  if (targetAbv <= abvOut[ABV_TABLE_SIZE - 1]) return abvTemp[ABV_TABLE_SIZE - 1];

  // 2. Поиск интервала в массиве abvOut
  // Массив abvOut отсортирован по убыванию (94% -> 0%).
  // Ищем пару индексов i и i+1, между которыми находится targetAbv
  int lowerIdx = -1;
  for (int i = 0; i < ABV_TABLE_SIZE - 1; i++) {
    // Ищем переход: [i] >= target > [i+1]
    if (abvOut[i] >= targetAbv && abvOut[i+1] < targetAbv) {
      lowerIdx = i;
      break;
    }
  }

  if (lowerIdx == -1) return 0.0; // Ошибка поиска

  // 3. Интерполяция температуры (находим T_base при 760 мм рт.ст.)
  // interpolate(x, x0, x1, y0, y1)
  float T_base = interpolate(targetAbv, abvOut[lowerIdx], abvOut[lowerIdx+1], abvTemp[lowerIdx], abvTemp[lowerIdx+1]);

  // 4. Корректировка на давление
  // Формула связи: T_привед = T_изм + (760 - P) * 0.037
  // Нам нужно T_изм (то, что покажет датчик).
  // T_изм = T_привед - (760 - P) * 0.037
  // T_изм = T_привед + (P - 760) * 0.037
  
  float T_corrected = T_base + (pressure_mmHg - 760.0) * 0.037;

  return T_corrected;
}
// Прямой расчет: Температура куба -> Крепость в струе (%)
float ConfigManager::getOutputABVForTemp(float temp, float pressure_mmHg) {
  // 1. Корректировка температуры
  float tempCorrected = temp + (760.0 - pressure_mmHg) * 0.037;

  // 2. Границы (защита от выхода за таблицу)
  if (tempCorrected <= abvTemp[0]) return abvOut[0]; 
  if (tempCorrected >= abvTemp[ABV_TABLE_SIZE - 1]) return abvOut[ABV_TABLE_SIZE - 1]; // Это 0.0

  // 3. Поиск и интерполяция
  for (int i = 0; i < ABV_TABLE_SIZE - 1; i++) {
    if (tempCorrected >= abvTemp[i] && tempCorrected <= abvTemp[i+1]) {
      return interpolate(tempCorrected, abvTemp[i], abvTemp[i+1], abvOut[i], abvOut[i+1]);
    }
  }
  return 0.0;
}

