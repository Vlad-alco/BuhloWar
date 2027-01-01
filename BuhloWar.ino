#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <EEPROM.h>
#include "AppNetwork.h"
#include "config.h"
#include "common.h"
#include "preferences.h"
#include "ProcessCommon.h"
#include "SensorManager.h"
#include "SensorAdapter.h"
#include "menu_main.h"
#include "menu_dist.h"
#include "menu_rect.h"
#include "menu_settings.h"
#include "menu_sensors.h"
#include "ProcessEngine.h"
#include "SensorLossLcd.h"
#include "OutputManager.h"
#include "SDLogger.h"
#include "CloudManager.h"
#include <RTClib.h>
#include <esp_sntp.h>
#include <atomic>

static RTC_DS3231 rtc;
static bool rtcAvailable = false;
static std::atomic<bool> networkTimeReceived{false};
#include <esp_system.h> // Для получения причины сброса
#include <esp_task_wdt.h>       // Сторожевой таймер задач (этап 2: авто-перезагрузка при зависании loop)
#include <esp_timer.h>
#include <esp_arduino_version.h> // Определяет ESP_ARDUINO_VERSION_MAJOR (совместимость API ядра 2.x / 3.x)
#include <freertos/semphr.h> // Для мьютекса SD карты

#include "RunDiagnostics.h"

// Веб читает только опубликованные значения, не меняя счётчики основного цикла.
std::atomic<const char*> wdtState{"WAIT"};
std::atomic<uint32_t> peakLoopUs{0};
static LoopStats loopStats;

SDLogger logger; // Создание глобального объекта

// === ГЛОБАЛЬНЫЙ МЬЮТЕКС ДЛЯ SD КАРТЫ ===
// Защищает SPI шину от одновременного доступа с разных ядер
SemaphoreHandle_t sdMutex = nullptr;
// ========================================

// === МЬЮТЕКСЫ ОБЩИХ ДАННЫХ (этап 4, C2) ===
// statusMutex — переключение/чтение снимка SystemStatus (ядро 0/ядро 1)
// configMutex — копирование/запись SystemConfig между ядрами
SemaphoreHandle_t statusMutex = nullptr;
SemaphoreHandle_t configMutex = nullptr;
SemaphoreHandle_t eepromMutex = nullptr;  // А16. Общий буфер EEPROM обоих ядер.
// ==========================================

bool needMainMenuRedraw = false;

// ================= ГЛОБАЛЬНЫЕ ОБЪЕКТЫ =================
LiquidCrystal_I2C lcd(LCD_ADDRESS, LCD_COLS, LCD_ROWS);
AppState currentState = STATE_MAIN_MENU;

// Менеджеры
SensorManager* sensorManager = nullptr;
SensorAdapter sensorAdapter;
ProcessEngine processEngine;
SensorLossLcd sensorLossLcd;
OutputManager outputManager;
AppNetwork appNetwork;
CloudManager cloudManager;
// Очередь команд: AppNetwork (Core 0) → loop() (Core 1)
QueueHandle_t commandQueue = nullptr;
#include "CommandQueue.h"
// Меню
MainMenu* mainMenu = NULL;
DistMenu* distMenu = NULL;
RectMenu* rectMenu = NULL;
SettingsMenu* settingsMenu = NULL;
SensorsMenu* sensorsMenu = NULL;

// Прототипы функций
void checkButtons();
void handleUpButton();
void handleDownButton();
void handleSetButton();
void handleBackButton();

// ================= НАСТРОЙКА =================
// Для функций без результата отмечаем лишь завершение вызова.
static void bootMark(const char* stage, const char* result, int64_t start) {
  const int64_t now = esp_timer_get_time();
  Serial.printf("[BOOT] +%lld ms %s %s (%lld us)\n", now / 1000, stage, result, now - start);
}

// Записываем только переходы. Ошибка WDT не меняет правила запуска процесса.
static void reportWatchdog(const char* reason) {
  wdtState.store(reason);
  String line = String("[WDT] loopTask ") + reason;
  if (!strcmp(reason, "OK")) line += " 30s";
  Serial.println(line);
  if (logger.isSdAvailable()) logger.log(line);
  if (currentState == STATE_MAIN_MENU && mainMenu) mainMenu->display();
}

// Разовая сверка А13/А14. Две строки на страницу, без задержки загрузки.
// При выходе из главного меню или старте приоритет у штатного экрана.
static void showConfigReview() {
  static bool finished = false;
  static uint8_t next = 0;
  static unsigned long shownAt = 0;
  if (finished) return;
  const auto& review = configManager.startupReview();
  if (!review.count || currentState != STATE_MAIN_MENU || processEngine.isProcessRunning()
      || sensorLossLcd.visible()) {
    finished = true;
    return;
  }
  if (next && millis() - shownAt < 6000) return;
  if (next >= review.count) {
    finished = true;
    mainMenu->display();
    return;
  }
  shownAt = millis();
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(review.failed ? "EEPROM ERROR" :
            (review.midtermOnly ? "Check MIDTERM" : "EEPROM v3 Flush 15s"));
  for (int row = 1; row <= 2 && next < review.count; ++row) {
    lcd.setCursor(0, row);
    lcd.print(review.rows[next++]);
  }
  lcd.setCursor(0, 3);
  lcd.print(review.failed ? "See system.log" : "Check units / log");
}

void setup() {
  Serial.begin(115200);
  Serial.println("BuhloWar System v2.0");
  
  // === СОЗДАНИЕ МЬЮТЕКСА SD КАРТЫ (ПЕРВЫМ ДЕЛОМ!) ===
  // Должен быть создан ДО любого обращения к SD
  sdMutex = xSemaphoreCreateMutex();
  if (sdMutex == nullptr) {
      Serial.println("[ERROR] Failed to create SD mutex!");
  } else {
      Serial.println("[System] SD mutex created OK");
  }
  // =================================================
  
  // === МЬЮТЕКСЫ ОБЩИХ ДАННЫХ (этап 4, C2) — создаются ДО начала задач ===
  statusMutex = xSemaphoreCreateMutex();   // Снимки SystemStatus (Web/процесс)
  configMutex = xSemaphoreCreateMutex();   // Копии SystemConfig (Web/процесс)
  eepromMutex = xSemaphoreCreateMutex();
  Serial.println(statusMutex && configMutex && eepromMutex ? "[System] Shared-data mutexes created OK"
                                            : "[ERROR] Shared-data mutex creation FAILED!");
  // =====================================================================
  
  // Создаём очередь команд (AppNetwork → loop)
  commandQueue = xQueueCreate(32, sizeof(CommandMessage));

  // === РАННЯЯ ИНИЦИАЛИЗАЦИЯ SD КАРТЫ ===
  // Важно: SD должна быть инициализирована ДО первого logger.log()
  int64_t stageStart = esp_timer_get_time();
  const bool sdReady = appNetwork.initSD();
  bootMark("SD", sdReady ? "OK" : "unavailable", stageStart);
  // =====================================
  
  // === ИНИЦИАЛИЗАЦИЯ ЛОГЕРА (сразу после SD) ===
  logger.init();

  // =============================================

// === АНАЛИЗ ПРИЧИНЫ СБРОСА ===
  esp_reset_reason_t reason = esp_reset_reason();
  
  if (reason == ESP_RST_PANIC) {
      logger.log("!!! SYSTEM CRASH: Kernel Panic (Code Error) !!!");
  } 
  else if (reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT) {
      logger.log("!!! SYSTEM CRASH: Watchdog Timeout (Hang/Infinite Loop) !!!");
  } 
  else if (reason == ESP_RST_POWERON) {
      logger.log("System Boot: Power On (Normal)");
  }
  else if (reason == ESP_RST_SW) {
      logger.log("System Boot: Software Reset (User Command)");
  }
  else {
      logger.log("System Boot: Other Reset");
  }
  logger.log("System Boot Start");
  logger.log("Firmware: " + String(FIRMWARE_VERSION));
  
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);

  // 1. ЗАГРУЗКА КОНФИГУРАЦИИ (этап 6: перенос РАНЬШЕ RTC-синка)
  // Как было: DS3231 синхронизировал время ДО loadConfig(), из EEPROM брался
  // не реальный часовой пояс пользователя, а дефолт структуры (UTC+3).
  // У пользователя с другим поясом системное время (логи, веб, Telegram)
  // уходило на разницу. Теперь конфиг загружается первым.
  stageStart = esp_timer_get_time();
  configManager.begin();
  bootMark("config", "done", stageStart);

  // А13/А14. Один отчёт о переходе до запуска сети. Ошибка не считается успехом.
  const auto& review = configManager.startupReview();
  if (review.count) logger.log(String(review.failed ? "EEPROM ERROR: " : "EEPROM v3: ") + review.details);
  if (!review.failed) logger.log("Config loaded OK");
  
  // Проверка "призрачного" процесса
  if (configManager.isProcessRunning()) {
    configManager.stopProcess(); 
    Serial.println("Cleared ghost process state on startup");
  }

   // === СИНХРОНИЗАЦИЯ ВРЕМЕНИ С DS3231 ===
  // Только сетевой клиент подтверждает получение точного времени.
  // В его задаче меняем один флаг, шину I2C обслуживает только loopTask.
  stageStart = esp_timer_get_time();
  sntp_set_time_sync_notification_cb([](struct timeval*) {
    networkTimeReceived.store(true);
  });
  // POSIX задаёт обратный знак смещения. Москва UTC+3 записывается UTC-3.
  const int offsetHours = configManager.getConfig().timezoneOffset;
  char timezoneRule[20];
  snprintf(timezoneRule, sizeof(timezoneRule), "UTC%+d", -offsetHours);
  setenv("TZ", timezoneRule, 1);
  tzset();

  rtcAvailable = rtc.begin(&Wire);
  if (rtcAvailable) {
    // DS3231 хранит UTC. Местный пояс применяется только при отображении.
    struct timeval tv = {};
    tv.tv_sec = rtc.now().unixtime();
    settimeofday(&tv, nullptr);
    Serial.println("[System] Time synced from DS3231 (UTC)");
    logger.log("Time synced from RTC");
  } else {
    Serial.println("[System] DS3231 not found");
    logger.log("DS3231 RTC not found!");
  }
  bootMark("RTC", rtcAvailable ? "UTC" : "absent", stageStart);
  pinMode(BUTTON_UP_PIN, INPUT_PULLUP);
  pinMode(BUTTON_DOWN_PIN, INPUT_PULLUP);
  pinMode(BUTTON_SET_PIN, INPUT_PULLUP);
  pinMode(BUTTON_BACK_PIN, INPUT_PULLUP);
  
  lcd.init();
  lcd.backlight();
  lcd.clear();
  
  // 2. Инициализация датчиков
  stageStart = esp_timer_get_time();
  sensorManager = SensorManager::getInstance();
  sensorManager->begin();
  
  const bool sensorReady = sensorAdapter.begin(sensorManager, &Wire);
  if (sensorReady) {
    Serial.println("Sensors: OK");
    logger.log("Sensors: OK");
  } else {
    Serial.println("Sensors: INIT ERROR");
    logger.log("Sensors: INIT ERROR");
  }
  bootMark("sensors", sensorReady ? "OK" : "error", stageStart);
  // 3. Инициализация сети (WEB и WiFi)
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("Starting Web...");
  
  // === ВАЖНО: Запускаем WebServer СРАЗУ (в AP режиме) ===
  // Web доступен по 192.168.4.1 даже до подключения к WiFi!
  stageStart = esp_timer_get_time();
  appNetwork.startWebServerEarly();
  Serial.println("[System] WebServer started (AP mode)");
  lcd.setCursor(0, 1); lcd.print("Web: 192.168.4.1");

  // === ПРИВЯЗЫВАЕМ processEngine ПЕРЕД ЗАПУСКОМ TASK ===
  // Это должно быть ДО startTask(), иначе processEngine = nullptr
  appNetwork.setEngine(&processEngine, &configManager);
  // =================================================
  
  // === ЗАПУСК NETWORK TASK НА CORE 0 ===
  appNetwork.startTask();
  Serial.println("[System] Network Task started on Core 0");
  // =================================

  delay(100);  // пауза для старта Core 0 задачи
  
  SystemConfig cfg = configManager.getConfig();
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("Connecting WiFi...");
  appNetwork.begin(cfg.chekwifi);

  // === B. ВЫВОД ИНФОРМАЦИИ О СЕТИ ===
  NetworkMode netMode = appNetwork.getNetworkMode();
  Serial.printf("[Cloud] Debug: netMode=%d, cloudUrl='%s', cloudKey='%s'\n", 
      (int)netMode, cfg.cloudUrl, cfg.cloudApiKey);
  
  if (netMode == NetworkMode::STA_MODE) {
      String ip = WiFi.localIP().toString();
      lcd.setCursor(0, 1); 
      lcd.print("IP: " + ip);
      Serial.print("System IP: "); Serial.println(ip);
      logger.log("WiFi Connected: " + ip);
      
      // === ИНИЦИАЛИЗАЦИЯ ОБЛАЧНОГО ПОДКЛЮЧЕНИЯ ===
      String cloudUrl = cfg.cloudUrl;
      String cloudKey = cfg.cloudApiKey;
      if (cloudUrl.length() > 0 && cloudKey.length() > 0) {
          cloudManager.begin(cloudUrl, cloudKey);
          cloudManager.onCommandReceived([](const String& command, const String& params) {
              auto sendCmd = [&](UiCommand cmd, int param = 0) {
                  CommandMessage msg = { cmd, param };
                  if (!enqueueCommand(msg)) {
                      Serial.printf("[CmdQueue] FULL! Dropped: %d\n", (int)cmd);
                  }
              };
              Serial.printf("[Cloud] Command: %s\n", command.c_str());
              if (command == "START_DIST") sendCmd(UiCommand::START_DIST);
              else if (command == "START_RECT") sendCmd(UiCommand::START_RECT);
              else if (command == "STOP") sendCmd(UiCommand::STOP_PROCESS);
              else if (command.indexOf("SENSOR_") == 0) {
                  UiCommand action;
                  int question = 0;
                  if (processEngine.decodeSensorAnswer(command, action, question))
                      sendCmd(action, question);
              }
              else if (command == "UP") sendCmd(UiCommand::UP);
              else if (command == "DOWN") sendCmd(UiCommand::DOWN);
              else if (command == "YES" || command == "DIALOG_YES") sendCmd(UiCommand::DIALOG_YES);
              else if (command == "NO" || command == "DIALOG_NO") sendCmd(UiCommand::DIALOG_NO);
              else if (command == "NEXT_STAGE") sendCmd(UiCommand::NEXT_STAGE);
          });
          logger.log("Cloud: Connected to " + cloudUrl);
      }
      // ==========================================
      
      delay(800);
  } 
  else if (netMode == NetworkMode::AP_MODE) {
      lcd.clear();
      lcd.setCursor(0, 0); lcd.print("AP: ");
      lcd.print(AP_SSID);
      lcd.setCursor(0, 1); lcd.print("IP: ");
      lcd.print(AP_IP_ADDR);
      Serial.println("[System] AP Mode active");
      Serial.print("[System] Connect to: "); Serial.println(AP_SSID);
      Serial.print("[System] Password: "); Serial.println(AP_PASS);
      Serial.print("[System] Web: http://"); Serial.println(AP_IP_ADDR);
      logger.log("AP Mode: " + String(AP_SSID));
      delay(800);
  } 
  else {
      lcd.setCursor(0, 1); lcd.print("OFFLINE Mode");
      Serial.println("[System] Full OFFLINE - LCD only");
      logger.log("Network: OFFLINE");
      delay(500);
  }
  bootMark("network", netMode == NetworkMode::STA_MODE ? "STA" : netMode == NetworkMode::AP_MODE ? "AP" : "offline", stageStart);
  // 5. Инициализация ProcessEngine (основная логика)
  stageStart = esp_timer_get_time();
  processEngine.begin(&lcd, &sensorAdapter, &outputManager, &configManager);
  bootMark("engine", "done", stageStart);

  
  // 6. Инициализация меню
  stageStart = esp_timer_get_time();
  mainMenu = new MainMenu(&lcd, &configManager, &currentState);
  distMenu = new DistMenu(&lcd, &configManager, &currentState, mainMenu);
  rectMenu = new RectMenu(&lcd, &configManager, &currentState, mainMenu);
  settingsMenu = new SettingsMenu(&lcd, &configManager, &currentState);
  sensorsMenu = new SensorsMenu(&lcd, &configManager, &currentState);
  bootMark("menu", "done", stageStart);


  // 7. Стартовый экран
  lcd.setCursor(0, 0);
  lcd.print("BUHLOWAR SYSTEM");
  lcd.setCursor(0, 1);
  lcd.print("ESP32 S3 ");
  delay(800);
  
  mainMenu->display();

  // 8. РАЗРЕШАЕМ ОБРАБОТКУ HTTP ЗАПРОСОВ
  // После этого NetworkTask может безопасно обрабатывать API handlers
  // (processEngine.begin() уже вызван, sensorAdapter != nullptr)
  appNetwork.setSystemReady(true);

  // ================================================================
  // 9. СТОРОЖЕВОЙ ТАЙМЕР loopTask (этап 2 аудита, фикс «зависание без перезагрузки»)
  // ----------------------------------------------------------------
  // Как это работает (для новичка): сторожевой таймер (Watchdog, «сторожевая
  // собака») — это таймер ESP32, который непрерывно тикает. Задача, за которой
  // он следит, обязана периодически его «кормить» (esp_task_wdt_reset). Если
  // кормления нет дольше таймаута — значит задача зависла (бесконечный цикл,
  // ожидание мёртвого датчика и т.п.) — и ESP32 перезагружается сама.
  // Подписываем loopTask (задачу, в которой крутится наш loop() на ядре 1):
  // сейчас зависание процесса никто не замечает — веб на ядре 0 продолжает
  // отвечать, а клапаны остаются в непредсказуемом состоянии.
  // Таймаут 30 с: самая длинная ЛЕГАЛЬНАЯ блокировка в loop() ≈1.5–2 с
  // (запись SD до ~1 с, сообщение в меню датчиков 1.5 с, прогрев при старте
  // процесса 1 с) — запас 15-кратный, ложных срабатываний не будет.
  // API различается между версиями ядра ESP32, поэтому выбор через #if.
  // ================================================================
  stageStart = esp_timer_get_time();
  const char* initialWdt = startLoopWatchdog();
  bootMark("WDT", initialWdt, stageStart);
  reportWatchdog(initialWdt);
}

// ================= ОСНОВНОЙ ЦИКЛ =================
void loop() {
  // Границы соседних участков совпадают, включая ожидание внутри вызовов.
  LoopTrace trace;
  trace.start = esp_timer_get_time();

  // Кормим сторожевого пса (этап 2): loop() жив и работает.
  // Вызывается каждый оборот — если loop() где-то зависнет, кормление
  // прекратится и через 30 с ESP32 перезагрузится (см. setup(), шаг 9).
  // Даже при ошибке настройки продолжаем обслуживать действующую подписку.
  static bool feeding = esp_task_wdt_status(nullptr) == ESP_OK;
  if (feeding && esp_task_wdt_reset() != ESP_OK) {
    feeding = esp_task_wdt_status(nullptr) == ESP_OK;
    if (strcmp(wdtState.load(), "RESET")) reportWatchdog("RESET");
  }
  trace.watchdog = esp_timer_get_time();
  // После первого ответа сервера сверяем часы раз в минуту.
  // Вычитание без знака сохраняет интервал при переполнении millis().
  static uint32_t lastRtcCheck = 0;
  const uint32_t rtcTick = millis();
  if (rtcAvailable && networkTimeReceived.load() && rtcTick - lastRtcCheck >= 60000UL) {
    lastRtcCheck = rtcTick;
    const DateTime reading = rtc.now();
    const int64_t utc = time(nullptr);
    const int64_t delta = utc - int64_t(reading.unixtime());
    // Не записываем при некорректном чтении или разнице ровно две секунды.
    if (reading.year() >= 2020 && reading.year() <= 2099 &&
        utc >= 1577836800LL && utc < 4102444800LL && (delta > 2 || delta < -2)) {
      rtc.adjust(DateTime(uint32_t(utc)));
      logger.log("RTC adjusted from network time (UTC)");
    }
  }


  trace.rtc = esp_timer_get_time();
  // === ВАЖНО: appNetwork.update() больше НЕ вызывается здесь! ===
  // Network Task запущен на Core 0 через startTask() в setup()
  // loop() работает на Core 1 и не блокируется Telegram
  // ===============================================================

  // 1. Обработка команд из очереди (AppNetwork → ProcessEngine)
  // Команды приходят из Network Task через FreeRTOS Queue
  CommandMessage msg;
  while (xQueueReceive(commandQueue, &msg, 0) == pdTRUE) {
      commandDequeued(msg);
      processEngine.executeQueued(msg);
  }

  trace.commands = esp_timer_get_time();
  // === ПЕРЕХОД AP→STA: инициализация CloudManager при фоновом подключении ===
  // Если WiFi подключился в фоне (после неудачного begin()), AppNetwork
  // устанавливает флаг switchedToSTA. Здесь мы инициализируем CloudManager,
  // который в setup() не был создан (т.к. тогда был AP_MODE).
  if (appNetwork.didSwitchToSTA()) {
      SystemConfig cfg = configManager.getConfig();
      String cloudUrl = cfg.cloudUrl;
      String cloudKey = cfg.cloudApiKey;
      if (cloudUrl.length() > 0 && cloudKey.length() > 0 && !cloudManager.isConfigured()) {
          cloudManager.begin(cloudUrl, cloudKey);
          cloudManager.onCommandReceived([](const String& command, const String& params) {
              auto sendCmd = [&](UiCommand cmd, int param = 0) {
                  CommandMessage msg = { cmd, param };
                  if (!enqueueCommand(msg)) {
                      Serial.printf("[CmdQueue] FULL! Dropped: %d\n", (int)cmd);
                  }
              };
              Serial.printf("[Cloud] Command: %s\n", command.c_str());
              if (command == "START_DIST") sendCmd(UiCommand::START_DIST);
              else if (command == "START_RECT") sendCmd(UiCommand::START_RECT);
              else if (command == "STOP") sendCmd(UiCommand::STOP_PROCESS);
              else if (command.indexOf("SENSOR_") == 0) {
                  UiCommand action;
                  int question = 0;
                  if (processEngine.decodeSensorAnswer(command, action, question))
                      sendCmd(action, question);
              }
              else if (command == "UP") sendCmd(UiCommand::UP);
              else if (command == "DOWN") sendCmd(UiCommand::DOWN);
              else if (command == "YES" || command == "DIALOG_YES") sendCmd(UiCommand::DIALOG_YES);
              else if (command == "NO" || command == "DIALOG_NO") sendCmd(UiCommand::DIALOG_NO);
              else if (command == "NEXT_STAGE") sendCmd(UiCommand::NEXT_STAGE);
          });
          Serial.println("[System] CloudManager initialized (background WiFi connect)");
          logger.log("Cloud: Initialized after background WiFi connect");
      }
  }
  // ==========================================================================

  trace.network = esp_timer_get_time();
  // 2. Потом ДВИЖОК (обработал команду, обновил температуры, сформировал строки line0-line3)
  processEngine.update();
  // Отложена только запись уже состоявшейся остановки, если память была занята.
  configManager.flushStoppedProcess();

  trace.engine = esp_timer_get_time();
  // 2.5 Облачная синхронизация
  // ----------------------------------------------------------------
  // ФИКС C3 (этап 2): сбор телеметрии НЕ чаще 1 раза в 2 секунды.
  // Как было: buildTelemetryJson() вызывался на КАЖДОМ обороте loop()
  // (сотни раз в секунду). Внутри она собирает JSON из ~40 строк через
  // String: каждый «+=» выделяет память в куче заново и копирует данные.
  // Тысячи аллокаций в секунду фрагментируют кучу — после часов/дней
  // работы это приводило к нестабильности. При этом CloudManager всё
  // равно отправляет данные раз в 2 секунды (telemetryIntervalMs = 2000),
  // т.е. собирать JSON чаще — чистый расход кучи без пользы.
  // ----------------------------------------------------------------
  static unsigned long lastTelemetryMs = 0; // Момент последнего сбора телеметрии (0 = ещё не собирали)
  if (cloudManager.isConfigured() && appNetwork.isOnline()
      && (millis() - lastTelemetryMs >= 2000)) {   // Прошло >= 2 секунд с прошлого сбора?
      lastTelemetryMs = millis();                  // Запоминаем момент текущего сбора
      String telemetry = appNetwork.buildTelemetryJson(); // Собираем JSON (~1КБ)
      if (telemetry.length()) cloudManager.update(telemetry);              // Кладём в буфер cloud-задаче + читаем очереди команд/настроек
  }

  trace.cloud = esp_timer_get_time();
  // 3. Синхронизация Web -> LCD (переключение меню)
  
  // === Обновление символа сети на LCD (ВСЕГДА, не только при процессе) ===
  // Без этого при фоновом переходе AP→STA символ 'A' на LCD не менялся на 'W'
  static char lastNetSymbol = 0;
  char currentNetSymbol = appNetwork.getNetworkSymbol();
  if (currentNetSymbol != lastNetSymbol) {
      lastNetSymbol = currentNetSymbol;
      processEngine.updateNetworkStatus(currentNetSymbol);
      Serial.printf("[System] Network symbol changed: %c\n", currentNetSymbol);
  }
  // =====================================================================

  static bool wasRunning = false; // Запоминаем, работал ли процесс
  static String lastStageName = "";
  bool refreshRect = false;
  
  if (processEngine.isProcessRunning()) {
     processEngine.updateNetworkStatus(appNetwork.getNetworkSymbol());  // 'W' / 'A' / 'X'
     
     const SystemStatus& status = processEngine.getStatus();
     
     // === ЛОГИКА СТАРТА (Edge Trigger) ===
     if (!wasRunning) {
         wasRunning = true;
         
         ProcessType pt = processEngine.getActiveProcessType();
         
         if (pt == PROCESS_DIST) {
             currentState = STATE_DIST_MENU;
             if (distMenu) {
                 // В DIST ВСЕГДА сначала показываем WATER TEST, чтобы работали кнопки
                 distMenu->setState(DIST_WATER_TEST);
                 distMenu->display();
             }
         } 
         else if (pt == PROCESS_RECT) {
             currentState = STATE_RECT_MENU;
             if (rectMenu) {
                 // В RECT проверяем этап
                 if (status.stageName == "WATER_TEST") {
                     rectMenu->setState(RECT_WATER_TEST);
                 } else {
                     rectMenu->setState(RECT_PROCESS_SCREEN);
                 }
                 rectMenu->display();
             }
         }
     }
     // === ЛОГИКА ПЕРЕХОДА НА VALVE_CAL / SET_PW_AS ===
     if (processEngine.getActiveProcessType() == PROCESS_RECT && rectMenu &&
         lastStageName != status.stageName) {
         // Кнопки принадлежат специальному экрану и после перехода с веба.
         if (status.stageName == "VALVE_CAL" || status.stageName == "SET_PW_AS") {
             currentState = STATE_RECT_MENU;
             rectMenu->setState(RECT_PROCESS_SCREEN);
         } else if (currentState == STATE_RECT_MENU) {
             refreshRect = rectMenu->getState() == RECT_PROCESS_SCREEN ||
                           rectMenu->getState() == RECT_WATER_TEST;
         }
     }

     // Запоминаем текущий этап для следующего цикла
     lastStageName = status.stageName;
  } else {
     // === ЛОГИКА ОСТАНОВКИ ===
     if (wasRunning) {
         wasRunning = false;
         lastStageName = "";  // Сброс при остановке
         
         // Возвращаемся в меню ТОГО процесса, который был активен
         if (currentState == STATE_DIST_MENU && distMenu) {
             distMenu->setState(DIST_MAIN_MENU); 
             distMenu->display();
             Serial.println("[System] DIST stopped. Returning to menu.");
         } 
         else if (currentState == STATE_RECT_MENU && rectMenu) {
             rectMenu->setState(RECT_MAIN_MENU);
             rectMenu->display();
             Serial.println("[System] RECT stopped. Returning to menu.");
         }
     }
  }
  

  trace.lcd = esp_timer_get_time();
  // 5. Датчики (не критично, можно и тут)
  sensorAdapter.update();
  
  trace.sensors = esp_timer_get_time();
  // 6. Кнопки
  const bool sensorWasVisible = sensorLossLcd.visible();
  checkButtons();
  showConfigReview();
  
    // 7. Обновление экрана по таймеру (500ms - баланс между отзывчивостью и нагрузкой)
  trace.buttons = esp_timer_get_time();
  static unsigned long lastUpdate = 0;
  // После ответа сразу возвращаем актуальный экран. Мастер клапанов и меню
  // мощности восстанавливаются отдельно и не должны затираться обычным меню.
  if (!sensorLossLcd.visible() && (refreshRect || sensorWasVisible || millis() - lastUpdate > 500)) {
    lastUpdate = millis();
    
    // === ВАЖНО: Блокируем обновление RectMenu на этапе SET_PW_AS ===
    // Иначе он затирает экран меню SetPwAsMenu
    bool skipRectUpdate = false;
    if (currentState == STATE_RECT_MENU && rectMenu) {
        const SystemStatus& status = processEngine.getStatus();
        // Проверяем оба варианта написания (на всякий случай)
        if (status.stageName == "SET PW & AS" || status.stageName == "SET_PW_AS" || status.stageName == "VALVE_CAL") {
            skipRectUpdate = true;
        }
    }
    
    if (currentState == STATE_DIST_MENU && distMenu) {
      distMenu->update();
    }
    // Обновляем RectMenu только если разрешено
    if (currentState == STATE_RECT_MENU && rectMenu && !skipRectUpdate) {
      rectMenu->update();
    }
    if (currentState == STATE_SENSORS_MENU && sensorsMenu) {
      sensorsMenu->update();
    }
  }
  
  // === ДИАГНОСТИКА: время выполнения loop ===
  trace.end = esp_timer_get_time();
  const bool report = loopStats.observe(trace);
  if (loopStats.peakUs > peakLoopUs.load()) peakLoopUs.store(loopStats.peakUs);

  // Передаём строки по одной при наличии места. Не ждём UART и не обращаемся к SD.
  static char detail[2][144];
  static uint8_t nextLine = 2;
  if (nextLine < 2) {
    const size_t length = strlen(detail[nextLine]);
    if (Serial.availableForWrite() >= int(length)) {
      Serial.write(reinterpret_cast<const uint8_t*>(detail[nextLine]), length);
      ++nextLine;
    }
  } else if (report && Serial.availableForWrite() >= 80) {
    const LoopBreakdown& t = loopStats.longest;
    // Одинаковая метка начала связывает строки при выводе из разных задач.
    snprintf(detail[0], sizeof(detail[0]),
             "[PART] ms=%llu us: wdt=%u rtc=%u cmd=%u net=%u engine=%u\n",
             t.startMs, t.wdt, t.rtc, t.cmd, t.net, t.engine);
    snprintf(detail[1], sizeof(detail[1]),
             "[PART] ms=%llu us: cloud=%u lcd=%u sensors=%u buttons=%u menu=%u\n",
             t.startMs, t.cloud, t.lcd, t.sensors, t.buttons, t.menu);
    Serial.printf("[LOOP] slow=%u window=%u us max=%u us\n",
                  loopStats.slow, loopStats.pendingMax, loopStats.peakUs);
    nextLine = 0;
    loopStats.pendingMax = 0;
  }
}

// ================= ПРОВЕРКА КНОПОК =================
void checkButtons() {
  static unsigned long lastPress = 0;
  unsigned long currentTime = millis();
  // ОК срабатывает один раз. Отпускание отслеживаем даже во время паузы между нажатиями.
  static bool okLocked = false;
  static bool releasing = false;
  static unsigned long releasedAt = 0;
  const bool okDown = digitalRead(BUTTON_SET_PIN) == LOW;
  if (okDown) {
    releasing = false;
  } else if (okLocked) {
    if (!releasing) {
      releasedAt = currentTime;
      releasing = true;
    } else if (currentTime - releasedAt >= DEBOUNCE_DELAY) {
      okLocked = false;
    }
  }
  // Обрабатываем потерю раньше других диалогов, но не прерываем основной цикл.
  if (sensorLossLcd.update(processEngine, lcd, currentTime)) return;
  if (currentTime - lastPress < DEBOUNCE_DELAY) return;
  
  if (digitalRead(BUTTON_UP_PIN) == LOW) { lastPress = currentTime; handleUpButton(); }
  if (digitalRead(BUTTON_DOWN_PIN) == LOW) { lastPress = currentTime; handleDownButton(); }
  if (okDown && !okLocked) {
    okLocked = true;
    lastPress = currentTime;
    handleSetButton();
  }
  if (digitalRead(BUTTON_BACK_PIN) == LOW) { lastPress = currentTime; handleBackButton(); }
}

// ================= ОБРАБОТЧИКИ КНОПОК =================
void handleUpButton() {
  const SystemStatus& status = processEngine.getStatus();
  bool isProcessScreen = false;
  if (currentState == STATE_DIST_MENU && distMenu && distMenu->getState() == DIST_PROCESS_SCREEN) isProcessScreen = true;
  if (currentState == STATE_RECT_MENU && rectMenu && rectMenu->getState() == RECT_PROCESS_SCREEN) isProcessScreen = true;
  
  // === ВАЖНО: VALVE_CAL и SET_PW_AS всегда передают управление в ProcessEngine ===
  if (status.stageName == "VALVE_CAL" || status.stageName == "SET_PW_AS") {
      isProcessScreen = true;
  }

  if (processEngine.isProcessRunning() && isProcessScreen) {
      if (status.stageName == "VALVE_CAL" || status.stageName == "SET_PW_AS") {
          processEngine.handleUiUp();
          return;
      }
  }
  switch(currentState) {
    case STATE_MAIN_MENU: if (mainMenu) mainMenu->handleUpButton(); break;
    case STATE_DIST_MENU: if (distMenu) distMenu->handleUpButton(); break;
    case STATE_RECT_MENU: if (rectMenu) rectMenu->handleUpButton(); break;
    case STATE_SETTINGS_MENU: if (settingsMenu) settingsMenu->handleUpButton(); break;
    case STATE_SENSORS_MENU: if (sensorsMenu) sensorsMenu->handleUpButton(); break;
    default: break;
  }
}

void handleDownButton() {
  const SystemStatus& status = processEngine.getStatus();
  bool isProcessScreen = false;
  if (currentState == STATE_DIST_MENU && distMenu && distMenu->getState() == DIST_PROCESS_SCREEN) isProcessScreen = true;
  if (currentState == STATE_RECT_MENU && rectMenu && rectMenu->getState() == RECT_PROCESS_SCREEN) isProcessScreen = true;
  
  // === ВАЖНО: VALVE_CAL и SET_PW_AS всегда передают управление в ProcessEngine ===
  if (status.stageName == "VALVE_CAL" || status.stageName == "SET_PW_AS") {
      isProcessScreen = true;
  }

  if (processEngine.isProcessRunning() && isProcessScreen) {
      if (status.stageName == "VALVE_CAL" || status.stageName == "SET_PW_AS") {
          processEngine.handleUiDown();
          return;
      }
  }
  switch(currentState) {
    case STATE_MAIN_MENU: if (mainMenu) mainMenu->handleDownButton(); break;
    case STATE_DIST_MENU: if (distMenu) distMenu->handleDownButton(); break;
    case STATE_RECT_MENU: if (rectMenu) rectMenu->handleDownButton(); break;
    case STATE_SETTINGS_MENU: if (settingsMenu) settingsMenu->handleDownButton(); break;
    case STATE_SENSORS_MENU: if (sensorsMenu) sensorsMenu->handleDownButton(); break;
    default: break;
  }
}

void handleSetButton() {
  const SystemStatus& status = processEngine.getStatus();
  bool isProcessScreen = false;
  if (currentState == STATE_DIST_MENU && distMenu && distMenu->getState() == DIST_PROCESS_SCREEN) isProcessScreen = true;
  if (currentState == STATE_RECT_MENU && rectMenu && rectMenu->getState() == RECT_PROCESS_SCREEN) isProcessScreen = true;
  
  // === ВАЖНО: VALVE_CAL и SET_PW_AS всегда передают управление в ProcessEngine ===
  // Даже если rectMenu->state не RECT_PROCESS_SCREEN
  if (status.stageName == "VALVE_CAL" || status.stageName == "SET_PW_AS") {
      isProcessScreen = true;
  }

  if (processEngine.isProcessRunning() && isProcessScreen) {
      // VALVE_CAL, SET_PW_AS - свои меню, GOLOVY_OK - диалог подтверждения
      if (status.stageName == "VALVE_CAL" || status.stageName == "SET_PW_AS" || status.stageName == "GOLOVY_OK") {
          processEngine.handleUiSet();
          return;
      }
  }
  switch(currentState) {
    case STATE_MAIN_MENU:
      if (mainMenu) mainMenu->handleSetButton();
      // Первый кадр настроек без входа в редактирование.
      if (currentState == STATE_SETTINGS_MENU && settingsMenu) settingsMenu->display();
      break;
    case STATE_DIST_MENU: 
      if (distMenu) distMenu->handleSetButton(); 
      break;
    case STATE_RECT_MENU: 
      if (rectMenu) rectMenu->handleSetButton(); 
      break;
    case STATE_SETTINGS_MENU: 
      if (settingsMenu) settingsMenu->handleSetButton(); 
      break;
    case STATE_SENSORS_MENU: 
      if (sensorsMenu) sensorsMenu->handleSetButton(); 
      break;
    default: break;
  }
}

void handleBackButton() {
  // Особый случай: WATER_TEST
  // Если процесс запущен и мы на этапе WATER_TEST, Back должен отменить процесс.
  const SystemStatus& status = processEngine.getStatus();
  
  // Проверяем, находимся ли мы в контексте экрана процесса
  bool isProcessScreen = false;
  if (currentState == STATE_DIST_MENU && distMenu && distMenu->getState() == DIST_PROCESS_SCREEN) isProcessScreen = true;
  if (currentState == STATE_RECT_MENU && rectMenu && rectMenu->getState() == RECT_PROCESS_SCREEN) isProcessScreen = true;
  
  // === ВАЖНО: VALVE_CAL и SET_PW_AS всегда передают управление в ProcessEngine ===
  if (status.stageName == "VALVE_CAL" || status.stageName == "SET_PW_AS") {
      isProcessScreen = true;
  }

  if (processEngine.isProcessRunning() && isProcessScreen) {
      // Если это этап с диалогом -> передаем движку
      if (status.stageName == "WATER_TEST" || status.stageName == "REPLACEMENT" || 
          status.stageName == "VALVE_CAL" || status.stageName == "SET_PW_AS") {
          processEngine.handleUiBack();
          return;
      }
      // Если это обычный этап (RAZGON, OTBOR, TELO) -> просто выходим в меню, процесс продолжает работать
  }

  // Стандартная логика меню
  switch(currentState) {
    case STATE_MAIN_MENU: if (mainMenu) mainMenu->handleBackButton(); break;
    case STATE_DIST_MENU:
      if (distMenu) { distMenu->handleBackButton(); if (currentState == STATE_MAIN_MENU && mainMenu) mainMenu->display(); }
      break;
    case STATE_RECT_MENU:
      if (rectMenu) { rectMenu->handleBackButton(); if (currentState == STATE_MAIN_MENU && mainMenu) mainMenu->display(); }
      break;
    case STATE_SETTINGS_MENU:
      if (settingsMenu) { settingsMenu->handleBackButton(); if (currentState == STATE_MAIN_MENU && mainMenu) mainMenu->display(); }
      break;
    case STATE_SENSORS_MENU:
      if (sensorsMenu) { sensorsMenu->handleBackButton(); if (currentState == STATE_MAIN_MENU && mainMenu) mainMenu->display(); }
      break;
    default: break;
  }
}
