#include "ReportGenerator.h"
#include "config.h"
#include <time.h>
#include <math.h>
#include <stdlib.h>

// ==================== Этап 6 (С44, шаг 6.2): ГЕНЕРАТОР HTML-ОТЧЁТА ====================
// Реализация. Два прохода по CSV (скан -> точки), HTML пишется кусками под
// общим sdMutex. Геометрия графиков — в пикселях SVG (viewBox 800x310),
// ширину на странице задаёт CSS (svg{width:100%}).
// Колонки CSV (16, разделитель ';') описаны в TelemetryLogger.h — там единый
// источник правды формата. Здесь колонки адресуются по индексу:
//   0 sec | 1 этап | 2..5 T_куб/царга/TSA/вода | 6 крепость | 7 давление
//   8 скор_тела | 9 скор_гол | 10 объём_гол | 11 объём_тело | 12..15 выходы
// ======================================================================================

// ---------- геометрия SVG (одна для всех трёх графиков) ----------
static const int SVG_W  = 800;
static const int SVG_H  = 310;
static const int PLOT_L = 52;   // отступ слева — подписи оси Y
static const int PLOT_R = 10;
static const int PLOT_T = 14;   // отступ сверху
static const int PLOT_W = SVG_W - PLOT_L - PLOT_R;                 // 738
static const int BAND_H  = 18;  // высота полосы этапов
static const int BAND_GAP = 8;  // зазор между графиком и полосой этапов
static const int PLOT_H  = SVG_H - PLOT_T - 14 - BAND_H - BAND_GAP; // 256
static const int BAND_Y  = PLOT_T + PLOT_H + BAND_GAP;              // 278
static const int XLABEL_Y = BAND_Y + BAND_H + 13;                   // 309

// ---------- цвета линий (семантика одинаковая на всех графиках) ----------
static const char* COL_TANK  = "#c0392b";  // куб — красный
static const char* COL_TSAR  = "#2471a3";  // царга — синий
static const char* COL_TSA   = "#1e8449";  // TSA — зелёный
static const char* COL_AQUA  = "#7f8c8d";  // вода — серый
static const char* COL_BODY  = "#7d3c98";  // тело — фиолетовый (скорость и объём)
static const char* COL_HEADS = "#ca6f1e";  // головы — оранжевый (скорость и объём)

// ---------- подписи и пастельные полосы этапов (словарь С42-1) ----------
struct StageStyle { const char* key; const char* ru; const char* fill; };
static const StageStyle STAGE_STYLES[] = {
    {"WATER_TEST",     "ТЕСТ ВОДЫ",  "#e9e9e9"},
    {"RAZGON",         "РАЗГОН",     "#ffe8cc"},
    {"WAITING",        "ОЖИДАНИЕ",   "#fff3bf"},
    {"OTBOR",          "ОТБОР",      "#d3f2e0"},
    {"REPLACEMENT",    "СМЕНА",      "#e6dcf7"},
    {"BAKSTOP",        "БАКСТОП",    "#ffd6d6"},
    {"NASEBYA",        "НА СЕБЯ",    "#d9ecff"},
    {"GOLOVY",         "ГОЛОВЫ",     "#ffdfef"},
    {"GOLOVY_OK",      "ГОЛОВЫ ОК",  "#f3e0ff"},
    {"TELO",           "ТЕЛО",       "#d6f0ff"},
    {"FINISHING_WORK", "ФИНИШ",      "#d9f2d9"},
    {"VALVE_CAL",      "КАЛИБРОВКА", "#e9e9e9"},
    {"SET_PW_AS",      "НАСТРОЙКА",  "#e9e9e9"},
    {"IDLE",           "—",          "#ececec"},
};
static const StageStyle* stageStyle(const String& name) {
    const int n = (int)(sizeof(STAGE_STYLES) / sizeof(STAGE_STYLES[0]));
    for (int i = 0; i < n; i++)
        if (name == STAGE_STYLES[i].key) return &STAGE_STYLES[i];
    return nullptr;   // неизвестное имя — серая полоса, подпись как в CSV
}

// ==================== РАЗБОР И ФОРМАТИРОВАНИЕ ====================

// Разбить строку CSV по ';'. maxF ограничивает: лишний хвост отбрасывается.
static int splitCsv(const String& line, String* f, int maxF) {
    int count = 0, start = 0;
    int len = line.length();
    for (int i = 0; i <= len && count < maxF; i++) {
        if (i == len || line.charAt(i) == ';') {
            f[count] = line.substring(start, i);
            f[count].trim();          // снимает и '\r' у последней клетки
            count++;
            start = i + 1;
        }
    }
    return count;
}

// Числа: наши клетки либо пустые (нет данных), либо правильные числа —
// проверяем первый символ, остальное доверяем toFloat().
static bool parseF(const String& s, float& v) {
    if (!s.length()) return false;
    char c = s.charAt(0);
    if (!(isDigit(c) || c == '-' || c == '.')) return false;
    v = s.toFloat();
    return true;
}

static bool parseUL(const String& s, unsigned long& v) {
    if (!s.length()) return false;
    char* end = nullptr;
    v = strtoul(s.c_str(), &end, 10);
    return (end != nullptr && end != s.c_str() && *end == '\0');
}

// Красивая верхняя граница оси: 1/2/2.5/5 × 10^n, не меньше v.
static float niceCeil(float v) {
    if (v <= 0) return 1.0f;
    float p = powf(10.0f, floorf(log10f(v)));
    float m[5] = {1.0f, 2.0f, 2.5f, 5.0f, 10.0f};
    for (int i = 0; i < 5; i++)
        if (m[i] * p >= v) return m[i] * p;
    return 10.0f * p;
}

// Число без лишних нулей: целые — без дробной части, остальные — 1 знак.
static String fmtNum(float v, int dec) {
    if (v == floorf(v)) return String((long)v);
    return String(v, dec);
}

// «1:05» — часы:минуты от начала прогона (часы не ограничены сутками).
static String fmtClock(unsigned long sec) {
    unsigned long h = sec / 3600;
    unsigned int  m = (sec % 3600) / 60;
    String s = String((unsigned long)h) + ":";
    if (m < 10) s += "0";
    return s + String(m);
}

// «6 ч 24 мин» / «35 мин».
static String fmtDur(unsigned long sec) {
    unsigned long h = sec / 3600;
    unsigned int  m = (sec % 3600) / 60;
    if (h > 0) {
        String s = String((unsigned long)h) + " ч ";
        if (m < 10) s += "0";
        return s + String(m) + " мин";
    }
    return String(m) + " мин";
}

// Текущее время для подписи «отчёт создан» (пусто, если часы не выставлены).
static String nowStr() {
    time_t now = time(nullptr);
    if (now > 1609459200) {
        char b[20];
        strftime(b, sizeof(b), "%d.%m.%Y %H:%M", localtime(&now));
        return String(b);
    }
    return "";
}

static String escHtml(const String& s) {
    String r = s;
    r.replace("&", "&amp;");
    r.replace("<", "&lt;");
    r.replace(">", "&gt;");
    return r;
}

// ---------- координаты -> пиксели SVG ----------
static float pxOf(unsigned long t, unsigned long t0, float pxPerSec) {
    if (t < t0) t = t0;
    return (float)PLOT_L + (float)(t - t0) * pxPerSec;
}
static float pyOf(float v, float lo, float hi) {
    if (hi <= lo) hi = lo + 1.0f;
    float f = (v - lo) / (hi - lo);
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    return (float)PLOT_T + (1.0f - f) * (float)PLOT_H;
}

// Добавить точку в список polyline: "x,y x,y ..." (1 знак после запятой).
static void addPt(String& pts, float x, float y) {
    if (pts.length()) pts += ' ';
    pts += String(x, 1);
    pts += ',';
    pts += String(y, 1);
}

// ---------- имена ----------
static String baseNameOf(const String& path) {
    int slash = path.lastIndexOf('/');
    return (slash >= 0) ? path.substring(slash + 1) : path;
}

// Имя отчёта — пара к CSV: run_ -> report_, .csv -> .html. ТО ЖЕ правило,
// что в ротации прогонов TelemetryLogger (CSV и отчёт удаляются вместе).
static String reportPathFor(const String& csvPath) {
    String base = baseNameOf(csvPath);
    base.replace("run_", "report_");
    base.replace(".csv", ".html");
    return "/report/" + base;
}

static String procLabel(const String& raw) {
    if (raw == "RECT") return "Ректификация";
    if (raw == "DIST") return "Дистилляция";
    return raw;
}

// Разбор имени CSV: run_<PROC>_<ГГГГММДД>_ЧЧММ[_N].csv (вариант без даты —
// когда часы не были синхронизированы: run_RECT_12345.csv).
static void parseCsvName(const String& csvPath, String& procRaw, String& dateStr) {
    String base = baseNameOf(csvPath);
    int dot = base.lastIndexOf('.');
    if (dot > 0) base = base.substring(0, dot);
    if (base.startsWith("run_")) base = base.substring(4);

    procRaw = base;
    dateStr = "";
    String tok[6];
    int nt = 0, start = 0;
    int len = base.length();
    for (int i = 0; i <= len && nt < 6; i++) {
        if (i == len || base.charAt(i) == '_') {
            tok[nt++] = base.substring(start, i);
            start = i + 1;
        }
    }
    procRaw = (nt > 0) ? tok[0] : base;

    if (nt >= 3 && tok[1].length() == 8 && tok[2].length() == 4) {
        bool digits = true;
        for (int i = 0; i < 8 && digits; i++) if (!isDigit(tok[1].charAt(i))) digits = false;
        for (int i = 0; i < 4 && digits; i++) if (!isDigit(tok[2].charAt(i))) digits = false;
        if (digits) {
            // ГГГГММДД ЧЧММ -> ДД.ММ.ГГГГ ЧЧ:ММ
            dateStr = tok[1].substring(6, 8) + "." + tok[1].substring(4, 6) + "." +
                      tok[1].substring(0, 4) + " " + tok[2].substring(0, 2) + ":" +
                      tok[2].substring(2, 4);
        }
    }
}

// ==================== ЧТЕНИЕ CSV ====================

// Читает ОДНУ строку из открытого CSV. Каждое чтение — под общим sdMutex:
// между строками другие задачи (лог, веб) спокойно работают с SD. Если
// мьютекс занят — ждём и повторяем ТУ ЖЕ строку (позиция файла не меняется).
// false = файл кончился (или SD занята дольше ~1 с — тогда отчёт строится
// по прочитанному, данные всё равно правильные).
static bool readLine(File& f, String& line) {
    for (int attempt = 0; attempt < 20; attempt++) {
        SDScopeLock lock;
        if (!lock.locked) { delay(50); continue; }
        if (!f.available()) return false;
        line = f.readStringUntil('\n');
        return true;
    }
    return false;
}

// ==================== ПРОХОД 1: СКАН ====================
bool ReportGenerator::scanCsv(const String& csvPath, Scan& sc) {
    File f;
    {
        SDScopeLock lock;
        if (!lock.locked) { Serial.println("[Report] SD занята — скан пропущен"); return false; }
        f = SD.open(csvPath, FILE_READ);
    }
    if (!f) {
        logger.log("ОТЧЁТ: не удалось открыть CSV: " + csvPath);
        return false;
    }

    String line, fl[16];
    bool header = true;               // первая строка = BOM + заголовок колонок
    while (readLine(f, line)) {
        line.trim();
        if (header) { header = false; continue; }
        if (!line.length()) continue;
        int n = splitCsv(line, fl, 16);
        if (n < 12) continue;         // строка неполная — мимо (объёмы не дошли)
        unsigned long t;
        if (!parseUL(fl[0], t)) continue;
        sc.rowCount++;
        if (sc.rowCount == 1) sc.t0 = t;
        sc.t1 = t;

        float v;
        for (int k = 0; k < 4; k++) {                       // температуры: колонки 2..5
            if (parseF(fl[2 + k], v)) {
                if (!sc.tHas[k]) { sc.tMin[k] = v; sc.tMax[k] = v; sc.tHas[k] = true; }
                else {
                    if (v < sc.tMin[k]) sc.tMin[k] = v;
                    if (v > sc.tMax[k]) sc.tMax[k] = v;
                }
            }
        }
        if (parseF(fl[8], v) && v > sc.speedMax) sc.speedMax = v;   // скор_тела
        if (parseF(fl[9], v) && v > sc.speedMax) sc.speedMax = v;   // скор_гол
        if (parseF(fl[10], v)) {                                    // объём_гол
            if (v > sc.volMax) sc.volMax = v;
            sc.hasHeads = true;
            sc.volHeadsLast = v;                                    // последняя строка = итог
        }
        if (parseF(fl[11], v)) {                                    // объём_тело
            if (v > sc.volMax) sc.volMax = v;
            sc.hasBody = true;
            sc.volBodyLast = v;
        }
        if (parseF(fl[6], v)) sc.strengthLast = v;                  // крепость

        String stg = fl[1];
        if (stg.length()) {                                         // сегменты этапов
            if (sc.segs.empty() || sc.segs.back().name != stg) {
                StageSeg seg;
                seg.t0 = t; seg.t1 = t; seg.name = stg;
                sc.segs.push_back(seg);
            } else {
                sc.segs.back().t1 = t;
            }
        }
    }
    f.close();
    return true;
}

// ==================== ПРОХОД 2: ТОЧКИ ЛИНИЙ ====================
// pts[0..3] — температуры (куб/царга/TSA/вода), pts[4] — скор_тела,
// pts[5] — скор_гол, pts[6] — объём_гол, pts[7] — объём_тело.
bool ReportGenerator::collectPoints(const String& csvPath, const Scan& sc,
                                    const Scales& ks, String* pts, int* cnt) {
    File f;
    {
        SDScopeLock lock;
        if (!lock.locked) { Serial.println("[Report] SD занята — точки пропущены"); return false; }
        f = SD.open(csvPath, FILE_READ);
    }
    if (!f) return false;

    // Прореживание: из rowCount строк берём каждую stride-ю + ПОСЛЕДНЮЮ
    // (итоговые объёмы в сводке должны совпадать с концом линии).
    int stride = (sc.rowCount + REPORT_MAX_POINTS - 1) / REPORT_MAX_POINTS;
    if (stride < 1) stride = 1;
    int expected = sc.rowCount / stride + 2;
    for (int k = 0; k < 8; k++) {
        pts[k] = "";
        cnt[k] = 0;
        pts[k].reserve(expected * 12);   // ~12 байт на точку, без реаллокаций
    }

    unsigned long span = (sc.t1 > sc.t0) ? (sc.t1 - sc.t0) : 1;
    float pxPerSec = (float)PLOT_W / (float)span;

    String line, fl[16];
    bool header = true;
    int rowIdx = -1;
    while (readLine(f, line)) {
        line.trim();
        if (header) { header = false; continue; }
        if (!line.length()) continue;
        int n = splitCsv(line, fl, 16);
        if (n < 12) continue;
        unsigned long t;
        if (!parseUL(fl[0], t)) continue;
        rowIdx++;
        bool keep = (rowIdx % stride == 0) || (rowIdx == sc.rowCount - 1);
        if (!keep) continue;

        float x = pxOf(t, sc.t0, pxPerSec);
        float v;
        for (int k = 0; k < 4; k++) {
            if (parseF(fl[2 + k], v)) {
                addPt(pts[k], x, pyOf(v, ks.tLo, ks.tHi));
                cnt[k]++;
            }
        }
        if (parseF(fl[8], v))  { addPt(pts[4], x, pyOf(v, 0, ks.sHi)); cnt[4]++; }
        if (parseF(fl[9], v))  { addPt(pts[5], x, pyOf(v, 0, ks.sHi)); cnt[5]++; }
        if (parseF(fl[10], v)) { addPt(pts[6], x, pyOf(v, 0, ks.vHi)); cnt[6]++; }
        if (parseF(fl[11], v)) { addPt(pts[7], x, pyOf(v, 0, ks.vHi)); cnt[7]++; }
    }
    f.close();
    return true;
}

// ==================== ЗАПИСЬ ФАЙЛА ОТЧЁТА ====================

bool ReportGenerator::outOpen(const String& repPath) {
    SDScopeLock lock;
    if (!lock.locked) { Serial.println("[Report] SD занята — отчёт не начат"); return false; }
    SD.mkdir("/report");              // не помешает: папку уже создаёт beginProcess
    out = SD.open(repPath, FILE_WRITE);   // создать/очистить
    return (bool)out;
}

// Один кусок HTML под мьютексом. Между кусками шина свободна для других задач.
bool ReportGenerator::outWrite(const String& chunk) {
    if (outFailed) return false;
    if (!chunk.length()) return true;
    for (int attempt = 0; attempt < 20; attempt++) {
        SDScopeLock lock;
        if (!lock.locked) { delay(50); continue; }
        if (out.print(chunk) == chunk.length()) return true;
        break;   // SD отказала записать — не мучаемся
    }
    outFailed = true;
    return false;
}

void ReportGenerator::outClose(const String& repPath, bool removeOnFail) {
    if (out) {
        for (int attempt = 0; attempt < 20 && out; attempt++) {
            SDScopeLock lock;
            if (lock.locked) { out.close(); break; }
            delay(50);
        }
        if (out) out.close();   // страховка: закрыть даже без мьютекса
        out = File();
    }
    if (removeOnFail) {         // недописанный отчёт не оставляем на SD
        SDScopeLock lock;
        if (lock.locked) SD.remove(repPath);
    }
}

// ==================== КАРКАС ГРАФИКА ====================
// Поле графика, сетка Y с подписями, подписи X (5 интервалов времени),
// полосы этапов (withBands — только на графике температур).
void ReportGenerator::writeChartFrame(const Scan& sc, const Scales& ks, bool withBands,
                                      float yLo, float yHi, float yStep) {
    String s = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 ";
    s += String(SVG_W) + " " + String(SVG_H) + "\">\n";

    // поле графика
    s += "<rect x=\"" + String(PLOT_L) + "\" y=\"" + String(PLOT_T) +
         "\" width=\"" + String(PLOT_W) + "\" height=\"" + String(PLOT_H) +
         "\" fill=\"#fcfcfd\" stroke=\"#dde1e6\"/>\n";

    // сетка Y + подписи
    if (yStep > 0) {
        for (float v = ceilf(yLo / yStep) * yStep; v <= yHi + 0.001f; v += yStep) {
            float y = pyOf(v, yLo, yHi);
            if (y > PLOT_T + 0.5f && y < PLOT_T + PLOT_H - 0.5f)
                s += "<line x1=\"" + String(PLOT_L) + "\" y1=\"" + String(y, 1) +
                     "\" x2=\"" + String(PLOT_L + PLOT_W) + "\" y2=\"" + String(y, 1) +
                     "\" stroke=\"#eceef1\"/>\n";
            s += "<text x=\"" + String(PLOT_L - 6) + "\" y=\"" + String(y + 4.0f, 1) +
                 "\" text-anchor=\"end\" font-size=\"11\" fill=\"#666\">" +
                 fmtNum(v, 1) + "</text>\n";
        }
    }

    unsigned long span = (ks.t1 > ks.t0) ? (ks.t1 - ks.t0) : 1;
    float pxPerSec = (float)PLOT_W / (float)span;

    // подписи X: время от начала прогона
    for (int i = 0; i <= 5; i++) {
        unsigned long t = ks.t0 + (unsigned long)((float)span * i / 5.0f + 0.5f);
        float x = pxOf(t, ks.t0, pxPerSec);
        s += "<text x=\"" + String(x, 1) + "\" y=\"" + String(XLABEL_Y) +
             "\" text-anchor=\"middle\" font-size=\"11\" fill=\"#666\">" +
             fmtClock(t - ks.t0) + "</text>\n";
    }

    // полосы этапов: пастельная подложка + подпись (если полоса шире ~56 px)
    if (withBands) {
        for (unsigned i = 0; i < sc.segs.size(); i++) {
            const StageSeg& g = sc.segs[i];
            float x0 = pxOf(g.t0, ks.t0, pxPerSec);
            float x1 = pxOf(g.t1, ks.t0, pxPerSec);
            if (x1 < x0 + 1) x1 = x0 + 1;
            const StageStyle* st = stageStyle(g.name);
            s += "<rect x=\"" + String(x0, 1) + "\" y=\"" + String(BAND_Y) +
                 "\" width=\"" + String(x1 - x0, 1) + "\" height=\"" + String(BAND_H) +
                 "\" fill=\"" + (st ? st->fill : "#ececec") + "\"/>\n";
            if (x1 - x0 > 56) {
                float mid = (x0 + x1) / 2.0f;
                String label = st ? String(st->ru) : g.name;
                s += "<text x=\"" + String(mid, 1) + "\" y=\"" + String(BAND_Y + 13) +
                     "\" text-anchor=\"middle\" font-size=\"10\" fill=\"#555\">" +
                     escHtml(label) + "</text>\n";
            }
        }
    }

    outWrite(s);
}

// Одна линия графика. Единственная точка polyline не рисует — ставим кружок.
void ReportGenerator::writeSeries(const String& pts, int cnt, const char* color) {
    if (cnt <= 0 || !pts.length()) return;
    if (cnt == 1) {
        int comma = pts.indexOf(',');
        if (comma > 0) {
            outWrite("<circle cx=\"" + pts.substring(0, comma) + "\" cy=\"" +
                     pts.substring(comma + 1) + "\" r=\"3\" fill=\"" + String(color) + "\"/>\n");
        }
        return;
    }
    outWrite("<polyline fill=\"none\" stroke=\"" + String(color) +
             "\" stroke-width=\"2\" stroke-linejoin=\"round\" stroke-linecap=\"round\" points=\"" +
             pts + "\"/>\n");
}

// ==================== СБОРКА HTML ====================
bool ReportGenerator::writeHtml(const String& repPath, const String& csvPath,
                                const Scan& sc, const Scales& ks,
                                const String& procRaw, const String& dateStr,
                                String* pts, int* cnt) {
    outFailed = false;
    if (!outOpen(repPath)) return false;

    // ---------- голова + стили ----------
    String h = "<!DOCTYPE html>\n<html lang=\"ru\">\n<head>\n"
               "<meta charset=\"utf-8\">\n"
               "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
               "<title>Отчёт о перегонке";
    if (dateStr.length()) h += " — " + escHtml(dateStr);
    h += "</title>\n<style>\n"
         "body{font-family:Arial,Helvetica,sans-serif;background:#f2f4f7;color:#222;margin:0;padding:16px;}\n"
         ".card{background:#fff;border-radius:10px;box-shadow:0 1px 4px rgba(0,0,0,.08);max-width:880px;margin:0 auto 16px;padding:14px 20px;}\n"
         "h1{font-size:22px;margin:0;}\n"
         "h2{font-size:16px;margin:0 0 6px;color:#333;}\n"
         ".sub{color:#777;font-size:13px;margin:3px 0 10px;}\n"
         ".sum{border-collapse:collapse;}\n"
         ".sum td{padding:3px 22px 3px 0;font-size:14px;}\n"
         ".sum td:first-child{color:#888;}\n"
         ".lg{font-size:13px;color:#555;margin:0 0 4px;}\n"
         ".lg span{margin-right:16px;white-space:nowrap;}\n"
         ".sw{display:inline-block;width:11px;height:11px;border-radius:2px;margin-right:5px;vertical-align:-1px;}\n"
         "svg{width:100%;height:auto;display:block;}\n"
         "svg text{font-family:Arial,Helvetica,sans-serif;}\n"
         ".foot{max-width:880px;margin:0 auto;color:#888;font-size:12px;padding:0 4px 22px;}\n"
         "</style>\n</head>\n<body>\n";
    if (!outWrite(h)) { outClose(repPath, true); return false; }

    // ---------- сводка ----------
    h = "<div class=\"card\">\n<h1>Отчёт о перегонке</h1>\n";
    h += "<div class=\"sub\">" + escHtml(procLabel(procRaw));
    if (dateStr.length()) h += " · старт " + escHtml(dateStr);
    else h += " · время старта неизвестно (часы не были синхронизированы)";
    h += "</div>\n<table class=\"sum\">\n";
    h += "<tr><td>Длительность</td><td>" + fmtDur(sc.t1 - sc.t0) + "</td></tr>\n";
    h += "<tr><td>Головы, итого</td><td>" + (sc.hasHeads ? fmtNum(sc.volHeadsLast, 2) + " л" : String("—")) + "</td></tr>\n";
    h += "<tr><td>Тело, итого</td><td>" + (sc.hasBody ? fmtNum(sc.volBodyLast, 2) + " л" : String("—")) + "</td></tr>\n";
    if (sc.strengthLast > 0)
        h += "<tr><td>Крепость в струе (в конце)</td><td>" + fmtNum(sc.strengthLast, 1) + " %</td></tr>\n";
    h += "</table>\n</div>\n";
    if (!outWrite(h)) { outClose(repPath, true); return false; }

    // ---------- график 1: температуры (с полосами этапов) ----------
    {
        const char* nm[4] = {"Куб", "Царга", "TSA", "Вода"};
        const char* cl[4] = {COL_TANK, COL_TSAR, COL_TSA, COL_AQUA};
        String lg = "<div class=\"lg\">";
        for (int k = 0; k < 4; k++)
            lg += "<span><span class=\"sw\" style=\"background:" + String(cl[k]) +
                  "\"></span>" + nm[k] + "</span>";
        lg += "</div>\n";

        float step = niceCeil((ks.tHi - ks.tLo) / 5.0f);
        outWrite("<div class=\"card\"><h2>Температуры, °C</h2>\n" + lg);
        writeChartFrame(sc, ks, true, ks.tLo, ks.tHi, step);
        for (int k = 0; k < 4; k++) writeSeries(pts[k], cnt[k], cl[k]);
        outWrite("</svg>\n</div>\n");
    }
    if (outFailed) { outClose(repPath, true); return false; }

    // ---------- график 2: скорость отбора ----------
    {
        const char* nm[2] = {"Тело", "Головы"};
        const char* cl[2] = {COL_BODY, COL_HEADS};
        String lg = "<div class=\"lg\">";
        for (int k = 0; k < 2; k++)
            lg += "<span><span class=\"sw\" style=\"background:" + String(cl[k]) +
                  "\"></span>" + nm[k] + "</span>";
        lg += "</div>\n";

        outWrite("<div class=\"card\"><h2>Скорость отбора, мл/ч</h2>\n" + lg);
        writeChartFrame(sc, ks, false, 0.0f, ks.sHi, niceCeil(ks.sHi / 5.0f));
        writeSeries(pts[4], cnt[4], cl[0]);
        writeSeries(pts[5], cnt[5], cl[1]);
        outWrite("</svg>\n</div>\n");
    }
    if (outFailed) { outClose(repPath, true); return false; }

    // ---------- график 3: объёмы нарастающим итогом ----------
    {
        const char* nm[2] = {"Головы", "Тело"};
        const char* cl[2] = {COL_HEADS, COL_BODY};
        String lg = "<div class=\"lg\">";
        for (int k = 0; k < 2; k++)
            lg += "<span><span class=\"sw\" style=\"background:" + String(cl[k]) +
                  "\"></span>" + nm[k] + "</span>";
        lg += "</div>\n";

        outWrite("<div class=\"card\"><h2>Объём, л — нарастающий итог</h2>\n" + lg);
        writeChartFrame(sc, ks, false, 0.0f, ks.vHi, niceCeil(ks.vHi / 5.0f));
        writeSeries(pts[6], cnt[6], cl[0]);
        writeSeries(pts[7], cnt[7], cl[1]);
        outWrite("</svg>\n</div>\n");
    }
    if (outFailed) { outClose(repPath, true); return false; }

    // ---------- подвал ----------
    h = "<div class=\"foot\">BuhloWar v2.0 · строк данных: " + String(sc.rowCount) +
        " · источник: " + escHtml(baseNameOf(csvPath));
    String made = nowStr();
    if (made.length()) h += " · отчёт создан: " + escHtml(made);
    h += "</div>\n</body>\n</html>\n";
    if (!outWrite(h)) { outClose(repPath, true); return false; }

    outClose(repPath, false);
    return true;
}

// ==================== ВХОД ====================
bool ReportGenerator::generateFromCsv(const String& csvPath) {
    if (!csvPath.length()) {
        // CSV не открывался (SD была недоступна на старте процесса)
        Serial.println("[Report] CSV нет — отчёт не строится");
        return false;
    }

    // --- проход 1: скан ---
    Scan sc;
    if (!scanCsv(csvPath, sc)) return false;
    if (sc.rowCount == 0) {
        logger.log("ОТЧЁТ: в CSV нет строк данных — отчёт не строится: " + csvPath);
        return false;
    }

    // --- шкалы осей ---
    Scales ks;
    ks.t0 = sc.t0;
    ks.t1 = sc.t1;
    float lo = 1e9f, hi = -1e9f;
    bool any = false;
    for (int k = 0; k < 4; k++) {
        if (!sc.tHas[k]) continue;
        any = true;
        if (sc.tMin[k] < lo) lo = sc.tMin[k];
        if (sc.tMax[k] > hi) hi = sc.tMax[k];
    }
    if (any) {
        ks.tLo = floorf(lo / 5.0f) * 5.0f;
        ks.tHi = ceilf(hi / 5.0f) * 5.0f;
        if (ks.tHi - ks.tLo < 5.0f) ks.tHi = ks.tLo + 5.0f;
    }
    ks.sHi = niceCeil(sc.speedMax);
    if (sc.speedMax < 50.0f) ks.sHi = 1000.0f;   // скоростей нет (ДИСТ) — линия 0 на шкале 0..1000
    ks.vHi = niceCeil(sc.volMax);
    if (ks.vHi < 1.0f) ks.vHi = 1.0f;

    // --- имя отчёта и метаданные из имени CSV ---
    String repPath = reportPathFor(csvPath);
    String procRaw, dateStr;
    parseCsvName(csvPath, procRaw, dateStr);

    // --- проход 2: точки ---
    String pts[8];
    int cnt[8];
    if (!collectPoints(csvPath, sc, ks, pts, cnt)) return false;

    // --- сборка HTML ---
    if (!writeHtml(repPath, csvPath, sc, ks, procRaw, dateStr, pts, cnt)) return false;

    logger.log("ОТЧЁТ: создан " + repPath + " (строк данных: " + String(sc.rowCount) + ")");
    return true;
}
