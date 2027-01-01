#ifndef REPORTGENERATOR_H
#define REPORTGENERATOR_H

#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <vector>
#include "SDLogger.h"   // sdMutex + SDScopeLock + logger — общий доступ к SD-карте

// ==================== Этап 6 (С44, шаг 6.2): HTML-ОТЧЁТ О ПЕРЕГОНКЕ ====================
// Что это: по CSV-телеметрии прогона (/data/run_*.csv — шаг 6.1) прошивка строит
// самодостаточный HTML-отчёт /report/report_*.html: сводка (процесс, дата,
// длительность, итоговые объёмы) + 3 графика SVG — температуры, скорость отбора,
// объёмы нарастающим итогом. Под графиком температур — цветные полосы этапов.
// Файл открывается в любом браузере двойным щелчком: интернет и внешние
// библиотеки не нужны (инлайн-CSS, без JavaScript).
//
// Как строится (память от длины прогона НЕ зависит):
//   Проход 1 (скан): границы осей (мин/макс), сегменты этапов, итоговые
//     значения. В памяти только числа.
//   Проход 2 (точки): координаты линий. Строки CSV прореживаются до
//     REPORT_MAX_POINTS точек на линию (config.h) — потолок памяти фиксированный.
//   Отчёт пишется кусками под общим sdMutex (SPI-шина одна на всех), между
//   кусками другие задачи (лог, веб) спокойно пользуются SD.
//
// Где вызывается: ProcessEngine::changeStage() при входе в FINISHING_WORK —
// начало ФИНИША (решение автора 2026-12-18: охлаждение в CSV не пишется и в
// отчёт не попадает). Генерация ~1-2 с: LCD замирает на это время, активная
// фаза перегонки уже закончена — безопасно (сторож 30 с не сработает).
//
// Модуль только пишет файл: на логику процесса не влияет. Не получилось —
// причина в /system.log, ФИНИШ идёт как шёл. Имя отчёта — пара к CSV
// (run_ -> report_, .csv -> .html): ту же пару удаляет ротация прогонов.
// ======================================================================================

class ReportGenerator {
public:
    // Построить отчёт по CSV. csvPath — полный путь "/data/run_RECT_...csv".
    // Отчёт ложится рядом: "/report/report_RECT_...html". true = записан.
    bool generateFromCsv(const String& csvPath, unsigned long written, const String& loss);

private:
    // --- сегмент этапа для цветных полос под графиком температур ---
    struct StageSeg {
        unsigned long t0 = 0;    // секунда прогона, начало сегмента
        unsigned long t1 = 0;    // секунда прогона, конец сегмента
        String name = "";        // имя этапа, как в CSV (RAZGON, TELO...)
    };

    // --- результат прохода 1 (скан): только числа и короткий список этапов ---
    struct Scan {
        String reason;
        int readCount=0;
        uint32_t fingerprint=0;
        bool graphs=true;
        int rowCount = 0;                  // строк данных (без строки заголовка)
        unsigned long t0 = 0;              // первая секунда прогона
        unsigned long t1 = 0;              // последняя секунда прогона
        float tMin[4] = {0, 0, 0, 0};      // мин/макс температур: куб, царга, TSA, вода
        float tMax[4] = {0, 0, 0, 0};
        bool  tHas[4] = {false, false, false, false}; // была ли валидная точка
        float speedMax = 0;                // максимум скоростей (мл/ч)
        float volMax = 0;                  // максимум объёмов (л)
        bool hasHeads = false, hasBody = false;
        float volHeadsLast = 0;            // итоговый объём голов (из последней строки)
        float volBodyLast = 0;             // итоговый объём тела
        float strengthLast = 0;            // последняя крепость в струе, %
        std::vector<StageSeg> segs;        // сегменты этапов по порядку
    };

    // --- шкалы осей (вычисляются между проходами, по ним считаются точки) ---
    struct Scales {
        unsigned long t0 = 0;              // ось X: начало, сек от старта
        unsigned long t1 = 0;              // ось X: конец
        float tLo = 0;                     // ось Y температур, низ
        float tHi = 100;                   // ось Y температур, верх
        float sHi = 1000;                  // ось Y скоростей (мл/ч), от 0
        float vHi = 1;                     // ось Y объёмов (л), от 0
    };

    // --- служебные шаги генерации ---
    bool scanCsv(const String& csvPath, Scan& sc);                 // проход 1
    bool collectPoints(const String& csvPath, const Scan& sc,
                       const Scales& ks, String* pts, int* cnt);   // проход 2
    bool writeHtml(const String& repPath, const String& csvPath,
                   const Scan& sc, const Scales& ks,
                   const String& procRaw, const String& dateStr,
                   String* pts, int* cnt);                          // сборка HTML

    void writeChartFrame(const Scan& sc, const Scales& ks, bool withBands,
                         float yLo, float yHi, float yStep);       // каркас SVG
    void writeSeries(const String& pts, int cnt, const char* color); // одна линия

    // --- запись отчёта: файл держим открытым, пишем кусками под sdMutex ---
    bool outOpen(const String& repPath);
    bool outWrite(const String& chunk);
    void outClose(const String& repPath, bool removeOnFail);
    File out;                  // открытый файл отчёта (только внутри генерации)
    bool outFailed = false;    // SD отказала — дальше не пишем, файл удаляем
};

#endif // REPORTGENERATOR_H
