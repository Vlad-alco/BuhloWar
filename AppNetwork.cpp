#include "AppNetwork.h"
#include "SettingsUpdate.h"
#include <atomic>
#include <esp_timer.h>
extern std::atomic<const char*> wdtState;
extern std::atomic<uint32_t> peakLoopUs;

// Одинаковая диагностика для местного и облачного просмотра.
static void appendRunDiagnostics(String& json) {
    json += "\"wdt\":\"";
    json += wdtState.load();
    json += "\",\"uptimeSec\":" + String(uint32_t(esp_timer_get_time() / 1000000));
    json += ",\"maxLoopMs\":" + String(peakLoopUs.load() / 1000.0, 3);
    json += ",\"heapKiB\":" + String(ESP.getFreeHeap() / 1024) + ",";
}

#include "config.h"
// Подключаем ProcessEngine, чтобы брать из него данные
#include "ProcessEngine.h"
#include "LocalReceipts.h"
#include "preferences.h"
#include "SDLogger.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include "SensorManager.h"
// Подключаем внешний объект логера
extern SDLogger logger;
// Внешний мьютекс для SD карты (создаётся в .ino)
extern SemaphoreHandle_t sdMutex;
// Внешняя очередь команд (создаётся в .ino)
extern QueueHandle_t commandQueue;

// === ИНИЦИАЛИЗАЦИЯ SD КАРТЫ (отдельная функция) ===
bool AppNetwork::initSD() {
    SPI.begin(SD_SPI_SCK, SD_SPI_MISO, SD_SPI_MOSI, SD_SPI_CS);
    Serial.println("[NetMgr] Mounting SD Card...");

    if(!SD.begin(SD_SPI_CS)) {
        Serial.println("[NetMgr] SD Card Mount FAILED!");
        sdInitialized = false;
        return false;
    }

    Serial.println("[NetMgr] SD Card Mounted OK.");
    sdInitialized = true;
    return true;
}

// === РАННИЙ ЗАПУСК WEBSERVER (В AP РЕЖИМЕ) ===
// Вызывается сразу после initSD() в setup()
// WebServer доступен по 192.168.4.1 даже до подключения к WiFi
void AppNetwork::startWebServerEarly() {
    if (webServerStarted) return;  // Уже запущен
    
    // Запускаем AP режим для раннего доступа к Web
    Serial.println("[NetMgr] Starting AP mode for early Web access...");
    
    IPAddress local_IP(192, 168, 4, 1);
    IPAddress gateway(192, 168, 4, 1);
    IPAddress subnet(255, 255, 255, 0);
    
    if (!WiFi.softAPConfig(local_IP, gateway, subnet)) {
        Serial.println("[NetMgr] AP Config FAILED!");
        return;
    }
    
    if (!WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL)) {
        Serial.println("[NetMgr] AP Start FAILED!");
        return;
    }
    
    // Запускаем DNS сервер (Captive Portal)
    if (dnsServer) {
        dnsServer->stop();
        delete dnsServer;
    }
    dnsServer = new DNSServer();
    dnsServer->start(53, "*", WiFi.softAPIP());
    
    // Создаём и настраиваем WebServer
    if (server) {
        server->stop();
        delete server;
    }
    server = new WebServer(80);
    
    // Регистрируем обработчики API
    server->on("/api/status", [this]() { handleApiStatus(); });
    server->on("/api/command", HTTP_POST, [this]() { handleApiCommand(); });
    server->on("/api/initial-review", HTTP_POST, [this]() { handleInitialReview(); });
    server->on("/api/settings", HTTP_POST, [this]() { handleApiSettings(); });
    server->on("/api/saveprofile", HTTP_POST, [this]() { handleSaveProfile(); });
    server->on("/api/listprofiles", HTTP_GET, [this]() { handleListProfiles(); });
    server->on("/api/loadprofile", HTTP_POST, [this]() { handleLoadProfile(); });
    server->on("/api/logs", HTTP_GET, [this]() {
        String logContent = logger.readLastLog();
        // Сессия 41: charset=utf-8 обязателен — кнопка «ПОЛНЫЙ ЛОГ» открывает
        // ответ как отдельный документ в новой вкладке браузера, где нет
        // <meta charset>. Без charset браузер угадывает кодировку (в русской
        // Windows — windows-1251) и UTF-8-кириллица превращается в
        // кракозябры. Тело ответа не меняется, только заголовок.
        server->send(200, "text/plain; charset=utf-8", logContent);
    });

    // С45-2 (Этап 6 шаг 6.3): отчёты о перегонках — список и отдача файлов с SD.
    // Регистрируются ДО serveStatic("/"), как остальные /api/* — WebServer
    // перебирает обработчики в порядке регистрации, и статика с корнем "/"
    // не должна перехватить эти адреса.
    server->on("/api/reports", HTTP_GET, [this]() { handleApiReports(); });
    server->on("/report", HTTP_GET, [this]() { handleReportFile(); });

    // С49-2 (Л-3а): полный экспорт журнала — ВЕСЬ файл /system.log файлом на
    // скачивание (кнопка «СКАЧАТЬ ЛОГ» в панели ЛОГИ). /api/logs показывает
    // только окно ~16 КБ (readLastLog), а файл ротацией ограничен 100 КБ —
    // при разборе прогона начало событий терялось. Регистрация до
    // serveStatic("/"), как у остальных /api/*.
    server->on("/api/logfile", HTTP_GET, [this]() { handleApiLogFile(); });

    // Главная страница
    // sdMutex НЕ используется: serveStatic() (строка ниже) тоже читает SD
    // без мьютекса и работает стабильно. Мьютекс нужен только для записи
    // (logger.log на Core 1). Чтение — thread-safe на уровне ESP32 SD библиотеки.
    server->on("/", HTTP_GET, [this]() {
        // SD.open с retry
        File file;
        for (int retry = 0; retry < 3; retry++) {
            file = SD.open("/www/index.html", "r");
            if (file) break;
            delay(10);
        }
        
        if (file) {
            server->streamFile(file, "text/html");
            file.close();
        } else {
            server->send(404, "text/plain", "File Not Found: index.html");
        }
    });

    // Статика с кешированием
    server->serveStatic("/", SD, "/www/", "max-age=86400");

    server->onNotFound([this]() {
        server->send(404, "text/plain", "Not Found");
    });
    
    server->begin();
    webServerStarted = true;
    networkMode = NetworkMode::AP_MODE;
    
    Serial.println("[NetMgr] WebServer started (AP mode, IP: 192.168.4.1)");
    Serial.println("[NetMgr] Connect to WiFi: " + String(AP_SSID));
    logger.log("WebServer: AP mode started");
}

// === ОСНОВНАЯ ИНИЦИАЛИЗАЦИЯ (БЕЗ БЛОКИРОВКИ) ===
void AppNetwork::begin(int checkIntervalMinutes) {
    // А17. Начальный интервал используется до подключения менеджера настроек.
    checkIntervalMinutes = SettingRanges::wifiCheck.bounded(checkIntervalMinutes);
    checkIntervalMs = checkIntervalMinutes * 60000;
    Serial.printf("[NetMgr] Check interval: %d min (%d ms)\n", checkIntervalMinutes, checkIntervalMs);

    // 1. SD карта уже инициализирована (initSD вызван раньше)
    if (!sdInitialized) {
        Serial.println("[NetMgr] SD not initialized! Cannot load WiFi config.");
        return;
    }

    // 2. Чтение конфигурации WiFi
    if (!loadConfigFromSD()) {
        Serial.println("[NetMgr] WiFi config not found. AP mode only.");
        return;
    }
    
    // 3. WebServer должен быть уже запущен через startWebServerEarly()
    if (!webServerStarted) {
        Serial.println("[NetMgr] WARNING: WebServer not started! Call startWebServerEarly() first.");
        startWebServerEarly();
    }
    
    // 4. Пробуем подключиться к WiFi (с повторными попытками)
    Serial.println("[NetMgr] Trying to connect to WiFi...");
    
    // === Увеличенный таймаут для холодного старта ===
    // При Power On WiFi радио требует больше времени на инициализацию
    // 3 попытки по 5 сек = до 15 сек максимум
    // При подключении к новой точке доступа ESP32 может требовать больше времени
    // Переменная для логирования — какой SSID реально подключился
    String connectedSSID = ssid1;

    bool connected = false;
    // === Попытка подключения к SSID1 ===
    for (int attempt = 0; attempt < 3 && !connected; attempt++) {
        Serial.printf("[NetMgr] WiFi connect attempt %d/3 (SSID1: %s)\n", attempt + 1, ssid1.c_str());

        // === Безопасный сброс WiFi перед новой попыткой ===
        // disconnect(false) — отключиться от STA, но НЕ выключать WiFi радио.
        // disconnect(true) ВЫКЛЮЧАЕТ WiFi полностью (WIFI_OFF), что УБИВАЕТ AP режим,
        // который уже запущен через startWebServerEarly(). WebServer и DNS при этом
        // остаются привязаны к несуществующему интерфейсу → Kernel Panic при обращении.
        // WiFi.mode(WIFI_AP_STA) — гарантирует dual режим (AP+STA), AP остаётся живым.
        WiFi.disconnect(false);
        WiFi.mode(WIFI_AP_STA);
        delay(100);  // Короткая пауза для применения режима

        WiFi.begin(ssid1.c_str(), pass1.c_str());
        
        int tries = 0;
        while (WiFi.status() != WL_CONNECTED && tries < 50) {  // 5 сек на попытку
            delay(100);
            if (server && systemReady) server->handleClient();
            yield();
            tries++;
        }
        
        if (WiFi.status() == WL_CONNECTED) {
            connected = true;
        }
    }

    // === Попытка подключения к SSID2 (если SSID1 не удалось и SSID2 задан) ===
    if (!connected && ssid2.length() > 0) {
        Serial.printf("[NetMgr] SSID1 failed. Trying SSID2: %s\n", ssid2.c_str());
        connectedSSID = ssid2;  // Запоминаем для логирования

        for (int attempt = 0; attempt < 3 && !connected; attempt++) {
            Serial.printf("[NetMgr] WiFi connect attempt %d/3 (SSID2: %s)\n", attempt + 1, ssid2.c_str());

            // Безопасный сброс перед переключением на другую сеть
            WiFi.disconnect(false);
            WiFi.mode(WIFI_AP_STA);
            delay(100);

            WiFi.begin(ssid2.c_str(), pass2.c_str());
            
            int tries = 0;
            while (WiFi.status() != WL_CONNECTED && tries < 50) {  // 5 сек на попытку
                delay(100);
                if (server && systemReady) server->handleClient();
                yield();
                tries++;
            }
            
            if (WiFi.status() == WL_CONNECTED) {
                connected = true;
            }
        }
    }
    
    if (WiFi.status() == WL_CONNECTED) {
        wifiConnected = true;
        networkMode = NetworkMode::STA_MODE;
        
        // === ВАЖНО: НЕ отключаем AP режим! ===
        // Двойной режим (AP+STA) обеспечивает无缝 переход
        // 192.168.4.1 всегда доступен, 192.168.1.x когда WiFi подключен
        // Это решает проблему долгой загрузки при переключении
        Serial.println("[NetMgr] WiFi connected! (AP+STA dual mode)");
        
        Serial.print("[NetMgr] STA IP: "); Serial.println(WiFi.localIP());
        Serial.print("[NetMgr] AP IP: "); Serial.println(WiFi.softAPIP());
        logger.log("WiFi: Connected to " + connectedSSID + " (dual mode)");
        
        // Проверяем интернет (неблокирующе)
        online = checkInternet();
        
        if (online) {
            // Telegram ОТКЛЮЧЁН — не инициализируем
            // client.setCACert(TELEGRAM_CERTIFICATE_ROOT);
            // if (tgToken.length() > 0) { bot = new UniversalTelegramBot(tgToken, client); }
            
            // NTP синхронизация (неблокирующе)
            syncNTP();
            
            Serial.println("[NetMgr] Internet OK. NTP enabled.");
            
            // Telegram disabled
            // String msg = "System " + String(FIRMWARE_VERSION) + " started. IP: " + WiFi.localIP().toString();
            // queueMessage(msg);
        } else {
            Serial.println("[NetMgr] No internet. Web only mode.");
        }
        
        logger.log("Network: STA mode, IP: " + WiFi.localIP().toString());
        
    } else {
        // WiFi не подключился - остаёмся в AP режиме (Web уже работает!)
        Serial.println("[NetMgr] WiFi connection failed. Staying in AP mode.");
        Serial.println("[NetMgr] Web interface: http://192.168.4.1");
        logger.log("WiFi: Connection failed, AP mode");
        // WebServer уже работает в AP режиме!
    }
    
    networkInitialized = true;
}

// === ПОШАГОВЫЙ РЕКОННЕКТ (Причина №2) ===
// startReconnect() — инициализация переменных для пошагового реконнекта.
// Вызывается один раз, когда решено начинать попытки подключения.
void AppNetwork::startReconnect() {
    reconnecting = true;
    reconnectAttempt = 0;
    reconnectSSID = 1;  // Начинаем с первой сети
    Serial.println("[NetMgr] Starting incremental reconnect (SSID1, attempt 1)...");
}

// tryReconnectOnce() — делает ровно 1 попытку подключения к текущей SSID.
// Блокировка: максимум ~1.5 сек (15 итераций × 100мс).
// Возвращает true если подключился, false если нет.
bool AppNetwork::tryReconnectOnce() {
    // Определяем, какую сеть пробуем в этой попытке
    const String& ssid = (reconnectSSID == 1) ? ssid1 : ssid2;
    const String& pass = (reconnectSSID == 1) ? pass1 : pass2;

    Serial.printf("[NetMgr] Reconnect try: %s (attempt %d/3)\n",
                  reconnectSSID == 1 ? "SSID1" : "SSID2", reconnectAttempt + 1);

    WiFi.begin(ssid.c_str(), pass.c_str());

    // Ждём подключения: 15 итераций × 100мс = 1.5 сек максимум
    int tries = 0;
    while (WiFi.status() != WL_CONNECTED && tries < 15) {
        delay(100);
        // handleClient каждые 5 итераций (500мс) — WebServer не теряет отзывчивость
        if (tries % 5 == 0 && server && systemReady) server->handleClient();
        yield();
        tries++;
    }

    if (WiFi.status() == WL_CONNECTED) {
        wifiConnected = true;
        return true;
    }

    // Не подключилось — продвигаем счётчик
    reconnectAttempt++;

    if (reconnectAttempt >= 3) {
        // 3 попытки текущей SSID исчерпаны
        reconnectAttempt = 0;
        if (reconnectSSID == 1 && ssid2.length() > 0) {
            // Переходим ко второй SSID
            reconnectSSID = 2;
            Serial.println("[NetMgr] SSID1 exhausted. Switching to SSID2.");
        } else {
            // Все сети исчерпаны — реконнект провален
            Serial.println("[NetMgr] All reconnect attempts failed. Switching to AP...");
            resetReconnect();
            wifiLostTime = 0;
            if (startAPMode()) {
                networkMode = NetworkMode::AP_MODE;
            } else {
                networkMode = NetworkMode::OFFLINE;
            }
        }
    }
    return false;
}

// resetReconnect() — сброс всех переменных пошагового реконнекта.
// Вызывается при успешном подключении или при полном отказе (переход в AP/OFFLINE).
void AppNetwork::resetReconnect() {
    reconnecting = false;
    reconnectAttempt = 0;
    reconnectSSID = 1;
}

// === АСИНХРОННАЯ ПЕРЕПОДКЛЮЧЕННАЯ К WIFI (начальное подключение при старте) ===
// Вызывается из beginNetwork() один раз при запуске системы.
// Здесь блокировка допустима — WebServer ещё не обрабатывает пользовательские запросы
// (systemReady = false, API handlers заблокированы).
bool AppNetwork::connectToWiFi() {
    // Пробуем первую сеть (до 3 раз, 15 итераций × 100мс = 1.5 сек на попытку)
    for (int i = 0; i < 3; i++) {
        Serial.printf("[NetMgr] Try %s (Attempt %d)\n", ssid1.c_str(), i+1);
        WiFi.begin(ssid1.c_str(), pass1.c_str());
        
        int tries = 0;
        while (WiFi.status() != WL_CONNECTED && tries < 15) {
            delay(100);
            // handleClient каждые 5 итераций — WebServer не подвисает
            if (tries % 5 == 0 && server && systemReady) server->handleClient();
            yield();
            tries++;
        }
        
        if (WiFi.status() == WL_CONNECTED) return true;
        if (server && systemReady) server->handleClient();
        yield();
    }
    
    // Пробуем вторую сеть
    if (ssid2.length() > 0) {
        for (int i = 0; i < 3; i++) {
            Serial.printf("[NetMgr] Try %s (Attempt %d)\n", ssid2.c_str(), i+1);
            WiFi.begin(ssid2.c_str(), pass2.c_str());
            
            int tries = 0;
            while (WiFi.status() != WL_CONNECTED && tries < 15) {
                delay(100);
                if (tries % 5 == 0 && server && systemReady) server->handleClient();
                yield();
                tries++;
            }
            
            if (WiFi.status() == WL_CONNECTED) return true;
            if (server && systemReady) server->handleClient();
            yield();
        }
    }
    
    return false;
}

// === ЗАПУСК ТОЧКИ ДОСТУПА (AP MODE) ===
bool AppNetwork::startAPMode() {
    Serial.println("[NetMgr] Starting AP Mode...");
    Serial.print("[NetMgr] SSID: "); Serial.println(AP_SSID);
    Serial.print("[NetMgr] IP: "); Serial.println(AP_IP_ADDR);
    
    // Настройка IP адреса
    IPAddress local_IP(192, 168, 4, 1);
    IPAddress gateway(192, 168, 4, 1);
    IPAddress subnet(255, 255, 255, 0);
    
    if (!WiFi.softAPConfig(local_IP, gateway, subnet)) {
        Serial.println("[NetMgr] AP Config FAILED!");
        return false;
    }
    
    // Запуск точки доступа
    if (!WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL)) {
        Serial.println("[NetMgr] AP Start FAILED!");
        return false;
    }
    
    Serial.println("[NetMgr] AP Mode started successfully!");
    
    // DNS сервер (Captive Portal)
    if (dnsServer) {
        dnsServer->stop();
        delete dnsServer;
    }
    dnsServer = new DNSServer();
    dnsServer->start(53, "*", WiFi.softAPIP());
    Serial.println("[NetMgr] DNS Server started (Captive Portal)");
    
    // WebServer должен быть уже запущен через startWebServerEarly()
    if (!webServerStarted) {
        Serial.println("[NetMgr] ERROR: WebServer not started!");
        return false;
    }
    
    logger.log("Network: AP Mode");
    return true;
}

// === ПОЛУЧЕНИЕ РЕЖИМА СЕТИ ===
NetworkMode AppNetwork::getNetworkMode() {
    return networkMode;
}

// === ФЛАГ ПЕРЕХОДА AP→STA (сбрасывается после чтения) ===
bool AppNetwork::didSwitchToSTA() {
    if (switchedToSTA) {
        switchedToSTA = false;  // Сброс после чтения
        return true;
    }
    return false;
}

// === СИМВОЛ СЕТИ ДЛЯ LCD ===
char AppNetwork::getNetworkSymbol() {
    switch (networkMode) {
        case NetworkMode::STA_MODE: return 'W';
        case NetworkMode::AP_MODE:  return 'A';
        default:                    return 'X';
    }
}


void AppNetwork::setEngine(ProcessEngine* engine, ConfigManager* cfgMgr) {
    this->processEngine = engine;
    this->configManager = cfgMgr;
}

void AppNetwork::setSystemReady(bool ready) {
    systemReady = ready;
    if (ready) {
        Serial.println("[NetMgr] System ready — API handlers enabled");
    }
}


void AppNetwork::update() {
    // За проход обрабатываем одно событие, команды управления не ждут записи на SD.
    if (processEngine) processEngine->flushSensorEvent();
    if (!server) return; 
    unsigned long now = millis();
    
    // === ЗАЩИТА: не обрабатываем HTTP до полной инициализации системы ===
    // Без этого processEngine->getSensorData() крашит (sensorAdapter = nullptr)
    // Время window: между startTask() и processEngine.begin() (~1-2 сек при загрузке)
    // =========================================================================
    if (!systemReady) {
        return;  // Браузер подождёт, запрос обработается после systemReady
    }
    
    // === ДИАГНОСТИКА ПАМЯТИ (каждые 5 минут) ===
    static unsigned long lastMemCheck = 0;
    if (now - lastMemCheck > 300000) {
        lastMemCheck = now;
        Serial.printf("[MEM] Free heap: %u bytes\n", ESP.getFreeHeap());
    }
    // ===========================================
    
    // === ПЕРВЫМ ДЕЛОМ: WebServer (самый приоритетный!) ===
    server->handleClient();
    
    // === DNS SERVER (всегда, если активен) ===
    // В dual mode (AP+STA) DNS нужен для AP интерфейса
    // 3 итерации вместо 10 — достаточно для отзывчивости, не перегружает CPU
    if (dnsServer) {
        for (int i = 0; i < 3; i++) {
            dnsServer->processNextRequest();
        }
    }
    
    // === ПЕРИОДИЧЕСКАЯ ПРОВЕРКА СЕТИ ===
    // В AP режиме проверяем чаще (каждые 10 сек), чтобы быстрее обнаружить
    // подключение WiFi в фоне. В STA режиме — по сохранённому интервалу 1–5 минут.
    unsigned long safeInterval;
    if (networkMode == NetworkMode::AP_MODE) {
        safeInterval = 10000;  // 10 сек в AP режиме — быстрее обнаружим подключение
    } else {
        // А17. Изменение из меню или браузера действует со следующего прохода.
        safeInterval = configManager ? configManager->wifiCheckMinutes() * 60000UL : checkIntervalMs;
    }
    
    if (networkInitialized && (now - lastCheckTime > safeInterval || lastCheckTime == 0)) {
        lastCheckTime = now;
        
        // === ПЕРЕХОД AP → STA: WiFi подключился в фоне ===
        // Если при старте begin() не удалось подключиться за отведённое время,
        // но ESP32 в фоне всё-таки подключился к роутеру — переводим в STA режим.
        // Без этой проверки система навсегда оставалась в AP_MODE даже при
        // работающем WiFi (IP получен, веб-интерфейс доступен, но телеметрия не шлётся).
        if (networkMode == NetworkMode::AP_MODE) {
            if (WiFi.status() == WL_CONNECTED) {
                wifiConnected = true;
                networkMode = NetworkMode::STA_MODE;
                switchedToSTA = true;  // Сигнал для loop() — инициализировать CloudManager
                
                Serial.println("[NetMgr] WiFi connected in background! Switching AP -> STA mode.");
                Serial.print("[NetMgr] STA IP: "); Serial.println(WiFi.localIP());
                Serial.print("[NetMgr] AP IP: "); Serial.println(WiFi.softAPIP());
                logger.log("WiFi: Background connected -> STA mode (AP+STA dual)");

                // checkInternet() и syncNTP() НЕ вызываем здесь!
                // Они блокируют на 1-3 сек, а update() работает в том же потоке
                // что и WebServer (Core 0). Вызов отложен в следующий цикл update(),
                // где в блоке STA_MODE они выполнятся при периодической проверке.
                Serial.println("[NetMgr] Internet/NTP check deferred to next cycle.");
            }
        }
        
        if (networkMode == NetworkMode::STA_MODE) {
            // === Проверка WiFi ===
            if (WiFi.status() != WL_CONNECTED) {
                // --- Пошаговый реконнект (Причина №2) ---
                // Старый код: connectToWiFi() блокировал до 9 сек (6 попыток × 1.5 сек)
                // Новый код: 1 попытка за цикл update(), WebServer «дышит» между попытками.

                // Если реконнект ещё не начат — запускаем (с 3-сек защитной задержкой)
                if (!reconnecting) {
                    // Защита от «морганий» WiFi: ждём 3 сек перед началом реконнекта.
                    // Если WiFi вернётся сам за эти 3 сек — вообще не нужно реконнектиться.
                    if (wifiLostTime == 0) {
                        wifiLostTime = now;  // Запоминаем момент потери
                        Serial.println("[NetMgr] WiFi lost. Waiting 3s before reconnect...");
                    } else if (now - wifiLostTime >= 3000) {
                        // 3 секунды прошли, WiFi не вернулся — начинаем пошаговый реконнект
                        startReconnect();
                    }
                    // Пока ждём 3 сек — выходим, WebServer продолжит работать
                }

                // Если реконнект активен — делаем 1 попытку за этот цикл
                if (reconnecting) {
                    if (tryReconnectOnce()) {
                        // Подключение успешно!
                        Serial.println("[NetMgr] WiFi reconnected (incremental).");
                        resetReconnect();
                        wifiLostTime = 0;
                        // Не проверяем интернет здесь — он проверится
                        // в следующем цикле update() в блоке ниже
                    }
                    // Если не получилось — просто выходим, следующая попытка
                    // в следующем цикле update() (через ~30 сек или при следующей проверке)
                }
            } else {
                // WiFi подключен — сбрасываем состояние реконнекта на всякий случай
                if (reconnecting) {
                    resetReconnect();
                    wifiLostTime = 0;
                }
                if (wifiLostTime != 0) {
                    wifiLostTime = 0;
                    // WiFi вернулся сам (до начала реконнекта)
                }

                // === Статус интернета = WiFi connected (без блокировки) ===
                if (WiFi.status() == WL_CONNECTED) {
                    if (!online) {
                        online = true;
                        syncNTP();
                        Serial.println("[NetMgr] Internet restored (WiFi up).");
                    }
                } else if (online) {
                    online = false;
                    Serial.println("[NetMgr] Internet lost (WiFi down).");
                }
            }
        }
    }

    // === TELEGRAM ОТКЛЮЧЁН ===
    // if (processEngine && online) {
    //     const SystemStatus& status = processEngine->getStatus();
    //     const SensorData& sensors = processEngine->getSensorData(); 
    //     if (status.safety == SafetyState::WARNING_TSA || status.safety == SafetyState::EMERGENCY) {
    //         if (now - lastAlarmTgTime > 60000) {
    //             lastAlarmTgTime = now;
    //             String msg = "🔥 АВАРИЯ! TSA: " + String(status.currentTsa, 1) + "C (Limit: " + String(configManager->getConfig().tsaLimit) + "C)";
    //             sendMessage(msg);
    //         }
    //     }
    //     else if (status.safety == SafetyState::WARNING_BOX) {
    //         if (now - lastAlarmTgTime > 60000) {
    //             lastAlarmTgTime = now;
    //             String msg = "⚠️ ВНИМАНИЕ! Перегрев бокса: " + String(sensors.boxTemp, 1) + "C";
    //             sendMessage(msg);
    //         }
    //     }
    //     else {
    //         lastAlarmTgTime = 0;
    //     }
    // }
    // processMessageQueue();
}

// ================== API HANDLERS ==================

// Идентификаторы не зависят от календарных часов. Показания и команды
// выводам относятся к одному проходу. Возраст датчика считаем от последнего чтения.
// Одна и та же информация в локальном ответе и облачной телеметрии.
static void appendSensorLoss(String& json, const SensorLossState& loss) {
    if (!loss.pending || !loss.questionId) return;
    json += "\"sensorLoss\":{\"id\":" + String(loss.questionId)
          + ",\"pending\":" + String(int(loss.pending))
          + ",\"active\":" + String(int(loss.active)) + "},";
}

// А10. Внутренние номера SafetyState не входят в протокол.
// Оба канала получают одну и ту же причину, показания и остаток VREAC.
static void appendSafety(String& json, const ProcessFrame& f) {
    const auto& status = f.status;
    const bool tsaValid = f.sensors.isTsaValid();
    int code = -1;
    const char* text = "Статус неизвестен";
    String detail;
    switch (status.safety) {
        case SafetyState::NORMAL:
            code = 0;
            text = "НОРМА";
            break;
        case SafetyState::WARNING_BOX:
            code = 1;
            text = "ВНИМАНИЕ: BOX";
            detail = f.boxValid ? String("Температура корпуса: ") + String(f.sensors.boxTemp, 1) + " C"
                                : String("BOX недоступен. Перегрев не снят");
            break;
        case SafetyState::WARNING_TSA:
            code = 2;
            text = "АВАРИЯ: TSA";
            detail = tsaValid ? String("TSA: ") + String(status.currentTsa, 1) + " C"
                              : String("TSA недоступен. Отсчёт продолжается");
            break;
        case SafetyState::EMERGENCY:
            code = 3;
            text = "АВАРИЯ: VREAC";
            detail = "Началось аварийное завершение";
            break;
    }
    json += "\"safety_code\":" + String(code) + ",\"safety\":" + String(code) + ",";
    json += "\"safety_text\":\"" + String(text) + "\",\"safety_detail\":\"" + detail + "\",";
    json += "\"alarmTimerSec\":" + String(status.alarmTimerSec) + ",";
    json += "\"sensorValid\":{\"tsa\":" + String(tsaValid ? "true" : "false");
    json += ",\"box\":" + String(f.boxValid ? "true" : "false");
    json += ",\"tank\":" + String(f.sensors.isTankValid() ? "true" : "false");
    json += ",\"tsar\":" + String(f.sensors.isTsarValid() ? "true" : "false");
    json += ",\"aqua\":" + String(f.sensors.isAquaValid() ? "true" : "false") + "},";
}

static void appendFrameInfo(String& json, const ProcessFrame& f) {
    // А14. Общий снимок для двух страниц. Только фиксированный текст и числа,
    // сформированные при загрузке, без пользовательских строк и ключей.
    // Значения только для просмотра. Подтвердить можно отдельным локальным POST.
    if (::configManager.needsInitialReview()) {
        const auto& c = f.config;
        json += "\"initialReview\":{\"razgonTemp\":" + String(c.razgonTemp) +
                ",\"bodyValveNC\":" + String(c.bodyValveNC ? "true" : "false") +
                ",\"bakStopTemp\":" + String(c.bakStopTemp) +
                ",\"valveuse\":" + String(c.valveuse ? "true" : "false") + "},";
    }
    const auto& review = ::configManager.startupReview();
    if (review.count) json += "\"configReview\":\"" + review.details + "\",";

    json += "\"sensorSearch\":" + String(f.status.sensorSearch ? "true" : "false") + ",";
    appendSensorLoss(json, f.status.sensorLoss);
    const uint32_t age = uint32_t(millis() - f.atMs);
    // В сообщении только имена из фиксированного списка датчиков, без пользовательского ввода.
    // Название поля берём из того же снимка, что и этап. Плохое значение не запускает отбор.
    const char* blocked=f.status.stageName=="SET_PW_AS" ? f.config.missingRectCapacity() : nullptr;
    if (blocked || f.status.sensorErrorMsg.indexOf("CALIBRATE ")==0) {
        const String field=blocked ? String(blocked) : f.status.sensorErrorMsg.substring(10);
        const String valve=field=="HCAP"?"голов":field=="BCAP"?"тела НЗ":"тела НО";
        json += "\"sensorErrorMsg\":\"Отбор голов запрещён. Клапан "+valve+" ("+field+"). Пройдите мастер или введите мл/мин на аппарате.\",";
        if (blocked) json += "\"capacityRequired\":\""+field+"\",";
    } else if (f.status.sensorErrorMsg == "CHECK LOCAL WEB")
        json += "\"sensorErrorMsg\":\"Проверьте настройки в локальном вебе\",";
    else if (f.status.sensorErrorMsg.length())
        json += "\"sensorErrorMsg\":\"Нет достоверных данных: " + f.status.sensorErrorMsg + "\",";
    // Данные старше двух периодов облачной отправки не выдаём за свежие.
    json += "\"snapshotStale\":" + String(age > 4000 ? "true" : "false") + ",";
    json += "\"bootId\":\"" + f.bootId + "\",\"runId\":\"" + f.runId + "\",";
    json += "\"snapshot\":" + String((unsigned long long)f.number) + ",";
    json += "\"snapshotMs\":" + String(f.atMs) + ",\"snapshotAgeMs\":" + String(age) + ",";
    json += "\"running\":" + String(f.status.isRunning ? "true" : "false") + ",";
    json += "\"paused\":" + String(f.status.isPaused ? "true" : "false") + ",";
    json += "\"extraHeadsActive\":" + String(f.status.extraHeadsActive && !f.status.isPaused ? "true" : "false") + ",";
    json += "\"headValveOpen\":" + String(f.head ? "true" : "false") + ",";
    json += "\"bodyValveOpen\":" + String(f.body ? "true" : "false") + ",";
    json += "\"headValveCycling\":" + String(f.headCycling ? "true" : "false") + ",";
    json += "\"bodyValveCycling\":" + String(f.bodyCycling ? "true" : "false") + ",";
    json += "\"volumesValid\":" + String(f.rectVolumes ? "true" : "false") + ",";
    appendSafety(json, f);
    json += "\"readingAgeMs\":{";
    const char* names[] = {"tsa", "aqua", "tsar", "tank"};
    for (int i = 0; i < SENSOR_COUNT; ++i) {
        if (i) json += ",";
        json += "\"" + String(names[i]) + "\":";
        json += f.measuredMs[i] ? String(uint32_t(f.atMs - f.measuredMs[i])) : String("null");
    }
    json += "},";
}

void AppNetwork::handleApiStatus() {
    if (!processEngine || !configManager) {
        server->send(500, "application/json", "{\"error\":\"Engine not linked\"}");
        return;
    }

    // Один снимок цикла для датчиков, процесса, выходов и настроек.
    // Web-задача крутится на ядре 0, процесс — на ядре 1; прямая ссылка на
    // общие структуры могла «порваться» под одновременной записью.
    ProcessFrame frame;
    if (!processEngine->getFrame(frame)) { server->send(503, "application/json", "{\"available\":false}"); return; }
    const SystemStatus& status = frame.status;
    const SensorData& sensors = frame.sensors;
    const SystemConfig& cfg = frame.config;

    // Формируем JSON вручную
    String json = "{";

    // --- Сеть и Время ---
    json += "\"online\":" + String(online ? "true" : "false") + ",";
    json += "\"network_mode\":\"" + String(getNetworkSymbol()) + "\",";
    appendRunDiagnostics(json);
    appendFrameInfo(json, frame);
    json += "\"time\":" + String(status.processTimeSec) + ",";
    
    // --- Процесс ---
    json += "\"process\":" + String(status.activeProcess) + ",";
    json += "\"stage\":\"" + status.stageName + "\",";

    // --- Датчики ---
    json += "\"tsa\":" + String(status.currentTsa) + ",";
    json += "\"tsar\":" + String(status.currentTsar) + ",";
    json += "\"aqua\":" + String(status.currentAqua) + ",";
    json += "\"tank\":" + String(status.currentTank) + ",";

    // Счётчики относятся к тому же такту, что и температуры.
    {
        json += "\"sig\":{\"tsa\":[" + String((unsigned long)frame.rejected[SENSOR_TSA]) + "," + String((unsigned long)frame.stale[SENSOR_TSA]) + "]";
        json += ",\"aqua\":[" + String((unsigned long)frame.rejected[SENSOR_AQUA]) + "," + String((unsigned long)frame.stale[SENSOR_AQUA]) + "]";
        json += ",\"tsar\":[" + String((unsigned long)frame.rejected[SENSOR_TSAR]) + "," + String((unsigned long)frame.stale[SENSOR_TSAR]) + "]";
        json += ",\"tank\":[" + String((unsigned long)frame.rejected[SENSOR_TANK]) + "," + String((unsigned long)frame.stale[SENSOR_TANK]) + "]";
        json += "},";
    }

    // --- Крепость (Сессия 10: один знак после запятой — согласовано с уставкой 0.1%) ---
    json += "\"str_bak\":" + String(status.currentStrengthBak, 1) + ",";
    json += "\"str_out\":" + String(status.currentStrength, 1) + ",";
    json += "\"str_bak_valid\":" + String(status.strengthBakValid ? "true" : "false") + ",";
    json += "\"str_out_valid\":" + String(status.strengthOutValid ? "true" : "false") + ",";
    json += "\"pressure\":" + String(sensors.pressure * 0.75) + ",";
    json += "\"box_temp\":" + String(sensors.boxTemp) + ",";
    json += "\"humidity\":" + String(sensors.humidity, 1) + ",";
    json += "\"bmeWorking\":" + String(sensors.bmeStatus == SensorStatus::OK ? "true" : "false") + ",";
    
    // --- Калибровка датчиков ---
    json += "\"webCalibStatus\":" + String(status.webCalibStatus) + ",";
    json += "\"webSearchId\":" + String(status.webSearchId) + ",";
    json += "\"webCalibSensorName\":\"" + status.webCalibSensorName + "\",";

    // === RECT INFO ===
    json += "\"rectMethodName\":\"" + status.rectMethodName + "\",";
    json += "\"rectSubStage\":\"" + status.rectSubStage + "\",";
    json += "\"rectTimeRemaining\":" + String(status.rectTimeRemaining) + ",";
    json += "\"rectVolumeTarget\":" + String(status.rectVolumeTarget) + ",";
    json += "\"bodyMethodName\":\"" + status.bodyMethodName + "\",";
    json += "\"bodySpeedCalc\":" + String(status.bodySpeedCalc, 1) + ",";
    json += "\"bodySpeed\":" + String(status.bodySpeed, 1) + ",";
    json += "\"bodyLimit\":" + String(status.bodyLimit) + ",";
    json += "\"bodyVolDone\":" + (frame.rectVolumes ? String(status.bodyVolDone, 1) : String("null")) + ",";
    json += "\"headsSpeed\":" + String(status.headsSpeed, 1) + ",";
    json += "\"headsLimit\":" + String(status.headsLimit) + ",";
    json += "\"headsSpeedCalc\":" + String(status.headsSpeedCalc, 1) + ",";
    json += "\"bodyCycle\":" + String(status.bodyCycle) + ",";
    
    // === Накопленный объём ===
    json += "\"headsVolDone\":" + (frame.rectVolumes ? String(status.headsVolDone, 0) : String("null")) + ",";
    json += "\"headsVolSub\":" + (frame.rectVolumes ? String(status.headsVolSub, 1) : String("null")) + ",";
    json += "\"headsVolTarget\":" + String(status.headsVolTarget) + ",";
    json += "\"finishingRemainSec\":" + String(status.finishingRemainSec) + ",";
    json += "\"stabilizationRemainSec\":" + String(status.stabilizationRemainSec) + ",";
    json += "\"stageTimeSec\":" + String(status.stageTimeSec) + ",";
    
    // === Статусы выходов ===
    json += "\"heaterOn\":" + String(frame.heat ? "true" : "false") + ",";
    json += "\"mixerOn\":" + String(frame.mixer ? "true" : "false") + ",";
    json += "\"waterValveOpen\":" + String(frame.water ? "true" : "false") + ",";
    
    // === Референтные значения ===
    json += "\"rtsarM\":" + String(frame.referenceTemp, 2) + ",";
    json += "\"adPressM\":" + String(frame.referencePressure, 1) + ",";
    json += "\"pressureCorrection\":" + String(status.pressureCorrection, 4) + ",";
    
    // === Общий объём голов ===
    // Сессия 14: в ST при заданном ручном объёме показываем его (иначе шапка
    // «ГОЛОВЫ X/Y» показывает 10% АС, а реальная цель — ручная)
    const float headsTotalTarget = status.primaryHeadsTarget>=0 ? status.primaryHeadsTarget : cfg.headsTargetMl();
    json += "\"headsTotalTarget\":" + String((int)roundf(headsTotalTarget)) + ",";

    // --- Настройки ---
    json += "\"power\":" + String(cfg.power) + ",";
    json += "\"heater\":" + String(cfg.heaterType) + ",";
    json += "\"cfg\": " + buildCfgJson(cfg);

    // === СОСТОЯНИЕ МАСТЕРА КАЛИБРОВКИ ===
    json += ",\"calibWizard\":{";
    json += "\"valve\":" + String(status.calibWizard.valve) + ",";
    json += "\"measurementId\":" + String(status.calibWizard.measurementId) + ",";
    const auto& reviewTable=status.calibWizard;
    if (*reviewTable.rejection) json += String("\"rejection\":\"")+reviewTable.rejection+"\",";
    json += "\"active\":" + String(reviewTable.active?"true":"false") + ",";
    json += "\"writeError\":" + String(reviewTable.writeError?"true":"false") + ",";
    if (reviewTable.active) {
        json += "\"openedMs\":" + String(reviewTable.openedMs) + ",";
        json += "\"measuredMs\":" + String(reviewTable.measuredMs) + ",";
        json += "\"averageMlHour\":" + String(reviewTable.averageMlHour,1) + ",";
        for(int k=0;k<2;k++) {
            const int* values=k?reviewTable.pending:reviewTable.original;
            json += k?"\"pending\":[":"\"original\":[";
            for(int i=0;i<3;i++) { if(i) json+=","; json+=String(values[i]); }
            json+="],";
        }
    }
    json += "\"step\":" + String(status.calibWizard.step) + ",";
    json += "\"isRunning\":" + String(status.calibWizard.isRunning ? "true" : "false") + ",";
    json += "\"remainingSec\":" + String(status.calibWizard.remainingSec) + ",";
    json += "\"totalSec\":" + String(status.calibWizard.totalSec) + ",";
    json += "\"volume\":" + String(status.calibWizard.volume, 1) + ",";
    json += "\"capacity\":" + String(status.calibWizard.capacity, 1) + ",";
    json += "\"invalidMeasure\":" + String(status.calibWizard.invalidMeasure ? "true" : "false") + ",";
    json += "\"sanityWarn\":" + String(status.calibWizard.sanityWarn ? "true" : "false"); // Этап 2.2
    json += "}";
    
    json += "}";
    
    // === ЛОГИ: последние 30 строк из SD как JSON-массив ===
    // Добавляется в конец JSON, после calibWizard.
    // Сессия 9: было 10 строк / окно 1KB — старт этапа (4-6 строк подряд)
    // выталкивал важные записи (Stage change) из окна, а серии >10 строк
    // между опросами вообще не доходили до браузера. Теперь 30 строк / 4KB.
    // Использует getLastLogLinesJson() — читает ~4KB с SD, быстро.
    // Формат: ,"logs":["строка1","строка2",...]
    // Новые строки сверху (индекс 0), старые внизу.
    // Фронтенд (index_landscape_knob.html) поверх этого ведёт свой буфер на 50 строк.
    json = json.substring(0, json.length() - 1); // Убираем последнюю }
    json += ",\"logs\":" + logger.getLastLogLinesJson(30);
    json += "}";
    
    // Один номер на нажатие. Уже завершённые записи видны до минуты.
    json.remove(json.length() - 1);
    json += ",\"results\":{";
    bool firstResult = true;
    for (const auto& r : receipts) {
        if (!r.id[0]) continue;
        const int value = r.result.load();
        if (value >= 0 && uint32_t(millis() - r.receivedMs) > 60000) continue;
        if (!firstResult) json += ",";
        firstResult = false;
        json += "\"" + String(r.id) + "\":" + String(value);
    }
    json += "}}";
    server->send(200, "application/json", json);
}

String AppNetwork::buildTelemetryJson() {
    if (!processEngine || !configManager) {
        return "";
    }

    // Этап 4 (C2): потокобезопасные копии статуса/конфига/датчиков (см. handleApiStatus)
    ProcessFrame frame;
    if (!processEngine->getFrame(frame)) { return ""; }
    const SystemStatus& status = frame.status;
    const SensorData& sensors = frame.sensors;
    const SystemConfig& cfg = frame.config;

    const float headsTotalTarget = status.primaryHeadsTarget>=0 ? status.primaryHeadsTarget : cfg.headsTargetMl();

    String json = "{";
    appendRunDiagnostics(json);
    appendFrameInfo(json, frame);
    json += "\"time\":" + String(status.processTimeSec) + ",";
    json += "\"stage\":\"" + status.stageName + "\",";
    json += "\"process\":" + String(status.activeProcess) + ",";
    json += "\"tsa\":" + String(status.currentTsa) + ",";
    json += "\"tsar\":" + String(status.currentTsar) + ",";
    json += "\"aqua\":" + String(status.currentAqua) + ",";
    json += "\"tank\":" + String(status.currentTank) + ",";
    json += "\"str_bak\":" + String(status.currentStrengthBak, 1) + ",";
    json += "\"str_out\":" + String(status.currentStrength, 1) + ",";
    json += "\"str_bak_valid\":" + String(status.strengthBakValid ? "true" : "false") + ",";
    json += "\"str_out_valid\":" + String(status.strengthOutValid ? "true" : "false") + ",";
    json += "\"pressure\":" + String(sensors.pressure * 0.75) + ",";
    json += "\"box_temp\":" + String(sensors.boxTemp) + ",";
    json += "\"humidity\":" + String(sensors.humidity, 1) + ",";
    json += "\"bmeWorking\":" + String(sensors.bmeStatus == SensorStatus::OK ? "true" : "false") + ",";
    json += "\"stageTimeSec\":" + String(status.stageTimeSec) + ",";
    json += "\"finishingRemainSec\":" + String(status.finishingRemainSec) + ",";
    json += "\"stabilizationRemainSec\":" + String(status.stabilizationRemainSec) + ",";
    json += "\"rectMethodName\":\"" + status.rectMethodName + "\",";
    json += "\"rectSubStage\":\"" + status.rectSubStage + "\",";
    json += "\"rectTimeRemaining\":" + String(status.rectTimeRemaining) + ",";
    json += "\"rectVolumeTarget\":" + String(status.rectVolumeTarget) + ",";
    json += "\"bodyMethodName\":\"" + status.bodyMethodName + "\",";
    json += "\"bodySpeedCalc\":" + String(status.bodySpeedCalc, 1) + ",";
    json += "\"bodySpeed\":" + String(status.bodySpeed, 1) + ",";
    json += "\"bodyLimit\":" + String(status.bodyLimit) + ",";
    json += "\"bodyVolDone\":" + (frame.rectVolumes ? String(status.bodyVolDone, 1) : String("null")) + ",";
    json += "\"bodyCycle\":" + String(status.bodyCycle) + ",";
    json += "\"headsSpeed\":" + String(status.headsSpeed, 1) + ",";
    json += "\"headsLimit\":" + String(status.headsLimit) + ",";
    json += "\"headsSpeedCalc\":" + String(status.headsSpeedCalc, 1) + ",";
    json += "\"headsVolDone\":" + (frame.rectVolumes ? String(status.headsVolDone, 0) : String("null")) + ",";
    json += "\"headsVolSub\":" + (frame.rectVolumes ? String(status.headsVolSub, 1) : String("null")) + ",";
    json += "\"headsVolTarget\":" + String(status.headsVolTarget) + ",";
    json += "\"headsTotalTarget\":" + String((int)roundf(headsTotalTarget)) + ",";
    json += "\"heaterOn\":" + String(frame.heat ? "true" : "false") + ",";
    json += "\"mixerOn\":" + String(frame.mixer ? "true" : "false") + ",";
    json += "\"waterValveOpen\":" + String(frame.water ? "true" : "false") + ",";

    json += "\"rtsarM\":" + String(frame.referenceTemp, 2) + ",";
    json += "\"adPressM\":" + String(frame.referencePressure, 1) + ",";
    json += "\"pressureCorrection\":" + String(status.pressureCorrection, 4) + ",";
    json += "\"useHeadValve\":" + String(cfg.useHeadValve ? "true" : "false") + ",";
    json += "\"bodyValveNC\":" + String(cfg.bodyValveNC ? "true" : "false") + ",";
    json += "\"headsTypeKSS\":" + String(cfg.headsTypeKSS ? "true" : "false") + ",";
    json += "\"heaterType\":" + String(cfg.heaterType) + ",";
    json += "\"power\":" + String(cfg.power) + ",";
    json += "\"asVolume\":" + String(cfg.asVolume) + ",";
    json += "\"valve_head_capacity\":" + String(cfg.valve_head_capacity) + ",";
    json += "\"valve_body_capacity\":" + String(cfg.valve_body_capacity) + ",";
    json += "\"minOpenTime\":" + String(cfg.minOpenTime) + ",";
    json += "\"speedHeadCorr\":" + String(cfg.speedHeadCorr) + ",";
    json += "\"speedBodyCorr\":" + String(cfg.speedBodyCorr);
    json += ",";
    // Используем готовый buildCfgJson(cfg)
    json += "\"cfg\": " + buildCfgJson(cfg);
    
    // === ОТПРАВКА НОВЫХ ЛОГОВ В ОБЛАКО ===
    String newLogs = logger.readNewLog(lastLogSize);
    if (newLogs.length() > 0) {
        newLogs.replace("\\", "\\\\");
        newLogs.replace("\"", "\\\"");
        newLogs.replace("\n", "\\n");
        newLogs.replace("\r", "");
        json += ",\"new_logs\":\"" + newLogs + "\"";
    }
    // =========================================
    
    json += "}";
    
    return json;
}

void AppNetwork::handleApiCommand() {
    if (!server->hasArg("plain")) {
        server->send(400, "text/plain", "Bad Request");
        return;
    }

    String body = server->arg("plain");
    Serial.println("[API] Command: " + body);

    String id;
    const int marker = body.indexOf("\"requestId\":\"");
    if (marker >= 0) {
        const int from = marker + 13;
        const int end = body.indexOf('"', from);
        if (end <= from) { server->send(400, "text/plain", "Invalid requestId"); return; }
        id = body.substring(from, end);
    }
    bool accepted = false;
    auto sendCmd = [&](UiCommand cmd, int param = 0) {
        accepted = submitLocal(cmd, param, id);
    };
    
    if      (body.indexOf("\"cmd\":\"START_DIST\"") > 0)        sendCmd(UiCommand::START_DIST);
    else if (body.indexOf("\"cmd\":\"START_RECT\"") > 0)        sendCmd(UiCommand::START_RECT);
    else if (body.indexOf("\"cmd\":\"STOP\"") > 0)              sendCmd(UiCommand::STOP_PROCESS);
    else if (body.indexOf("\"cmd\":\"SENSOR_") > 0) {
        const int from = body.indexOf("\"cmd\":\"") + 7;
        const int end = body.indexOf('"', from);
        UiCommand action;
        int question = 0;
        if (!processEngine || end <= from ||
            !processEngine->decodeSensorAnswer(body.substring(from, end), action, question, true)) {
            server->send(409, "text/plain", "Sensor question changed");
            return;
        }
        sendCmd(action, question);
    }
    // === Сессия 20: ручное управление клапаном воды из веб-мониторинга ===
    // Действует только когда процесс не запущен (гвард в ProcessEngine::handleCommand):
    // сценарий — после IND-финала закрыть воду, оставленную открытой ради безопасности
    else if (body.indexOf("\"cmd\":\"WATER_OPEN\"") > 0)        sendCmd(UiCommand::MANUAL_VALVE_WATER_OPEN);
    else if (body.indexOf("\"cmd\":\"WATER_CLOSE\"") > 0)       sendCmd(UiCommand::MANUAL_VALVE_WATER_CLOSE);
    else if (body.indexOf("\"cmd\":\"FINISH_CALIBRATION\"") > 0) sendCmd(UiCommand::FINISH_CALIBRATION);
    else if (body.indexOf("\"cmd\":\"DIALOG_YES\"") > 0)        sendCmd(UiCommand::DIALOG_YES);
    else if (body.indexOf("\"cmd\":\"DIALOG_NO\"") > 0)         sendCmd(UiCommand::DIALOG_NO);
    else if (body.indexOf("\"cmd\":\"NEXT_STAGE\"") > 0)        sendCmd(UiCommand::NEXT_STAGE);
    else if (body.indexOf("\"cmd\":\"CALIB_START_") > 0 ||
             body.indexOf("\"cmd\":\"CALIB_COMMIT\"") > 0 ||
             body.indexOf("\"cmd\":\"CALIB_DISCARD\"") > 0 ||
             body.indexOf("\"cmd\":\"CALIB_CANCEL\"") > 0) {
        String reason;
        SettingsJson parsed(body,reason);
        const auto action=parsed.getString("cmd");
        const auto valve=parsed.getInt("valve");
        const auto number=parsed.getInt("measurementId");
        UiCommand cmd=UiCommand::NONE;
        if (action) {
            if (*action=="CALIB_START_DRY") cmd=UiCommand::CALIB_START_DRY;
            if (*action=="CALIB_START_FLUSH") cmd=UiCommand::CALIB_START_FLUSH;
            if (*action=="CALIB_START_CAP") cmd=UiCommand::CALIB_START_CAPACITY;
            if (*action=="CALIB_COMMIT") cmd=UiCommand::CALIB_COMMIT;
            if (*action=="CALIB_DISCARD") cmd=UiCommand::CALIB_DISCARD;
            if (*action=="CALIB_CANCEL") cmd=UiCommand::CALIB_CANCEL;
        }
        if (reason.length() || cmd==UiCommand::NONE || !valve || *valve<1 || *valve>3 ||
            (cmd!=UiCommand::CALIB_START_DRY && number.value_or(0)<=0)) {
            logger.log("CALIB: неверный запрос");
            server->send(400,"text/plain; charset=utf-8","Проверьте клапан и номер попытки");
            return;
        }
        accepted=submitLocal(cmd,*valve,id,*valve,number.value_or(0));
    }
    else if (body.indexOf("\"cmd\":\"CALIB_SET_VOLUME\"") > 0 ||
             body.indexOf("\"cmd\":\"CALIB_SAVE_ANYWAY\"") > 0 ||
             body.indexOf("\"cmd\":\"CALIB_REDOMEASURE\"") > 0) {
        String reason;
        SettingsJson parsed(body, reason);
        const auto action = parsed.getString("cmd");
        const auto valve = parsed.getInt("valve");
        const auto volume = parsed.getInt("volume");
        const auto measurementId = parsed.getInt("measurementId");
        if (!measurementId || *measurementId <= 0 || reason.length() || !action || !valve || *valve < 1 || *valve > 3 ||
            (*action != "CALIB_SET_VOLUME" && *action != "CALIB_SAVE_ANYWAY" && *action != "CALIB_REDOMEASURE") ||
            (*action == "CALIB_SET_VOLUME" && (!volume || *volume < 0 || *volume > 9999))) {
            logger.log("CALIB: неверная команда замера");
            server->send(400, "text/plain; charset=utf-8", "Обновите страницу и проверьте замер, клапан и объём");
            return;
        }
        const UiCommand cmd = *action == "CALIB_SET_VOLUME" ? UiCommand::CALIB_SET_VOLUME :
            *action == "CALIB_SAVE_ANYWAY" ? UiCommand::CALIB_SAVE_ANYWAY : UiCommand::CALIB_REDOMEASURE;
        accepted = submitLocal(cmd, volume.value_or(0), id, *valve, *measurementId);
    }
    else if (body.indexOf("\"cmd\":\"IDENTIFY_") > 0) {
        if      (body.indexOf("TSAR") > 0) sendCmd(UiCommand::IDENTIFY_TSAR);
        else if (body.indexOf("TANK") > 0) sendCmd(UiCommand::IDENTIFY_TANK);
        else if (body.indexOf("AQUA") > 0) sendCmd(UiCommand::IDENTIFY_AQUA);
        else if (body.indexOf("TSA") > 0)  sendCmd(UiCommand::IDENTIFY_TSA);
    }
    else {
        server->send(400, "text/plain", "Unknown Command");
        return;
    }

    if (!accepted) { server->send(503, "text/plain", "Command rejected"); return; }
    server->send(200, "text/plain", "OK");
}

// В обработчике облачных команд и при загрузке профиля такого действия нет.
void AppNetwork::handleInitialReview() {
    String reason;
    const String body = server->arg("plain");
    SettingsJson data(body, reason);
    const auto confirm = data.getBool("confirm");
    const auto r = data.getInt("razgonTemp");
    const auto nc = data.getBool("bodyValveNC");
    const auto stop = data.getInt("bakStopTemp");
    const auto use = data.getBool("valveuse");
    if (reason.length() || !confirm.value_or(false) || !r || !nc || !stop || !use) {
        reason = "Требуется подтверждение всех четырёх настроек";
        logger.log(String("[Initial] ") + reason);
        server->send(400, "text/plain; charset=utf-8", reason);
        return;
    }
    if (!configManager || !configManager->confirmInitial(*r, *nc, *stop, *use, reason)) {
        if (!reason.length()) reason = "Настройки недоступны";
        logger.log(String("[Initial] ") + reason);
        server->send(409, "text/plain; charset=utf-8", reason);
        return;
    }
    logger.log("[Initial] Четыре настройки подтверждены в локальном вебе");
    server->send(200, "text/plain; charset=utf-8", "Проверка сохранена");
}

void AppNetwork::handleApiSettings() {
    if (!server->hasArg("plain")) {
        server->send(400, "text/plain", "Bad Request");
        return;
    }
    
    String body = server->arg("plain");
    Serial.println("[API] Settings Save Request received.");

    if (!configManager) {
        server->send(500, "application/json", "{\"error\":\"Config not ready\"}");
        return;
    }
    // А16. Разбор вне блокировки, затем одно применение и одно сохранение.
    const SettingsUpdate changes(body, false);
    String reason;
    if (!configManager->saveChanges(changes, &reason)) {
        if (reason.length()) {
            logger.log(String("[Settings] Отказ: ") + reason);
            server->send(changes.error.length() ? 400 : 409, "text/plain; charset=utf-8", reason);
            return;
        }
        server->send(503, "text/plain", "Config busy or write failed");
        return;
    }
    Serial.println("[API] Settings SAVED to EEPROM.");
    server->send(200, "text/plain", "Settings Saved");
}

// === Загрузка конфигурации WiFi с SD ===
bool AppNetwork::loadConfigFromSD() {
    File file = SD.open("/wifi_config.txt");
    if (!file) {
        Serial.println("[NetMgr] wifi_config.txt not found");
        return false;
    }
    
    while(file.available()) {
        String line = file.readStringUntil('\n');
        line.trim();
        
        if (line.startsWith("ssid1=")) ssid1 = parseLine(line, "ssid1");
        else if (line.startsWith("pass1=")) pass1 = parseLine(line, "pass1");
        else if (line.startsWith("ssid2=")) ssid2 = parseLine(line, "ssid2");
        else if (line.startsWith("pass2=")) pass2 = parseLine(line, "pass2");
        else if (line.startsWith("tg_token=")) tgToken = parseLine(line, "tg_token");
        else if (line.startsWith("tg_chat=")) tgChatId = parseLine(line, "tg_chat");
    }
    file.close();
    
    if (ssid1.length() == 0) return false;
    return true;
}

String AppNetwork::parseLine(String line, String key) {
    int idx = line.indexOf('=');
    if (idx == -1) return "";
    String val = line.substring(idx + 1);
    val.trim();
    return val;
}

void AppNetwork::syncNTP() {
    Serial.println("[NetMgr] Syncing NTP...");
    int tzOffset = configManager ? configManager->getConfig().timezoneOffset : 3;
    configTime(tzOffset * 3600, 0, "pool.ntp.org", "time.nist.gov");
    
    struct tm timeinfo;
    // Таймаут 500 мс: достаточно для ответа NTP-сервера при наличии интернета.
    // configTime() уже запустил фоновый SNTP-клиент ESP32 — он продолжит
    // синхронизацию автоматически, даже если первая попытка не успела.
    // getLocalTime() здесь — лишь проверка, что время уже получено.
    // Было 2000 мс — слишком долго для update() в потоке WebServer (Core 0).
    if (!getLocalTime(&timeinfo, 500)) {
        Serial.println("[NetMgr] NTP Failed");
        return;
    }
    Serial.println("[NetMgr] NTP Sync OK");
}

bool AppNetwork::checkInternet() {
    WiFiClient testClient;
    testClient.setTimeout(1);  // 1 сек таймаут TCP-подключения

    // 1 попытка: максимальная блокировка ~1 сек вместо 3 сек (было 3 попытки).
    // checkInternet() вызывается из update() (Core 0), который также
    // обслуживает WebServer через handleClient(). Каждая лишняя секунда
    // блокировки = зависание веб-интерфейса.
    // Точность не критична — проверка повторится через 10-30 сек.
    if (testClient.connect("google.com", 80)) {
        testClient.stop();
        Serial.println("[NetMgr] Internet check: OK");
        return true;
    }

    testClient.stop();
    Serial.println("[NetMgr] Internet check: FAILED");
    return false;
}

// === TELEGRAM ОТКЛЮЧЁН ===

void AppNetwork::sendMessage(const String& text) {
    // Telegram disabled - do nothing
}

bool AppNetwork::isOnline() {
    return online;
}

String AppNetwork::getTimeStr() {
    struct tm timeinfo;
    if(!getLocalTime(&timeinfo)){
        return "??:??";
    }
    char buf[6];
    strftime(buf, sizeof(buf), "%H:%M", &timeinfo);
    return String(buf);
}

// === FREERTOS TASK ===
static void networkTaskWrapper(void* param) {
    AppNetwork* self = static_cast<AppNetwork*>(param);
    for (;;) {
        self->update();
        // 10мс вместо 2мс - меньше нагрузка на CPU
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void AppNetwork::startTask() {
    xTaskCreatePinnedToCore(
        networkTaskWrapper,
        "NetworkTask",
        8192,
        this,
        1,
        &networkTaskHandle,
        0
    );
}

// === ВСПОМОГАТЕЛЬНЫЕ ===

String AppNetwork::buildCfgJson(const SystemConfig& cfg) {
    String json = "{";
    json += "\"emergencyTime\":" + String(cfg.emergencyTime) + ",";
    json += "\"nasebTime\":" + String(cfg.nasebTime) + ",";
    json += "\"reklapTime\":" + String(cfg.reklapTime) + ",";
    json += "\"boxMaxTemp\":" + String(cfg.boxMaxTemp) + ",";
    json += "\"power\":" + String(cfg.power) + ",";
    json += "\"asVolume\":" + String(cfg.asVolume) + ",";
    json += "\"headsManualMl\":" + String(cfg.headsManualMl) + ","; // Сессия 14: явный объём голов (0 = авто)
    json += "\"chekwifi\":" + String(cfg.chekwifi) + ",";
    json += "\"razgonTemp\":" + String(cfg.razgonTemp) + ",";
    json += "\"bakStopTemp\":" + String(cfg.bakStopTemp) + ",";
    // Сессия 10: midterm/midterm_abv хранятся x10 — в JSON отдаём °C/% с одним знаком
    json += "\"midterm\":" + String(cfg.midterm * 0.1f, 1) + ",";
    json += "\"midterm_abv\":" + String(cfg.midterm_abv * 0.1f, 1) + ",";
    json += "\"heaterType\":" + String(cfg.heaterType) + ",";
    json += "\"fullPwr\":" + String(cfg.fullPwr ? "true" : "false") + ",";
    json += "\"valveuse\":" + String(cfg.valveuse ? "true" : "false") + ",";
    json += "\"mixerEnabled\":" + String(cfg.mixerEnabled ? "true" : "false") + ",";
    json += "\"mixerOnTime\":" + String(cfg.mixerOnTime) + ",";
    json += "\"mixerOffTime\":" + String(cfg.mixerOffTime) + ",";
    json += "\"tsaLimit\":" + String(cfg.tsaLimit) + ",";
    json += "\"cycleLim\":" + String(cfg.cycleLim) + ",";
    json += "\"histeresis\":" + String(cfg.histeresis, 2) + ",";
    json += "\"delta\":" + String(cfg.delta, 2) + ",";
    json += "\"useHeadValve\":" + String(cfg.useHeadValve ? "true" : "false") + ",";
    json += "\"bodyValveNC\":" + String(cfg.bodyValveNC ? "true" : "false") + ",";
    json += "\"headsTypeKSS\":" + String(cfg.headsTypeKSS ? "true" : "false") + ",";
    json += "\"calibration\":" + String(cfg.calibration ? "true" : "false") + ",";
    json += "\"valve_head_capacity\":" + String(cfg.valve_head_capacity) + ",";
    json += "\"valve_body_capacity\":" + String(cfg.valve_body_capacity) + ",";
    json += "\"valve0_body_capacity\":" + String(cfg.valve0_body_capacity) + ",";
    json += "\"minOpenTime\":" + String(cfg.minOpenTime) + ",";
    json += "\"speedHeadCorr\":" + String(cfg.speedHeadCorr) + ",";
    json += "\"speedBodyCorr\":" + String(cfg.speedBodyCorr) + ",";
    json += "\"cloudUrl\":\"" + String(cfg.cloudUrl) + "\",";
    // Этап 5 (C4): НЕ отдаём API-ключ веб-клиентам в открытом виде —
    // страница могла быть открыта на чужом компьютере/в общей сети.
    // Отправляем маску: первые 4 и последние 4 символа, середина — звёздочки.
    {
        String key = String(cfg.cloudApiKey);
        String masked;
        if (key.length() > 8) {
            masked = key.substring(0, 4) + "****" + key.substring(key.length() - 4);
        } else if (key.length() > 0) {
            masked = "****";
        } // пустой ключ — остаётся пустым
        json += "\"cloudApiKey\":\"" + masked + "\"";
    }
    json += ",\"eng\":{";
    json += "\"speedGolovyBase\":" + String(cfg.speedGolovyBase) + ",";
    json += "\"speedTeloBase\":" + String(cfg.speedTeloBase) + ",";
    json += "\"distHeadsSpeed\":" + String(cfg.distHeadsSpeed) + ",";
    json += "\"shporaCorr\":" + String(cfg.shporaCorr, 2) + ",";
    json += "\"shporaStabMs\":" + String(cfg.shporaStabMs) + ",";
    json += "\"minBodySpeed\":" + String(cfg.minBodySpeed) + ",";
    json += "\"headsShareStd\":" + String(cfg.headsShareStd, 5) + ",";
    json += "\"headsShareKssSpit\":" + String(cfg.headsShareKssSpit, 2) + ",";
    json += "\"headsShareKssStd\":" + String(cfg.headsShareKssStd, 2) + ",";
    json += "\"headsShareKssAkatelo\":" + String(cfg.headsShareKssAkatelo, 2) + ",";
    json += "\"pressureCoeff\":" + String(cfg.pressureCoeff, 4) + ",";
    json += "\"coolingDurationSec\":" + String(cfg.coolingDurationSec) + ",";
    json += "\"bakstopDelaySec\":" + String(cfg.bakstopDelaySec) + ",";
    json += "\"calibDrySec\":" + String(cfg.calibDrySec) + ",";
    json += "\"calibCapacitySec\":" + String(cfg.calibCapacitySec) + ",";
    json += "\"calibFlushSec\":" + String(cfg.calibFlushSec) + ","; // Этап 2.2
    json += "\"teloRefDelayMin\":" + String(cfg.teloRefDelayMin); // Сессия 16
    json += "}";
    json += "}";
    
    return json;
}

// А30. Только номера ESP32. Название оператора не является частью пути.
static bool profileKey(const String& key) {
    if (key.length()!=12 || key[0]!='p' || !key.endsWith(".json") || key=="p000000.json") return false;
    for (int i=1;i<=6;++i) if (key[i]<'0' || key[i]>'9') return false;
    return true;
}

static bool profileTitle(const String& title) {
    unsigned units=0;
    for (size_t i=0;i<title.length();++i) {
        const unsigned char c=title[i];
        if (c<32) return false;
        // Та же длина, что у maxlength в браузере, включая пары UTF-16.
        if ((c&192)!=128) units+=c>=240?2:1;
    }
    return units>0 && units<=30;
}

static String profileEscape(const String& name) {
    String out;
    for (size_t i=0;i<name.length();++i) {
        if (name[i]=='"' || name[i]=='\\') out+='\\';
        out+=name[i];
    }
    return out;
}

// Под обычным замком карты нет ни журнала, ни сетевого ответа.
static String storeProfile(String& key, const String& json) {
    SDScopeLock lock;
    if (!lock.locked) return "SD занята";
    if (!SD.exists("/profiles") && !SD.mkdir("/profiles")) return "Нет каталога профилей на SD";
    const bool replacing=key.length()!=0;
    if (replacing && !profileKey(key)) return "Неверный номер профиля";
    if (!replacing) {
        // После перезапуска не полагаемся на счётчик. Проверяем также незавершённые замены.
        static unsigned hint=1;
        for (unsigned n=0;n<999999;++n) {
            char candidate[13];
            snprintf(candidate,sizeof(candidate),"p%06u.json",hint);
            hint=hint==999999?1:hint+1;
            const String path=String("/profiles/")+candidate;
            if (!SD.exists(path.c_str()) && !SD.exists((path+".bak").c_str()) && !SD.exists((path+".tmp").c_str())) {
                key=candidate;
                break;
            }
        }
        if (!key.length()) return "Нет свободного номера";
    }
    const String path="/profiles/"+key, tmp=path+".tmp", bak=path+".bak";
    if (replacing && !SD.exists(path.c_str())) return "Выбранный профиль отсутствует";
    if (SD.exists(tmp.c_str()) || SD.exists(bak.c_str())) return "Проверьте резервные файлы профиля на SD";
    // Сначала проверяем временный файл побайтно, не открывая старый на запись.
    File file=SD.open(tmp.c_str(),FILE_WRITE);
    if (!file) return "Не создан временный профиль";
    bool ok=file.print(json)==json.length();
    file.close();
    File check=SD.open(tmp.c_str());
    ok=ok && check && check.size()==json.length();
    uint8_t block[256];
    for (size_t pos=0;ok && pos<json.length();pos+=sizeof(block)) {
        const size_t left=json.length()-pos, n=left<sizeof(block)?left:sizeof(block);
        ok=check.read(block,n)==n && !memcmp(block,json.c_str()+pos,n);
    }
    check.close();
    if (!ok || (replacing && !SD.rename(path.c_str(),bak.c_str()))) {
        SD.remove(tmp.c_str());
        return ok?"Не создана резервная копия":"Ошибка записи или сверки профиля";
    }
    if (!SD.rename(tmp.c_str(),path.c_str())) {
        const bool restored=!replacing || SD.rename(bak.c_str(),path.c_str());
        SD.remove(tmp.c_str());
        return restored?"Замена отклонена, прежние файлы сохранены":"Восстановите прежний файл из .bak";
    }
    if (replacing && !SD.remove(bak.c_str())) return "Профиль обновлён, на SD осталась копия .bak";
    return "";
}

// А30. Возврат из функции освобождает файл и SD до журнала, ответа и применения.
static int readProfileFile(const String& filename, String& content, String& reason) {
    SDScopeLock lock;
    if (!lock.locked) {
        reason = "Карта SD занята или недоступна";
        return 503;
    }
    File file = SD.open(filename.c_str());
    if (!file || file.isDirectory()) {
        reason = "Не удалось открыть профиль на SD";
        return 404;
    }
    const size_t size = file.size();
    uint8_t block[256];
    // Не доверяем available(): при обрыве граница файла ещё не достигнута.
    while (content.length() < size) {
        const size_t left = size - content.length();
        const size_t chunk = left < sizeof(block) ? left : sizeof(block);
        if (file.read(block, chunk) != chunk || memchr(block, 0, chunk) ||
            !content.concat(reinterpret_cast<const char*>(block), chunk)) {
            reason = "Не удалось полностью прочитать профиль";
            return 500;
        }
    }
    if (!size || file.size() != size) {
        reason = "Профиль пуст или размер изменился";
        return 400;
    }
    return 200;
}

void AppNetwork::handleSaveProfile() {
    String error;
    const String body=server->arg("plain");
    SettingsJson request(body,error);
    String name=request.getString("name").value_or(String(""));
    name.trim();
    const auto selected=request.getString("file");
    const auto confirm=request.getBool("replace");
    if (error.length() || !profileTitle(name) || (selected && (!profileKey(*selected) || !confirm.value_or(false))) ||
        (!selected && confirm.value_or(false))) {
        logger.log("[Profile] Отказ: название или подтверждение");
        server->send(400,"text/plain; charset=utf-8","Проверьте название (1–30 символов), номер и подтверждение");
        return;
    }
    String key=selected.value_or(String(""));
    if (!configManager) {
        server->send(503,"text/plain","Config unavailable");
        return;
    }
    // Сохраняем текущий конфиг
    // Этап 4 (C2): потокобезопасная копия конфига
    SystemConfig cfg;
    if (!configManager->getConfigCopy(cfg)) {
        server->send(503, "text/plain", "Config busy");
        return;
    }
    
    String json = "{";
    json += "\"name\":\"" + profileEscape(name) + "\",";
    json += "\"emergencyTime\":" + String(cfg.emergencyTime) + ",";
    json += "\"nasebTime\":" + String(cfg.nasebTime) + ",";
    json += "\"reklapTime\":" + String(cfg.reklapTime) + ",";
    json += "\"boxMaxTemp\":" + String(cfg.boxMaxTemp) + ",";
    json += "\"power\":" + String(cfg.power) + ",";
    json += "\"asVolume\":" + String(cfg.asVolume) + ",";
    json += "\"headsManualMl\":" + String(cfg.headsManualMl) + ","; // Сессия 14: в профиле, как asVolume
    json += "\"razgonTemp\":" + String(cfg.razgonTemp) + ",";
    json += "\"bakStopTemp\":" + String(cfg.bakStopTemp) + ",";
    // Сессия 10: в профиле midterm/midterm_abv тоже в °C/% с одним знаком;
    // старые профили (целые) совместимы — парсер переводит их в x10 (см. handleLoadProfile)
    json += "\"midterm\":" + String(cfg.midterm * 0.1f, 1) + ",";
    json += "\"midterm_abv\":" + String(cfg.midterm_abv * 0.1f, 1) + ",";
    json += "\"heaterType\":" + String(cfg.heaterType) + ",";
    json += "\"fullPwr\":" + String(cfg.fullPwr ? "true" : "false") + ",";
    json += "\"valveuse\":" + String(cfg.valveuse ? "true" : "false") + ",";
    json += "\"mixerEnabled\":" + String(cfg.mixerEnabled ? "true" : "false") + ",";
    json += "\"mixerOnTime\":" + String(cfg.mixerOnTime) + ",";
    json += "\"mixerOffTime\":" + String(cfg.mixerOffTime) + ",";
    json += "\"tsaLimit\":" + String(cfg.tsaLimit) + ",";
    json += "\"cycleLim\":" + String(cfg.cycleLim) + ",";
    json += "\"histeresis\":" + String(cfg.histeresis, 2) + ",";
    json += "\"delta\":" + String(cfg.delta, 2) + ",";
    json += "\"useHeadValve\":" + String(cfg.useHeadValve ? "true" : "false") + ",";
    json += "\"bodyValveNC\":" + String(cfg.bodyValveNC ? "true" : "false") + ",";
    json += "\"headsTypeKSS\":" + String(cfg.headsTypeKSS ? "true" : "false") + ",";
    json += "\"calibration\":" + String(cfg.calibration ? "true" : "false") + ",";
    json += "\"valve_head_capacity\":" + String(cfg.valve_head_capacity) + ",";
    json += "\"valve_body_capacity\":" + String(cfg.valve_body_capacity) + ",";
    json += "\"valve0_body_capacity\":" + String(cfg.valve0_body_capacity) + ",";
    json += "\"minOpenTime\":" + String(cfg.minOpenTime) + ",";
    json += "\"speedHeadCorr\":" + String(cfg.speedHeadCorr) + ",";
    json += "\"speedBodyCorr\":" + String(cfg.speedBodyCorr);
    json += "}";
    
    SettingsJson verified(json,error);
    if (!error.length() && verified.getString("name").value_or(String(""))==name) error=storeProfile(key,json);
    else error="Не удалось сформировать профиль";
    if (error.length()) {
        logger.log("[Profile] "+error);
        server->send(503,"text/plain; charset=utf-8",error);
        return;
    }
    logger.log("[Profile] Saved: "+key);
    server->send(200,"text/plain",key);
}

void AppNetwork::handleListProfiles() {
    const int page=server->arg("page").toInt();
    if (page<0 || page>19999) {
        server->send(400,"text/plain","Invalid page");
        return;
    }
    // Берём только имена текущей страницы. Файлы читаем по одному с освобождением SD.
    std::vector<String> keys;
    bool more=false;
    String error;
    {
        SDScopeLock lock;
        if (!lock.locked) error="SD занята";
        else {
            File dir=SD.open("/profiles");
            if (!dir || !dir.isDirectory()) error="Не удалось открыть каталог профилей";
            else {
                int skip=page*50;
                while (File f=dir.openNextFile()) {
                    String key=f.name();
                    if (f.isDirectory() || !profileKey(key)) continue;
                    if (skip>0) { --skip; continue; }
                    if (keys.size()==50) {more=true; break;}
                    keys.push_back(key);
                }
            }
        }
    }
    String json="{\"profiles\":[";
    bool first=true;
    for (const String& key:keys) {
        String data;
        if (readProfileFile("/profiles/"+key,data,error)!=200) break;
        String invalid;
        SettingsJson parsed(data,invalid);
        auto name=parsed.getString("name");
        const String label=invalid.length() || !name || !profileTitle(*name) ? String("Повреждённый профиль") : profileEscape(*name);
        if (!first) json+=",";
        first=false;
        json+="{\"file\":\""+key+"\",\"name\":\""+label+"\"}";
    }
    if (error.length()) {
        logger.log("[Profile] "+error);
        server->send(503,"text/plain; charset=utf-8",error);
        return;
    }
    json+=more?"],\"more\":true}":"],\"more\":false}";
    server->send(200,"application/json",json);
}

// === С45-2 (Этап 6 шаг 6.3): СПИСОК ОТЧЁТОВ о перегонках ===
// GET /api/reports -> {"reports":[{"n":"report_RECT_20261218_1153.html","s":54321},...]}
// n — имя файла на SD (папка /report), s — размер в байтах.
// Дату и процесс веб-страница разбирает из имени (шаг 6.1 даёт имена
// report_<DIST|RECT>_ГГГГММДД_ЧЧММ.html; если часы не были синхронизированы —
// вместо даты секунды от включения, тогда веб покажет имя как есть).
// Папку /report создаёт TelemetryLogger::beginProcess на старте процесса;
// если процесса ещё не было — папки нет, отвечаем пустым списком (не ошибкой).
void AppNetwork::handleApiReports() {
    String json = "{\"reports\":[";

    SDScopeLock lock;
    if (!lock.locked) {
        server->send(503, "application/json", "{\"error\":\"SD busy\"}");
        return;
    }

    File dir = SD.open("/report");
    if (!dir || !dir.isDirectory()) {
        json += "]}";
        server->send(200, "application/json", json);
        return;
    }

    // Лимит: ротация телеметрии держит CSV_KEEP_SESSIONS=10 последних прогонов
    // (каждому соответствует один отчёт). 30 — запас на нештатные случаи
    // (ручные копии на SD), чтобы «мусорная» папка не раздувала ответ.
    const int MAX_REPORTS = 30;
    bool first = true;
    int count = 0;
    for (File f = dir.openNextFile(); f && count < MAX_REPORTS; f = dir.openNextFile()) {
        String name = String(f.name());
        // Отдаём только свои файлы отчётов: префикс report_ и суффикс .html
        if (!f.isDirectory() && name.startsWith("report_") && name.endsWith(".html")) {
            if (!first) json += ",";
            first = false;
            count++;
            json += "{\"n\":\"" + name + "\",\"s\":" + String(f.size()) + "}";
        }
        f.close();
    }
    dir.close();
    json += "]}";
    server->send(200, "application/json", json);
}

// === С45-2 (Этап 6 шаг 6.3): ОТДАЧА ОДНОГО ОТЧЁТА ===
// GET /report?name=report_RECT_20261218_1153.html -> содержимое файла с SD.
// Защита от выхода за пределы папки (path traversal): имя обязано иметь вид
// report_*.html и состоять ТОЛЬКО из букв/цифр/подчёркивания/точки — «..»,
// слэши и прочие символы отсекаются, путь всегда строится как "/report/"+имя.
// Открытие файла — с коротким retry как у главной страницы (строка / выше):
// SD может быть занята записью лога, повтор через 10 мк помогает.
// Само ЧТЕНИЕ без мьютекса — так же, как serveStatic("/"): чтение с SD
// потокобезопасно на уровне библиотеки, а держать мьютекс на 1-2 секунды
// стриминга нельзя — встанут записи лога и телеметрии.
void AppNetwork::handleReportFile() {
    if (!server->hasArg("name")) {
        server->send(400, "text/plain; charset=utf-8", "Missing name");
        return;
    }
    String name = server->arg("name");

    bool okShape = (name.length() >= 12) && (name.length() <= 80)
                   && name.startsWith("report_") && name.endsWith(".html");
    for (unsigned int i = 0; i < name.length() && okShape; i++) {
        char c = name.charAt(i);
        if (!(isalnum((unsigned char)c) || c == '_' || c == '.')) okShape = false;
    }
    // «..» внутри имени не остаётся даже теоретически (точка разрешена,
    // поэтому проверяем явно) — на случай обхода через "report_.._.html".
    if (!okShape || name.indexOf("..") >= 0) {
        server->send(400, "text/plain; charset=utf-8", "Bad name");
        return;
    }

    String path = "/report/" + name;
    File file;
    for (int retry = 0; retry < 3; retry++) {
        file = SD.open(path, "r");
        if (file) break;
        delay(10);
    }
    if (!file) {
        server->send(404, "text/plain; charset=utf-8", "Report Not Found");
        return;
    }
    // charset=utf-8 в типе — то же решение, что для /api/logs (С41): отчёт
    // открывается как отдельный документ, но у него есть свой <meta charset>,
    // заголовок — дополнительная страховка от «кракозябр».
    server->streamFile(file, "text/html; charset=utf-8");
    file.close();
}

// === С49-2 (Л-3а): ПОЛНЫЙ ЭКСПОРТ ЖУРНАЛА ===
// GET /api/logfile -> весь файл /system.log как скачиваемый файл.
// Отличие от /api/logs: тот отдаёт последние ~16 КБ (окно readLastLog), а файл
// ротацией ограничен 100 КБ — при разборе прогона начало событий терялось.
// Файл отдаётся ЦЕЛИКОМ потоково, стиль /report (С45-2): открытие с коротким
// retry (SD может быть занята записью лога), чтение БЕЗ мьютекса (потокобезопасно
// на уровне библиотеки; держать мьютекс на время стриминга нельзя — встали бы
// записи лога и телеметрии). Заголовок Content-Disposition превращает ответ в
// скачивание (браузер сохранит файл как system.log); charset=utf-8 в типе —
// то же решение, что для /api/logs (С41): если браузер вместо скачивания
// откроет файл вкладкой, кириллица не превратится в «кракозябры». BOM внутри
// файла сохраняется — файл отдаётся как есть, Блокнот Windows распознает
// UTF-8 сам (С38). Путь фиксированный — path traversal исключён конструктивно.
// Если журнал дописывается во время стриминга, длина ответа фиксируется по
// размеру на момент старта — ответ не ломается, новые строки просто не
// попадают в ЭТУ выгрузку (попадут в следующую).
void AppNetwork::handleApiLogFile() {
    File file;
    for (int retry = 0; retry < 3; retry++) {
        file = SD.open("/system.log", "r");
        if (file) break;
        delay(10);
    }
    if (!file) {
        // Файла может не быть на свежей SD до первой записи лога
        server->send(404, "text/plain; charset=utf-8", "Log file not found");
        return;
    }
    server->sendHeader("Content-Disposition", "attachment; filename=\"system.log\"");
    server->streamFile(file, "text/plain; charset=utf-8");
    file.close();
}

void AppNetwork::handleLoadProfile() {
    String error;
    const String body = server->arg("plain");
    SettingsJson request(body, error);
    const auto key = request.getString("file");
    if (!key || error.length() || !profileKey(*key)) {
        logger.log("[Profile] Отказ: неверное имя файла");
        server->send(400, "text/plain; charset=utf-8", "Неверное имя файла профиля");
        return;
    }
    const String filename = "/profiles/" + *key;
    String content;
    const int code = readProfileFile(filename, content, error);
    if (code != 200 || !configManager) {
        if (code == 200) error = "Настройки недоступны";
        logger.log(String("[Profile] Отказ: ") + error);
        server->send(code == 200 ? 503 : code, "text/plain; charset=utf-8", error);
        return;
    }

    // А16. Разбор вне блокировки, затем одно применение и одно сохранение.
    const SettingsUpdate changes(content, true);
    String reason;
    if (!configManager->saveChanges(changes, &reason)) {
        if (reason.length()) {
            logger.log(String("[Profile] Отказ: ") + reason);
            server->send(changes.error.length() ? 400 : 409, "text/plain; charset=utf-8", reason);
            return;
        }
        logger.log("[Profile] Отказ: настройки заняты или запись не удалась");
        server->send(503, "text/plain; charset=utf-8", "Настройки заняты или запись не удалась");
        return;
    }
    Serial.println("[Profile] Loaded: " + filename);
    logger.log("[Profile] Loaded: " + filename);
    
    server->send(200, "text/plain", "Profile loaded");
}
