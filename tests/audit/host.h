#pragma once
// Только для ПК. Виртуальные часы не ждут реального времени.
#include <algorithm>
#include <atomic>
#include <array>
#include <cassert>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <iostream>
#include <fstream>
#include <string>
#include <type_traits>
#include <vector>
using std::string;
using std::min;
using std::max;
using byte = uint8_t;
using SemaphoreHandle_t = int;
using QueueHandle_t = int;
unsigned long clockms = 3000;
unsigned long millis() { return clockms; }
void delay(unsigned long ms) { clockms += ms; }
int pdMS_TO_TICKS(int v) { return v; }
constexpr int portMAX_DELAY = -1;
int blockedMutex = -1;
int xSemaphoreTake(int id, int) { return id != blockedMutex; }
uint32_t esp_random() { static uint32_t seq = 20; return ++seq; }
void xSemaphoreGive(int) {}

#define F(x) x
#define LOW 0
#define HIGH 1
#define pdTRUE 1
#define OUTPUT 1
#define HEX 16
#define DEVICE_DISCONNECTED_C -127
#define BME280_ADDRESS_ALTERNATE 0x76
std::array<int, 64> pins{};
void pinMode(int, int) {}
// Проверяем также краткие и повторные записи с тем же уровнем.
std::array<unsigned, 64> pinWrites{};
void digitalWrite(int pin, int value) {
    ++pinWrites.at(pin);
    pins.at(pin) = value;
}

// Только операции String, которые нужны проверяемым модулям.
struct String : string {
    using string::string;
    String(const string& s) : string(s) {}
    String(char c) : string(1, c) {}
    template<class T, std::enable_if_t<std::is_arithmetic_v<T>, int> = 0>
    String(T x, int = 2) : string(std::to_string(x)) {}
    char charAt(unsigned i) const{return at(i);}
    int lastIndexOf(char c)const{return rfind(c)==npos?-1:int(rfind(c));}
    bool startsWith(const string& s)const{return find(s)==0;}
    using string::replace;
    void replace(const string& a,const string& b){
        size_t pos=0;
        while((pos=find(a,pos))!=npos){string::replace(pos,a.size(),b);pos+=b.size();}
    }
    String substring(int a, int b = 10000) const { return substr(a, b - a); }
    template<class T> int indexOf(T item, int start = 0) const {
        auto i = find(item, start);
        return i == npos ? -1 : int(i);
    }
    bool endsWith(const string& s) const {return size()>=s.size() && substr(size()-s.size())==s;}
    int toInt() const {return atoi(c_str());}
    bool concat(const char* p,size_t n){append(p,n);return true;}
    void trim() {
        erase(0, find_first_not_of(" \t\r\n"));
        erase(find_last_not_of(" \t\r\n") + 1);
    }
    bool equalsIgnoreCase(const String& other) const {
        return size() == other.size() && std::equal(begin(), end(), other.begin(),
            [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
    }
    void toCharArray(char* dest, size_t length) const {
        if (!length) return;
        const size_t count = copy(dest, length - 1);
        dest[count] = 0;
    }
    int toInt() { return std::atoi(c_str()); }
    float toFloat() { return std::atof(c_str()); }
};

// Перехватываем только диагностические строки А12, отдельно от журнала SD.
std::vector<string> bmeUsb;
struct LiquidCrystal_I2C {
    void printf(const char* fmt, unsigned long ms, unsigned addr, const char* result) {
        if (std::strncmp(fmt, "[BME280]", 8) != 0) return;
        char line[96];
        const int n = std::snprintf(line, sizeof(line), fmt, ms, addr, result);
        assert(n > 0 && n < int(sizeof(line)));
        bmeUsb.emplace_back(line);
    }
    template<class... T> void print(T...) {}
    template<class... T> void println(T...) {}
    template<class... T> void printf(T...) {}
    int clears=0, row=0;
    string screen[4];
    void print(const char* s) { screen[row]+=s; }
    void print(const String& s) { screen[row]+=s; }
    void clear() { ++clears; for(auto& line:screen) line.clear(); }
    void setCursor(int x, int y) { row=y; if(!x) screen[row].clear(); }
    void write(int) {}
} Serial;
// А12/А31. Реальные файлы только во временной папке стенда.
struct LogCard {
    enum Mode { FILE_READ, FILE_APPEND, FILE_WRITE };
    static inline int fault=0, moves=0;
    static inline bool held=false;
    static inline string prefix;
    struct SDScopeLock {
        bool locked=fault!=1;
        explicit SDScopeLock(unsigned=500){assert(!held);held=locked;}
        ~SDScopeLock(){held=false;}
    };
    struct File {
        std::fstream stream;
        explicit operator bool() const { return stream.is_open(); }
        size_t fileSize=0;
        size_t size() { assert(held);return fileSize; }
        void close() { stream.close(); }
        size_t write(const uint8_t* bytes, size_t count) {
            assert(held);
            if(fault==2)count=1;
            stream.write(reinterpret_cast<const char*>(bytes), count);
            return stream?count:0;
        }
        size_t println(const String& line) {
            assert(held);
            if(fault==3){stream<<"?";return 1;}
            stream<<line<<"\r\n";return stream?line.size()+2:0;
        }
        bool seek(unsigned n){stream.clear();stream.seekg(n);return bool(stream);}
        int read(uint8_t* dst,int n){stream.read((char*)dst,n);return stream.gcount();}
        int read(){return stream.get();}
        bool available(){return stream.peek()!=EOF;}
        size_t position(){return stream.tellg();}
    };
    struct Card {
        unsigned cardSize() {assert(held);return fault==4?0:1024;}
        string path(const string& s){assert(held && s.find("/system")==0);return prefix+s.substr(1);}
        bool exists(const string& s){return bool(std::ifstream(path(s)));}
        bool remove(const string& s){return fault!=5 && !std::remove(path(s).c_str());}
        bool rename(const string& a,const string& b){
            assert(!exists(b));
            if(++moves==fault-5)return false;
            return !std::rename(path(a).c_str(),path(b).c_str());
        }
        File open(const string& s, Mode mode=FILE_READ) {
            File f;
            if(fault!=11)f.stream.open(path(s), std::ios::binary | std::ios::ate |
                          (mode == FILE_READ ? std::ios::in : std::ios::out | (mode==FILE_WRITE?std::ios::trunc:std::ios::app)));
            if(f){
                f.fileSize=size_t(f.stream.tellp());
                if(mode==FILE_READ)f.stream.seekg(0);
            }
            return f;
        }
    } SD;
    bool sdChecked = false, sdAvailable = false, rotationPending=true;
    size_t currentFileSize=0, partialBom=0;
    std::atomic<unsigned> missedLines{0};
    static constexpr size_t MAX_LOG_SIZE=102400;
    String getTimeStr() { return String(millis()); }
    #include "system_log.inc"
};
struct SDLogger {
    LogCard card;
    bool record = false;
    std::vector<string> messages;
    void log(String s) {
        messages.push_back(s);
        if (record) card.log(s);
    }
    int count(const string& part) const {
        return std::count_if(messages.begin(), messages.end(),
            [&](const string& s) { return s.find(part) != string::npos; });
    }
} logger;
struct File {};
struct Memory {
    std::array<byte, 512> bytes;
    Memory() { bytes.fill(255); }
    bool begin(int) { return true; }
    // А14. Снимки содержимого при успешных commit только в опытах миграции.
    bool trace = false;
    std::vector<std::array<byte, 512>> snapshots;
    // Образ после последнего успешного сохранения отдельно от рабочего буфера.
    std::array<byte, 512> persisted{};
    bool badReadback = false;
    bool failCommit = false;
    unsigned commitDelayMs = 0;
    bool commit() {
        clockms += commitDelayMs;
        if (failCommit) return false;
        persisted = bytes;
        if (trace) snapshots.push_back(bytes);
        return true;
    }
    void write(int i, byte v) { bytes.at(i) = v; }
    byte read(int i) { return bytes.at(i); }
} EEPROM;
struct EEPROMClass {
    bool begin(int size) { return size == 512; }
    byte read(int i) { return EEPROM.persisted.at(i) ^ (EEPROM.badReadback && i == 486); }
};

// Четыре адреса DS18B20. Порядок адресов задаётся в engine.cpp.
struct OneWire { OneWire(int) {} };
using DeviceAddress = byte[8];
std::array<float, 4> temp{20, 21, 22, 23};
// Порядок перечисления устройств не обязан совпадать с физическим адресом.
std::array<int, 4> scanOrder{1, 2, 3, 4};
struct DallasTemperature {
    DallasTemperature(OneWire*) {}
    void begin() {}
    void setWaitForConversion(bool) {}
    void requestTemperatures() {}
    int getDeviceCount() { return int(temp.size()); }
    bool getAddress(DeviceAddress addr, int i) {
        if (!scanOrder.at(i)) return false;
        memset(addr, scanOrder.at(i), 8);
        return true;
    }
    float getTempC(DeviceAddress addr) {
        return addr[0] >= 1 && addr[0] <= temp.size() ? temp.at(addr[0] - 1) : -127;
    }
    float getTempCByIndex(int i) { return temp.at(scanOrder.at(i) - 1); }
};
// А12. Ответ на адрес и содержимое измерений моделируем независимо.
extern int bmeAddress;
struct TwoWire {
    int selected = -1;
    void beginTransmission(uint8_t addr) { selected = addr; }
    int endTransmission() { return selected == bmeAddress ? 0 : 2; }
} Wire;
std::vector<int> bmeAttempts;
float boxReading = 25, humidityReading = 44, pressurePa = 101325;
int bmeAddress = 0x76, bmeReads = 0; // -1 — нет ответа на шине
int bmeChipId = 0x60;
struct Adafruit_BME280 {
protected:
    int32_t _sensorID = 0;
public:
    enum { MODE_NORMAL, SAMPLING_X1, FILTER_OFF, STANDBY_MS_1000 };
    bool begin(int address, TwoWire*) {
        bmeAttempts.push_back(address);
        // Как в Adafruit 2.3.0, при отсутствии ответа чтение ID пропускается.
        if (address != bmeAddress) return false;
        _sensorID = bmeChipId;
        return _sensorID == 0x60;
    }
    void setSampling(int, int, int, int, int, int) {}
    float readPressure() { ++bmeReads; return pressurePa; }
    float readTemperature() { return boxReading; }
    float readHumidity() { return humidityReading; }
};
