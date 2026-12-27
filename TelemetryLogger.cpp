#include "TelemetryLogger.h"
#include "config.h"
#include <time.h>

// ==================== Этап 6 (С44): CSV-ТЕЛЕМЕТРИЯ ПРОГОНА ====================
// Реализация. Все обращения к SD — под общим sdMutex через SDScopeLock
// (SDLogger.h): SPI-шина карты одна на прошивку, веб-сервер и лог — без
// мьютекса шину повредим. Стиль записи повторяет logger.log: короткие
// «открыл-дописал-закрыл» с 3 повторами при неудаче.
// =============================================================================

// Нормализованное имя файла без пути: File::name() в разных версиях
// Arduino-esp32 (2.x/3.x — оба наши сборочные окружения) может вернуть
// имя с путём или без — берём часть после последнего '/'.
static String telemetryBaseName(const String& n) {
    int slash = n.lastIndexOf('/');
    return (slash >= 0) ? n.substring(slash + 1) : n;
}

// ==================== НАЧАЛО ПРОГОНА ====================
void TelemetryLogger::beginProcess(const String& processName) {
    open = false;        // На случай рестарта без endProcess
    rowsWritten = 0;

    if (!sdAvailable()) {
        Serial.println("[Telemetry] SD недоступна — CSV-телеметрия не пишется");
        return;
    }

    // Папки для CSV (/data) и отчётов (/report, шаг 6.2). mkdir не трогает
    // уже существующие папки.
    {
        SDScopeLock lock;
        if (!lock.locked) {
            Serial.println("[Telemetry] SD занята — старт телеметрии пропущен");
            return;
        }
        SD.mkdir("/data");
        SD.mkdir("/report");
    }

    // Не даём файлам копиться бесконечно: удаляем самые старые прогоны,
    // чтобы после создания нового осталось ровно CSV_KEEP_SESSIONS.
    rotateOldSessions();

    // Имя файла: run_<процесс>_<дата_время>.csv. Если файл с таким именем
    // уже есть (два старта в одну минуту) — добавляем _2, _3... чтобы НЕ
    // затереть старый прогон.
    String base = buildBaseName(processName);
    String candidate = "/data/" + base + ".csv";
    int suffix = 1;
    {
        SDScopeLock lock;
        if (!lock.locked) {
            Serial.println("[Telemetry] SD занята — старт телеметрии пропущен");
            return;
        }
        while (SD.exists(candidate) && suffix < 10) {
            suffix++;
            candidate = "/data/" + base + "_" + String(suffix) + ".csv";
        }
        // Создаём файл и сразу пишем UTF-8 BOM + строку заголовка колонок.
        // BOM (как у /system.log, С38-П2) — чтобы Excel сам понял кодировку
        // и русские названия колонок не превратились в «Ñ‹Ñ€Ð¾Ðµ».
        File f = SD.open(candidate, FILE_WRITE);   // FILE_WRITE = создать/очистить
        if (!f) {
            Serial.println("[Telemetry] Не удалось создать " + candidate);
            return;
        }
        static const uint8_t utf8Bom[3] = {0xEF, 0xBB, 0xBF};
        f.write(utf8Bom, 3);
        f.println("sec;этап;T_куб;T_царга;T_TSA;T_вода;крепость;давление;"
                  "скор_тела;скор_гол;объём_гол;объём_тело;вода;ТЭН;клапан_гол;клапан_тело");
        f.close();
    }

    csvPath = candidate;
    csvName = telemetryBaseName(csvPath);
    open = true;

    // Видимость в «человеческом» логе: откуда взялся отчёт за этот прогон.
    logger.log("CSV: телеметрия начата: " + csvPath);
}

// ==================== СТРОКА ТЕЛЕМЕТРИИ ====================
void TelemetryLogger::writeRow(const TelemetrySample& s) {
    if (!open) return;

    // Собираем строку по фиксированному порядку колонок (см. заголовок в
    // beginProcess). Пустая клетка = значение недоступно (датчик не отвечает,
    // крепость ещё не определена и т.п.).
    String row = String(s.tSec);
    row += ";" + s.stage;
    row += ";" + (s.tankValid ? String(s.tTank, 1) : String(""));
    row += ";" + (s.tsarValid ? String(s.tTsar, 2) : String(""));  // 2 знака: разбор «залёта» идёт по сотым градуса
    row += ";" + (s.tsaValid  ? String(s.tTsa, 1)  : String(""));
    row += ";" + (s.aquaValid ? String(s.tAqua, 1) : String(""));
    row += ";" + (s.strengthValid ? String(s.strength, 1)   : String(""));
    row += ";" + (s.pressureValid ? String(s.pressureMm, 0) : String(""));
    row += ";" + String(s.speedBody, 0);
    row += ";" + String(s.speedHeads, 0);
    row += ";" + (s.volumesValid ? String(s.volHeads, 2) : String(""));
    row += ";" + (s.volumesValid ? String(s.volBody, 2) : String(""));
    row += ";" + String(s.waterOpen ? 1 : 0);
    row += ";" + String(s.heaterOn ? 1 : 0);
    row += ";" + String(s.headValveOpen ? 1 : 0);
    row += ";" + String(s.bodyValveOpen ? 1 : 0);

    appendLine(row);
}

// ==================== КОНЕЦ ПРОГОНА ====================
void TelemetryLogger::endProcess() {
    if (!open) return;   // Идемпотентно: второй путь выхода уже закрыл файл
    open = false;
    // Итог в «человеческий» лог: видно, что отчёт этого прогона готов к шагу 6.2.
    logger.log("CSV: телеметрия завершена: " + csvName
             + " (строк: " + String((unsigned long)rowsWritten) + ")");
}

// ==================== СЛУЖЕБНЫЕ ====================

// Лёгкая проверка карты: cardSize()>0 значит карта отвечает. Под мьютексом —
// cardSize() делает SPI-транзакцию.
bool TelemetryLogger::sdAvailable() {
    SDScopeLock lock;
    if (!lock.locked) return false;
    return SD.cardSize() > 0;
}

// База имени файла с датой/временем. Если системное время ещё не выставлено
// (RTC/NTP не успели синхронизироваться) — порог тот же, что в SDLogger —
// вместо даты используем секунды от включения: имя всё равно уникальное.
String TelemetryLogger::buildBaseName(const String& processName) {
    time_t now = time(nullptr);
    if (now > 1609459200) {
        struct tm* t = localtime(&now);
        char buf[24];
        strftime(buf, sizeof(buf), "%Y%m%d_%H%M", t);
        return "run_" + processName + "_" + String(buf);
    }
    return "run_" + processName + "_" + String(millis() / 1000);
}

// Хранить последние CSV_KEEP_SESSIONS прогонов: считаем run_*.csv в /data и,
// пока их не меньше лимита (новому прогону нужно место), удаляем самый старый
// CSV вместе с его отчётом. Имена содержат дату — алфавитный порядок совпадает
// с порядком по времени, поэтому «самый старый» = минимальное имя.
// Вызывается один раз на старт процесса — перебор маленькой папки дешёвый.
void TelemetryLogger::rotateOldSessions() {
    SDScopeLock lock;
    if (!lock.locked) return;   // Мьютекс не достался — удалять не будем, файлы не пропадут

    // 1) Считаем существующие CSV
    int count = 0;
    {
        File dir = SD.open("/data");
        if (!dir) return;   // Папки нет — удалять нечего
        for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
            String n = telemetryBaseName(f.name());
            if (n.startsWith("run_") && n.endsWith(".csv")) count++;
            f.close();
        }
        dir.close();
    }

    // 2) Пока файлов не меньше лимита — находим и удаляем старейший (и парный отчёт)
    while (count >= CSV_KEEP_SESSIONS) {
        String oldest = "";
        File dir = SD.open("/data");
        if (!dir) return;
        for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
            String n = telemetryBaseName(f.name());
            if (n.startsWith("run_") && n.endsWith(".csv")) {
                if (oldest == "" || n < oldest) oldest = n;
            }
            f.close();
        }
        dir.close();
        if (oldest == "") return;   // CSV больше нет — защита от зацикливания

        SD.remove("/data/" + oldest);
        // Парный отчёт (создаётся в шаге 6.2): report_ вместо run_, .html вместо .csv
        String rep = oldest;
        rep.replace("run_", "report_");
        rep.replace(".csv", ".html");
        SD.remove("/report/" + rep);
        Serial.println("[Telemetry] Ротация: удалён " + oldest);
        count--;
    }
}

// Дописать строку: открыл-дописал-закрыл под мьютексом, 3 повтора при неудаче
// (тот же стиль, что logger.log). Файл не держится открытым между строками —
// данные переживают перезагрузку, веб-серверу не с чем конфликтовать.
void TelemetryLogger::appendLine(const String& line) {
    SDScopeLock lock;
    if (!lock.locked) {
        // Мьютекс не достался (кто-то долго читает SD) — лучше потерять одну
        // строку графика, чем блокировать поток процесса.
        Serial.println("[Telemetry] SD занята — строка CSV пропущена");
        return;
    }
    const int maxRetries = 3;
    File file;
    for (int retry = 0; retry < maxRetries; retry++) {
        file = SD.open(csvPath, FILE_APPEND);
        if (file) break;
        delay(10);   // Пауза между попытками
    }
    if (!file) {
        Serial.println("[Telemetry] Не удалось открыть " + csvPath + " — строка пропущена");
        return;
    }
    file.println(line);
    file.close();
    rowsWritten++;
    Serial.println("CSV: " + line);   // Дублируем в Serial для отладки
}
