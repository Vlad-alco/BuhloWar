#include "TelemetryLogger.h"
#include "config.h"
#include <time.h>
#include <dirent.h>
#include <errno.h>
#include <nvs.h>
#include "ArchiveOrder.h"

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
    open=false;
    rowsWritten=0;
    writeError="";
    csvName=csvPath="";
    String note;
    {
        SDScopeLock lock;
        Archive29::List files;
        bool ready=lock.locked && SD.cardSize()>0;
        if (ready) {
            SD.mkdir("/data");
            SD.mkdir("/report");
            ready=Archive29::scan(files,false) && Archive29::scan(files,true);
        }
        // Даже без карты принятый запуск занимает номер. Пропуски допустимы.
        uint32_t number=Archive29::reserve(files.highest);
        if (!number) note="CSV: ошибка счётчика ESP32, запись пропущена";
        else if (!ready) note="CSV: SD занята, недоступна или каталог не прочитан";
        else {
            String name=buildBaseName(processName)+"_N"+String(number)+".csv";
            String path="/data/"+name;
            // Не открывать занятое имя с очисткой, даже если остался только HTML.
            if (SD.exists(path) || SD.exists(Archive29::pairName(name)))
                note="CSV: имя занято "+name;
            else {
                File file=SD.open(path,FILE_WRITE);
                static const uint8_t bom[]={0xEF,0xBB,0xBF};
                static const char header[]="sec;этап;T_куб;T_царга;T_TSA;T_вода;крепость;давление;"
                  "скор_тела;скор_гол;объём_гол;объём_тело;вода;ТЭН;клапан_гол;клапан_тело";
                bool good=file && file.write(bom,sizeof(bom))==sizeof(bom) &&
                          file.println(header)==sizeof(header)-1+2;
                if (file) file.close();
                if (!good) note="CSV: не записан заголовок "+name;
                else {
                    csvPath=path;
                    csvName=name;
                    open=true;
                    Archive29::add(files,name.c_str(),false);
                    note=Archive29::rotate(files);
                }
            }
        }
    }
    // Журнал сам берёт замок SD, поэтому вызываем его после выхода из блока.
    if (note.length()) logger.log(note);
    if (open) logger.log("CSV: телеметрия начата: "+csvPath);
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
    if (writeError.length()) logger.log("CSV: "+writeError+" "+csvName);
    logger.log("CSV: телеметрия завершена: " + csvName
             + " (строк: " + String((unsigned long)rowsWritten) + ")");
}

// ==================== СЛУЖЕБНЫЕ ====================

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

// Дописать строку: открыл-дописал-закрыл под мьютексом, 3 повтора при неудаче
// (тот же стиль, что logger.log). Файл не держится открытым между строками —
// данные переживают перезагрузку, веб-серверу не с чем конфликтовать.
void TelemetryLogger::appendLine(const String& line) {
    SDScopeLock lock;
    if (!lock.locked) {
        // Мьютекс не достался (кто-то долго читает SD) — лучше потерять одну
        // строку графика, чем блокировать поток процесса.
        if (!writeError.length()) writeError="SD занята при записи строки";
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
        if (!writeError.length()) writeError="CSV не открылся для записи строки";
        return;
    }
    // При короткой записи не повторяем уже записанную часть строки.
    const bool complete=file.println(line)==line.length()+2;
    file.close();
    if (!complete) {
        if (!writeError.length()) writeError="Строка CSV записана не полностью";
        return;
    }
    rowsWritten++;
    Serial.println("CSV: " + line);   // Дублируем в Serial для отладки
}
