#ifndef SDLOGGER_H
#define SDLOGGER_H

#include <Arduino.h>
#include <atomic>
#include <FS.h>
#include <SD.h>
#include <time.h> 
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// === ИЗМЕНЕНО: Уменьшен лимит до 100 КБ ===
// 100 КБ хватит на ~1 час детального лога
const unsigned long MAX_LOG_SIZE = 102400; 
// ==================================================

// === ГЛОБАЛЬНЫЙ МЬЮТЕКС ДЛЯ SD КАРТЫ ===
// Объявлен в .ino файле, создаётся в setup()
// Защищает SPI шину от одновременного доступа с разных ядер ESP32
extern SemaphoreHandle_t sdMutex;
// =======================================

// === КЛАСС ДЛЯ АВТОМАТИЧЕСКОГО ЗАХВАТА МЬЮТЕКСА ===
// При создании - захватывает мьютекс
// При уничтожении (выход из области видимости) - освобождает
class SDScopeLock {
public:
    bool locked = false;  // Флаг: мьютекс успешно захвачен

    explicit SDScopeLock(unsigned waitMs=500) {
        if (sdMutex) {
            // Таймаут 500 мс вместо 5000 мс (Причина №4).
            // Вызывается из Core 1 (logger.log) и Core 0 (readLastLog).
            // Если мьютекс недоступен — лучше пропустить операцию,
            // чем блокировать поток на 5 секунд.
            locked = xSemaphoreTake(sdMutex, pdMS_TO_TICKS(waitMs));
        }
    }
    ~SDScopeLock() {
        if (sdMutex && locked) {
            xSemaphoreGive(sdMutex);
        }
    }
    // Запрещаем копирование
    SDScopeLock(const SDScopeLock&) = delete;
    SDScopeLock& operator=(const SDScopeLock&) = delete;
};
// ==================================================

class SDLogger {
public:
    void init() {
        // Ничего не делаем. SD должна быть инициализирована раньше (в AppNetwork).
    }

    void log(const String &message) {
        String logLine="["+getTimeStr()+"] "+message;
        bool saved=false;
        {
            // Одна блокировка от проверки карты до закрытия файла на обоих ядрах.
            SDScopeLock lock;
            if (lock.locked) {
                if (!sdChecked) {
                    sdAvailable=SD.cardSize()>0;
                    sdChecked=true;
                }
                if (sdAvailable) saved=appendLocked(logLine);
            }
        }
        // Даже при занятой карте не потерять признак пропуска. Не ждать её повторно.
        if (!saved) ++missedLines;
        Serial.println(saved?logLine:"[SD ERROR] "+logLine);
    }

    void log(const String &label, int value) { log(label + String(value)); }
    void log(const String &label, float value) { log(label + String(value, 2)); }

    String readLastLog() {
        if (!sdAvailable) return "SD Error";
        
        // === КРИТИЧЕСКАЯ СЕКЦИЯ: чтение с SD ===
        SDScopeLock lock;  // Захват мьютекса (таймаут 500мс)
        if (!lock.locked) {
            return "Log unavailable (SD busy)";
        }
        
        File file = SD.open("/system.log");
        if (!file) return "Log file not found";
        
        String content = "";
        
        // === Буфер 16 КБ ===
        const int bufferSize = 16384; 
        
        if (file.size() > bufferSize) {
            file.seek(file.size() - bufferSize);
        }
        
        content.reserve(bufferSize); 
        
        while (file.available()) {
            content += (char)file.read();
        }
        file.close();
        
        // === П2 (Сессия 38): окно 16KB читается с начала файла, когда он
        // меньше окна — первые 3 байта BOM не должны попасть в вывод
        // кнопки ЛОГИ ===
        stripUtf8Bom(content);
        
        return content;
    }

    // === НОВЫЙ МЕТОД: последние N строк лога как JSON-массив ===
    // Сессия 9: окно чтения 1KB → 4KB, лимит по умолчанию 10 → 30 строк.
    // Зачем: старт этапа пишет 4-6 строк подряд, окно в 10 строк «выталкивало»
    // важные записи (Stage change) за секунды, а серии >10 строк между опросами
    // /api/status вообще не доходили до веб-интерфейса. 4KB вмещает ~30-40 строк.
    // Нагрузка: чтение 4KB с SD на каждый опрос остаётся быстрым (полный
    // readLastLog для кнопки ЛОГИ и так читает 16KB по требованию).
    // Возвращает: ["строка1","строка2",...] (новые сверху, старые внизу)
    String getLastLogLinesJson(int maxLines = 30) {
        if (!sdAvailable) return "[]";
        
        SDScopeLock lock;
        if (!lock.locked) return "[]";
        
        File file = SD.open("/system.log");
        if (!file) return "[]";
        
        // Читаем последнее окно 4KB — хватит на maxLines строк с запасом
        const int readSize = 4096;
        // Флаг: файл обрезан с начала (окно меньше файла) → первая строка
        // в окне может быть неполной («надкусанной» посередине).
        bool fileCut = (file.size() > (unsigned long)readSize);
        String content = "";
        content.reserve(readSize);
        
        if (fileCut) {
            file.seek(file.size() - readSize);
        }
        
        while (file.available()) {
            content += (char)file.read();
        }
        file.close();
        
        // === П2 (Сессия 38): BOM пропускаем ДО разбиения на строки — иначе
        // при fileCut=false (файл меньше окна 4KB) он попадает в первую
        // строку JSON-массива ===
        stripUtf8Bom(content);
        
        // === Фикс «надкусанной» первой строки (Сессия 9) ===
        // Если файл больше окна, чтение начинается с середины строки.
        // Пропускаем неполный фрагмент до первого '\n' — в JSON попадают
        // только целые строки. Если '\n' нет вовсе — фрагмент мусорный целиком.
        // При fileCut=false файл прочитан с начала — ничего не пропускаем.
        int startIdx = 0;
        if (fileCut) {
            int nl = content.indexOf('\n');
            startIdx = (nl >= 0) ? (nl + 1) : content.length();
        }
        
        // Разбиваем на строки, собираем ПОСЛЕДНИЕ maxLines (новые сверху).
        // Сканируем ВСЕ строки в окне без остановки по maxLines: каждая новая
        // строка сдвигает предыдущие вниз — после прохода lines[0..lineCount-1] =
        // последние maxLines строки, новейшая в index 0.
        // (Раньше цикл останавливался на maxLines, а всё, что оставалось после
        // него, приклеивалось в «хвост» одной склейкой из нескольких строк —
        // с окном 4KB и длинными строками это становилось достижимо.)
        String lines[maxLines];
        int lineCount = 0;
        
        for (int i = startIdx; i < content.length(); i++) {
            if (content.charAt(i) == '\n') {
                String line = content.substring(startIdx, i);
                line.trim();
                if (line.length() > 0) {
                    for (int j = maxLines - 1; j > 0; j--) {
                        lines[j] = lines[j - 1];
                    }
                    lines[0] = line;
                    if (lineCount < maxLines) lineCount++;
                }
                startIdx = i + 1;
            }
        }
        // Последняя строка (если нет \n в конце)
        if (startIdx < content.length()) {
            String line = content.substring(startIdx);
            line.trim();
            if (line.length() > 0) {
                for (int j = maxLines - 1; j > 0; j--) {
                    lines[j] = lines[j - 1];
                }
                lines[0] = line;
                if (lineCount < maxLines) lineCount++;
            }
        }
        
        // Формируем JSON-массив с экранированием
        String json = "[";
        for (int i = 0; i < lineCount; i++) {
            if (i > 0) json += ",";
            String escaped = lines[i];
            escaped.replace("\\", "\\\\");
            escaped.replace("\"", "\\\"");
            json += "\"" + escaped + "\"";
        }
        json += "]";
        
        return json;
    }
    
    // Читает только НОВЫЕ записи с момента последнего вызова (для облака)
    String readNewLog(unsigned long &lastSize) {
        if (!sdAvailable) return "";
        
        SDScopeLock lock;
        // Этап 5: без проверки lock.locked чтение шло бы В ОБХОД мьютекса —
        // параллельный SPI-доступ с ядром 1 повреждает шину.
        if (!lock.locked) return "";
        
        File file = SD.open("/system.log");
        if (!file) return "";
        
        unsigned long fileSize = file.size();
        
        // Если файл уменьшился (ротация) - сбрасываем
        if (fileSize < lastSize) {
            lastSize = 0;
        }
        
        // Нет новых данных
        if (fileSize <= lastSize) {
            file.close();
            return "";
        }
        
        // Читаем только новую часть
        if (!file.seek(lastSize)) { file.close(); return ""; }
        
        // === П2 (Сессия 38): читая с начала файла (lastSize==0), пропускаем
        // BOM — иначе первые 3 байта уйдут в облачный payload ===
        if (lastSize == 0) {
            uint8_t bom[3] = {0, 0, 0};
            int got = file.read(bom, 3);
            if (got < 3 || bom[0] != 0xEF || bom[1] != 0xBB || bom[2] != 0xBF) {
                if (!file.seek(0)) { file.close(); return ""; }
            }
        }
        
        const int maxNewBytes = 2048;  // Макс 2KB за раз
        String newContent = "";
        newContent.reserve(maxNewBytes);
        
        int bytesRead = 0;
        int lastBreak=0;
        const unsigned long start=file.position();
        while (file.available() && bytesRead<maxNewBytes) {
            int c=file.read();
            if (c<0) break;
            char byteRead=char(c);
            if (!newContent.concat(&byteRead,1)) break;
            ++bytesRead;
            if (c=='\n') lastBreak=bytesRead;
        }
        file.close();
        // Остаток строки заберём следующим чтением. Для длинной строки оставляем
        // неполный символ UTF-8 на следующий блок, не перескакивая через байты.
        if (start+bytesRead<fileSize && bytesRead) {
            if (lastBreak) bytesRead=lastBreak;
            else {
                int i=bytesRead-1;
                while (i>0 && (newContent[i]&0xC0)==0x80) --i;
                uint8_t c=newContent[i];
                int width=c>=0xF0?4:c>=0xE0?3:c>=0xC0?2:1;
                if (bytesRead-i<width) bytesRead=i;
            }
            newContent=newContent.substring(0,bytesRead);
        }
        lastSize=start+bytesRead;
        return newContent;
    }
    
    // Один блок для облачной задачи. Если карта занята, немедленно
    // уступаем её без ожидания. -1 означает недоступные данные.
    int cloudChunk(uint32_t previous, unsigned long offset, uint32_t& gen,
                   unsigned long& pos,uint8_t* bytes) {
        SDScopeLock lock(0);
        if (!lock.locked) return 0;
        if (!sdAvailable) return -1;
        const uint32_t current=generation();
        if (!current || previous>current) return -1;
        // Во время незаконченного сдвига в ряду архивов бывает свободное место.
        // Считаем только существующие файлы от текущего к старым.
        static const char* names[]={"/system.log","/system1.log","/system2.log",
                                    "/system3.log","/system4.log","/system5.log"};
        uint8_t active[6]={};
        unsigned count=1;
        if (previous!=current) {
            for (int i=1;i<=5;i++) if (SD.exists(names[i])) active[count++]=i;
        }
        for (int i=int(count)-1;i>=0;--i) {
            gen=current-i;
            if (gen<previous) continue;
            File file=SD.open(names[active[i]],FILE_READ);
            if (!file) return -1;
            const size_t size=file.size();
            pos=gen==previous?offset:0;
            if (pos>size) { file.close(); return -1; }
            if (pos==size) { file.close(); continue; }
            if (pos && !file.seek(pos)) { file.close(); return -1; }
            size_t want=size-pos;
            if (want>2048) want=2048;
            size_t got=file.read(bytes,want);
            file.close();
            if (got!=want) return -1;
            pos+=got;
            return int(got);
        }
        return 0;
    }

    // П5. Вызывается только под sdMutex, чтобы сверить источник выгрузки.
    uint32_t logGenerationLocked() { return generation(); }

    bool isSdAvailable() { return sdAvailable; }

private:
    std::atomic<bool> sdAvailable{false};
    std::atomic<unsigned> missedLines{0};
    size_t partialBom=0;
    bool sdChecked = false;  // Флаг: уже проверяли SD
    // === НОВАЯ ПЕРЕМЕННАЯ ===
    unsigned long currentFileSize = 0; 
    // ========================

    // === П2 (Сессия 38): снять UTF-8 BOM (EF BB BF) с начала строки,
    // если он попал в окно чтения. Файл без BOM (старые логи) — no-op. ===
    static void stripUtf8Bom(String &s) {
        if (s.length() >= 3 &&
            (uint8_t)s.charAt(0) == 0xEF &&
            (uint8_t)s.charAt(1) == 0xBB &&
            (uint8_t)s.charAt(2) == 0xBF) {
            s.remove(0, 3);
        }
    }

    String getTimeStr() {
        time_t now = time(nullptr);
        if (now > 1609459200) {
            struct tm* timeinfo = localtime(&now);
            char buffer[20];
            strftime(buffer, 20, "%d.%m.%Y %H:%M:%S", timeinfo);
            return String(buffer);
        } else {
            return String(millis() / 1000) + "s";
        }
    }

    // А31. Старые system5…system получили номера 1…6. Дальше номер
    // переходит вместе с файлом. Подготовленный следующий журнал позволяет
    // завершить оборванную смену после перезапуска, без зависимости от RTC.
    bool rotationPending=true;
    bool recoverLog() {
        if (SD.exists("/system.log") || !SD.exists("/system.next")) return true;
        return SD.rename("/system.next","/system.log");
    }

    uint32_t generation() {
        File file=SD.open("/system.log",FILE_READ);
        if (!file) return 0;
        uint8_t head[21]={};
        size_t need=file.size()<20?file.size():20;
        size_t got=file.read(head,need);
        file.close();
        if (got!=need) return 0;
        if (got<10 || memcmp(head,"\xEF\xBB\xBF[BW31:",9)!=0) return 6;
        char* end=nullptr;
        auto id=strtoul((char*)head+9,&end,10);
        return *end==']' && id>6 && id<=UINT32_MAX ? uint32_t(id) : 0;
    }

    bool prepareLog() {
        auto id=generation();
        if (!id || id==UINT32_MAX) return false;
        File file=SD.open("/system.next",FILE_WRITE);
        if (!file) return false;
        String line="\xEF\xBB\xBF[BW31:"+String(id+1)+"] Начало журнала";
        size_t written=file.println(line);
        file.close();
        return written==line.length()+2;
    }

    // Открываем без очистки. Прежняя граница — три попытки.
    bool openLog(File& file) {
        for (int attempt=0;attempt<3;attempt++) {
            file=SD.open("/system.log",FILE_APPEND);
            if (file) return true;
            delay(10);
        }
        return false;
    }

    bool appendLocked(const String& line) {
        File file;
        if (rotationPending && !recoverLog()) return false;
        rotationPending=false;
        if (!openLog(file)) return false;
        currentFileSize=file.size();
        if (currentFileSize>MAX_LOG_SIZE) {
            file.close();
            // При отказе не обнулять размер и не удалять ещё один архив.
            if (!rotateLogs()) return false;
            currentFileSize=0;
            rotationPending=true;
            if (!recoverLog()) return false;
            rotationPending=false;
            if (!openLog(file)) return false;
            currentFileSize=file.size();
        }
        static const uint8_t bom[]={0xEF,0xBB,0xBF};
        bool ok=true;
        // Если карта приняла лишь начало BOM, дописываем только недостающие байты.
        if (!currentFileSize || (partialBom && currentFileSize==partialBom)) {
            size_t n=file.write(bom+currentFileSize,3-currentFileSize);
            currentFileSize+=n;
            ok=currentFileSize==3;
            partialBom=ok?0:currentFileSize;
        }
        const unsigned missed=missedLines.load();
        if (ok && missed) {
            // Перевод строки отделяет остаток возможной короткой записи.
            String warning="\r\n[SD] Пропущено записей: "+String(missed);
            size_t n=file.println(warning);
            currentFileSize+=n;
            ok=n==warning.length()+2;
            if (ok) missedLines.fetch_sub(missed);
        }
        if (ok) {
            size_t n=file.println(line);
            currentFileSize+=n;
            ok=n==line.length()+2;
        }
        file.close();
        return ok;
    }

    // Вызывается с захваченным sdMutex. При частичном сдвиге продолжить
    // до первого свободного места, не вытеснять пятый архив повторно.
    bool rotateLogs() {
        if (!prepareLog()) return false;
        static const char* names[]={"/system.log","/system1.log","/system2.log",
                                    "/system3.log","/system4.log","/system5.log"};
        int slot=1;
        while (slot<=5 && SD.exists(names[slot])) ++slot;
        if (slot==6) {
            if (!SD.remove(names[5])) return false;
            slot=5;
        }
        for (;slot>0;--slot) {
            if (!SD.rename(names[slot-1],names[slot])) return false;
        }
        return true;
    }
};

extern SDLogger logger;

#endif
