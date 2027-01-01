#ifndef PREFERENCES_H
#define PREFERENCES_H

#include <Arduino.h>
#include <cmath>
#include <atomic>
#include <EEPROM.h>  // Стандартная EEPROM
#include "common.h"

// А17. Одни и те же пределы для меню, веб-запроса и файла профиля.
namespace SettingRanges {
  struct Integer {
    int low, high, step, initial;

    // Шаг относится только к кнопкам. Внутри диапазона сохраняем точное число.
    constexpr int bounded(int value) const {
      return value < low ? low : (value > high ? high : value);
    }
  };

  // А17. Начальные значения структуры. Чтение пустой памяти отдельно задано в А18.
  // А17. Сравниваем сотые доли градуса, чтобы разница 0,24 − 0,18 не теряла шаг.
  constexpr Integer hysteresis{18, 500, 6, 24};
  constexpr Integer delta{6, 18, 6, 6};

  inline int hundredths(float value, const Integer& range) {
    if (!std::isfinite(value)) return range.initial;
    if (value <= range.low / 100.0f) return range.low;
    if (value >= range.high / 100.0f) return range.high;
    return (int)roundf(value * 100.0f);
  }

  // При правке одного поля второе остаётся неизменным в обоих методах RECT.
  inline float boundHister(float value, float d) {
    const int low = hundredths(d, delta) + 6;
    const int h = hundredths(value, hysteresis);
    return (h < low ? low : h) / 100.0f;
  }

  inline float boundDelta(float value, float h) {
    const int high = hundredths(h, hysteresis) - 6;
    const int d = hundredths(value, delta);
    return (d > high ? high : d) / 100.0f;
  }

  // А17. Когда приходят оба поля, сохраняем порог завершения в его базовых границах.
  inline void boundRectPair(float& h, float& d) {
    h = hundredths(h, hysteresis) / 100.0f;
    d = boundDelta(d, h);
  }

  constexpr Integer midTemp{785, 980, 1, 920};  // Десятые °C при 760 мм рт. ст.
  constexpr Integer midAbv{287, 944, 1, 560};   // Десятые процента в отборе
  constexpr Integer razgon{30, 80, 1, 78};
  constexpr Integer bakStop{50, 100, 1, 99};
  // А17. У двух независимых поправок одинаковы пределы, шаг и начальное значение.
  constexpr Integer speedCorr{10, 200, 1, 100};
  // А17. Время в минутах. Первая и повторная стабилизация задаются независимо.
  // Пороги предупреждения BOX и аварии TSA в градусах Цельсия.
  constexpr Integer boxLimit{50, 70, 1, 60};
  constexpr Integer tsaLimit{40, 55, 1, 40};
  // Инженерные настройки «Шпоры». Шаг относится к кнопкам.
  constexpr Integer shporaPause{10000, 300000, 10000, 60000};
  constexpr float shporaDefault = 1.13f;
  inline float boundShpora(float value) {
    if (!std::isfinite(value)) return shporaDefault;
    return value < 1.05f ? 1.05f : value > 1.50f ? 1.50f : value;
  }
  // Для старых данных и расчёта используем штатное значение при ошибке.
  inline float safeShpora(float value) {
    return value == boundShpora(value) ? value : shporaDefault;
  }
  inline int safePause(int ms) {
    return ms == shporaPause.bounded(ms) ? ms : shporaPause.initial;
  }
  constexpr Integer capacity{0, 1000, 5, 100}; // Ручная производительность, мл/мин
  constexpr Integer wifiCheck{1, 5, 1, 5};  // Проверка подключения к роутеру, минуты
  constexpr Integer vreac{1, 10, 1, 3};
  constexpr Integer stabilization{1, 30, 1, 10};
  constexpr Integer cycle{1, 3, 1, 3};            // Циклы отбора RECT
  constexpr Integer minOpen{50, 2000, 10, 100};  // Минимальное открытие клапана, мс
  constexpr Integer power{100, 7000, 100, 3500};       // Вт
  constexpr Integer asVolume{1000, 10000, 100, 5000};  // мл абсолютного спирта
  constexpr Integer mixerOn{1, 300, 5, 30};    // Работа мешалки в секундах
  constexpr Integer mixerOff{1, 300, 5, 300};  // Пауза мешалки в секундах
}

// Адреса в EEPROM для каждой переменной
#define EEPROM_SIZE 512  // Размер EEPROM

enum EEPROMAddress {
  ADDR_HEATER_TYPE = 0,
  ADDR_POWER = 4,
  ADDR_AS_VOLUME = 8,
  ADDR_TSA_LIMIT = 12,
  ADDR_HISTERESIS = 16,
  ADDR_CORRELATION = 20,
  ADDR_DELTA = 24,
  ADDR_RAZGON_TEMP = 28,
  ADDR_CYCLE_LIM = 32,
  ADDR_USE_HEAD_VALVE = 36,
  ADDR_HEADS_TYPE_KSS = 40,
  ADDR_BODY_VALVE_NC = 44,
  ADDR_BAK_STOP_TEMP = 48,
  ADDR_MIXER_ON_TIME = 52,
  ADDR_MIXER_OFF_TIME = 56,
  ADDR_MIXER_ENABLED = 60,
  ADDR_HEAD_OPEN_SEC = 64,   // Время открытия клапана голов (СЕКУНДЫ, план A)
  ADDR_HEAD_CLOSE_SEC = 68,  // Время закрытия клапана голов (сек)
  ADDR_BODY_OPEN_SEC = 72,   // Время открытия клапана тела (сек)
  ADDR_BODY_CLOSE_SEC = 76,  // Время закрытия клапана тела (сек)
  
  ADDR_EMERGENCY_TIME = 96,
  ADDR_NASEB_TIME = 100,
  ADDR_REKLAP_TIME = 104,
  ADDR_BOX_MAX_TEMP = 108,
  ADDR_ACTIVE_PROCESS = 112,
  ADDR_PROCESS_RUNNING = 116,
  ADDR_PROCESS_START_TIME = 120,
  ADDR_VALVE_CAL = 124, // Удалено, но адрес зарезервирован для совместимости
  ADDR_SYNC_IN_PROGRESS = 140,
  
  // Адреса датчиков
  ADDR_TSA_ADDRESS = 144,    // 8 байт (144-151)
  ADDR_AQUA_ADDRESS = 152,   // 8 байт (152-159)  
  ADDR_TSAR_ADDRESS = 160,   // 8 байт (160-167)
  ADDR_TANK_ADDRESS = 168,   // 8 байт (168-175)

  // --- НОВЫЕ АДРЕСА (вместо ZATOR/AUTOCLAVE) ---
  ADDR_CHEKWIFI = 176,       // Интервал проверки WiFi (мин)
  ADDR_VALVE_USE = 180,      // Использование клапана при DIST (bool)
  ADDR_MIDTERM = 184,        // Температура смены посуды (DIST)
  ADDR_CALIBRATION = 188,    // Флаг калибровки клапанов (bool)
  ADDR_ACTIVE_TEST = 192,    // Резерв прежней длительности теста. Не использовать повторно.
  
  // Пропускные способности клапанов
  ADDR_VALVE_HEAD_CAP = 196,    // HCAP (мл/мин)
  ADDR_VALVE_BODY_CAP = 200,    // BCAP (мл/мин)
  ADDR_VALVE0_BODY_CAP = 204,   // B0CAP (мл/мин) для НО клапана
  ADDR_FULL_PWR = 208,
  ADDR_MIDTERM_ABV = 212,   // Крепость смены тары (%)     
  
  // === НОВЫЕ ПАРАМЕТРЫ КАЛИБРОВКИ КЛАПАНОВ ===
  ADDR_MIN_OPEN_TIME = 216,    // minOpenTime (мс), по умолчанию 100
  ADDR_SPEED_HEAD_CORR = 220,  // speedHeadCorr (%), 10-200, по умолчанию 100
  ADDR_SPEED_BODY_CORR = 224,  // speedBodyCorr (%), 10-200, по умолчанию 100
  
  // === ОБЛАЧНОЕ ПОДКЛЮЧЕНИЕ ===
  ADDR_CLOUD_ENABLED = 228,   // cloudEnabled (bool)
  ADDR_CLOUD_MIGRATED = 229,  // А33.4: разрешение обмена уже определено
  ADDR_CLOUD_URL = 230,       // cloudUrl (128 bytes)
  ADDR_CLOUD_API_KEY = 358,    // cloudApiKey (64 bytes)

  // === ИНЖЕНЕРНОЕ МЕНЮ ===
  ADDR_ENG_SPEED_GOL_base = 422,     // speedGolovyBase (int) — default 50
  ADDR_ENG_SPEED_TELO_base = 426,    // speedTeloBase (int) — default 500
  ADDR_ENG_DIST_HEADS_SPEED = 430,   // distHeadsSpeed (int) — default 50
  ADDR_ENG_SHPORA_CORR = 434,        // shporaCorr (float) — default 1.13
  ADDR_ENG_SHPORA_STAB_MS = 438,     // shporaStabMs (int) — default 60000
  ADDR_ENG_MIN_BODY_SPEED = 442,     // minBodySpeed (int) — default 300
  ADDR_ENG_HEADS_SHARE_STD = 446,    // headsShareStd (float) — default 0.10
  ADDR_ENG_HEADS_SHARE_KSS_SPIT = 450, // headsShareKssSpit (float) — default 0.02
  ADDR_ENG_HEADS_SHARE_KSS_STD = 454,  // headsShareKssStd (float) — default 0.03
  ADDR_ENG_HEADS_SHARE_KSS_AKATELO = 458, // headsShareKssAkatelo (float) — default 0.15
  ADDR_ENG_PRESSURE_COEFF = 462,     // pressureCoeff (float) — default 0.028
  ADDR_ENG_COOLING_SEC = 466,        // coolingDurationSec (int) — default 300
  ADDR_ENG_BAKSTOP_DELAY = 470,      // bakstopDelaySec (int) — default 5
  ADDR_ENG_CALIB_DRY_SEC = 474,      // calibDrySec (int) — default 10
  ADDR_ENG_CALIB_CAP_SEC = 478,      // calibCapacitySec (int) — default 60
  ADDR_ENG_CALIB_FLUSH_SEC = 482,    // Этап 2.2: calibFlushSec (int) — default 15; 482..485 (до CONFIG_VERSION=486)
  ADDR_CONFIG_VERSION = 486,         // Версия формата конфига (1 байт; миграция единиц *Ms→*Sec)
  ADDR_HEADS_MANUAL_ML = 487,        // Сессия 14: явный объём голов, мл (0 = авто; 487..490, EEPROM 512)
  ADDR_INITIAL_REVIEW = 495,         // А18. Отдельно от настроек и версии формата.
  ADDR_ENG_TELO_REF_DELAY = 491      // Сессия 16: задержка захвата опорной T царги в ТЕЛО, мин (0 = сразу; 491..494, EEPROM 512)
};

// Структура для хранения всех переменных
struct SystemConfig {
  // Основные настройки
  int heaterType = 0;
  int power = SettingRanges::power.initial;
  int asVolume = SettingRanges::asVolume.initial;
  // Сессия 14: явный объём голов для ректификации (мл). Задаётся только через web.
  // 0 = авто — считать от АС как раньше (ST: АС*headsShareStd; KSS: доли KSS).
  // Используется ТОЛЬКО в методе ST (startStandardGolovy / updateRectWebInfo).
  int headsManualMl = 0;

  // Оба канала статуса используют те же цели, что и подэтапы отбора.
  float headsTargetMl() const {
    if (headsTypeKSS)
      return asVolume * headsShareKssSpit + asVolume * headsShareKssStd + asVolume * headsShareKssAkatelo;
    return headsManualMl > 0 ? (float)headsManualMl : asVolume * headsShareStd;
  }
  int tsaLimit = SettingRanges::tsaLimit.initial;
  float histeresis = 0.24f;
  float correlation = 1.13f;
  float delta = 0.06f;
  
  // Настройки дистилляции/ректификации
  int razgonTemp = SettingRanges::razgon.initial;
  int cycleLim = SettingRanges::cycle.initial;
  bool useHeadValve = true;
  bool headsTypeKSS = false;
  bool bodyValveNC = true;
  int bakStopTemp = SettingRanges::bakStop.initial;
  
  // Настройки миксера
  int mixerOnTime = SettingRanges::mixerOn.initial;
  int mixerOffTime = SettingRanges::mixerOff.initial;
  bool mixerEnabled = true;
  
  // Интервалы прежней EEPROM (А14). bodyOpenSec также используется в диагностике RECT.
  int headOpenSec = 1;          // Время открытия клапана голов (сек), по ТЗ: 1
  int headCloseSec = 10;        // Время закрытия клапана голов (сек), по ТЗ: 10
  int bodyOpenSec = 2;          // Время открытия клапана тела (сек), по ТЗ: 2
  int bodyCloseSec = 10;        // Время закрытия клапана тела (сек), по ТЗ: 10

  // Адреса датчиков температуры (по 8 байт каждый)
  uint8_t tsaAddress[8] = {0};
  uint8_t aquaAddress[8] = {0};
  uint8_t tsarAddress[8] = {0};
  uint8_t tankAddress[8] = {0};
  
  // Безопасность
  int emergencyTime = SettingRanges::vreac.initial;  // VREAC
  int nasebTime = SettingRanges::stabilization.initial;
  int reklapTime = SettingRanges::stabilization.initial;
  int boxMaxTemp = SettingRanges::boxLimit.initial;
  
  // --- НОВЫЕ ПЕРЕМЕННЫЕ ---
  int chekwifi = SettingRanges::wifiCheck.initial;             // Интервал проверки WiFi (мин)
  bool valveuse = false;        // Использовать клапан при DIST
  // Сессия 10: midterm/midterm_abv хранятся в ДЕСЯТЫХ долях (x10):
  // midterm 920 = 92.0°C, midterm_abv 430 = 43.0%. Целые градусы не давали
  // задать точный момент смены тары по крепости отбора (ошибка до ±2.3% об.).
  // JSON API и профили по-прежнему в °C/% с одним знаком (совместимость).
  int midterm = SettingRanges::midTemp.initial;            // Температура смены посуды, °C x10 (92.0°C)
  int midterm_abv = SettingRanges::midAbv.initial;  // 56,0% в отборе
  bool calibration = true;      // Калибровка клапанов (флаг запуска этапа)
  int timezoneOffset = 3;
  
  // Пропускные способности
  int valve_head_capacity = 100; // HCAP
  int valve_body_capacity = 100; // BCAP — capacity для скорости тела
  int valve0_body_capacity = 100; // B0CAP
  bool fullPwr = true; // Использовать полную мощность при разгоне (DIST)
  
  // === НОВЫЕ ПАРАМЕТРЫ КАЛИБРОВКИ КЛАПАНОВ ===
  int minOpenTime = SettingRanges::minOpen.initial;        // Минимальное время открытия клапана (мс), по умолчанию 100
  int speedHeadCorr = SettingRanges::speedCorr.initial;      // Коррекция скорости голов (%), 10-200
  int speedBodyCorr = SettingRanges::speedCorr.initial;      // Коррекция скорости тела (%), 10-200
  // ==========================================

  // === ИНЖЕНЕРНОЕ МЕНЮ ===
  int speedGolovyBase = 50;          // Базовая скорость голов (мл/ч/кВт)
  int speedTeloBase = 500;           // Базовая скорость тела (мл/ч/кВт)
  int distHeadsSpeed = 50;           // Скорость доотбора голов в TELO (мл/ч)
  float shporaCorr = SettingRanges::shporaDefault;          // Коэффициент снижения скорости Шпора
  int shporaStabMs = SettingRanges::shporaPause.initial;          // Пауза стабилизации Шпора (мс)
  int minBodySpeed = 300;            // Мин. скорость тела Шпора (мл/ч)
  float headsShareStd = 0.10f;       // Доля голов (Стандарт)
  float headsShareKssSpit = 0.02f;   // Доля КСС Спит
  float headsShareKssStd = 0.03f;    // Доля КСС Стандарт
  float headsShareKssAkatelo = 0.15f;// Доля КСС Акатело
  float pressureCoeff = 0.028f;      // Коэффициент коррекции давления (°C/hPa)
  int coolingDurationSec = 300;      // Время охлаждения при финишинге (сек)
  int bakstopDelaySec = 5;           // Задержка перед FINISHING при BAKSTOP (сек)
  int calibDrySec = 10;              // Время сухого теста калибровки (сек)
  int calibCapacitySec = 60;         // Время теста capacity калибровки (сек)
  int calibFlushSec = 15;            // Этап 2.2: слив линии перед замером калибровки (сек, диапазон 5–60)
  // Сессия 16: задержка фиксации опорной температуры царги (rtsarM) и опорного
  // давления (adPressM) при входе в этап ТЕЛО, минут. Колонка успевает
  // стабилизироваться после перехода с голов на тело. 0 = фиксировать сразу
  // (прежнее поведение). Настраивается в инженерном меню web.
  int teloRefDelayMin = 5;           // Задержка захвата опорной T царги в ТЕЛО (мин), 0 = сразу
  // =========================

  // Служебные
  unsigned long localChangeTimestamp = 0;
  unsigned long webChangeTimestamp = 0;
  bool configChangedLocally = false;
  bool syncInProgress = false;
  
  // Текущий активный процесс
  ProcessType activeProcess = PROCESS_NONE;
  // Служебный признак, в профили и память не записывается.
  bool calibrationActive = false; // Только на время мастера, не хранится в профиле.
  // А24. До охлаждения при RECT защищаем и будущий отбор, и доотбор голов.
  // Состояние не входит в профиль и не записывается в память.
  enum class CapacityPhase { Idle, BeforeBody, Body };
  CapacityPhase capacityPhase=CapacityPhase::Idle;
  // Порядок совпадает с таблицей мастера и saveCalibration.
  enum CapacitySlot { HeadCap, BodyCap, ManualCap, NoCap };
  bool needsCapacity(CapacitySlot slot) const {
    if (slot==HeadCap) return useHeadValve;
    if (slot==BodyCap) return bodyValveNC;
    // Отдельный НО клапан в ручном отборе тела не использует импульсы.
    return slot==ManualCap && !useHeadValve && !bodyValveNC;
  }
  CapacitySlot missingCapacitySlot() const {
    if (needsCapacity(HeadCap) && valve_head_capacity<=0) return HeadCap;
    if (needsCapacity(BodyCap) && valve_body_capacity<=0) return BodyCap;
    if (needsCapacity(ManualCap) && valve0_body_capacity<=0) return ManualCap;
    return NoCap;
  }
  const char* missingRectCapacity() const { return capacityName(missingCapacitySlot()); }
  static const char* capacityName(CapacitySlot slot) {
    switch (slot) {
      case HeadCap: return "HCAP";
      case BodyCap: return "BCAP";
      case ManualCap: return "B0CAP";
      default: return nullptr;
    }
  }
  // Нулевое поле можно повторить или исправить. Нельзя потерять нужное значение.
  bool blocksCapacityReset(CapacitySlot slot, int value) const {
    if (!processRunning || capacityPhase==CapacityPhase::Idle || value>0 || !needsCapacity(slot)) return false;
    if (slot==ManualCap) return capacityPhase==CapacityPhase::BeforeBody && valve0_body_capacity>0;
    return (slot==HeadCap ? valve_head_capacity : valve_body_capacity)>0;
  }

  bool processRunning = false;
  unsigned long processStartTime = 0;
  
  // === ОБЛАЧНОЕ ПОДКЛЮЧЕНИЕ ===
  char cloudUrl[128] = "";      // URL облачного сервера (напр. https://control.alcodist.ru)
  char cloudApiKey[64] = "";    // API ключ для авторизации
  bool cloudEnabled = false;      // Включить облачное подключение
  // =============================
};

// А13/А14. Только результат текущей загрузки. После запуска сети данные не меняются.
struct ConfigReview {
  bool failed = false;
  String details;
  uint8_t count = 0;
  bool midtermOnly = false;  // При версии 3 сообщение не касается слива.
  char rows[9][21] = {};  // Слив, четыре времени, две проверки единиц и две строки MIDTERM.
  void add(const char* line, const String& explanation);
};

struct SettingsUpdate;
extern SemaphoreHandle_t eepromMutex;

// А16. Если нужны обе защиты, сначала берём память, потом конфигурацию.
// Деструктор освобождает только успешно занятую блокировку, в том числе при отказе.
class SettingsLock {
  SemaphoreHandle_t handle;
public:
  explicit SettingsLock(SemaphoreHandle_t mutex, uint32_t wait = portMAX_DELAY)
      : handle(mutex && xSemaphoreTake(mutex, wait) ? mutex : 0) {}
  ~SettingsLock() { if (handle) xSemaphoreGive(handle); }
  SettingsLock(const SettingsLock&) = delete;
  SettingsLock& operator=(const SettingsLock&) = delete;
  explicit operator bool() const { return handle != 0; }
};

class ConfigManager {
private:
  SystemConfig currentConfig;
  // А17. Сеть на другом ядре читает одно число без блокировки и без копии конфигурации.
  // А33. Ноль оставляем местным командам. Смена настроек закрывает старый сеанс.
  std::atomic<uint32_t> cloudRevision{1};
  std::atomic<int> savedWifiMinutes{SettingRanges::wifiCheck.initial};
  ConfigReview review;
  std::atomic<bool> initialPending{false}; // Не входит в профиль и обычные настройки.
  bool reviewMidterm();
  void migrateSettings();
  void markSettingsSaved(const SettingsUpdate* cloud = nullptr);
  bool writeFullConfig(SystemConfig& snapshot, bool saveAddresses, bool saveWifi = true,
                       const SettingsUpdate* cloud = nullptr);
  bool stopWritePending = false;  // Только основной цикл. СТОП не ждёт веб-запись.
  
public:
  ConfigManager() {}
  // Сетевой таймер видит только загруженную или успешно записанную настройку.
  uint32_t cloudVersion() const { return cloudRevision.load(); }
  bool readCloud(uint32_t& version, String& url, String& key);
  int wifiCheckMinutes() const { return savedWifiMinutes.load(std::memory_order_relaxed); }
  const ConfigReview& startupReview() const { return review; }
  
  void begin();
  void loadConfig(bool restoreProcess = true);
  void saveConfig();
  
  SystemConfig& getConfig();
  // Этап 4 (C2): потокобезопасная копия конфига для задачи на другом ядре.
  // Копируется под мьютексом — читающий поток не увидит «половину» записи.
  bool getConfigCopy(SystemConfig& out);
  bool saveChanges(const SettingsUpdate& changes, String* reason = nullptr);
  void flushStoppedProcess();
  
  bool needsInitialReview() const { return initialPending.load(); }
  bool saveCalibration(const int values[3]);
  bool confirmInitial(int razgon, bool nc, int stop, bool use, String& reason);
  bool startProcess(ProcessType process);
  void stopProcess();
  
  ProcessType getActiveProcess();
  bool isProcessRunning();
  bool isDistProcessRunning();
  bool isRectProcessRunning();
  
  // Отдельные методы для сохранения
  void saveDistConfig();
  void saveRectConfig();

  // Методы для работы с адресами датчиков
  void saveSensorAddress(int address, uint8_t* addr);
  bool commitSensorAddress(int address, uint8_t* addr);
  void loadSensorAddress(int address, uint8_t* addr);
  
  // Функция расчета крепости
  float getABV(float temp, float pressure_mmHg, bool isOutput);
   // === НОВОЕ: Расчет температуры для смены тары ===
    // targetAbv - желаемая крепость в струе (например, 43.0)
    // pressure_mmHg - текущее давление в мм рт.ст.
    // Возвращает температуру куба, при которой нужно менять тару
    float getTempForOutputABV(float targetAbv, float pressure_mmHg);
    // Расчет крепости в струе по температуре куба
    float getOutputABVForTemp(float temp, float pressure_mmHg);

  // А15. Общий пересчёт для меню DIST и полученной копии веб-настроек.
  void setMidtermTemperature(SystemConfig& cfg, int tenths);
    // ================================================

private:
  // Вспомогательные методы для работы с EEPROM
  void writeInt(int address, int value);
  int readInt(int address, int defaultValue);
  void writeFloat(int address, float value);
  float readFloat(int address, float defaultValue);
  void writeBool(int address, bool value);
  bool readBool(int address, bool defaultValue);
  void writeULong(int address, unsigned long value);
  unsigned long readULong(int address, unsigned long defaultValue);
  void writeString(int address, const char* value, int maxLen);
  void readString(int address, char* value, int maxLen);
};

extern ConfigManager configManager;

#endif