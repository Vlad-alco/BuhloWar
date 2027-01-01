#ifndef TELEMETRYLOGGER_H
#define TELEMETRYLOGGER_H

#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include "SDLogger.h"   // sdMutex + SDScopeLock — общий доступ к SD-карте

// ==================== Этап 6 (С44): CSV-ТЕЛЕМЕТРИЯ ПРОГОНА ====================
// Что это: отдельный модуль, который во время перегонки пишет телеметрию
// (время, этап, температуры, крепость, скорости отбора, объёмы, состояния
// выходов) в файл на SD:
//   /data/run_<DIST|RECT>_<ГГГГММДД_ЧЧММ>.csv
// Зачем: генератор HTML-отчёта с графиками (шаг 6.2, BACKLOG п.1.3) строит
// отчёт по завершённому прогону из этих строк. Роли разделены (решение
// автора): /system.log — «человеческий» лог для чтения и разбора сессий,
// CSV — «машинные» данные одинакового формата для графиков.
// Когда пишется строка: раз в CSV_INTERVAL_SEC секунд (config.h) + при каждой
// смене этапа. Только пока идёт процесс; в IDLE — тишина.
// Как пишется: по одной строке «открыл-дописал-закрыл» (тот же стиль, что у
// logger.log) — данные переживают перезагрузку, файл не держится открытым
// между строками. Всё под общим sdMutex (SPI-шина у SD одна на всех).
// Модуль ТОЛЬКО наблюдает и пишет: на логику процесса не влияет. Если SD
// недоступна — телеметрия молча не пишется, процесс идёт как шёл.
// =============================================================================

// Порядок колонок ФИКСИРОВАН, разделитель ';' (Excel по двойному щелчку
// открывает такой файл сам, без мастера импорта). Заголовок пишется при
// создании файла. Невалидное значение = пустая клетка (между ; ;).
//   sec;этап;T_куб;T_царга;T_TSA;T_вода;крепость;давление;
//   скор_тела;скор_гол;объём_гол;объём_тело;вода;ТЭН;клапан_гол;клапан_тело
//   пример: 745;TELO;92.4;78.25;45.1;22.4;91.3;745;648;0;2.10;0.15;1;1;0;1
struct TelemetrySample {
    unsigned long tSec = 0;        // Секунды от старта процесса
    String stage = "";             // Название этапа (как в /system.log)

    float tTank = 0.0f;    bool tankValid = false;    // Куб
    float tTsar = 0.0f;    bool tsarValid = false;    // Царга (верх)
    float tTsa  = 0.0f;    bool tsaValid  = false;    // TSA (дефлегматор)
    float tAqua = 0.0f;    bool aquaValid = false;    // Вода/дистиллят

    float strength = 0.0f;    bool strengthValid = false;  // Крепость в струе, %
    float pressureMm = 0.0f;  bool pressureValid = false;  // Давление, мм рт.ст.

    float speedBody  = 0.0f;  // Скорость тела, мл/ч (на ДИСТ всегда 0)
    float speedHeads = 0.0f;  // Скорость голов, мл/ч
    bool volumesValid = false; // DIST не измеряет объёмы голов и тела
    float volHeads   = 0.0f;  // Объём голов нарастающим итогом, л
    float volBody    = 0.0f;  // Объём тела нарастающим итогом, л

    bool waterOpen     = false;  // Клапан воды открыт
    bool heaterOn      = false;  // ТЭН включён
    bool headValveOpen = false;  // Клапан голов открыт
    bool bodyValveOpen = false;  // Клапан тела открыт
};

class TelemetryLogger {
public:
    // Начать новый прогон: создать папки /data и /report, удалить самые старые
    // прогоны сверх лимита CSV_KEEP_SESSIONS (вместе с их отчётами), создать
    // файл с UTF-8 BOM и строкой заголовка. processName — "DIST"/"RECT"
    // (входит в имя файла: run_RECT_20261218_1432.csv).
    void beginProcess(const String& processName);

    // Дописать одну строку телеметрии (значения из TelemetrySample).
    void writeRow(const TelemetrySample& s);

    // Завершить прогон: закрыть файл — строки больше не пишутся.
    // Идемпотентно: повторный вызов (второй путь выхода из процесса)
    // ничего не делает. Генерация отчёта — шаг 6.2, сюда не входит.
    void endProcess();

    bool isOpen() const { return open; }        // Идёт ли запись текущего прогона
    const String& fileName() const { return csvName; }  // Имя файла без папки
    // Полный путь текущего/последнего CSV ("/data/run_...csv") — вход для
    // генератора отчёта (шаг 6.2). После endProcess путь сохраняется.
    unsigned long written() const { return rowsWritten; }
    const String& loss() const { return writeError; }
    const String& filePath() const { return csvPath; }

private:
    String writeError;  // Первая причина неполноты, даже если SD снова доступна.
    bool open = false;                 // Открыт ли файл текущего прогона
    String csvPath = "";               // Полный путь "/data/run_....csv"
    String csvName = "";               // Только имя файла (для логов)
    unsigned long rowsWritten = 0;     // Строк записано в текущий файл

    String buildBaseName(const String& processName); // "run_RECT_20261218_1432"
    void appendLine(const String& line);             // Открыл-дописал-закрыл
};

#endif // TELEMETRYLOGGER_H
