// Каждый сценарий запускается в своём процессе. Размеры и распиновка взяты из проекта.
#include "Arduino.h"
#include <optional>
// Только стенду нужен доступ к внутренним этапам и признакам. Файлы проекта не правим.
#define private public
#include "ProcessEngine.cpp"
#include "OutputManager.cpp"
#include "preferences.cpp"
#include "SensorManager.cpp"
#include "SensorAdapter.cpp"
#undef private
#include <stdexcept>
#include <fstream>

ProcessEngine processEngine;
bool needMainMenuRedraw = false;
#include "menu_dist_setup.h"
#include "menu_rect_setup.h"
#include "menu_settings.h"
#include "menu_sensors.h"
SemaphoreHandle_t statusMutex = 1, configMutex = 1, eepromMutex = 3;
QueueHandle_t commandQueue = 1;
using Stage = ProcessEngine::Stage;
using Cmd = UiCommand;
auto& engine = processEngine;
SensorAdapter sensors;
OutputManager outputs;
LiquidCrystal_I2C lcd;
std::vector<TelemetrySample> rows;
int reports = 0;
bool reportPowered = false;
bool powered() {
    return pins.at(HEATER_PIN1) || pins.at(HEATER_PIN2) || pins.at(CONTACTOR_PIN);
}
void TelemetryLogger::beginProcess(const String&) { open = true; rows.clear(); }
void TelemetryLogger::endProcess() { open = false; }
void TelemetryLogger::writeRow(const TelemetrySample& s) { rows.push_back(s); }
bool ReportGenerator::generateFromCsv(const String&,unsigned long,const String&) {
    ++reports;
    reportPowered |= powered();
    clockms += 1100; // Искусственная задержка записи, не измерение длительности на ESP32.
    return true;
}

bool held = false;
int arrowPin = -1;
int presses = 0;
int digitalRead(int pin) { return (held && pin == BUTTON_SET_PIN) || pin == arrowPin ? LOW : HIGH; }
#include "SensorLossLcd.h"
SensorLossLcd sensorLossLcd;
void handleUpButton() {}
void handleDownButton() {}
void handleBackButton() {}
void handleSetButton() { ++presses; }
// Проверяем реальный обработчик POST, подменяя только сервер и очередь.
struct FakeServer {
    int code = 0;
    bool hasArg(const String&) { return true; }
    String body = R"({"cmd":"STOP"})";
    String arg(const String&) { return body; }
    String response;
    void send(int status, String, String text) { code = status; response = text; }
} http;
bool full = false;
int attempts = 0;
std::vector<CommandMessage> queue;
int xQueueSend(QueueHandle_t, const CommandMessage* msg, int) {
    ++attempts;
    if (full) return 0;
    queue.push_back(*msg);
    return 1;
}
#include "CommandQueue.h"
#include "LocalReceipts.h"
struct CommandEndpoint {
    ProcessEngine* processEngine = &::processEngine;
    FakeServer* server = &http;
    void handleApiCommand();
};
// run.py берёт актуальные функции из .ino и AppNetwork.cpp при каждой сборке.
// Изолированный экран для проверки однократного сообщения А14.
namespace migrationScreen {
    AppState currentState = STATE_MAIN_MENU;
    struct Screen {
        std::array<string, 4> lines;
        int row = 0;
        void clear() { lines.fill(""); }
        void setCursor(int, int n) { row = n; }
        void print(const char* line) { lines.at(row) = line; }
        void display() { clear(); lines[0] = "menu"; }
    } lcd;
    Screen* mainMenu = &lcd;
}
#include <map>
namespace profileSD {
bool busy=false, held=false, shortRead=false, shortWrite=false, failRename=false;
std::map<string,string> files;
struct SDScopeLock {
    bool locked=!busy;
    SDScopeLock(){ assert(!held); held=locked; }
    ~SDScopeLock(){ held=false; }
};
struct File {
    string path;
    size_t pos=0;
    operator bool() const { return files.count(path); }
    bool isDirectory(){return path=="/profiles";}
    size_t size(){return files.at(path).size();}
    const char* name(){return path.c_str()+10;}
    File openNextFile(){
        if(pos>=files.size()) return {};
        auto it=files.begin(); std::advance(it,pos++); return {it->first};
    }
    void close(){}
    size_t print(String text){assert(held); files[path]=text.substr(0,text.size()-shortWrite); return size();}
    size_t read(uint8_t* buf,size_t n){
        assert(held);
        size_t k=files.at(path).copy((char*)buf,n-shortRead,pos);
        pos+=k;
        return k;
    }
};
constexpr int FILE_WRITE=1;
struct Card {
    bool exists(const char* p){assert(held);return files.count(p);}
    bool mkdir(const char* p){ files[p]="";return true; }
    File open(const char* p,int mode=0){assert(held);if(mode) files[p]="";return {p};}
    bool remove(const char* p){return files.erase(p);}
    bool rename(const char* p,const char* q){
        if(!exists(p)||exists(q)||(failRename && string(p).find(".tmp")!=string::npos)) return false;
        files[q]=files.at(p); files.erase(p); return true;
    }
} SD;
struct Endpoint {
    ConfigManager* configManager=&::configManager;
    FakeServer* server=&http;
    void handleSaveProfile();
    void handleListProfiles();
    void handleLoadProfile();
};
}
#include "extracted.inc"
#include "sd_web.inc"
#include <sstream>
#include "csv25.inc"
struct Network { char getNetworkSymbol(){return 'W';} } appNetwork;
struct Wdt { const char* load(){return "OK";} } wdtState;
#include "lcd27.inc"
}

// Транспорт сохраняет сырые байты для сравнения, размер соответствует Base64.
namespace tls75 {
// Без сети. Проверяем порядок подготовки реального клиента и обработку ответов,
// не подменяем криптографическую проверку цепочки её имитацией.
constexpr int HTTPC_DISABLE_FOLLOW_REDIRECTS=0, MBEDTLS_ERR_X509_CERT_VERIFY_FAILED=-9984;
struct WiFiClientSecure {
    int bundle=0, failure=0;
    void useBuiltinCACertBundle(){++bundle;}
    int lastError(char*,size_t){return failure;}
};
struct HTTPClient {
    bool valid=true;
    int calls=0, redirects=-1, timeout=0;
    bool begin(WiFiClientSecure& client,const String&){
        assert(client.bundle==1);++calls;return valid;
    }
    void setFollowRedirects(int v){redirects=v;}
    void setTimeout(int v){timeout=v;}
};
#include "https75.inc"
void check(int n){
    WiFiClientSecure client;
    HTTPClient http;
    CloudHttps transport;
    const char* urls[]={"http://example.invalid","https:///path","https://","https://user@example.invalid",
                        "https://?query","file:///path"};
    if(n<6){
        assert(!transport.prepare(client,http,urls[n]));
        assert(!client.bundle && !http.calls && *transport.error());return;
    }
    http.valid=n!=6;
    if(!transport.prepare(client,http,"https://example.invalid/api?commands=1")){
        assert(n==6 && *transport.error());return;
    }
    assert(n!=6 && !http.redirects && http.timeout==2000);
    if(n==7) client.failure=MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
    const int codes[]={-1,-1,403,302,500};
    transport.report(client,codes[n-7]);
    const char* messages[]={"сертификат","HTTPS","доступе","ответа","ответа"};
    assert(strstr(transport.error(),messages[n-7]));
    assert(transport.prepare(client,http,"https://example.invalid/api?telemetry=1"));
    assert(client.bundle==1 && http.calls==2 && *transport.error());
    transport.report(client,200);
    assert(!*transport.error());
}
}

#include "CloudPipe82.h"
namespace session76 {
using CloudHttps=tls75::CloudHttps;
struct LogDelivery {};
struct Cloud {
    int resets=0, _commandQueue=0, _settingsQueue=0, _telemetryMutex=0, errorCount=0;
    struct QueueItem {};
    struct Incoming82 {};
    CloudPipe82 pipe82;
    std::atomic<bool> busy{false}, _running{false};
    uint32_t version=0;
    String serverUrl, apiKey, session, _telemetryBuffer;
    LogDelivery logDelivery;
    void xQueueReset(int){++resets;}
    int xSemaphoreCreateMutex(){return 1;}
    int xQueueCreate(int count,size_t){return count;}
    #include "session76.inc"
};
void check(int n){
    auto& cfg=configManager.getConfig();
    cfg=SystemConfig{};
    Cloud c;
    if(n<16) {
        cfg.cloudEnabled=n&1;
        if(n&2) strcpy(cfg.cloudUrl,"https://example.invalid");
        if(n&4) strcpy(cfg.cloudApiKey,"fixture");
        if(n&8) {c.syncCloud(false);assert(!c.isConfigured() && !c._commandQueue);}
        c.syncCloud(true);
        assert(c.isConfigured()==((n&7)==7));
        assert(c.session.length()==(c.isConfigured()?16:0));
        return;
    }
    auto save=[](const char* json){return configManager.saveChanges(SettingsUpdate(json,false));};
    const char* on=R"({"cloudEnabled":1,"cloudUrl":"https://example.invalid","cloudApiKey":"fixture"})";
    assert(save(on));
    blockedMutex=configMutex;
    c.syncCloud(true);
    assert(!c.isConfigured());
    blockedMutex=-1;
    c.syncCloud(true);
    const auto id=c.session;
    const auto ver=c.version;
    assert(c.isConfigured() && id.length()==16);
    c.busy=true;c._running=true;
    if(n==16){
        assert(save(on));
        c.syncCloud(true);assert(c.isConfigured() && c._running && c.version==ver);return;
    }
    if(n==17){
        EEPROM.failCommit=true;
        assert(!save(R"({"cloudEnabled":0})"));
        c.syncCloud(true);assert(c.isConfigured() && c._running && c.version==ver);return;
    }
    c._telemetryBuffer="old";
    if(n==18 || n==19) {
        assert(save(R"({"cloudEnabled":0})"));
        assert(!c.isConfigured() && cfg.cloudUrl[0] && cfg.cloudApiKey[0]);
        if(n==19) assert(save(on)); // ВЫКЛ и ВКЛ между проходами главного цикла.
    } else assert(save(R"({"cloudUrl":"https://other.invalid","cloudApiKey":"new"})"));
    c.syncCloud(true);
    assert(!c._running && !c.isConfigured() && c.session==id && c.resets==0);
    c.busy=false;
    c.syncCloud(true);
    assert(c._telemetryBuffer.empty() && c.resets==2 && c.session!=id);
    assert(c.isConfigured()==(n!=18));
    if(n==20) assert(c.apiKey=="new" && c.serverUrl=="https://other.invalid");
    CommandMessage old{Cmd::START_RECT,0}, local{Cmd::STOP_PROCESS,0};
    old.cloudVersion=ver;
    int accepted=0;
    for(auto msg:{old,local}){
        #include "queued76.inc"
        assert(msg.command==Cmd::STOP_PROCESS);++accepted;
    }
    assert(accepted==1);
}
}

namespace cloud31 {
LogCard logger;
struct base64 {
    static inline String last;
    static String encode(uint8_t* bytes,int n){
        last=string((char*)bytes,n);
        return string(4*((n+2)/3),'A');
    }
};
#include "delivery.inc"
}
// А29. Подменяем файловую систему, но строим HTML настоящим генератором.
namespace report29 {
int mode=0, pass=0, waits=0;
String csv,html,temp;
enum {FILE_READ,FILE_WRITE,FILE_APPEND};
bool isDigit(char c){return c>='0'&&c<='9';}
struct SDScopeLock {
    bool locked=!(mode==13 && pass==1 && waits++<3);
};
struct File {
    bool active=false;
    size_t pos=0;
    operator bool() const{return active;}
    void close(){active=false;}
    size_t size(){return csv.size();}
    size_t read(uint8_t* buf,size_t n){
        if(mode==12 && pass==1 && pos)return 0;
        if(mode==14 && pass==2)return 0;
        if(mode==12)n=std::min(n,csv.find('\n',csv.find('\n')+1)+1);
        memcpy(buf,csv.data()+pos,n);pos+=n;return n;
    }
    size_t print(String part){
        if(mode==15)return 1;
        temp+=part;return part.length();
    }
    size_t println(String line){return mode==24?1:line.length()+2;}
};
struct Card {
    File open(String path,int access){
        if(access==FILE_READ){
            ++pass;
            if(mode==11)return {};
            if(mode==19 && pass==2)csv[csv.find("78.1")]='6';
        }
        if(access==FILE_WRITE && mode==16)return {};
        if(access==FILE_APPEND && mode==25)return {};
        return {true};
    }
    bool exists(String path){return mode==17 && path.endsWith(".html");}
    bool rename(String a,String b){if(mode==18)return false;html=temp;return true;}
    bool remove(String path){temp.clear();return true;}
    void mkdir(String){}
} SD;
struct TelemetryLogger {
    String csvPath,writeError;
    unsigned long rowsWritten=0;
    void appendLine(const String&);
};
#include "report29.inc"
void check(int n){
    mode=n;
    if(n>=23){
        TelemetryLogger log;log.appendLine("row");
        assert(log.rowsWritten==(n==23));
        assert(bool(log.writeError.length())==(n!=23));return;
    }
    csv="sec;stage;2;3;4;5;6;7;8;9;10;11;12;13;14;15\r\n";
    auto row=[](String sec,String temp){
        return String(sec+";TELO;"+temp+";78.1;;;60;760;500;0;0.10;0.25;1;0;0;1\r\n");
    };
    csv+=row("1","80");
    String line=row("12","81");
    switch(n){
        case 1:line=row("12","");break;
        case 2:line=row("12","8bad");break;
        case 3:line=row("0","81");break;
        case 4:line=row("4294967296","81");break;
        case 5:line="12;TELO\n";break;
        case 6:line="\n";break;
        case 7:line=row("12","-.");break;
        case 8:line=row("99","81");break;
        case 9:csv="";line="";break;
        case 10:line.pop_back();break;
        case 21:line="";break;
        case 22:line=row("12","nan");break;
    }
    csv+=line;
    if(n==1 || n==2)csv+=row("14","82");
    ReportGenerator gen;
    bool ok=gen.generateFromCsv("/data/run_RECT_20270101_1010_N3.csv",n==21?1:n==1||n==2?3:2,n==20?"Потеря записи":"");
    bool failed=n==9 || n==11 || n==13 || (n>=15&&n<=18);
    assert(ok!=failed && html.empty()==failed);
    if(failed)return;
    const bool partial=n!=0 && n!=1 && n!=21;
    assert(html.endsWith("</html>\n"));
    assert((html.indexOf("НЕПОЛНЫЙ ОТЧЁТ")>=0)==partial);
    assert((html.indexOf("Головы, итого")<0)==partial);
    if(n==1 || n==2)assert(html.indexOf(" M ")>=0);
    if(n==14 || n==19)assert(html.indexOf("<svg")<0 && html.indexOf("графики пропущены")>=0);
    if(n==3)assert(html.indexOf("Время идёт назад")>=0);
    if(n==12)assert(html.indexOf("Ошибка чтения CSV")>=0);
}
}

// Настоящие начало телеметрии и ротация с отказами памяти и SD.
namespace model29 {
using nvs_handle_t=int;
enum {ESP_OK=0,ESP_ERR_NVS_NOT_FOUND=1,NVS_READWRITE=2,DT_REG=3,DT_DIR=4,FILE_WRITE=5};
int fault=0, writes=0;
uint32_t memory=0, pending=0;
int nvs_open(const char*,int,int* h){*h=1;return fault==1?-1:0;}
int nvs_get_u32(int,const char*,uint32_t* v){*v=memory;return fault==2?-1:memory?0:1;}
int nvs_set_u32(int,const char*,uint32_t n){pending=n;return fault==3?-1:0;}
int nvs_commit(int){if(fault==4)return -1;memory=pending;return 0;}
void nvs_close(int){}
std::map<string,int> files;
struct DIR { std::vector<string> names; unsigned i=0; };
DIR* opendir(const char* path){
    if(fault==5)return nullptr;
    auto d=new DIR;
    string folder=string(path+3)+"/";
    for(auto& f:files)if(f.first.find(folder)==0)d->names.push_back(f.first.substr(folder.size()));
    return d;
}
struct Entry {int d_type=DT_REG;const char* d_name;} entry;
Entry* readdir(DIR* d){
    if(fault==6){errno=EIO;return nullptr;}
    if(d->i==d->names.size())return nullptr;
    entry.d_name=d->names[d->i++].c_str();return &entry;
}
int closedir(DIR* d){delete d;return 0;}
struct File {
    operator bool()const{return fault!=7;}
    size_t write(const uint8_t*,size_t n){return fault==8?1:n;}
    size_t println(const char* s){return strlen(s)+(fault==9?0:2);}
    void close(){}
};
struct SDScopeLock { bool locked=fault!=10; };
struct Card {
    int cardSize(){return fault!=11;}
    void mkdir(const char*){}
    bool exists(String path){
        if(fault==12 && path.indexOf("/data/")==0)return true;
        if(fault==13 && path.indexOf("/report/")==0)return true;
        return files.count(path);
    }
    File open(String path,int){assert(!files.count(path));++writes;if(fault!=7)files[path]=1;return {};}
    bool remove(String path){
        if((fault==14 && path.endsWith(".csv")) || (fault==15 && path.endsWith(".html")))return false;
        return files.erase(path);
    }
} SD;
struct Log {String warning;void log(String s){if(s.indexOf("CSV: телеметрия начата")!=0)warning=s;}} logger;
#include "ArchiveOrder.h"
struct TelemetryLogger {
    bool open=false;unsigned rowsWritten=0;String csvName,csvPath,writeError;
    String buildBaseName(String p){return "run_"+p+"_20270101_1010";}
    void beginProcess(const String&);
};
#include "begin29.inc"
void check(int n){
    TelemetryLogger log;
    auto start=[&](){log.beginProcess("RECT");};
    auto pair=[](String body){
        files["/data/run_"+body+".csv"]=1;
        files["/report/report_"+body+".html"]=1;
    };
    if(n==0){
        start();assert(memory==1 && log.open);
        TelemetryLogger reboot;reboot.beginProcess("DIST");
        assert(memory==2 && reboot.csvName=="run_DIST_20270101_1010_N2.csv");
        files.clear();start();assert(memory==3 && log.open);
        pair("DIST_12_N99");start();assert(memory==100);
        files["/report/report_DIST_30_N123.html"]=1;start();assert(memory==124);
        return;
    }
    for(int k=1;k<=9;k++) pair("RECT_2026120"+String(k)+"_1200");
    if(n==16){start();assert(files.size()==19 && log.open);return;}
    if(n==17)pair("RECT_1");
    else if(n==18)pair("DIST_20261201_1200");
    else if(n==19)pair("DIST_20260229_1200");
    else if(n==20)pair("DIST_20261201_1200_2");
    else if(n==21)pair("RECT_20261210_1200");
    else pair("DIST_20261222_1200");
    if(n==22)memory=UINT32_MAX;
    if(n==23){
        files.clear();
        for(int i=1;i<=10;i++)pair(String(i==1?"RECT_100_N":"DIST_1_N")+String(i));
    }
    fault=n;start();
    if(n<=13 || n==22){
        assert(!log.open && logger.warning.length() && files.size()==(n==8||n==9?21:20));
        assert(writes==(n>=7&&n<=9));
        if(n==10||n==11)assert(memory==1);
        return;
    }
    assert(log.open);
    if(n==14 || (n>=17 && n<=20))assert(files.size()==21 && logger.warning.length());
    else if(n==15)assert(files.size()==20 && logger.warning.length() &&
        files.count("/report/report_RECT_20261201_1200.html") && !files.count("/data/run_RECT_20261201_1200.csv"));
    else if(n==23)assert(memory==11 && !files.count("/data/run_RECT_100_N1.csv") && files.size()==19);
    else assert(files.size()==19 && !files.count("/data/run_RECT_20261201_1200.csv") &&
        (n==21 || files.count("/data/run_DIST_20261222_1200.csv")));
}
}


void tick(int ms) {
    // Соблюдаем порядок loop и даём датчикам закончить преобразование.
    assert(ms % 10 == 0);
    for (int i = 0; i < ms; i += 10) {
        clockms += 10;
        engine.update();
        sensors.update();
        // В прошивке эта операция выполняется сетевой задачей.
        engine.flushSensorEvent();
    }
}

// А11. Снимки для обеих страниц, полученные из действующего движка.
// После скачка времени даём обработчику и строкам LCD обновиться в том же такте.
static void timerProbe(const string& scenario) {
    auto& cfg = configManager.getConfig();
    auto& data = sensors.currentData;
    auto sample = [](unsigned long start, unsigned long seconds) {
        const auto instant = start + seconds * 1000UL;
        assert(instant >= clockms);
        clockms = instant;
        // Штатный возврат при исправном датчике. Просрочка проверяется в entry.auto.
        sensors.currentData.tsar.readAt = millis();
        for (int i = 0; i < 3; ++i) engine.update();
        SystemStatus frame;
        engine.getStatusCopy(frame);
        return frame;
    };
    SystemStatus frame;
    if (scenario == "cool" || scenario == "coolEnd") {
        engine.handleCommand(Cmd::STOP_PROCESS, 0);
        const auto start = engine.stageStartTime;
        frame = sample(start, scenario == "cool" ? 60 : 290);
        assert(engine.currentStage == Stage::FINISHING_WORK && outputs.isWaterValveOpen());
        assert(!powered());
        sample(start, 300);
        assert(!engine.processRunning);
    } else {
        const bool repeat = scenario == "short" || scenario == "long" || scenario == "same";
        cfg.nasebTime = scenario == "long" ? 3 : 10;
        cfg.reklapTime = scenario == "long" || scenario == "same" ? 10 : 3;
        data.tsar.value = 78;
        if (repeat) {
            // Вход в ТЕЛО задан стендом, повторную стабилизацию запускает сам движок.
            cfg.teloRefDelayMin = 0;
            engine.changeStage(Stage::TELO);
            engine.update();
            assert(engine.teloRefCaptured);
            data.tsar.value = 79;
            engine.update();
            assert(engine.counter == 1 && engine.nasebTimeOverride == cfg.reklapTime);
            data.tsar.value = 78;
        } else {
            engine.changeStage(Stage::NASEBYA);
        }
        assert(engine.currentStage == Stage::NASEBYA);
        const auto start = engine.stageStartTime;
        if (scenario == "alarm") {
            sample(start, 70);
            // Здесь моделируем новое измерение перегрева, а не ответ возрастом 70 с.
            data.tsa.readAt = millis();
            data.tsa.value = 95;
            engine.update();
            assert(engine.alarmTSA_Active);
        }
        frame = sample(start, scenario == "long" ? 240 : 120);
        assert(engine.currentStage == Stage::NASEBYA);
        if (repeat) {
            sample(start, cfg.reklapTime * 60 - 1);
            assert(engine.currentStage == Stage::NASEBYA);
            sample(start, cfg.reklapTime * 60);
            assert(engine.currentStage == Stage::TELO);
        }
    }
    std::cout << frame.stageName << "|" << frame.stageTimeSec << "|"
              << frame.stabilizationRemainSec << "|" << frame.finishingRemainSec << "|" << frame.alarmTimerSec << "|"
              << frame.currentTsa << "|" << cfg.nasebTime << "|" << cfg.reklapTime << "|"
              << frame.line1 << "|" << frame.line2;
}

// А13. Каждый запуск получает новую память с 0xFF. При повторном чтении
// сбрасываем только оперативную копию. Реальное питание платы не переключается.
static void storageProbe(const string& scenario) {
    auto& cfg = configManager.getConfig();
    auto& out = std::cout;
    if (scenario == "cloudStrings") {
        // Проверяем каждую длину и обрезку отдельно, пока соседнее поле не перезаписано.
        auto check = [&](int start, int next, int capacity) {
            assert(next - start == capacity);
            for (int len = 0; len <= capacity + 1; ++len) {
                const string value(len, 'x');
                const int stored = std::min(len, capacity - 1);
                EEPROM.write(start - 1, 0x55);
                EEPROM.write(next, 0x55);
                configManager.writeString(start, value.c_str(), capacity);
                assert(EEPROM.read(start - 1) == 0x55 && EEPROM.read(next) == 0x55);
                assert(EEPROM.read(start) == stored);
                if (stored < capacity - 1) assert(EEPROM.read(start + 1 + stored) == 0);
                std::vector<char> buf(capacity, '?');
                configManager.readString(start, buf.data(), capacity);
                assert(buf[stored] == 0 && string(buf.data()) == value.substr(0, stored));
            }
        };
        check(ADDR_CLOUD_URL, ADDR_CLOUD_API_KEY, sizeof(cfg.cloudUrl));
        check(ADDR_CLOUD_API_KEY, ADDR_ENG_SPEED_GOL_base, sizeof(cfg.cloudApiKey));
        out << 1;
        return;
    }
    if (scenario == "layout") {
        std::array<bool, EEPROM_SIZE> used{};
        bool separate = true;
        auto reserve = [&](int start, int count) {
            for (int i = start; i < start + count; ++i) {
                if (used.at(i)) separate = false;
                used.at(i) = true;
            }
        };
        reserve(ADDR_ENG_CALIB_CAP_SEC, 4);
        reserve(ADDR_ENG_CALIB_FLUSH_SEC, 4);
        reserve(ADDR_CONFIG_VERSION, 1);
        reserve(ADDR_CLOUD_ENABLED, 1);
        reserve(ADDR_CLOUD_MIGRATED, 1);
        reserve(ADDR_CLOUD_URL, 128);
        reserve(ADDR_CLOUD_API_KEY, 64);
        reserve(ADDR_HEADS_MANUAL_ML, 4);
        reserve(ADDR_ENG_TELO_REF_DELAY, 4);
        reserve(ADDR_INITIAL_REVIEW, 1);
        out << separate;
        return;
    }
    // А13. Старое число из общей ячейки не определяет производительность.
    if (scenario == "ambiguous" || scenario == "equal" || scenario == "zero") {
        int prior = scenario == "ambiguous" ? 125 : scenario == "equal" ? 15 : 0;
        EEPROM.write(ADDR_CONFIG_VERSION, 2);
        configManager.writeInt(ADDR_ENG_CALIB_FLUSH_SEC, prior);
        configManager.writeInt(ADDR_VALVE_BODY_CAP, 290);
        configManager.begin();
        assert(cfg.calibFlushSec == 15 && cfg.valve_body_capacity == 290);
        assert(configManager.startupReview().count == 1);
        assert(configManager.startupReview().details.find(std::to_string(prior)) != string::npos);
        cfg.calibFlushSec = 27;
        configManager.saveConfig();
        configManager.saveRectConfig();
        EEPROM.bytes = EEPROM.persisted;
        configManager.begin();
        assert(!configManager.startupReview().count);
        out << cfg.valve_body_capacity << "/" << cfg.calibFlushSec;
        return;
    }
    configManager.begin();
    const auto version = EEPROM.read(ADDR_CONFIG_VERSION);
    const bool valve = scenario == "standard" || scenario == "kss" || scenario == "control";
    cfg.calibFlushSec = 15;
    cfg.headsManualMl = 234;
    cfg.teloRefDelayMin = 7;
    cfg.useHeadValve = false;
    cfg.bodyValveNC = true;
    cfg.valve_body_capacity = 100;
    cfg.minOpenTime = 100;
    cfg.speedHeadCorr = 100;
    const bool web = scenario == "web" || scenario == "profile" || scenario == "flush";
    if (web) {
        if (scenario == "profile") handleLoadProfileProbe(cfg);
        else handleApiSettingsProbe(cfg);
    } else if (scenario == "rect") configManager.saveRectConfig();
    else if (scenario == "dist") configManager.saveDistConfig();
    else if (scenario == "pw") {
        configManager.saveConfig();
        configManager.saveRectConfig();
    } else if (scenario != "blank" && scenario != "control") {
        assert(valve || scenario == "full" || scenario == "neighbors" ||
               scenario == "equal" || scenario == "zero");
        configManager.saveConfig();
    }

    auto reload = [&]() {
        cfg = SystemConfig{};
        configManager.loadConfig();
    };
    if (!web && scenario != "control") reload();
    if (valve) {
        assert(!cfg.useHeadValve && cfg.bodyValveNC && cfg.valve_body_capacity == 100);
        engine.speedGolovy = 50;
        if (scenario == "kss") engine.startKssStandard(cfg);
        else engine.startStandardGolovy(cfg);
        assert(outputs.bodyValveCycling);
        out << outputs.bodyValveOpenMs << "/" << outputs.bodyValveCloseMs;
    } else if (scenario == "flush") {
        // А13. Проверяем прежние 15 секунд после обязательного пролива А19.
        assert(!engine.valveCalMenu->startFlushFromWeb(2));
        assert(engine.valveCalMenu->startDryRunFromWeb(2));
        auto& step=engine.valveCalMenu->getWizardState();
        clockms=step.testStartTime+step.testDurationSec*1000;
        engine.valveCalMenu->update();
        assert(engine.valveCalMenu->startFlushFromWeb(2));
        out << engine.valveCalMenu->getWizardState().testDurationSec;
    } else if (scenario == "neighbors") {
        for (int i = 0; i < 2; ++i) {
            assert(EEPROM.read(ADDR_CONFIG_VERSION) == version);
            out << cfg.headsManualMl << "/" << cfg.teloRefDelayMin;
            if (!i) { out << "|"; reload(); }
        }
    } else {
        out << cfg.valve_body_capacity << "/" << cfg.calibFlushSec << "|";
        reload();
        out << cfg.valve_body_capacity << "/" << cfg.calibFlushSec;
    }
}

// А14. Готовим данные до обновления. Проверяем и саму память, и то,
// как два последовательных чтения влияют на команды движка.
static void migrationProbe(const string& scenario) {
    auto& cfg = configManager.getConfig();
    auto& out = std::cout;
    // Облачное «Да/Нет» не должно передаваться мастеру калибровки.
    if (scenario=="visit78") {
        const auto initial=engine.stageVisit;
        engine.changeStage(Stage::REPLACEMENT);
        engine.publishStatus();
        const auto first=engine.publishFront->stageVisit;
        assert(first!=initial);
        engine.publishStatus();
        assert(engine.publishFront->stageVisit==first);
        engine.changeStage(Stage::OTBOR);
        engine.changeStage(Stage::REPLACEMENT);
        engine.publishStatus();
        assert(engine.publishFront->stageVisit==first+2);
        out<<1;return;
    }
    if (scenario=="dialog77") {
        engine.currentStage=Stage::VALVE_CAL;
        for(auto cmd:{Cmd::DIALOG_YES,Cmd::DIALOG_NO}){
            CommandReceipt reply;
            CommandMessage msg{cmd,0};
            msg.cloudVersion=1;msg.receipt=&reply;
            engine.executeQueued(msg);
            assert(reply.result.load()==int(EngineResponse::ERROR_INVALID_STATE));
        }
        out<<1;return;
    }
    if (scenario.rfind("session76.",0)==0) {
        session76::check(std::stoi(scenario.substr(10)));
        out<<1;return;
    }
    if (scenario.rfind("tls75.",0)==0) {
        tls75::check(std::stoi(scenario.substr(6)));
        out<<1;return;
    }
    // А33.4. Местный запрос проходит через настоящий разбор и сохранение.
    if (scenario.rfind("gate33.",0)==0) {
        const int n=std::stoi(scenario.substr(7));
        cfg=SystemConfig{};
        const char* both=R"({"cloudEnabled":true,"cloudUrl":"https://example.invalid","cloudApiKey":"fixture"})";
        String why;
        auto save=[&](const char* body,bool profile=false) {
            why="";
            return configManager.saveChanges(SettingsUpdate(body,profile),&why);
        };
        // С56-74. Не меняем получателя сохранённого ключа по маске или пустой строке.
        if(n>=18) {
            assert(save(both));
            const char* reset=R"({"resetCloudBinding":true})";
            if(n!=18 && n!=19 && n!=20 && n!=21 && n!=22) assert(save(R"({"cloudEnabled":0})"));
            const auto prior=EEPROM.bytes;
            if(n==18) assert(!save(reset));
            if(n==19) assert(!save(R"({"cloudUrl":"other","cloudApiKey":"****"})"));
            if(n==20) assert(!save(R"({"cloudUrl":"other","cloudApiKey":""})"));
            if(n==21) assert(!save(R"({"cloudUrl":"other","power":1800})"));
            if(n==22) {
                assert(save(R"({"cloudUrl":"other","cloudApiKey":"fresh"})"));
                configManager.loadConfig();
                assert(cfg.cloudEnabled && String(cfg.cloudUrl)=="other" && String(cfg.cloudApiKey)=="fresh");
                out<<1;return;
            }
            if(n==23) assert(!save(R"({"cloudUrl":"other"})"));
            if(n==24) {cfg.processRunning=true; assert(!save(reset));}
            if(n==25) {cfg.calibrationActive=true; assert(!save(reset));}
            if(n==26) assert(!save(R"({"resetCloudBinding":true,"cloudUrl":"other"})"));
            if(n==27) {EEPROM.failCommit=true;assert(!save(reset));}
            if(n==28) {
                assert(save(reset));
                configManager.loadConfig();
                assert(!cfg.cloudEnabled && !cfg.cloudUrl[0] && !cfg.cloudApiKey[0]);
                assert(save(R"({"cloudUrl":"other"})") && !save(R"({"cloudEnabled":true})"));
                assert(save(R"({"cloudApiKey":"fresh","cloudEnabled":1})"));
                out<<1;return;
            }
            if(n==29) assert(!save((string("{\"cloudUrl\":\"")+string(128,'a')+"\",\"cloudApiKey\":\"fresh\"}").c_str()));
            if(n==30) assert(!save((string("{\"cloudApiKey\":\"")+string(64,'a')+"\"}").c_str()));
            if(n==31) assert(save(reset,true));
            if(n!=31) assert(EEPROM.bytes==prior && EEPROM.persisted==prior);
            assert(String(cfg.cloudUrl)=="https://example.invalid" && String(cfg.cloudApiKey)=="fixture");
            out<<1;return;
        }
        if(n<4) {
            assert(save(n==0?"{}":n==1?R"({"cloudUrl":"https://example.invalid"})":
                        n==2?R"({"cloudApiKey":"fixture"})":R"({"cloudUrl":"   ","cloudApiKey":"fixture"})"));
            const auto prior=EEPROM.bytes;
            const int power=cfg.power;
            assert(!save(R"({"cloudEnabled":1,"power":1800})"));
            assert(why.indexOf(n==1?"ключ":"адрес")>=0 && (!n ? why.indexOf("ключ")>=0 : true));
            assert(!cfg.cloudEnabled && cfg.power==power && prior==EEPROM.bytes);
        } else if(n==4) {
            assert(save(both) && cfg.cloudEnabled && EEPROM.persisted[228]==1);
            assert(save(R"({"cloudEnabled":0})") && !cfg.cloudEnabled && EEPROM.persisted[228]==0);
            assert(save(R"({"cloudEnabled":1,"cloudApiKey":"****"})"));
            assert(cfg.cloudEnabled && String(cfg.cloudApiKey)=="fixture");
        } else if(n==5) {
            assert(save(both,true) && !cfg.cloudEnabled && !cfg.cloudUrl[0] && !cfg.cloudApiKey[0]);
            assert(!save(R"({"cloudEnabled":2})") && why.length());
        } else if(n==6) {
            assert(save(both));
            assert(!save(R"({"cloudUrl":""})") && cfg.cloudUrl[0]);
            assert(!save(R"({"cloudEnabled":false,"cloudUrl":""})") && cfg.cloudUrl[0]);
            assert(save(R"({"cloudEnabled":false})") && save(R"({"resetCloudBinding":true})"));
            assert(!cfg.cloudUrl[0] && !cfg.cloudApiKey[0]);
        } else if(n==7 || n>=14) {
            assert(save(R"({"cloudEnabled":false})") && EEPROM.persisted[228]==0);
            if(n>=14) assert(save(both));
            EEPROM.failCommit=true;
            const auto old=EEPROM.persisted;
            // Отдельно фиксируем реальный HTTP-отказ и оба несохранённых значения.
            // Ошибка включения, выключения, замены адреса, ключа или всей тройки.
            const char* edits[]={R"({"cloudEnabled":false})",R"({"cloudUrl":"https://new.invalid","cloudApiKey":"fixture"})",
                R"({"cloudApiKey":"replacement"})",R"({"cloudEnabled":0,"cloudUrl":"new","cloudApiKey":"new"})"};
            http.body=n==7?both:edits[n-14];
            settingsRequest(&http, [](){});
            assert(http.code==503 && EEPROM.persisted==old);
            auto verify=[&](){
                assert(cfg.cloudEnabled==(n!=7));
                assert(String(cfg.cloudUrl)==(n==7?"":"https://example.invalid"));
                assert(String(cfg.cloudApiKey)==(n==7?"":"fixture"));
                for(int i=228;i<422;i++) assert(EEPROM.bytes[i]==old[i]);
            };
            verify();
            EEPROM.failCommit=false;
            assert(save(R"({"power":1800})") && cfg.power==1800);
            EEPROM.bytes=EEPROM.persisted;
            configManager.loadConfig();
            verify();
            assert(save(http.body.c_str()));
            assert(cfg.cloudEnabled==(n==7 || n==15 || n==16));
        } else {
            assert(save(both));
            cfg.processRunning=n<11;
            cfg.calibrationActive=!cfg.processRunning;
            const auto prior=EEPROM.bytes;
            const int power=cfg.power;
            const char* body[] = {R"({"cloudEnabled":0,"power":1800})",R"({"cloudUrl":"new","power":1800})",
                                  R"({"cloudApiKey":"new","power":1800})"};
            assert(!save(body[(n-8)%3]) && why.indexOf("ожидания")>=0);
            assert(cfg.power==power && EEPROM.bytes==prior && cfg.cloudEnabled);
            assert(save(both));
        }
        out<<1; return;
    }
    // А33.4. Проверяем все 512 байтов при переносе и после решения оператора.
    if (scenario.rfind("cloud33.",0)==0) {
        const int n=std::stoi(scenario.substr(8));
        EEPROM.bytes.fill(255);
        const bool blank=n==16, marked=n&8, enabled=n&4;
        if(!blank) {
            EEPROM.write(ADDR_CONFIG_VERSION,n==19 ? 4 : 3);
            EEPROM.write(ADDR_CLOUD_ENABLED,enabled);
            if(marked) EEPROM.write(ADDR_CLOUD_MIGRATED,0xC3);
            configManager.writeString(ADDR_CLOUD_URL,n&1 ? "https://example.invalid" : "",128);
            configManager.writeString(ADDR_CLOUD_API_KEY,n&2 ? "fixture" : "",64);
            configManager.writeInt(ADDR_MIDTERM,920);
            configManager.writeInt(ADDR_MIDTERM_ABV,560);
        }
        EEPROM.persisted=EEPROM.bytes;
        auto wanted=EEPROM.bytes;
        EEPROM.trace=true;
        EEPROM.failCommit=n==17;
        EEPROM.badReadback=n==18;
        configManager.begin();
        if(n==17 || n==18) {
            assert(configManager.startupReview().failed && EEPROM.bytes==wanted);
            EEPROM.failCommit=EEPROM.badReadback=false;
            EEPROM.bytes=EEPROM.persisted;
            configManager.begin();
        }
        if(n==19) {
            assert(EEPROM.bytes==wanted && EEPROM.snapshots.empty());
            out<<1; return;
        }
        const bool expected=marked ? enabled : (n&3)==3;
        assert(!configManager.startupReview().failed && cfg.cloudEnabled==expected);
        assert(configManager.needsInitialReview()==blank);
        wanted[228]=expected;
        wanted[229]=0xC3;
        if(!blank) assert(EEPROM.bytes==wanted && EEPROM.persisted==wanted);
        if(n<17) assert(EEPROM.snapshots.size()==(marked?0u:1u));
        EEPROM.bytes=EEPROM.persisted;
        EEPROM.snapshots.clear();
        configManager.begin();
        assert(cfg.cloudEnabled==expected && EEPROM.snapshots.empty());
        if(n==3) {
            cfg.cloudEnabled=false;
            configManager.saveConfig();
            EEPROM.bytes=EEPROM.persisted;
            configManager.begin();
            assert(!cfg.cloudEnabled && cfg.cloudUrl[0] && cfg.cloudApiKey[0]);
        }
        out<<1; return;
    }
    // Для изолированных проверок А14/А17 перенос облака уже выполнен.
    if (scenario.rfind("shpora.",0)==0 || scenario.rfind("limits.",0)==0 ||
        scenario.rfind("mid.",0)==0 || scenario=="midFailure" || scenario=="untouched")
        EEPROM.write(ADDR_CLOUD_MIGRATED,0xC3);
    // А17. Проверяем запись исправленной пары, сохранность остальных полей и второй запуск.
    // С56-39. Проверяем весь блок до и после двух включений.
    if (scenario.rfind("shpora.", 0) == 0) {
        const string mode = scenario.substr(7);
        EEPROM.write(ADDR_CONFIG_VERSION, 3);
        configManager.writeInt(ADDR_MIDTERM, 920);
        configManager.writeInt(ADDR_MIDTERM_ABV, 560);
        const bool badCorr = mode == "corr" || mode == "both" || mode == "nan";
        const bool badPause = mode == "pause" || mode == "both";
        const float corr = badCorr || mode == "blank" ? 1.13f : 1.27f;
        const int ms = badPause || mode == "blank" ? 60000 : mode == "old" ? 50000 : 65536;
        if (mode != "blank") {
            configManager.writeFloat(ADDR_ENG_SHPORA_CORR, corr);
            configManager.writeInt(ADDR_ENG_SHPORA_STAB_MS, mode == "old" ? int(50000u << 16) : ms);
        }
        const auto expected = EEPROM.bytes;
        if (badCorr) configManager.writeFloat(ADDR_ENG_SHPORA_CORR, mode == "nan" ? NAN : mode == "both" ? 0.f : 1.51f);
        if (badPause) configManager.writeInt(ADDR_ENG_SHPORA_STAB_MS, mode == "both" ? 0 : 300001);
        const auto original = EEPROM.bytes;
        EEPROM.persisted = original;
        EEPROM.trace = true;
        if (mode == "both") {
            EEPROM.failCommit = true;
            configManager.begin();
            assert(configManager.startupReview().failed && EEPROM.persisted == original);
            assert(cfg.shporaCorr == corr && cfg.shporaStabMs == ms);
            EEPROM.failCommit = false;
        }
        for (int i=0; i<2; ++i) {
            EEPROM.bytes = EEPROM.persisted;
            configManager.begin();
            assert(!configManager.startupReview().failed && EEPROM.persisted == expected);
            assert(cfg.shporaCorr == corr && cfg.shporaStabMs == ms);
            assert(EEPROM.snapshots.size() == (original == expected ? 0 : 1));
        }
        out << 1; return;
    }
    if (scenario.rfind("limits.", 0) == 0) {
        int h, d, eh, ed, version, both, fail;
        assert(sscanf(scenario.c_str(), "limits.%d.%d.%d.%d.%d.%d.%d",
                      &h, &d, &eh, &ed, &version, &both, &fail) == 7);
        EEPROM.write(ADDR_CONFIG_VERSION, 3);
        configManager.writeFloat(ADDR_HISTERESIS, eh / 100.f);
        configManager.writeFloat(ADDR_DELTA, ed / 100.f);
        configManager.writeInt(ADDR_VALVE_BODY_CAP, 317);
        configManager.writeInt(ADDR_ENG_CALIB_FLUSH_SEC, version == 2 ? 15 : 27);
        configManager.writeInt(ADDR_MIDTERM, 920);
        configManager.writeInt(ADDR_MIDTERM_ABV, both ? 560 : 350);
        const auto expected = EEPROM.bytes;
        EEPROM.write(ADDR_CONFIG_VERSION, version);
        configManager.writeFloat(ADDR_HISTERESIS, h / 100.f);
        configManager.writeFloat(ADDR_DELTA, d / 100.f);
        if (both) configManager.writeInt(ADDR_MIDTERM_ABV, 0);
        const auto original = EEPROM.bytes;
        EEPROM.persisted = original;
        EEPROM.trace = true;
        if (fail) {
            EEPROM.failCommit = true;
            configManager.begin();
            assert(configManager.startupReview().failed && EEPROM.persisted == original);
            assert(cfg.histeresis == eh / 100.f && cfg.delta == ed / 100.f);
            EEPROM.failCommit = false;
        }
        for (int pass = 0; pass < 2; ++pass) {
            EEPROM.bytes = EEPROM.persisted;
            configManager.begin();
            assert(!configManager.startupReview().failed);
            assert(cfg.histeresis == eh / 100.f && cfg.delta == ed / 100.f);
            assert(EEPROM.persisted == expected && EEPROM.bytes == expected);
            assert(EEPROM.snapshots.size() == (original == expected ? 0 : 1));
        }
        out << 1; return;
    }
    if (scenario == "midTable") {
        // Проверяем всю сетку температур и крепости при штатном давлении.
        int temps = 0, strengths = 0;
        for (int t = 785; t <= 980; ++t) {
            cfg.midterm = 0;
            configManager.setMidtermTemperature(cfg, t);
            assert(cfg.midterm == t && cfg.midterm_abv >= 287 && cfg.midterm_abv <= 944);
            assert(round(configManager.getTempForOutputABV(cfg.midterm_abv * 0.1f, 760) * 10) == t);
            ++temps;
        }
        for (int a = 287; a <= 944; ++a) {
            cfg.midterm_abv = 0;
            String payload = String("{\"midterm_abv\":") + String(a * 0.1f, 1) + "}";
            applyMidterm(cfg, payload);
            assert(cfg.midterm_abv == a && cfg.midterm >= 785 && cfg.midterm <= 980);
            configManager.setMidtermTemperature(cfg, cfg.midterm);
            assert(cfg.midterm_abv == a);
            ++strengths;
        }
        out << temps << "/" << strengths;
        return;
    }
    if (scenario == "midFailure") {
        // Сбой записи крепости в версии 3 не должен сбрасывать длительность слива.
        EEPROM.write(ADDR_CONFIG_VERSION, 3);
        configManager.writeInt(ADDR_ENG_CALIB_FLUSH_SEC, 27);
        configManager.writeInt(ADDR_MIDTERM, 920);
        configManager.writeInt(ADDR_MIDTERM_ABV, 0);
        const auto initial = EEPROM.bytes;
        EEPROM.persisted = initial;
        EEPROM.failCommit = true;
        configManager.begin();
        assert(configManager.startupReview().failed && EEPROM.bytes == initial && EEPROM.persisted == initial);
        assert(cfg.calibFlushSec == 27 && cfg.midterm_abv == 0);
        EEPROM.failCommit = false;
        configManager.begin();
        assert(!configManager.startupReview().failed && cfg.midterm_abv == 560 && cfg.calibFlushSec == 27);
        out << 1; return;
    }
    // А17. Проверяем всю память формата 3 и отсутствие повторной записи.
    if (scenario.rfind("mid.", 0) == 0) {
        int temp, abv, expected;
        assert(sscanf(scenario.c_str(), "mid.%d.%d.%d", &temp, &abv, &expected) == 3);
        EEPROM.write(ADDR_CONFIG_VERSION, 3);
        configManager.writeInt(ADDR_VALVE_BODY_CAP, 317);
        configManager.writeInt(ADDR_ENG_CALIB_FLUSH_SEC, 27);
        configManager.writeInt(ADDR_MIDTERM, temp);
        configManager.writeInt(ADDR_MIDTERM_ABV, expected);
        const auto wanted = EEPROM.bytes;
        configManager.writeInt(ADDR_MIDTERM_ABV, abv);
        EEPROM.persisted = EEPROM.bytes;
        EEPROM.trace = true;
        for (int pass = 0; pass < 2; ++pass) {
            EEPROM.bytes = EEPROM.persisted;
            configManager.begin();
            assert(EEPROM.persisted == wanted && EEPROM.bytes == wanted);
            assert(cfg.midterm == temp && cfg.midterm_abv == expected);
            assert(cfg.valve_body_capacity == 317 && cfg.calibFlushSec == 27);
            assert(EEPROM.snapshots.size() == (abv == expected ? 0 : 1));
            if (temp < 785 || temp > 980) {
                const auto& r = configManager.startupReview();
                assert(r.count == 2 && r.midtermOnly);
                assert(string(r.rows[1]) == "DIST: SET 78.5-98.0C");
                if (!pass) {
                    migrationScreen::showConfigReview();
                    const auto& lines = migrationScreen::lcd.lines;
                    assert(lines[0] == "Check MIDTERM" && lines[1] == r.rows[0] && lines[2] == r.rows[1]);
                }
            }
        }
        out << 1; return;
    }
    if (scenario == "powerCut") {
        // Пропадание питания до и после единственной записи, без частичной порчи блока.
        configManager.writeInt(ADDR_HEAD_OPEN_SEC, 1200);
        configManager.writeInt(ADDR_MIDTERM, 92);
        configManager.writeInt(ADDR_ENG_CALIB_FLUSH_SEC, 125);
        const auto old = EEPROM.bytes;
        EEPROM.trace = true;
        configManager.begin();
        const auto updated = EEPROM.persisted;
        assert(EEPROM.snapshots.size() == 1 && updated != old);
        for (const auto& image : {old, updated}) {
            EEPROM.bytes = EEPROM.persisted = image;
            EEPROM.snapshots.clear();
            configManager.begin();
            assert(EEPROM.snapshots.size() == (image == old ? 1 : 0));
            assert(EEPROM.persisted == updated && cfg.midterm == 920 && cfg.headOpenSec == 1);
            assert(cfg.calibFlushSec == 15 && !configManager.startupReview().failed);
        }
        out << 1; return;
    }
    if (scenario == "review") {
        EEPROM.write(ADDR_CONFIG_VERSION, 2);
        configManager.writeInt(ADDR_HEAD_OPEN_SEC, 1200);
        configManager.writeInt(ADDR_MIDTERM, 92);
        configManager.writeInt(ADDR_MIDTERM_ABV, 43);
        configManager.writeInt(ADDR_ENG_CALIB_FLUSH_SEC, 27);
        configManager.begin();
        const auto& r = configManager.startupReview();
        assert(!r.failed && r.count == 6 && r.details.find("1200") != string::npos);
        migrationScreen::logReview();
        assert(logger.count("EEPROM v3:") == 1 && logger.count("1200") == 1);
        auto& lines = migrationScreen::lcd.lines;
        migrationScreen::showConfigReview();
        assert(lines[0].find("15s") != string::npos && lines[1] == "Old:27");
        assert(lines[2].find("1200 s") != string::npos);
        clockms += 6000;
        migrationScreen::showConfigReview();
        assert(lines[1] == "TEMP 9.2 C" && lines[2] == "ABV 4.3 %");
        clockms += 6000;
        migrationScreen::showConfigReview();
        assert(lines[1] == "MIDTERM 9.2 C" && lines[2] == "DIST: SET 78.5-98.0C");
        clockms += 6000;
        migrationScreen::showConfigReview();
        assert(lines[0] == "menu");
        assert(cfg.headOpenSec == 1200 && cfg.midterm == 92 && cfg.midterm_abv == 43);
        assert(cfg.calibFlushSec == 15 && EEPROM.read(ADDR_CONFIG_VERSION) == 3);
        EEPROM.bytes = EEPROM.persisted;
        configManager.begin();
        assert(r.count == 2 && r.midtermOnly && cfg.headOpenSec == 1200 && cfg.midterm == 92 && cfg.midterm_abv == 43);
        out << 1; return;
    }
    const bool v1 = scenario == "v1";
    const bool v2 = scenario == "current" || scenario == "small";
    const bool blank = scenario == "blank";
    if (!blank) {
        if (v1 || v2) EEPROM.write(ADDR_CONFIG_VERSION, v1 ? 1 : 2);
        configManager.writeInt(ADDR_HEAD_OPEN_SEC, v1 || v2 ? 1 : 1200);
        configManager.writeInt(ADDR_HEAD_CLOSE_SEC, v1 || v2 ? 3 : 3000);
        configManager.writeInt(ADDR_BODY_OPEN_SEC, v1 || v2 ? 2 : 2000);
        configManager.writeInt(ADDR_BODY_CLOSE_SEC, v1 || v2 ? 4 : 4000);
        configManager.writeInt(ADDR_MIDTERM, scenario == "current" ? 920 : 92);
        configManager.writeInt(ADDR_MIDTERM_ABV, scenario == "current" ? 430 : 43);
        configManager.writeInt(ADDR_BAK_STOP_TEMP, 99);
        configManager.writeInt(ADDR_HEADS_MANUAL_ML, 234);
    }
    if (scenario == "writeError" || scenario == "readError")
        configManager.writeInt(ADDR_ENG_CALIB_FLUSH_SEC, 125);
    const auto original = EEPROM.bytes;
    if (scenario == "writeError" || scenario == "readError") {
        EEPROM.persisted = original;
        EEPROM.failCommit = scenario == "writeError";
        EEPROM.badReadback = !EEPROM.failCommit;
        configManager.begin();
        assert(configManager.startupReview().failed && EEPROM.bytes == original);
        migrationScreen::logReview();
        assert(logger.count("EEPROM ERROR") == 1 && !logger.count("Config loaded OK"));
        migrationScreen::showConfigReview();
        assert(migrationScreen::lcd.lines[0] == "EEPROM ERROR");
        assert(cfg.headOpenSec == 1 && cfg.midterm == 920 && cfg.calibFlushSec == 15);
        EEPROM.bytes = EEPROM.persisted;
        EEPROM.failCommit = EEPROM.badReadback = false;
        configManager.begin();
        assert(!configManager.startupReview().failed && cfg.headOpenSec == 1 && cfg.midterm == 920);
        out << 1; return;
    }
    EEPROM.trace = true;
    configManager.begin();
    EEPROM.trace = false;
    const auto first = cfg;
    auto values = [&](const SystemConfig& c) {
        out << c.headOpenSec << "/" << c.headCloseSec << "/" << c.bodyOpenSec << "/"
            << c.bodyCloseSec << "/" << c.midterm << "/" << c.midterm_abv;
    };
    if (scenario == "commits") {
        // Ни одна сохранённая версия не должна обещать пересчёт, которого ещё нет.
        bool times = true, tenths = true, reached = false;
        assert(EEPROM.snapshots.size() == 1 && EEPROM.read(ADDR_CONFIG_VERSION) == 3);
        for (const auto& saved : EEPROM.snapshots) {
            EEPROM.bytes = saved;
            const auto v = EEPROM.read(ADDR_CONFIG_VERSION);
            if (v == 255) continue;
            if (v >= 1)
                times &= configManager.readInt(ADDR_HEAD_OPEN_SEC, -1) == 1 &&
                         configManager.readInt(ADDR_HEAD_CLOSE_SEC, -1) == 3 &&
                         configManager.readInt(ADDR_BODY_OPEN_SEC, -1) == 2 &&
                         configManager.readInt(ADDR_BODY_CLOSE_SEC, -1) == 4;
            if (v >= 2) {
                reached = true;
                tenths &= configManager.readInt(ADDR_MIDTERM, -1) == 920 &&
                          configManager.readInt(ADDR_MIDTERM_ABV, -1) == 430;
            }
        }
        out << reached << "/" << times << "/" << tenths;
        return;
    }
    if (scenario == "untouched") {
        auto after = EEPROM.bytes;
        // Пропускаем только поля обеих миграций и ячейки из А13.
        for (int addr : {ADDR_HEAD_OPEN_SEC, ADDR_HEAD_CLOSE_SEC, ADDR_BODY_OPEN_SEC,
                         ADDR_BODY_CLOSE_SEC, ADDR_MIDTERM, ADDR_MIDTERM_ABV,
                         ADDR_ENG_CALIB_FLUSH_SEC})
            for (int i = 0; i < 4; ++i) after.at(addr+i) = original.at(addr+i);
        after.at(ADDR_CONFIG_VERSION) = original.at(ADDR_CONFIG_VERSION);
        out << (after == original);
        return;
    }
    if (scenario == "full") configManager.saveConfig();
    if (scenario == "dist") configManager.saveDistConfig();
    if (scenario == "rect") configManager.saveRectConfig();
    if (scenario == "both") { configManager.saveDistConfig(); configManager.saveRectConfig(); }
    const auto saved = EEPROM.bytes;
    cfg = SystemConfig{};
    configManager.loadConfig();
    if (scenario == "threshold1" || scenario == "threshold2") {
        if (scenario == "threshold1") cfg = first;
        engine.activeProcess = PROCESS_DIST;
        engine.currentStatus.bmeAvailable = false;  // 760 мм рт. ст.
        engine.changeStage(Stage::OTBOR);
        sensors.currentData.tank.value = 80;
        engine.handleDistOtbor();
        assert(engine.currentStage == Stage::OTBOR || engine.currentStage == Stage::REPLACEMENT);
        out << (engine.currentStage == Stage::REPLACEMENT);
    } else if (scenario == "head1" || scenario == "head2") {
        // Проверяем реальные значения EEPROM после каждого чтения без запуска клапанов.
        const auto& readback = scenario == "head1" ? first : cfg;
        out << readback.headOpenSec << "/" << readback.headCloseSec;
    } else if (scenario == "repeat") {
        out << (saved == EEPROM.bytes);
    } else {
        values(first);
        out << "|";
        values(cfg);
    }
}

// А15. Используем обработчики кнопок самих меню. «Назад» при редактировании
// отменяет ввод, а после подтверждения вызывает сохранение при выходе.
template<class Menu>
static void editItem(Menu& menu, int index, int steps, bool cancel) {
    for (int i = 0; i < index; ++i) menu.handleDownButton();
    menu.handleSetButton();
    for (int i = 0; i < std::abs(steps); ++i) {
        if (steps > 0) menu.handleUpButton();
        else menu.handleDownButton();
    }
    if (cancel) menu.handleBackButton();
    else menu.handleSetButton();
    menu.handleBackButton();
}

static void menuProbe(const string& scenario, const char* payload) {
    auto& cfg = configManager.getConfig();
    cfg = SystemConfig{};
    cfg.power = 1000;
    cfg.tsaLimit = 50;
    cfg.fullPwr = scenario != "reverse";
    EEPROM.write(ADDR_CONFIG_VERSION, 2); // пересчёт А14 уже выполнен
    cfg.midterm = 900;
    applyMidterm(cfg, R"({"midterm":92.0})");
    assert(cfg.midterm == 920 && cfg.midterm_abv == 560);
    configManager.saveConfig();
    if (scenario == "blank") EEPROM.write(ADDR_FULL_PWR, 255);
    auto reload = [&]() {
        cfg = SystemConfig{};
        configManager.loadConfig();
    };
    reload();
    std::cout << menuJson() << "\n";
    DistSetupMenu dist(&lcd, &configManager);
    RectSetupMenu rect(&lcd, &configManager);
    AppState state = STATE_SETTINGS_MENU;
    SettingsMenu general(&lcd, &configManager, &state);
    if (scenario == "web") {
        applyMidterm(cfg, R"({"midterm":94.0})");
        handleApiSettingsProbe(cfg);
    } else if (scenario == "webAbv" || scenario == "webBoth") {
        if (scenario == "webAbv") applyMidterm(cfg, R"({"midterm":92.0,"midterm_abv":49.2})");
        else applyMidterm(cfg, R"({"midterm":94.0,"midterm_abv":51.1})");
        handleApiSettingsProbe(cfg);
    } else if (scenario == "low" || scenario == "lowpost" ||
               scenario == "oldCancel" || scenario == "oldConfirm" || scenario == "oldOther") {
        // Реальное старое значение загружается из памяти, а не задаётся новым запросом.
        cfg.midterm = 350;
        cfg.midterm_abv = 944;
        configManager.saveConfig();
        reload();
        if (scenario == "lowpost") {
            applyMidterm(cfg, payload);
            handleApiSettingsProbe(cfg);
        } else if (scenario == "oldOther") {
            editItem(dist, 4, -1, false);
        } else if (scenario != "low") {
            editItem(dist, 2, 135, scenario == "oldCancel");
        }
    } else if (scenario == "manual" || scenario == "manualPost" ||
               scenario == "manualSame" || scenario == "rounded" || scenario == "zeroAbv") {
        // Обратный пересчёт из 97,0 дал бы 35,1 вместо введённых оператором 35,0.
        applyMidterm(cfg, R"({"midterm_abv":35.0})");
        handleApiSettingsProbe(cfg);
        assert(cfg.midterm == 970 && cfg.midterm_abv == 350);
        if (scenario == "manualSame") {
            editItem(dist, 2, 0, false);
        } else if (scenario != "manual") {
            if (scenario == "rounded") applyMidterm(cfg, R"({"midterm":97.04,"midterm_abv":35.04})");
            else if (scenario == "zeroAbv") applyMidterm(cfg, R"({"midterm_abv":0})");
            else applyMidterm(cfg, payload);
            handleApiSettingsProbe(cfg);
        }
    } else if (scenario == "lower" || scenario == "lowerPost") {
        editItem(dist, 2, -135, false);
        reload();
        if (scenario == "lowerPost") {
            applyMidterm(cfg, payload);
            handleApiSettingsProbe(cfg);
        }
    } else if (scenario == "powerExit") {
        // До выхода подтверждённая правка остаётся в ОЗУ. Соседние настройки не пишутся.
        const auto initial = EEPROM.bytes;
        for (int n = 0; n < 4; ++n) dist.handleDownButton();
        dist.handleSetButton();
        dist.handleDownButton();
        dist.handleSetButton();
        assert(!cfg.fullPwr && EEPROM.bytes == initial);
        dist.handleBackButton();
        auto expected = initial;
        expected.at(ADDR_FULL_PWR) = 0;
        assert(EEPROM.bytes == expected);
    } else if (scenario == "post") {
        editItem(dist, 2, 20, false);
        reload();
        applyMidterm(cfg, payload);
        handleApiSettingsProbe(cfg);
    } else if (scenario == "cancel" || scenario == "blank" || scenario == "reverse" ||
               scenario == "masked" || scenario == "heater") {
        editItem(dist, 4, scenario == "reverse" ? 1 : -1, scenario == "cancel");
        if (scenario == "masked") configManager.saveConfig();
    } else {
        const int index = std::stoi(scenario.substr(1));
        const int steps = std::stoi(payload);
        switch (scenario.front()) {
            case 'D': editItem(dist, index, steps, false); break;
            case 'R': editItem(rect, index, steps, false); break;
            case 'S': editItem(general, index, steps, false); break;
            case 'P': editItem(*engine.setPwAsMenu, index, steps, false); break;
            default: throw std::invalid_argument(scenario);
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (i) reload();
        if (scenario == "heater") {
            engine.activeProcess = PROCESS_DIST;
            sensors.currentData.tank.value = 25;
            engine.handleRazgon();
            assert(pins.at(HEATER_PIN1) && pins.at(CONTACTOR_PIN));
            std::cout << pins.at(HEATER_PIN2) << "\n";
        } else std::cout << menuJson() << "\n";
    }
}

// А16. Управляем порядком событий, не запускаем потоки и не измеряем время на ESP32.
// После разбора полей, перед их применением выполняем второе действие.
static void overlapProbe(const string& scenario, const char* arg) {
    auto& cfg = configManager.getConfig();
    cfg.mixerEnabled = true;
    cfg.razgonTemp = 78;
    cfg.midterm = 920;
    cfg.midterm_abv = 560;
    EEPROM.write(ADDR_CONFIG_VERSION, 2);
    configManager.saveConfig();
    auto reload = [&]() {
        EEPROM.bytes = EEPROM.persisted;
        cfg = SystemConfig{};
        configManager.loadConfig();
    };
    auto start = [&](bool rect) {
        auto result = engine.handleCommand(rect ? Cmd::START_RECT : Cmd::START_DIST, 0);
        assert(result == EngineResponse::SHOW_WATER_TEST);
        engine.update();
        assert(engine.processRunning && engine.currentStage == Stage::WATER_TEST && !powered());
    };
    auto cancel = [&]() {
        engine.handleCommand(Cmd::DIALOG_NO, 0);
        assert(!engine.processRunning && !powered());
    };
    auto local = [&]() {
        DistSetupMenu menu(&lcd, &configManager);
        editItem(menu, 0, 1, false);
        assert(cfg.razgonTemp == 79);
    };
    auto save = [&](String payload, auto event) {
        http.body = payload;
        settingsRequest(&http, event);
        assert(http.code == 200 && !cfg.mixerEnabled);
    };
    const String patch = R"({"mixerEnabled":false})";
    auto none = []() {};
    if (scenario == "frames") {
        std::cout << menuJson() << "\n";
        local();
        reload();
        std::cout << menuJson();
        return;
    }
    if (scenario == "browser" || scenario == "patch" || scenario == "duringEdit") {
        if (scenario == "duringEdit") save(patch, local);
        else {
            local();
            save(scenario == "patch" ? patch : String(arg), none);
        }
        std::cout << cfg.razgonTemp << "/" << cfg.mixerEnabled;
        reload();
        std::cout << "/" << cfg.razgonTemp << "/" << cfg.mixerEnabled;
        return;
    }
    if (scenario == "sameField") {
        save(R"({"mixerEnabled":false,"razgonTemp":81})", local);
        std::cout << cfg.razgonTemp;
        reload();
        std::cout << "/" << cfg.razgonTemp;
        return;
    }
    if (scenario == "busyStorage" || scenario == "failedStart") {
        if (scenario == "busyStorage") {
            blockedMutex = eepromMutex;
            http.body = patch;
            settingsRequest(&http, none);
            assert(http.code == 503 && cfg.mixerEnabled);
        } else EEPROM.failCommit = true;
        assert(engine.handleCommand(Cmd::START_DIST, 0) == EngineResponse::ERROR_BUSY);
        assert(!powered() && !engine.processRunning && !cfg.processRunning);
        blockedMutex = -1;
        EEPROM.failCommit = false;
        configManager.saveConfig();
        reload();
        std::cout << cfg.processRunning << "/" << powered();
        return;
    }
    if (scenario == "delayedStop" || scenario == "newStart") {
        start(false);
        blockedMutex = eepromMutex;
        cancel();
        assert(!cfg.processRunning && EEPROM.persisted[ADDR_PROCESS_RUNNING]);
        blockedMutex = -1;
        if (scenario == "newStart") start(true);
        configManager.flushStoppedProcess();
        reload();
        std::cout << cfg.processRunning << "/" << (cfg.activeProcess == PROCESS_RECT);
        return;
    }
    if (scenario == "finish") {
        start(false);
        save(patch, [&]() {
            engine.handleCommand(Cmd::STOP_PROCESS, 0);
            assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            tick(cfg.coolingDurationSec * 1000UL);
            engine.handleFinishingWork();
            assert(!engine.processRunning && !powered());
        });
    } else if (scenario == "busyRead" || scenario == "busyWrite") {
        http.body = patch;
        if (scenario == "busyRead") blockedMutex = configMutex;
        settingsRequest(&http, [&]() { blockedMutex = configMutex; });
        assert(http.code == 503 && cfg.mixerEnabled);
        assert(engine.handleCommand(Cmd::START_DIST, 0) == EngineResponse::ERROR_BUSY);
        blockedMutex = -1;
        std::cout << !cfg.processRunning << "/" << !engine.processRunning;
        return;
    }
    else if (scenario == "slowCommit") {
        EEPROM.commitDelayMs = 37;  // На плате запись не мгновенна.
        start(true);
    }
    else if (scenario == "calibration") {
        start(true);
        auto& menu = *engine.valveCalMenu;
        menu.wizard.valve = CalibValve::HEADS;
        assert(menu.beginAttempt());
        menu.wizard.pending[0]=789;
        menu.wizard.step=CalibStep::RESULT;
        assert(menu.finishReview(true));
        assert(cfg.valve_head_capacity == 789);
    }
    else if (scenario == "before") { start(false); save(patch, none); }
    else if (scenario == "after") { save(patch, none); start(false); }
    else if (scenario == "start") save(patch, [&]() { start(false); });
    else if (scenario == "cancel" || scenario == "restart" || scenario == "boot") {
        start(false);
        save(patch, cancel);
        if (scenario == "restart") { tick(100); start(true); }
        if (scenario == "boot") {
            reload();
            clearOnBoot();
            std::cout << cfg.processRunning;
            reload();
            std::cout << "/" << cfg.processRunning;
            return;
        }
    } else if (scenario == "profile") {
        local();
        start(false);
        profileRequest(&http, R"({"mixerEnabled":false,"processRunning":false,"activeProcess":0})");
        assert(http.code == 409 && cfg.mixerEnabled && cfg.razgonTemp == 79);
    } else throw std::invalid_argument(scenario);
    auto matches = [&]() {
        return cfg.processRunning == engine.processRunning &&
               cfg.activeProcess == engine.activeProcess &&
               cfg.processStartTime == (engine.processRunning ? engine.processStartTime : 0);
    };
    std::cout << engine.processRunning << "/" << cfg.processRunning << "/" << matches();
    reload();
    if (scenario == "profile") assert(cfg.mixerEnabled && cfg.razgonTemp == 79);
    std::cout << "/" << matches();
    if (scenario == "restart") {
        assert(engine.activeProcess == PROCESS_RECT);
        std::cout << "/" << (cfg.activeProcess == PROCESS_DIST ? "DIST" :
                            cfg.activeProcess == PROCESS_RECT ? "RECT" : "NONE");
    }
}

static void rangeProbe(const string& mode, const char* payload) {
    auto& cfg = configManager.getConfig();
    cfg = SystemConfig{};
    cfg.midterm = 920;
    cfg.midterm_abv = 560;
    EEPROM.write(ADDR_CONFIG_VERSION, 2);
    // Верхнюю границу тоже нужно отличить от пропущенного поля.
    if (mode == "settings" || mode == "profile") {
        cfg.mixerOffTime = 87;
        cfg.mixerOnTime = 82;
        // Пропуск поля отличаем от значения для пустой памяти.
        // Старые значения за пределами диапазона не трогаем при пропуске поля.
        cfg.boxMaxTemp = 71;
        cfg.tsaLimit = 56;
        cfg.emergencyTime = 7;
        cfg.nasebTime = 12;
        cfg.reklapTime = 23;
        // Отличаем пропуск поправки от подстановки начальных 100%.
        cfg.speedHeadCorr = 73;
        cfg.speedBodyCorr = 126;
    }
    configManager.saveConfig();
    configManager.writeInt(ADDR_ACTIVE_TEST, 123);
    if (mode == "jsonSettings" || mode == "jsonProfile") {
        const auto old = EEPROM.persisted;
        const auto buffer = EEPROM.bytes;
        const auto json = menuJson();
        const auto oldCorr = cfg.shporaCorr;
        logger.messages.clear();
        if (mode == "jsonSettings") {
            http.body = payload;
            settingsRequest(&http, [](){});
        } else profileRequest(&http, payload);
        if (http.code != 200) {
            assert(http.code == 400 && http.response.length());
            assert(logger.count(mode == "jsonProfile" ? "[Profile] Отказ" : "[Settings] Отказ") == 1);
            assert(!logger.count("private-demo") && http.response.indexOf("private-demo") == -1);
            assert(EEPROM.persisted == old && EEPROM.bytes == buffer && menuJson() == json && cfg.shporaCorr == oldCorr);
        }
        std::cout << http.code << "/" << cfg.power << "/" << cfg.fullPwr;
        return;
    } else if (mode == "settings") {
        http.body = payload;
        settingsRequest(&http, [](){});
    } else if (mode == "profile" || mode == "active") {
        if (mode == "active") {
            engine.handleCommand(Cmd::START_DIST, 0);
            engine.update();
            assert(engine.processRunning && engine.currentStage == Stage::WATER_TEST && !powered());
        }
        profileRequest(&http, payload);
    } else if (mode.rfind("capMenu",0) == 0) {
        const int index = std::stoi(mode.substr(7));
        const int start = std::stoi(payload);
        int* caps[] = {&cfg.valve_head_capacity, &cfg.valve_body_capacity, &cfg.valve0_body_capacity};
        *caps[index] = std::abs(start);
        configManager.saveConfig();
        RectSetupMenu rect(&lcd,&configManager);
        editItem(rect,10+index,start <= 0 ? -1 : 1,false);
    } else if (mode == "headsGoal") {
        const int n = std::stoi(payload);
        cfg.asVolume = 5000;
        cfg.headsTypeKSS = n >= 3;
        cfg.headsManualMl = n % 3 == 2 ? 321 : 0;
        if (n % 3) {
            cfg.headsShareStd = .12f;
            cfg.headsShareKssSpit = .04f;
            cfg.headsShareKssStd = .06f;
            cfg.headsShareKssAkatelo = .20f;
        }
        configManager.saveConfig();
    } else if (mode == "boxLimit" || mode == "tsaLimit") {
        const int start = std::stoi(payload);
        const int step = start < 0 ? -1 : 1;
        if (mode == "boxLimit") {
            cfg.boxMaxTemp = std::abs(start);
            configManager.saveConfig();
            AppState state = STATE_SETTINGS_MENU;
            SettingsMenu menu(&lcd, &configManager, &state);
            editItem(menu, 3, step, false);
        } else {
            cfg.tsaLimit = std::abs(start);
            configManager.saveConfig();
            RectSetupMenu rect(&lcd, &configManager);
            editItem(rect, 0, step, false);
        }
    } else if (mode == "blankLimits") {
        assert(cfg.boxMaxTemp == 60 && cfg.tsaLimit == 40);
        for (int address : {ADDR_BOX_MAX_TEMP, ADDR_TSA_LIMIT})
            for (int i = 0; i < 4; ++i) EEPROM.write(address + i, 0xFF);
        assert(EEPROM.commit());
        cfg.boxMaxTemp = cfg.tsaLimit = 7;
        configManager.loadConfig();
    } else if (mode == "wifi") {
        const int start = std::stoi(payload);
        cfg.chekwifi = std::abs(start);
        configManager.saveConfig();
        AppState state = STATE_SETTINGS_MENU;
        SettingsMenu menu(&lcd, &configManager, &state);
        editItem(menu, 9, start < 0 ? -1 : 1, false);
        assert(configManager.wifiCheckMinutes() == cfg.chekwifi);
    } else if (mode == "wifiBlank") {
        for (int i = 0; i < 4; ++i) EEPROM.write(ADDR_CHEKWIFI + i, 0xFF);
        assert(EEPROM.commit());
        cfg.chekwifi = 1;
        configManager.loadConfig();
        assert(configManager.wifiCheckMinutes() == 5);
    } else if (mode == "wifiMenu" || mode == "wifiWeb" || mode == "wifiFailure") {
        // Отсчёт идёт от одной и той же последней проверки, без перезапуска.
        auto interval = [&](int minutes) {
            assert(configManager.wifiCheckMinutes() == minutes);
            assert(!wifiDue(false, 1000 + minutes * 60000UL, 1000));
            assert(wifiDue(false, 1001 + minutes * 60000UL, 1000));
            assert(wifiDue(false, 1000, 0));
            assert(!wifiDue(true, 11000, 1000) && wifiDue(true, 11001, 1000));
        };
        interval(5);
        for (int minutes : {1, 5}) {
            if (mode == "wifiMenu") {
                AppState state = STATE_SETTINGS_MENU;
                SettingsMenu menu(&lcd, &configManager, &state);
                for (int i = 0; i < 9; ++i) menu.handleDownButton();
                menu.handleSetButton();
                for (int i = 0; i < 4; ++i) {
                    if (minutes == 1) menu.handleDownButton();
                    else menu.handleUpButton();
                }
                menu.handleSetButton();
                interval(6 - minutes);
                menu.handleBackButton();
            } else {
                http.body = minutes == 1 ? R"({"chekwifi":1})" : R"({"chekwifi":5})";
                if (mode == "wifiFailure" && minutes == 1) {
                    EEPROM.failCommit = true;
                    settingsRequest(&http, [](){});
                    EEPROM.failCommit = false;
                    assert(http.code == 503);
                    interval(5);
                    profileRequest(&http, R"({"chekwifi":3})");
                    assert(configManager.readInt(ADDR_CHEKWIFI, -1) == 5);
                    interval(5);
                    configManager.loadConfig();
                    assert(cfg.chekwifi == 5);
                    break;
                }
                settingsRequest(&http, [](){});
                assert(http.code == 200);
            }
            interval(minutes);
            assert(wifiDue(false, 91000, 1000) == (minutes == 1));
            profileRequest(&http, R"({"chekwifi":3,"power":4200})");
            assert(http.code == 200 && cfg.power == 4200 && cfg.chekwifi == minutes);
            assert(configManager.readInt(ADDR_CHEKWIFI, -1) == minutes);
            interval(minutes);
        }
    } else if (mode == "blankMinutes") {
        assert(cfg.emergencyTime == 3 && cfg.nasebTime == 10 && cfg.reklapTime == 10);
        for (int address : {ADDR_EMERGENCY_TIME, ADDR_NASEB_TIME, ADDR_REKLAP_TIME})
            for (int i = 0; i < 4; ++i) EEPROM.write(address + i, 0xFF);
        assert(EEPROM.commit());
        cfg.emergencyTime = cfg.nasebTime = cfg.reklapTime = 7;
        configManager.loadConfig();
    } else if (mode == "vreac" || mode == "naseb" || mode == "vklap") {
        const int index = mode == "vreac" ? 0 : mode == "naseb" ? 1 : 2;
        const int start = std::stoi(payload);
        int* timers[] = {&cfg.emergencyTime, &cfg.nasebTime, &cfg.reklapTime};
        *timers[index] = std::abs(start);
        configManager.saveConfig();
        AppState state = STATE_SETTINGS_MENU;
        SettingsMenu menu(&lcd, &configManager, &state);
        editItem(menu, index, start < 0 ? -1 : 1, false);
        if (index != 0) assert(cfg.emergencyTime == 3);
        if (index != 1) assert(cfg.nasebTime == 10);
        if (index != 2) assert(cfg.reklapTime == 10);
    } else if (mode == "bounds") {
        // Все пары из базовых диапазонов и четыре действия с допустимой парой.
        int pairs = 0, clicks = 0;
        for (int h = 18; h <= 500; ++h) for (int d = 6; d <= 18; ++d) {
            const float hf = h / 100.f, df = d / 100.f;
            const bool valid = h - d >= 6;
            assert((SettingRanges::boundHister(hf, df) == hf) == valid);
            assert((SettingRanges::boundDelta(df, hf) == df) == valid);
            ++pairs;
            if (!valid) continue;
            for (int step : {-6, 6}) {
                assert(SettingRanges::boundHister(hf + step / 100.f, df) ==
                       std::clamp(h + step, std::max(18, d + 6), 500) / 100.f);
                assert(SettingRanges::boundDelta(df + step / 100.f, hf) ==
                       std::clamp(d + step, 6, std::min(18, h - 6)) / 100.f);
                clicks += 2;
            }
        }
        assert(pairs == 6279 && clicks == 25032);
    } else if (mode == "rectPair" || mode == "webPair" || mode == "profilePair") {
        int cycle, h, d, first, second;
        assert(sscanf(payload, "[%d,%d,%d,%d,%d,", &cycle, &h, &d, &first, &second) == 5);
        cfg.cycleLim = cycle;
        cfg.bodyValveNC = true;
        cfg.histeresis = h / 100.f;
        cfg.delta = d / 100.f;
        configManager.saveConfig();
        if (mode == "rectPair") {
            // Отдельно подтверждаем каждую настройку и перечитываем сохранённую пару.
            for (int clicks : {first, second}) {
                if (!clicks) continue;
                RectSetupMenu rectMenu(&lcd, &configManager);
                editItem(rectMenu, std::abs(clicks) >= 10 ? 3 : 4,
                         std::abs(clicks) >= 10 ? clicks / 10 : clicks, false);
                configManager.loadConfig();
            }
        } else {
            const string text(payload);
            const String body = text.substr(text.find('{'), text.rfind('}') - text.find('{') + 1).c_str();
            if (mode == "profilePair") profileRequest(&http, body);
            else {
                http.body = body;
                settingsRequest(&http, [](){});
            }
            assert(http.code == 200);
        }
        assert(cfg.cycleLim == cycle && cfg.bodyValveNC);
    } else if (mode == "midProfile") {
        // Пара из профиля сохраняется без потери точности после смены настроек.
        SettingsUpdate(payload, true).applyMidterm(cfg, configManager);
        const String encoded = midProfileJson(cfg);
        cfg.midterm = 920;
        cfg.midterm_abv = 560;
        profileRequest(&http, encoded);
        assert(http.code == 200);
    } else if (mode == "midLcd") {
        DistSetupMenu dist(&lcd, &configManager);
        int start = std::stoi(payload);
        cfg.midterm = std::abs(start);
        cfg.midterm_abv = start == 970 ? 350 : (int)round(configManager.getOutputABVForTemp(cfg.midterm * 0.1f, 760) * 10);
        configManager.saveConfig();
        editItem(dist, 2, start < 0 ? -1 : 1, false);
    } else if (mode == "blankCorr") {
        assert(cfg.speedHeadCorr == 100 && cfg.speedBodyCorr == 100);
        for (int address : {ADDR_SPEED_HEAD_CORR, ADDR_SPEED_BODY_CORR})
            for (int i = 0; i < 4; ++i) EEPROM.write(address + i, 0xFF);
        assert(EEPROM.commit());
        cfg.speedHeadCorr = 73;
        cfg.speedBodyCorr = 126;
        configManager.loadConfig();
    } else if (mode == "headCorr" || mode == "bodyCorr") {
        // Направление кнопки задаёт знак, две поправки редактируются отдельно.
        const int start = std::stoi(payload);
        const bool head = mode == "headCorr";
        cfg.speedHeadCorr = head ? std::abs(start) : 73;
        cfg.speedBodyCorr = head ? 126 : std::abs(start);
        configManager.saveConfig();
        AppState state = STATE_SETTINGS_MENU;
        SettingsMenu general(&lcd, &configManager, &state);
        editItem(general, head ? 7 : 8, start < 0 ? -1 : 1, false);
    } else if (mode == "blankCycleOpen") {
        assert(cfg.cycleLim == 3 && cfg.minOpenTime == 100);
        for (int address : {ADDR_CYCLE_LIM, ADDR_MIN_OPEN_TIME})
            for (int i = 0; i < 4; ++i) EEPROM.write(address + i, 0xFF);
        assert(EEPROM.commit());
        cfg.cycleLim = 2;
        cfg.minOpenTime = 500;
        configManager.loadConfig();
    } else if (mode == "cycles" || mode == "opening") {
        // Знак задаёт направление кнопки в соответствующем меню.
        const int start = std::stoi(payload);
        const int step = start < 0 ? -1 : 1;
        if (mode == "cycles") cfg.cycleLim = std::abs(start);
        else cfg.minOpenTime = std::abs(start);
        configManager.saveConfig();
        if (mode == "cycles") {
            RectSetupMenu rect(&lcd, &configManager);
            editItem(rect, 2, step, false);
        } else {
            AppState state = STATE_SETTINGS_MENU;
            SettingsMenu general(&lcd, &configManager, &state);
            editItem(general, 6, step, false);
        }
    } else if (mode == "blankTemps") {
        // А18. Отдельно проверяем структуру и пустые ячейки памяти.
        assert(cfg.razgonTemp == 78 && cfg.bakStopTemp == 99);
        for (int address : {ADDR_RAZGON_TEMP, ADDR_BAK_STOP_TEMP})
            for (int i = 0; i < 4; ++i) EEPROM.write(address + i, 0xFF);
        assert(EEPROM.commit());
        configManager.loadConfig();
    } else if (mode == "distHeat" || mode == "rectHeat" || mode == "distStop") {
        // Исходный порог задаём модулем числа, направление кнопки — знаком.
        const int start = std::stoi(payload);
        const int step = start < 0 ? -1 : 1;
        if (mode == "distStop") cfg.bakStopTemp = std::abs(start);
        else cfg.razgonTemp = std::abs(start);
        configManager.saveConfig();
        if (mode == "rectHeat") {
            RectSetupMenu rect(&lcd, &configManager);
            editItem(rect, 1, step, false);
        } else {
            DistSetupMenu dist(&lcd, &configManager);
            editItem(dist, mode == "distStop" ? 1 : 0, step, false);
        }
    } else if (mode == "blankPause" || mode == "blankOn") {
        assert(cfg.mixerOffTime == 300 && cfg.mixerOnTime == 30);
        const int address = mode == "blankOn" ? ADDR_MIXER_ON_TIME : ADDR_MIXER_OFF_TIME;
        for (int i = 0; i < 4; ++i) EEPROM.write(address + i, 0xFF);
        assert(EEPROM.commit());
        cfg.mixerOffTime = cfg.mixerOnTime = 87;
        configManager.loadConfig();
    } else if (mode == "pause" || mode == "work") {
        DistSetupMenu dist(&lcd, &configManager);
        const bool on = mode == "work";
        int& seconds = on ? cfg.mixerOnTime : cfg.mixerOffTime;
        seconds = std::stoi(payload);
        configManager.saveConfig();
        editItem(dist, on ? 7 : 8, seconds >= 10 ? 1 : -1, false);
    } else if (mode == "mixer") {
        DistSetupMenu dist(&lcd, &configManager);
        assert(cfg.mixerOffTime == 300);
        editItem(dist, 8, -1, false);
    } else if (mode == "general" || mode == "stage" || mode == "generalAS" || mode == "stageAS") {
        // Знак задаёт кнопку, модуль числа — исходное значение.
        const int start = std::stoi(payload);
        const bool volume = mode == "generalAS" || mode == "stageAS";
        if (volume) cfg.asVolume = std::abs(start);
        else cfg.power = std::abs(start);
        configManager.saveConfig();
        AppState state = STATE_SETTINGS_MENU;
        SettingsMenu general(&lcd, &configManager, &state);
        const int steps = start < 0 ? -1 : 1;
        if (mode == "general" || mode == "generalAS") editItem(general, volume ? 5 : 4, steps, false);
        else editItem(*engine.setPwAsMenu, volume ? 1 : 0, steps, false);
    } else throw std::invalid_argument(mode);
    // Старые профили загружаются без изменения интервалов и зарезервированной ячейки.
    const bool legacy = string(payload).find("active_test") != string::npos;
    auto report = [&]() {
        if (legacy) {
            assert(cfg.headOpenSec == 1 && cfg.headCloseSec == 10);
            assert(cfg.bodyOpenSec == 2 && cfg.bodyCloseSec == 10);
            assert(configManager.readInt(ADDR_ACTIVE_TEST, -1) == 123);
            const string json = menuJson();
            for (auto key : {"headOpenMs","headCloseMs","bodyOpenMs","bodyCloseMs","active_test"})
                assert(json.find(key) == string::npos);
        }
        std::cout << "[" << http.code << "," << menuJson() << ",[" << cfg.shporaCorr << "," << cfg.shporaStabMs
                  << "," << cfg.speedGolovyBase << "," << cfg.speedTeloBase << "," << cfg.distHeadsSpeed << "," << cfg.minBodySpeed
                  << "," << cfg.headsShareStd << "," << cfg.headsShareKssSpit << "," << cfg.headsShareKssStd << "," << cfg.headsShareKssAkatelo << "," << cfg.pressureCoeff << "," << cfg.headsTargetMl()
                  << "," << cfg.coolingDurationSec << "," << cfg.bakstopDelaySec << "," << cfg.calibDrySec << "," << cfg.calibCapacitySec << "," << cfg.calibFlushSec << "," << cfg.teloRefDelayMin  << "]" << "]\n";
    };
    report();
    EEPROM.bytes = EEPROM.persisted;
    cfg = SystemConfig{};
    configManager.loadConfig();
    // Проверяем независимость поправок после чтения при мощности 2 кВт.
    if (mode == "headCorr" || mode == "bodyCorr") {
        if (mode == "headCorr") assert(cfg.speedBodyCorr == 126);
        else assert(cfg.speedHeadCorr == 73);
        cfg.power = 2000;
        engine.currentGolovyStage = ProcessEngine::GolovyStage::ST_MAIN;
        engine.countHeads();
        engine.updateHeadsPulse(cfg,true);
        assert(std::abs(engine.currentStatus.headsSpeed - cfg.speedHeadCorr) < 0.01f);
        engine.currentGolovyStage = ProcessEngine::GolovyStage::KSS_AKATELO;
        engine.countHeads();
        engine.updateHeadsPulse(cfg,true);
        assert(std::abs(engine.currentStatus.headsSpeed - 10 * cfg.speedBodyCorr) < 0.01f);
    }
    // При доле открытия 1/4 пауза втрое длиннее прочитанного минимума.
    if (mode == "opening") {
        int open = 0, closed = 0;
        engine.calcValveTiming(1500, 100, open, closed);
        assert(open == cfg.minOpenTime && closed == 3 * open);
    }
    // А17. После 5 → 1 проверяем и выход модели по записанным секундам.
    if (mode == "work" && std::stoi(payload) == 5) {
        assert(cfg.mixerOnTime == 1 && cfg.mixerOffTime == 300);
        outputs.startMixerCycling(cfg.mixerOnTime, cfg.mixerOffTime);
        const auto start = clockms;
        auto checkMixer = [&](unsigned elapsed, bool expected) {
            clockms = start + elapsed;
            outputs.update();
            assert(outputs.isMixerOn() == expected && !powered());
        };
        checkMixer(0, true);
        checkMixer(999, true);
        checkMixer(1000, false);
        checkMixer(300999, false);
        checkMixer(301000, true);
        outputs.stopMixer();
    }
    report();
}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const string test = argv[1];
    if (test.rfind("bme", 0) == 0) {
        // Каждый сценарий получает новый файл в отдельной временной папке запуска.
        std::ofstream("system.log", std::ios::binary | std::ios::trunc);
        logger.record = true;
    }
    // А18. Проверяем чтение новой платы до ввода и подтверждения оператором.
    if(test=="blank18"){
        EEPROM.bytes.fill(255);
        EEPROM.persisted=EEPROM.bytes;
        auto checkDefaults=[](){
            const auto& c=configManager.getConfig();
            assert(!configManager.startupReview().failed);
            assert(c.razgonTemp==30 && !c.bodyValveNC && c.bakStopTemp==40 && c.valveuse);
            assert(c.midterm==920 && c.midterm_abv==560 && c.calibFlushSec==15);
        };
        configManager.begin();
        checkDefaults();
        configManager.loadConfig();
        checkDefaults();
        configManager.saveConfig();
        EEPROM.bytes=EEPROM.persisted;
        configManager.getConfig()=SystemConfig{};
        configManager.begin();
        checkDefaults();
        std::cout << 1;
        return 0;
    }
    if(test.rfind("slot18.",0)==0){
        std::ofstream("system.log", std::ios::binary | std::ios::trunc);
        logger.record=true;
    }
    const bool rect = string(argv[2]) == "RECT";
    auto& cfg = configManager.getConfig();
    cfg = SystemConfig{};
    cfg.heaterType = 0;
    cfg.bodyValveNC = true;
    cfg.power = 1000;
    cfg.speedTeloBase = 700;
    cfg.cycleLim = 3;
    cfg.coolingDurationSec = 300;
    cfg.emergencyTime = 3;
    cfg.tsaLimit = 92;
    cfg.boxMaxTemp = 60;
    memset(cfg.tsaAddress, 1, 8);
    memset(cfg.aquaAddress, 2, 8);
    memset(cfg.tsarAddress, 3, 8);
    memset(cfg.tankAddress, 4, 8);
    auto sm = SensorManager::getInstance();
    sm->begin();
    if (test.rfind("slot18.",0)==0) {
        int mode = test.back()-'0';
        uint8_t* addr[] = {cfg.tsaAddress,cfg.aquaAddress,cfg.tsarAddress,cfg.tankAddress};
        for(int i=0;i<4;i++) memset(addr[i],mode==0?0:mode==1?255:i+1,8);
        if(mode==2) memset(addr[2],255,8);
        if(mode==3) memset(addr[2],99,8);
        if(mode==4) addr[2][4]=255;
        sm->begin();
        sm->lastConversionStart=clockms;
        sm->updateSensorData();
        for(int i=0;i<4;i++){
            auto idx=static_cast<SensorIndex>(i);
            bool defined=mode>=2 && !(mode==2 && i==2);
            assert(sm->isCalibrated(idx)==defined);
            assert(sm->isReady(idx)==(defined && !(mode==3 && i==2)));
            SensorData::TempSensor reading{};
            sm->copyReading(idx,reading);
            assert(reading.status==(!defined?SensorStatus::NOT_FOUND:mode==3 && i==2?SensorStatus::OFF:SensorStatus::OK));
        }
    }
    if (test == "bme77") bmeAddress = 0x77;
    if (test == "bmeAbsent" || test == "bmeLate" || test == "returnAbsent") bmeAddress = -1;
    if (test == "bmeZero") pressurePa = 0;
    if (test == "bmeEarly") clockms = 0;
    sensors.begin(sm, &Wire);
    if (test == "bmeEarly") {
        clockms += 100;
        sensors.update();
        std::cout << (sensors.currentData.isBmeValid() && !bmeReads);
        return 0;
    }
    outputs.begin(cfg.bodyValveNC);
    engine.begin(&lcd, &sensors, &outputs, &configManager);
    if(test.rfind("card30.",0)==0){
        namespace fs=profileSD;
        fs::Endpoint api;
        auto& files=fs::files;
        string mode=test.substr(7);
        std::ofstream("system.log",std::ios::trunc);
        logger.record=true;
        http.body=R"({"name":"Яблоко 1"})";
        api.handleSaveProfile();
        assert(http.code==200 && http.response=="p000001.json");
        const auto old=files;
        const string first="/profiles/p000001.json";
        cfg.power=2300;
        if(mode=="limits"){
            const string limit(30,'a');
            http.body=String("{\"name\":\""+limit+"b\"}");
            api.handleSaveProfile();
            assert(http.code==400 && files==old);
            http.body=String("{\"name\":\""+limit+"\"}");
            api.handleSaveProfile();
            assert(http.code==200 && files.at(first)==old.at(first));
        } else if(mode=="occupied"){
            files["/profiles/p000002.json"]="occupied";
            api.handleSaveProfile();
            assert(http.code==200 && http.response=="p000003.json" && files.at("/profiles/p000002.json")=="occupied");
        } else if(mode=="pages"){
            for(int i=1;i<=50;i++){
                http.body=i==1?R"({"name":"Яблоко_1"})":R"({"name":"Яблоко 1"})";
                api.handleSaveProfile(); assert(http.code==200);
            }
            assert(files.at(first)==old.at(first));
            http.body="0";api.handleListProfiles();
            assert(http.code==200 && http.response.find("p000050.json")!=string::npos && http.response.find("p000051.json")==string::npos);
            http.body="1";api.handleListProfiles();
            assert(http.response.find("p000051.json")!=string::npos);
        } else if(mode=="load" || mode=="shortRead" || mode=="bad" || mode=="path" || mode=="active"){
            fs::shortRead=mode=="shortRead";
            if(mode=="bad") files[first]="{";
            if(mode=="active") cfg.processRunning=true;
            http.body=mode=="path"?R"({"file":"../p000001.json"})":R"({"file":"p000001.json"})";
            api.handleLoadProfile();
            assert((http.code==200)==(mode=="load"));
            assert(cfg.power==(mode=="load"?1000:2300));
            if(mode=="load"){
                std::ifstream log("system.log",std::ios::binary);
                string text((std::istreambuf_iterator<char>(log)),{});
                assert(text.find("[Profile] Saved:")!=string::npos && text.find("[Profile] Loaded:")!=string::npos);
            }
        } else {
            fs::busy=mode=="busy";fs::shortWrite=mode=="shortWrite";fs::failRename=mode=="rename";
            http.body=mode=="cancel"?R"({"name":"Яблоко 1","file":"p000001.json"})":R"({"name":"Яблоко 1","file":"p000001.json","replace":true})";
            api.handleSaveProfile();
            assert((http.code==200)==(mode=="update"));
            assert((files==old)==(mode!="update"));
        }
        assert(!fs::held);
        std::cout << 1; return 0;
    }
    if (test.rfind("first18.",0)==0) {
        const auto mode=test.substr(8);
        const auto process=rect?PROCESS_RECT:PROCESS_DIST;
        const auto command=rect?Cmd::START_RECT:Cmd::START_DIST;
        EEPROM.bytes.fill(255);
        if(mode=="partial") EEPROM.write(511,0);
        if(mode=="existing"){
            EEPROM.write(ADDR_CONFIG_VERSION,3);
            configManager.writeInt(ADDR_BAK_STOP_TEMP,87);
        }
        EEPROM.persisted=EEPROM.bytes;
        EEPROM.failCommit=mode=="migration";
        configManager.begin();
        if(mode=="partial" || mode=="existing"){
            assert(!configManager.needsInitialReview() && EEPROM.read(ADDR_INITIAL_REVIEW)==255);
            if(mode=="existing") assert(cfg.bakStopTemp==87);
            else assert(EEPROM.read(511)==0);
        } else {
            assert(configManager.needsInitialReview());
            assert(!configManager.startProcess(process));
            assert(engine.handleCommand(command,0)==EngineResponse::ERROR_INVALID_STATE);
            assert(engine.getStatus().sensorErrorMsg=="CHECK LOCAL WEB" && !powered());
            EEPROM.failCommit=false;
            if(mode=="migration"){
                assert(configManager.startupReview().failed);
                configManager.saveConfig();
            }
            if(mode!="invalid" && mode!="migration"){
                assert(configManager.saveChanges(SettingsUpdate(R"({"bakStopTemp":85,"confirm":true})",mode=="profile")));
                assert(configManager.needsInitialReview());
            }
            http.body=R"({"confirm":true,"razgonTemp":30,"bodyValveNC":false,"bakStopTemp":85,"valveuse":true})";
            if(mode=="missing") http.body=R"({"confirm":true,"bakStopTemp":85})";
            if(mode=="cancel") http.body=R"({"confirm":false,"razgonTemp":30,"bodyValveNC":false,"bakStopTemp":85,"valveuse":true})";
            if(mode=="invalid") http.body=R"({"confirm":true,"razgonTemp":30,"bodyValveNC":false,"bakStopTemp":40,"valveuse":true})";
            if(mode=="stale") cfg.bodyValveNC=true;
            const auto prior=EEPROM.persisted;
            EEPROM.failCommit=mode=="failed";
            EEPROM.badReadback=mode=="readback";
            if(mode!="profile") initialRequest(&http);
            EEPROM.failCommit=EEPROM.badReadback=false;
            const bool success=mode=="confirm";
            if(success){
                assert(http.code==200 && !configManager.needsInitialReview() && !cfg.processRunning && !powered());
                initialRequest(&http);
                assert(http.code==409);
            } else {
                if(mode!="profile") assert(http.code==400 || http.code==409);
                assert(configManager.needsInitialReview() && prior==EEPROM.persisted);
            }
            EEPROM.bytes=EEPROM.persisted;
            cfg=SystemConfig{};
            configManager.begin();
            assert(configManager.needsInitialReview()!=success);
            if(success) assert(cfg.bakStopTemp==85 && cfg.razgonTemp==30 && !cfg.bodyValveNC && cfg.valveuse);
            assert(configManager.startProcess(process)==success);
        }
        std::cout << 1;
        return 0;
    }
    if (test.rfind("slot18.",0)==0) {
        int mode=test.back()-'0';
        if(mode==5 || mode==6){
            temp[2]=mode==5?150:-127;
            sm->updateSensorData();
            if(mode==6){temp[2]=22; sm->updateSensorData();}
        }
        if(mode==7) sm->sensorData[2].lastValidRead=clockms-DS_MAX_AGE_MS;
        auto result=engine.handleCommand(string(argv[2])=="RECT"?Cmd::START_RECT:Cmd::START_DIST,0);
        assert((result==EngineResponse::SHOW_WATER_TEST)==(test.back()=='4'));
        struct Screen {
            string rows[4];
            int y=0;
            void setCursor(int x,int row){assert(x==0 && row<4); y=row;}
            void print(const char* line){rows[y]=line; assert(rows[y].size()==20);}
        } display;
        engine.getStatus().showStartError(display);
        for(unsigned i=0;i<engine.SENSOR_EVENTS;i++) engine.flushSensorEvent();
        std::ifstream file("system.log",std::ios::binary);
        string log((std::istreambuf_iterator<char>(file)),{});
        const char* names[]={"TSA","TANK","TSAR","AQUA"};
        const char* reasons[]={"NO ADDRESS","NO ADDRESS","NO ADDRESS","NO LINK","","INVALID","RECOVERING","STALE"};
        const int count=mode<2?4:mode==4?0:1;
        for(int i=0;i<count;i++){
            string label=string(count==1?"TSAR":names[i])+" "+reasons[mode];
            assert(display.rows[i].find(label)==0);
            string event="START BLOCKED: "+label;
            assert(log.find(event)!=string::npos && log.find(event)==log.rfind(event));
        }
        if(mode==6){
            for(int n=2;n<=3;n++){
                clockms+=1000;
                sm->lastConversionStart=clockms;
                sm->updateSensorData();
                assert(sm->isReady(SENSOR_TSAR)==(n==3));
            }
            assert(!memcmp(sm->sensorData[2].address,cfg.tsarAddress,8));
            assert(engine.handleCommand(rect?Cmd::START_RECT:Cmd::START_DIST,0)==EngineResponse::SHOW_WATER_TEST);
            assert(!engine.getStatus().sensorErrorMsg.length());
        }
        assert(!powered());
        std::cout << 1;
        return 0;
    }
    if (test.rfind("lcd.", 0) == 0) {
        menuProbe(test.substr(4), argv[2]);
        return 0;
    }
    if (test.rfind("mig.", 0) == 0) {
        migrationProbe(test.substr(4));
        return 0;
    }
    if (test.rfind("mem.", 0) == 0) {
        storageProbe(test.substr(4));
        return 0;
    }
    tick(5000);
    auto& data = sensors.currentData;
    auto& state = engine.currentStatus;
    auto cmd = [](Cmd c) { return engine.handleCommand(c, 0); };
    auto& out = std::cout;
    assert(data.isTsaValid() && data.isTankValid() && data.isTsarValid());

    if(test.rfind("sdweb.",0)==0){sdWebTest::check(std::stoi(test.substr(6)));out<<1;return 0;}
    if(test.rfind("log31.",0)==0){
        int n=std::stoi(test.substr(6));
        LogCard card;
        auto& root=LogCard::prefix;
        root="case"+std::to_string(n)+"-";
        string current=root+"system.log",bom="\xEF\xBB\xBF";
        auto write=[](string name,string text){std::ofstream(name,std::ios::binary)<<text;};
        auto read=[](string name){std::ifstream f(name,std::ios::binary);return string(std::istreambuf_iterator<char>(f),{});};
        auto path=[&](int i){return root+"system"+std::to_string(i)+".log";};
        if(n>=20) {
            auto& stream=cloud31::logger;
            stream.sdAvailable=true;
            cloud31::LogDelivery sender;
            auto ack=[](String pos){return String("{\"success\":true,\"log31\":\""+pos+"\"}");};
            assert(sender.block()=="{\"hello\":1}");
            sender.accept("{\"success\":true}");
            assert(sender.block()=="{\"hello\":1}");
            sender.accept(ack("0:0"));
            if(n==20){
                write(current,"A\n");
                auto first=sender.block();
                assert(first.indexOf("\"to\":\"6:2\"")>=0);
                write(current,"A\nB\n");
                sender.accept(ack("6:4"));assert(sender.block()==first);
                sender.accept(ack("6:2"));
                assert(sender.block().indexOf("\"from\":\"6:2\"")>=0);
                cloud31::LogDelivery reboot;
                reboot.accept(ack("6:2"));
                assert(reboot.block()==sender.block());
                reboot.accept(ack("6:4"));assert(!reboot.block().length());
            } else if(n==21){
                write(current,"C\n");write(path(1),"B\n");write(path(2),"A\n");
                for(int i=4;i<=6;++i) {
                    assert(sender.block().indexOf(String("\"to\":\"")+String(i)+":2\"")>=0);
                    assert(cloud31::base64::last==String(char('A'+i-4))+"\n");
                    sender.accept(ack(String(i)+":2"));
                }
                assert(sender.block()=="");
            } else if(n==22 || n==23){
                write(current,string(102401,'X'));
                LogCard::fault=n==23?7:0;
                stream.log("новый");
                if(n==23){
                    assert(read(current).empty() && !read(root+"system.next").empty());
                    LogCard::fault=0;LogCard reboot;reboot.log("после сбоя");
                }
                auto fresh=read(current);
                assert(fresh.find(bom+"[BW31:7]")==0);
                write(current,fresh+string(102401-fresh.size(),'X'));
                cloud31::LogDelivery after;
                after.accept(ack("6:102401"));
                assert(after.block().indexOf("\"to\":\"7:2048\"")>=0);
            } else if(n==24){
                write(current,"A\n");
                LogCard::fault=1;
                assert(sender.block().empty());
                LogCard::fault=11;
                assert(sender.block()=="{\"unavailable\":1}");
                LogCard::fault=0;
                assert(sender.block().indexOf("\"to\":\"6:2\"")>=0);
            } else {
                string body=bom+string(2044,'x')+"Я\n";
                write(current,body);
                assert(sender.block().indexOf("\"to\":\"6:2048\"")>=0);
                auto first=cloud31::base64::last;
                sender.accept(ack("6:2048"));
                assert(sender.block().indexOf("\"to\":\"6:2050\"")>=0);
                assert(first+cloud31::base64::last==body);
            }
            out<<1;return 0;
        }
        if(n<12){
            LogCard::fault=n;
            if(n>=5&&n<=10){
                write(current,string(102401,'X'));
                for(int i=1;i<=5;i++)write(path(i),std::to_string(i));
            }
            card.log("первое");
            assert(!LogCard::held && card.missedLines==(n?1:0));
            assert(card.currentFileSize==read(current).size());
            if(n!=4){
                LogCard::fault=0;card.log("второе");
                auto text=read(current);
                assert(!card.missedLines && card.currentFileSize==text.size());
                assert(text.find(bom)==0 && text.find(bom,1)==string::npos);
                assert(text.find("второе\r\n")!=string::npos);
                assert((text.find("Пропущено записей: 1")!=string::npos)==bool(n));
                if(n>=5 && n<=10){
                    assert(read(path(1))==string(102401,'X'));
                    for(int i=2;i<=5;i++)assert(read(path(i))==std::to_string(i-1));
                }
            }
        } else {
            string body(n==12?2048:n==13?2049:3000,'A');
            if(n==16)body=string(2047,'x')+"Я\n";
            if(n==17)body="первая\n"+string(2048,'x')+"\n";
            if(n==18)body=string(2046,'x')+"🌡\n";
            if(n==19)body="Я";
            string all=(n==14||n==19?"":bom)+body;
            write(current,all);
            unsigned long pos=0;card.sdAvailable=true;
            String a=card.readNewLog(pos);
            if(n==16)assert(a.length()==2047);
            if(n==17)assert(a=="первая\n");
            if(n==18)assert(a.length()==2046);
            assert(pos==a.length()+all.length()-body.size());
            string joined=a;
            for(int i=0;i<4;i++)joined+=card.readNewLog(pos);
            assert(joined==body && pos==all.size());
        }
        out<<1;return 0;
    }
    if(test.rfind("report29.",0)==0){report29::check(std::stoi(test.substr(9)));out<<1;return 0;}
    if(test.rfind("archive29.",0)==0){model29::check(std::stoi(test.substr(10)));out<<1;return 0;}
    if (test.rfind("screen27.",0)==0) {
        namespace ui=screen27;
        int n=std::stoi(test.substr(9));
        if (n<13 || n>=15) assert(cmd(n==15||n==16?Cmd::START_DIST:Cmd::START_RECT)==EngineResponse::SHOW_WATER_TEST);
        MainMenu home(&lcd,&configManager,&ui::currentState);
        RectMenu rectScreen(&lcd,&configManager,&ui::currentState,&home);
        SettingsMenu settings(&lcd,&configManager,&ui::currentState);
        ui::mainMenu=&home;ui::rectMenu=&rectScreen;ui::settingsMenu=&settings;
        if(n<13) {
            ui::currentState=STATE_RECT_MENU;
            rectScreen.setState(RECT_PROCESS_SCREEN);
            engine.changeStage(n<7?Stage::VALVE_CAL:n==7?Stage::SET_PW_AS:n==8?Stage::TELO:Stage::GOLOVY_OK);
            if(n<7) {
                auto& menu=*engine.valveCalMenu;
                menu.currentState=CalibState(n);
                menu.display();
            }
            engine.updateDisplayData();
            int before=lcd.clears;
            rectScreen.update();
            assert(lcd.clears==before+(n>=8));
            if(n>=8) {
                if(n==10) rectScreen.handleBackButton(); else ui::handleBackButton();
                assert(rectScreen.getState()==RECT_MAIN_MENU && engine.processRunning);
                assert(engine.currentStage==(n==8?Stage::TELO:Stage::GOLOVY_OK));
                if(n==11) {
                    ui::handleSetButton();
                    assert(lcd.screen[0].find("GOLOVY OK?")!=string::npos && engine.currentStage==Stage::GOLOVY_OK);
                } else {
                    rectScreen.handleDownButton();rectScreen.handleDownButton();ui::handleSetButton();
                    assert(engine.currentStage==Stage::FINISHING_WORK);
                }
            }
        } else {
            home.handleDownButton();home.handleDownButton();ui::handleSetButton();
            assert(ui::currentState==STATE_SETTINGS_MENU && lcd.screen[0].find(">VREAC:")==0);
            assert(lcd.screen[0].find("[")==string::npos);
            if(n%2) {ui::handleSetButton();assert(lcd.screen[0].find("[")!=string::npos);ui::handleBackButton();}
            else {settings.handleDownButton();assert(lcd.screen[1].find(">NASEB")==0);}
            ui::handleBackButton();assert(ui::currentState==STATE_MAIN_MENU);
        }
        out<<1;return 0;
    }
    // Настройки и профиль при работе, на паузе, после СТОП и после завершения.
    if (test.rfind("live.",0) == 0) {
        const int n = std::stoi(test.substr(5));
        const Stage stages[] = {Stage::IDLE,Stage::WATER_TEST,Stage::RAZGON,Stage::OTBOR,
            Stage::WATER_TEST,Stage::GOLOVY,Stage::TELO,Stage::NASEBYA,Stage::TELO,
            Stage::FINISHING_WORK,Stage::FINISHING_WORK};
        const bool rectMode = n>=4 && n!=9;
        cfg.power = 3500;
        cfg.heaterType = 0;
        cfg.useHeadValve = cfg.calibration = true;
        cfg.valveuse = cfg.headsTypeKSS = false;
        configManager.saveConfig();
        if (n) {
            assert(cmd(rectMode ? Cmd::START_RECT : Cmd::START_DIST) == EngineResponse::SHOW_WATER_TEST);
            if (n>=9) cmd(Cmd::STOP_PROCESS);
            else engine.changeStage(stages[n]);
            engine.processPaused = n==8;
        }
        const auto old = EEPROM.persisted;
        const auto pins = pinWrites;
        const auto before = menuJson();
        const String patch = R"({"power":4200,"heaterType":1,"cycleLim":1,"bodyValveNC":false,"histeresis":0.48,"delta":0.12})";
        profileRequest(&http,patch);
        assert(http.code == (n ? 409 : 200));
        if (n) {
            assert(logger.count("[Profile] Отказ")==1 && EEPROM.persisted==old && before==menuJson());
            for (String body : {patch, String(R"({"power":4200,"headsTypeKSS":true})"),
                String(R"({"power":4200,"useHeadValve":false})"),String(R"({"power":4200,"valveuse":true})"),
                String(R"({"power":4200,"calibration":0})")}) {
                http.body = body;
                settingsRequest(&http,[](){});
                assert(http.code==409 && before==menuJson() && EEPROM.persisted==old && pins==pinWrites);
            }
            assert(logger.count("[Settings] Отказ")==5);
            http.body = R"({"heaterType":0,"headsTypeKSS":false,"useHeadValve":1,"valveuse":0,"calibration":true,"power":4100})";
            settingsRequest(&http,[](){});
            assert(http.code==200 && cfg.power==4100 && engine.currentStage==stages[n]);
            if (n>=9) {
                clockms=engine.stageStartTime+300000;
                engine.handleFinishingWork();
                assert(!cfg.processRunning && cfg.power==4100 && cfg.heaterType==0);
                profileRequest(&http,patch);
                assert(http.code==200 && cfg.power==4200);
            }
        } else {
            assert(cfg.power==4200 && cfg.heaterType==1);
            http.body = patch;
            settingsRequest(&http,[](){});
            assert(http.code==200);
            SettingsUpdate pending(patch,true);
            assert(cmd(Cmd::START_DIST)==EngineResponse::SHOW_WATER_TEST);
            String why;
            assert(!configManager.saveChanges(pending,&why) && why.length());
        }
        out << 1; return 0;
    }
    // А24. Будущий клапан тела проверяется даже при исправном отдельном клапане голов.
    // А24–А25. Сверяем две схемы подключения с независимым расчётом за интервал.
    if (test.rfind("extra25.",0)==0) {
        const int n=std::stoi(test.substr(8));
        cfg.useHeadValve=n!=5 && n!=6 && n!=8;
        cfg.bodyValveNC=true;cfg.headsTypeKSS=n==7 || n==8;
        cfg.cycleLim=(n==4 || n==6)?1:3;
        cfg.minBodySpeed=300;cfg.minOpenTime=100;cfg.teloRefDelayMin=0;
        cfg.power=1000;cfg.speedGolovyBase=50;cfg.speedTeloBase=500;
        cfg.speedHeadCorr=cfg.speedBodyCorr=100;cfg.distHeadsSpeed=n==3?80:50;
        cfg.asVolume=5000;cfg.headsManualMl=100;
        cfg.headsShareKssSpit=.02f;cfg.headsShareKssStd=.03f;cfg.headsShareKssAkatelo=.15f;
        cfg.valve_head_capacity=cfg.valve_body_capacity=100;
        assert(cmd(Cmd::START_RECT)==EngineResponse::SHOW_WATER_TEST);
        engine.update();cmd(Cmd::DIALOG_YES);
        engine.changeStage(Stage::GOLOVY);
        auto step=[&](unsigned long ms) {
            clockms+=ms;data.tsar.readAt=millis();
            engine.handleRectProcess();engine.updateRectWebInfo();
        };
        step(0);
        if (cfg.headsTypeKSS) {step(60000);step(10800000);step(5400000);}
        else step(7200000);
        const float goal=cfg.headsTypeKSS?1000:100;
        assert(engine.currentStage==Stage::GOLOVY_OK && std::abs(state.primaryHeadsTarget-goal)<.01f);
        if (n==9) step(720000);
        assert(cmd(Cmd::DIALOG_YES)==EngineResponse::SHOW_PROCESS_SCREEN);
        if (n==1 || n==2) cfg.speedHeadCorr=n==1?50:200;
        if (n==14) { cfg.distHeadsSpeed=10; cfg.speedHeadCorr=10; }
        if (n==15) { cfg.valve_head_capacity=5; cfg.distHeadsSpeed=200; }
        step(0);
        const float start=goal+(n==9?10:0);
        assert(std::abs(engine.headsVolDone-start)<.01f);
        assert(state.extraHeadsActive==cfg.useHeadValve);
        float rate=!cfg.useHeadValve?0:n==1?25:n==2?100:n==3?80:n==14?6:n==15?150:50;
        assert(std::abs(state.headsSpeed-rate)<.01f);
        auto checkRow=[&](float ml,float speed) {
            auto line=csv25(rows.back());
            std::istringstream input(line);
            String fields[16];string cell;int k=0;
            while(std::getline(input,cell,';')) {assert(k<16);fields[k++]=cell;}
            assert(k==16 && std::abs(fields[9].toFloat()-speed)<.01f);
            assert(std::abs(report25(fields)-ml/1000.f)<.00001f);
        };
        if (n==10) {
            step(500);outputs.update();assert(!outputs.isHeadValveOpen() && state.extraHeadsActive);
            cfg.speedHeadCorr=50;step(3599500);
            assert(state.headsSpeed==25 && std::abs(engine.headsVolDone-150)<.001f);
            step(3600000);assert(std::abs(engine.headsVolDone-175)<.001f);
        } else if (n==11) {
            step(360000);engine.processPaused=true;step(3600000);
            assert(!state.extraHeadsActive && state.headsSpeed==0);
            engine.processPaused=false;step(0);step(360000);
            assert(std::abs(engine.headsVolDone-110)<.001f);
        } else if (n==12) {
            step(360000);outputs.stopValveCycling();engine.changeStage(Stage::NASEBYA);
            assert(!state.extraHeadsActive && state.headsSpeed==0);
            clockms+=600000;engine.changeStage(Stage::TELO);step(0);step(360000);
            assert(std::abs(engine.headsVolDone-110)<.001f);
        } else if (n==13) {
            clockms+=360000;cmd(Cmd::STOP_PROCESS);
            assert(!state.extraHeadsActive && !outputs.isHeadValveCycling());
            checkRow(105,0);
        } else {
            for(int i=0;i<60;i++) step(60000);
            assert(std::abs(engine.headsVolDone-start-rate)<.01f && std::abs(engine.bodyVolDone-500)<.01f);
            assert(std::abs(state.primaryHeadsTarget-goal)<.01f);
            const float left=4250-engine.headsVolDone-engine.bodyVolDone;
            assert(std::abs(state.rectTimeRemaining-int(left*3600/500))<=1);
            engine.logSnapshot();engine.writeCsvRow();checkRow(start+rate,rate);
            if(cfg.useHeadValve) assert(logger.count("ДООТБОР")>0);
            cmd(Cmd::STOP_PROCESS);checkRow(start+rate,0);
            assert(!state.extraHeadsActive && state.headsSpeed==0);
        }
        out<<1;return 0;
    }
    if (test.rfind("heads25.",0)==0) {
        const int n=std::stoi(test.substr(8)), mode=n/2;
        const bool head=n%2;
        cfg.useHeadValve=head;cfg.bodyValveNC=true;
        cfg.headsTypeKSS=(mode>=3 && mode<12) || mode==13 || mode==15;
        cfg.power=1000;cfg.speedGolovyBase=50;cfg.speedTeloBase=500;
        cfg.asVolume=5000;cfg.headsManualMl=100;cfg.minOpenTime=100;
        cfg.headsShareKssSpit=.02f;cfg.headsShareKssStd=.03f;cfg.headsShareKssAkatelo=.15f;
        cfg.valve_head_capacity=cfg.valve_body_capacity=100;
        cfg.speedHeadCorr=cfg.speedBodyCorr=100;
        if(mode<12) {
            const int corr[]={50,100,200};
            if (mode>=6 && mode<9) cfg.speedBodyCorr=corr[mode%3];
            else cfg.speedHeadCorr=corr[mode%3];
        }
        if(mode>=12 && mode<16) {
            cfg.power=2000;cfg.speedGolovyBase=200;
            if (mode<14) (head?cfg.valve_head_capacity:cfg.valve_body_capacity)=10;
        }
        if (mode>=16 && mode<=18) cfg.speedHeadCorr=mode==16?10:mode==17?12:15;
        assert(cmd(Cmd::START_RECT)==EngineResponse::SHOW_WATER_TEST);
        engine.update();cmd(Cmd::DIALOG_YES);
        engine.changeStage(Stage::GOLOVY);
        if(mode==20) cfg.speedHeadCorr=0;
        auto step=[&](unsigned long ms) {
            clockms+=ms;
            engine.handleRectProcess();
            engine.updateRectWebInfo();
        };
        auto cycling=[&](){return head?outputs.isHeadValveCycling():outputs.isBodyValveCycling();};
        auto opened=[&](){return head?outputs.isHeadValveOpen():outputs.isBodyValveOpen();};
        auto advance=[&](float ml,float rate) {
            step((unsigned long)std::lround(ml*3600000.0/rate));
        };
        step(0);
        if (mode<12) {
            if (mode>=3 && mode<9) advance(100,6000);
            if (mode>=6 && mode<9) advance(150,50);
            const float rates[]={25,50,100,25,50,100,250,500,1000,6000,6000,6000};
            const int halfSeconds[]={7200,3600,1800,10800,5400,2700,5400,2700,1350,30,30,30};
            step(halfSeconds[mode]*1000);
            assert(std::abs(state.headsSpeed-rates[mode])<.01f);
            assert(std::abs(state.rectTimeRemaining-halfSeconds[mode])<=1);
            assert(std::abs(engine.headsVolSub-state.rectVolumeTarget*.5f)<.01f);
        } else if (mode<16) {
            const int rate=mode<14?300:400;
            if (cfg.headsTypeKSS) advance(100,mode<14?600:6000);
            assert(state.headsSpeed==rate && state.headsLimit==(mode<14?2:0));
            const int duration=cfg.headsTypeKSS?540000/rate:360000/rate;
            assert(state.rectTimeRemaining==duration);
            for(int i=1;i<duration;i++) step(1000);
            assert(engine.currentStage==Stage::GOLOVY && engine.headsVolSub<state.rectVolumeTarget);
            step(1000);
            if (cfg.headsTypeKSS) {
                assert(engine.currentGolovyStage==ProcessEngine::GolovyStage::KSS_AKATELO);
                const int aka=mode<14?300:1000;
                assert(state.headsSpeed==aka);
                advance(750,aka);
            }
            assert(engine.currentStage==Stage::GOLOVY_OK && cycling());
            const float before=engine.headsVolDone;
            step(60000);
            assert(std::abs(engine.headsVolDone-before-state.headsSpeed/60)<.01f);
        } else if (mode<=18) {
            step(3600000);
            const float expected=mode==18?7.5f:6.f;
            assert(std::abs(engine.headsVolDone-expected)<.01f && state.headsLimit==(mode==16?1:0));
        } else if (mode==19) {
            const auto start=engine.stageStartTime;
            clockms+=3599500;outputs.update();
            assert(!opened());
            http.body=R"({"speedHeadCorr":50})";
            settingsRequest(&http,[](){});assert(http.code==200);
            const auto writes=pinWrites;
            step(500);
            assert(!opened() && writes==pinWrites && engine.stageStartTime==start);
            assert(std::abs(engine.headsVolDone-50)<.001f && state.headsSpeed==25);
            assert(state.rectTimeRemaining==7200);
            step(3600000);
            assert(std::abs(engine.headsVolDone-75)<.001f && state.rectTimeRemaining==3600);
        } else {
            if(mode==21) cfg.speedHeadCorr=0;
            if(mode==22) (head?cfg.valve_head_capacity:cfg.valve_body_capacity)=0;
            step(0);
            assert(!cycling() && !opened() && state.headsSpeed==0);
            assert(state.headsLimit==(mode==22?4:3));
            step(60000);
            assert(engine.headsVolDone==0 && state.rectTimeRemaining==0);
        }
        out<<1;return 0;
    }
    if (test.rfind("ready24.",0)==0) {
        const int n=std::stoi(test.substr(8)), mode=n/2;
        cfg.headsTypeKSS=n%2;
        cfg.useHeadValve=cfg.bodyValveNC=true;
        cfg.calibration=mode>1;
        cfg.valve_head_capacity=mode==4?0:135;
        cfg.valve_body_capacity=mode==1?100:0;
        cfg.valve0_body_capacity=215;
        configManager.saveConfig();
        const auto result=cmd(Cmd::START_RECT);
        if (!mode) {
            assert(result==EngineResponse::ERROR_INVALID_STATE && !powered() && !cfg.processRunning);
            assert(state.sensorErrorMsg=="CALIBRATE BCAP");
        } else {
            assert(result==EngineResponse::SHOW_WATER_TEST);
            engine.update();
            if (mode==1) {
                cfg.valve_body_capacity=0;
                assert(cmd(Cmd::DIALOG_YES)==EngineResponse::ERROR_INVALID_STATE && !powered());
                assert(!cfg.processRunning);
            } else {
                cmd(Cmd::DIALOG_YES);
                engine.changeStage(Stage::VALVE_CAL);
                cmd(Cmd::NEXT_STAGE);
                if (mode==4) {
                    assert(cmd(Cmd::NEXT_STAGE)==EngineResponse::ERROR_INVALID_STATE);
                    assert(state.sensorErrorMsg=="CALIBRATE HCAP");
                    http.body=R"({"valve_head_capacity":135})";
                    settingsRequest(&http,[](){});
                    assert(http.code==200 && cfg.valve_head_capacity==135);
                    engine.handleRectProcess();
                }
                if (mode==3) {
                    engine.handleUiDown(); engine.handleUiDown(); engine.handleUiSet();
                    engine.handleRectProcess();
                } else assert(cmd(Cmd::NEXT_STAGE)==EngineResponse::ERROR_INVALID_STATE);
                assert(engine.currentStage==Stage::SET_PW_AS && state.sensorErrorMsg=="CALIBRATE BCAP");
                assert(!outputs.isHeadValveOpen() && !outputs.isHeadValveCycling() && !outputs.isBodyValveOpen());
                if (mode==5) {
                    engine.handleUiSet();engine.handleRectProcess();
                    assert(engine.currentStage==Stage::VALVE_CAL && !engine.valveCalMenu->isTestRunning());
                } else {
                    if (mode==3) {
                        engine.handleUiDown();engine.handleUiSet();
                        for(int i=0;i<23;i++) engine.handleUiUp();
                        engine.handleUiSet();
                    } else {
                        http.body=R"({"valve_body_capacity":115})";
                        settingsRequest(&http,[](){});assert(http.code==200);
                    }
                    engine.handleRectProcess();
                    assert(engine.currentStage==Stage::SET_PW_AS && !outputs.isHeadValveOpen());
                    assert(cfg.valve_head_capacity==135 && cfg.valve_body_capacity==115 && cfg.valve0_body_capacity==215);
                    assert(configManager.readInt(ADDR_VALVE_HEAD_CAP,-1)==135);
                    assert(configManager.readInt(ADDR_VALVE_BODY_CAP,-1)==115);
                    assert(configManager.readInt(ADDR_VALVE0_BODY_CAP,-1)==215);
                    cmd(Cmd::NEXT_STAGE);
                    assert(engine.currentStage==Stage::GOLOVY);
                    engine.handleRectProcess();
                    assert(outputs.isHeadValveOpen() || outputs.isHeadValveCycling());
                }
            }
        }
        out<<1;return 0;
    }
    // Защита действующей и будущей производительности, с разрешением ненужных нулей.
    if (test.rfind("reset24.",0)==0) {
        const int n=std::stoi(test.substr(8));
        const Stage stages[]={Stage::WATER_TEST,Stage::VALVE_CAL,Stage::GOLOVY,Stage::GOLOVY_OK,
                              Stage::TELO,Stage::NASEBYA,Stage::FINISHING_WORK};
        const bool head=n%2;
        cfg.useHeadValve=cfg.bodyValveNC=true;
        cfg.valve_body_capacity=cfg.valve_head_capacity=100;
        assert(cmd(Cmd::START_RECT)==EngineResponse::SHOW_WATER_TEST);
        const Stage stage=stages[n/2];
        if (stage==Stage::NASEBYA) engine.changeStage(Stage::TELO);
        engine.changeStage(stage);
        const bool blocked=stage!=Stage::FINISHING_WORK;
        const auto writes=pinWrites;
        const auto saved=EEPROM.persisted;
        http.body=head?R"({"valve_head_capacity":0,"power":3200})":R"({"valve_body_capacity":0,"power":3200})";
        settingsRequest(&http,[](){});
        assert(http.code==(blocked?409:200) && cfg.power==(blocked?1000:3200));
        if (blocked) {
            assert(saved==EEPROM.persisted);
            RectSetupMenu rect(&lcd,&configManager);
            editItem(rect,head?10:11,-20,false);
            assert(cfg.valve_body_capacity==100 && cfg.valve_head_capacity==100);
            http.body=R"({"valve0_body_capacity":0,"power":3100})";
            settingsRequest(&http,[](){});
            assert(http.code==200 && cfg.valve0_body_capacity==0 && cfg.power==3100);
        }
        assert(writes==pinWrites);
        out<<1;return 0;
    }
    if (test.rfind("cap22.",0)==0) {
        const int v=test[6]-'0', mode=test[8]-'0';
        cfg.headsTypeKSS=v!=3 && mode!=5;
        cfg.useHeadValve=v==1;
        cfg.bodyValveNC=v!=3;
        cfg.calibration=mode>1;
        int& cap=v==1?cfg.valve_head_capacity:v==2?cfg.valve_body_capacity:cfg.valve0_body_capacity;
        cap=mode==1?100:0;
        const auto result=cmd(Cmd::START_RECT);
        if (!mode) {
            assert(result==EngineResponse::ERROR_INVALID_STATE && !powered());
        } else if (mode==1) {
            engine.update();
            cap=0;
            assert(result==EngineResponse::SHOW_WATER_TEST);
            assert(cmd(Cmd::DIALOG_YES)==EngineResponse::ERROR_INVALID_STATE && !powered());
        } else {
            assert(result==EngineResponse::SHOW_WATER_TEST);
            engine.changeStage(Stage::VALVE_CAL);
            cmd(Cmd::NEXT_STAGE);
            assert(engine.currentStage==Stage::SET_PW_AS);
            // НО открыт без питания. У отказа не должно быть команды на клапан.
            const bool beforeBody=outputs.isBodyValveOpen();
            const auto writes=pinWrites.at(VALVE_BODY_PIN);
            if (mode==3) {
                engine.handleUiDown(); engine.handleUiDown(); engine.handleUiSet();
                engine.handleRectProcess();
            } else assert(cmd(Cmd::NEXT_STAGE)==EngineResponse::ERROR_INVALID_STATE);
            assert(engine.currentStage==Stage::SET_PW_AS && !engine.setPwAsMenu->isReadyToRun());
            assert(!outputs.isHeadValveOpen() && outputs.isBodyValveOpen()==beforeBody);
            assert(pinWrites.at(VALVE_BODY_PIN)==writes && (v==3 || !beforeBody));
            assert(!engine.valveCalMenu->isTestRunning());
            assert(logger.count("Отбор запрещён")==1);
            if (mode==4) {
                // На горизонтальной странице меняется только выбранное число.
                http.body=v==1?R"({"valve_head_capacity":117})":v==2?R"({"valve_body_capacity":117})":R"({"valve0_body_capacity":117})";
                settingsRequest(&http,[](){});
                assert(http.code==200 && cap==117);
                engine.handleRectProcess();
                assert(engine.currentStage==Stage::SET_PW_AS && !cfg.missingRectCapacity());
                assert(cmd(Cmd::NEXT_STAGE)==EngineResponse::SHOW_PROCESS_SCREEN);
                assert(engine.currentStage==Stage::GOLOVY);
            } else if (mode==3) {
                engine.handleUiSet();
                engine.handleRectProcess();
                assert(engine.currentStage==Stage::VALVE_CAL && !engine.valveCalMenu->isTestRunning());
            } else {
                engine.handleUiDown(); engine.handleUiSet();
                assert(engine.setPwAsMenu->editingCapacity());
                assert(cmd(Cmd::NEXT_STAGE)==EngineResponse::ERROR_INVALID_STATE);
                engine.handleUiSet(); assert(cap==0);
                engine.handleUiUp(); engine.handleUiBack(); assert(cap==0);
                engine.handleUiSet();
                for(int i=0;i<20;i++) engine.handleUiUp();
                engine.handleUiSet();
                engine.handleRectProcess();
                assert(cap==100 && engine.currentStage==Stage::SET_PW_AS);
                engine.handleRectProcess();
                assert(engine.currentStage==Stage::SET_PW_AS);
                cmd(Cmd::NEXT_STAGE);
                assert(engine.currentStage==Stage::GOLOVY);
                engine.handleRectProcess();
                if (cfg.headsTypeKSS) {
                    assert(cfg.capacityPhase==SystemConfig::CapacityPhase::BeforeBody);
                    http.body=v==1?R"({"valve_head_capacity":0,"power":3200})":R"({"valve_body_capacity":0,"power":3200})";
                    settingsRequest(&http,[](){});
                    assert(http.code==409 && cap==100 && cfg.power==1000);
                    RectSetupMenu rect(&lcd,&configManager);
                    for(int i=0;i<9+v;i++) rect.handleDownButton();
                    rect.handleSetButton();
                    for(int i=0;i<20;i++) rect.handleDownButton();
                    rect.handleSetButton();
                    assert(cap==100);
                    http.body=v==1?R"({"valve_body_capacity":0})":R"({"valve_head_capacity":0})";
                    settingsRequest(&http,[](){});
                    // А24: будущий BCAP также защищён, ненужный HCAP можно сбросить.
                    assert(http.code==(v==1?409:200) && cap==100);
                    engine.startKssStandard(cfg);
                    assert(cfg.capacityPhase==SystemConfig::CapacityPhase::BeforeBody);
                }
            }
            cmd(Cmd::STOP_PROCESS);
            assert(cfg.capacityPhase==SystemConfig::CapacityPhase::Idle);
        }
        out<<1; return 0;
    }
    // В1. В обоих направлениях проверяем кнопки, смешанный запрос и прежнее значение.
    if (test.rfind("typeLock.",0)==0) {
        const int n=std::stoi(test.substr(9));
        const bool nc=n%2, dist=n/2<3;
        const Stage stages[]={Stage::WATER_TEST,Stage::OTBOR,Stage::FINISHING_WORK,
            Stage::WATER_TEST,Stage::VALVE_CAL,Stage::SET_PW_AS,Stage::GOLOVY,
            Stage::GOLOVY_OK,Stage::TELO,Stage::NASEBYA,Stage::TELO,Stage::FINISHING_WORK};
        cfg.bodyValveNC=nc;
        cfg.headsTypeKSS=cfg.useHeadValve=true;
        assert(cmd(dist?Cmd::START_DIST:Cmd::START_RECT)==EngineResponse::SHOW_WATER_TEST);
        const auto stage=stages[n/2];
        if (stage==Stage::FINISHING_WORK) cmd(Cmd::STOP_PROCESS);
        else engine.changeStage(stage);
        engine.processPaused=n/2==10;
        const auto old=EEPROM.persisted;
        const auto writes=pinWrites;
        const bool outputType=outputs.bodyIsNC();
        const String patch=nc?R"({"bodyValveNC":false,"power":3200})":R"({"bodyValveNC":true,"power":3200})";
        http.body=patch;
        settingsRequest(&http,[](){});
        assert(http.code==409 && cfg.bodyValveNC==nc && cfg.power==1000 && EEPROM.persisted==old);
        RectSetupMenu rect(&lcd,&configManager);
        editItem(rect,7,1,false);
        assert(cfg.bodyValveNC==nc && outputs.bodyIsNC()==outputType && writes==pinWrites);
        assert(logger.count("VALVEBODY")>=2 && engine.currentStage==stage);
        http.body=nc?R"({"bodyValveNC":true,"power":3100})":R"({"bodyValveNC":false,"power":3100})";
        settingsRequest(&http,[](){});
        assert(http.code==200 && cfg.power==3100 && cfg.bodyValveNC==nc);
        if(stage==Stage::FINISHING_WORK) {
            clockms=engine.stageStartTime+300000;
            engine.handleFinishingWork();
            assert(!cfg.processRunning);
            http.body=patch;
            settingsRequest(&http,[](){});
            assert(http.code==200 && cfg.bodyValveNC!=nc && cfg.power==3200);
            RectSetupMenu idle(&lcd,&configManager);
            editItem(idle,7,1,false);
            assert(cfg.bodyValveNC==nc);
        }
        out<<1;return 0;
    }
    if (test=="kssLock") {
        cfg.headsTypeKSS = true;
        cfg.useHeadValve = cfg.bodyValveNC = false;
        assert(cmd(Cmd::START_RECT)==EngineResponse::ERROR_INVALID_STATE && !powered());
        cfg.bodyValveNC = true;
        assert(cmd(Cmd::START_RECT)==EngineResponse::SHOW_WATER_TEST);
        http.body = R"({"bodyValveNC":false,"power":3200})";
        settingsRequest(&http,[](){});
        assert(http.code==409 && cfg.bodyValveNC && cfg.power==1000);
        engine.changeStage(Stage::TELO);
        settingsRequest(&http,[](){});
        assert(http.code==409 && cfg.bodyValveNC && cfg.power==1000);
        out << 1; return 0;
    }
    if (test.rfind("restartBind.", 0) == 0) {
        // Проверяем все четыре роли после загрузки только записанных данных.
        const int slot = test.back() - '0';
        const auto idx = SensorIndex(slot);
        const Cmd actions[] = {Cmd::IDENTIFY_TSA, Cmd::IDENTIFY_AQUA, Cmd::IDENTIFY_TSAR, Cmd::IDENTIFY_TANK};
        uint8_t* fields[] = {cfg.tsaAddress, cfg.aquaAddress, cfg.tsarAddress, cfg.tankAddress};
        memset(fields[slot], 9, 8);
        memset(sm->sensorData[slot].address, 9, 8);
        configManager.saveConfig();
        EEPROM.trace = true;
        // Обе страницы отправляют команды через локальный HTTP-обработчик и очередь.
        auto post = [&](String text, String requestId) {
            http.body = String("{\"cmd\":\"") + text + "\",\"requestId\":\"" + requestId + "\"}";
            CommandEndpoint{}.handleApiCommand();
            return http.code;
        };
        const char* names[] = {"TSA", "AQUA", "TSAR", "TANK"};
        assert(post(String("IDENTIFY_") + names[slot], "aaa1") == 200 && queue.size() == 1);
        assert(queue.back().command == actions[slot]);
        engine.executeQueued(queue.back());
        queue.clear();
        tick(1100);
        temp[slot] += 6;
        tick(1100);
        assert(state.webCalibStatus == SEARCH_FOUND && EEPROM.snapshots.empty());
        const bool cancelled = test.find("cancel") != string::npos;
        const String key = engine.bootId + ":" + String(state.webSearchId);
        assert(post("SENSOR_SAVE:old:1", "aaa2") == 409 && queue.empty());
        const String response = String(cancelled ? "SENSOR_CANCEL:" : "SENSOR_SAVE:") + key;
        assert(post(response, "aaa3") == 200 && queue.size() == 1);
        assert(queue.back().param == state.webSearchId);
        assert(queue.back().command == (cancelled ? Cmd::SENSOR_CANCEL_SEARCH : Cmd::SENSOR_SAVE_ADDRESS));
        engine.executeQueued(queue.back());
        tick(2100);
        assert(EEPROM.snapshots.size() == (cancelled ? 0u : 1u));
        if (!cancelled) EEPROM.bytes = EEPROM.snapshots.front();
        cfg = SystemConfig{};
        configManager.loadConfig();
        SensorManager reboot;
        reboot.begin();
        assert(!reboot.searchActive() && !reboot.pendingAddress && !reboot.isReady(idx));
        for (int i = 0; i < SENSOR_COUNT; ++i) {
            for (int j = 0; j < 8; ++j) {
                assert(fields[i][j] == (cancelled && i == slot ? 9 : i+1));
                assert(reboot.sensorData[i].address[j] == fields[i][j]);
            }
        }
        out << 1;
        return 0;
    }

    if (test.rfind("bind.", 0) == 0) {
        const string mode = test.substr(5);
        using Reply = EngineResponse;
        auto& sd = sm->sensorData[SENSOR_TSA];
        // Адрес 9 не на шине. В слоте ещё остались показания прежнего датчика.
        memset(sd.address, 9, 8);
        memset(cfg.tsaAddress, 9, 8);
        configManager.saveSensorAddress(ADDR_TSA_ADDRESS, cfg.tsaAddress);
        const auto before = EEPROM.bytes;
        EEPROM.trace = true;
        logger.messages.clear();
        auto unchanged = [&] {
            assert(cfg.tsaAddress[0] == 9 && sd.address[0] == 9);
            assert(before == EEPROM.bytes && EEPROM.snapshots.empty());
        };
        auto saved = [&] {
            assert(cfg.tsaAddress[0] == 1 && sd.address[0] == 1);
            assert(EEPROM.read(ADDR_TSA_ADDRESS) == 1 && EEPROM.snapshots.size() == 1);
            assert(!sd.received && !sd.isConnected && !sd.lastValidRead && !sd.medianFilled);
            assert(!sd.medianIndex && sd.filteredTemperature == -127 && !sm->isReady(SENSOR_TSA));
            assert(sm->waitingForPoll() && logger.count("saved slot=0") == 1);
            tick(2500);
            assert(sm->isReady(SENSOR_TSA) && sm->getTSA() == temp[0]);
            uint8_t bytes[8];
            configManager.loadSensorAddress(ADDR_TSA_ADDRESS, bytes);
            assert(!memcmp(bytes, cfg.tsaAddress, 8));
        };
        if (mode == "multiple" || mode == "lcdMultiple") {
            memset(cfg.aquaAddress, 8, 8);
            memset(sm->sensorData[SENSOR_AQUA].address, 8, 8);
        }
        if (mode == "address") scanOrder[0] = 0;
        if (mode == "reorder") scanOrder = {2,1,3,4};
        if (mode == "initialLoss") temp[0] = -127;
        if (mode == "lcd" || mode == "lcdError" || mode == "lcdMultiple") {
            AppState screen = STATE_SENSORS_MENU;
            SensorsMenu menu(&lcd, &configManager, &screen);
            menu.handleSetButton();
            tick(1200);
            menu.update();
            temp[0] = 26;
            temp[1] = 36;
            EEPROM.failCommit = mode == "lcdError";
            tick(1200);
            menu.update();
            if (mode == "lcd") saved();
            else {
                assert(sm->searchResult() == (mode == "lcdError" ? SEARCH_WRITE_ERROR : SEARCH_MULTIPLE));
                unchanged();
            }
            assert(!sm->searchActive() && !state.webCalibStatus);
        } else {
            assert(cmd(Cmd::IDENTIFY_TSA) == Reply::OK);
            const int id = state.webSearchId;
            auto answer = [&](Cmd c) { return engine.handleCommand(c, id); };
            tick(1100);
            assert(state.webCalibStatus == SEARCH_RUNNING);
            if (mode == "reorder") scanOrder = {1,2,3,4};
            if (mode == "initialLoss" || mode == "repeatLoss") {
                if (mode == "repeatLoss") {
                    temp[0] = -127;
                    tick(1700);
                }
                temp[0] = 31;
                tick(1000);
                assert(state.webCalibStatus == SEARCH_RUNNING);
                unchanged();
                assert(logger.count("scan lost") == 1 && logger.count("scan restored") == 1);
                temp[0] = 37;
            } else {
                temp[0] = mode == "boundary" ? 25 : mode == "busy" ? 20 : 25.0625f;
                if (mode == "busy" || mode == "multiple") temp[1] = 44;
                if (mode == "invalid") temp[0] = NAN;
                if (mode == "range") temp[0] = 126;
            }
            tick(1100);
            unchanged();
            if (mode == "address" || mode == "busy" || mode == "boundary" ||
                mode == "invalid" || mode == "range" || mode == "multiple") {
                assert(state.webCalibStatus == (mode == "multiple" ? SEARCH_MULTIPLE : SEARCH_RUNNING));
                assert(answer(Cmd::SENSOR_SAVE_ADDRESS) == Reply::ERROR_INVALID_STATE);
                assert(answer(Cmd::SENSOR_CANCEL_SEARCH) == Reply::OK);
            } else {
                assert(state.webCalibStatus == SEARCH_FOUND && logger.count("detected ") == 1);
                cmd(Cmd::DIALOG_YES); // Общий ответ старой страницы недействителен.
                unchanged();
                assert(state.webCalibStatus == SEARCH_FOUND);
                Cmd decoded = Cmd::NONE;
                int key = 0;
                const String suffix = engine.bootId + ":" + String(id);
                assert(!engine.decodeSensorAnswer(String("SENSOR_SAVE:") + suffix, decoded, key)); // Даже с верным номером через облако нельзя.
                assert(engine.decodeSensorAnswer(String("SENSOR_SAVE:") + suffix, decoded, key, true));
                assert(decoded == Cmd::SENSOR_SAVE_ADDRESS && key == id);
                assert(!engine.decodeSensorAnswer(String("SENSOR_SAVE:old:") + String(id), decoded, key, true));
                assert(!engine.decodeSensorAnswer(String("SENSOR_CANCEL:") + suffix, decoded, key)); // Даже с верным номером через облако нельзя.
                assert(engine.decodeSensorAnswer(String("SENSOR_CANCEL:") + suffix, decoded, key, true));
                assert(decoded == Cmd::SENSOR_CANCEL_SEARCH);
                if (mode == "closed" || mode == "cancel" || mode == "retry" || mode == "process") {
                    if (mode == "closed") tick(31000);
                    else if (mode == "process") {
                        // Потерянный старый датчик снова доступен для запуска.
                        memset(cfg.tsaAddress, 1, 8);
                        memset(sd.address, 1, 8);
                        tick(8000);
                        assert(cmd(Cmd::START_DIST) == Reply::SHOW_WATER_TEST);
                        assert(answer(Cmd::SENSOR_SAVE_ADDRESS) == Reply::ERROR_INVALID_STATE);
                        assert(!sm->pendingAddress && !state.webCalibStatus);
                        out << 1;
                        return 0;
                    } else assert(answer(Cmd::SENSOR_CANCEL_SEARCH) == Reply::OK);
                    if (mode == "retry") {
                        temp[0] = 20;
                        cmd(Cmd::IDENTIFY_TSA);
                        tick(1100);
                        temp[0] = 28;
                        tick(1100);
                        assert(state.webCalibStatus == SEARCH_FOUND && state.webSearchId != id);
                        assert(answer(Cmd::SENSOR_CANCEL_SEARCH) == Reply::ERROR_INVALID_STATE);
                    }
                    assert(answer(Cmd::SENSOR_SAVE_ADDRESS) == Reply::ERROR_INVALID_STATE);
                    unchanged();
                } else {
                    if (mode == "occupied") memset(cfg.aquaAddress, 1, 8);
                    if (mode == "unplug") temp[0] = -127;
                    EEPROM.failCommit = mode == "writeError";
                    assert(answer(Cmd::SENSOR_SAVE_ADDRESS) == Reply::OK);
                    assert(answer(Cmd::SENSOR_SAVE_ADDRESS) == Reply::ERROR_INVALID_STATE);
                    tick(500);
                    unchanged();
                    assert(cmd(Cmd::START_DIST) == Reply::ERROR_INVALID_STATE);
                    // Преобразование длится 800 мс, адаптер опрашивает менеджер раз в секунду.
                    for (int i = 0; i < 140 && state.webCalibStatus == SEARCH_VERIFY; ++i) tick(10);
                    if (mode == "writeError" || mode == "unplug" || mode == "occupied") {
                        assert(state.webCalibStatus == (mode == "writeError" ? SEARCH_WRITE_ERROR : SEARCH_FAILED));
                        unchanged();
                        assert(!logger.count("saved slot="));
                    } else {
                        assert(state.webCalibStatus == SEARCH_SAVED);
                        assert(answer(Cmd::SENSOR_SAVE_ADDRESS) == Reply::ERROR_INVALID_STATE);
                        saved();
                    }
                }
            }
        }
        // Проверяем строки журнала из этого запуска отдельно от состояния движка.
        std::ofstream log("bind.log");
        for (auto& line : logger.messages) log << line << "\n";
        assert(log.good());
        out << 1;
        return 0;
    }

    if (test.rfind("identify.", 0) == 0) {
        const string mode = test.substr(9);
        const auto start = rect ? Cmd::START_RECT : Cmd::START_DIST;
        using Reply = EngineResponse;
        AppState screen = STATE_SENSORS_MENU;
        SensorsMenu menu(&lcd, &configManager, &screen);
        if (mode == "pending" || mode == "active" || mode == "timeout" ||
            mode == "lcd" || mode == "abandoned" || mode == "lost" || mode == "found") {
            const bool local = mode == "lcd" || mode == "abandoned";
            if (local) menu.handleSetButton();
            else assert(cmd(Cmd::IDENTIFY_TSA) == Reply::OK);
            if (mode != "pending") tick(1500);
            assert(sm->isCalibrating(SENSOR_TSA) && sm->searchFromWeb() != local);
            assert(cmd(start) == Reply::ERROR_INVALID_STATE && !powered());
            assert(!engine.startProcess(rect ? PROCESS_RECT : PROCESS_DIST));
            assert(!cfg.processRunning && !engine.processRunning);
            const auto since = sm->calibScanRequestTime;
            assert(cmd(Cmd::IDENTIFY_TANK) == Reply::ERROR_BUSY);
            assert(cmd(Cmd::IDENTIFY_TSA) == Reply::ERROR_BUSY);
            if (!local) {
                menu.handleDownButton();
                menu.handleSetButton();
                assert(state.webCalibSensorName == "TSA" && state.webCalibStatus == 1);
            }
            assert(sm->calibScanRequestTime == since && sm->isCalibrating(SENSOR_TSA));
            assert(!sm->isCalibrating(SENSOR_TANK) && !sm->isCalibrating(SENSOR_AQUA));
            if (mode == "timeout" || mode == "abandoned") {
                // Не вызываем меню LCD, не посылаем команды браузера.
                tick(32000);
                assert(logger.count("search timeout") == 1);
                if (!local) assert(state.webCalibStatus == 3);
            } else if (mode == "found") {
                temp[0] = 30;
                tick(1500);
                assert(state.webCalibStatus == 2 && logger.count("search found") == 1);
                temp[0] = 20;
            } else if (local) menu.handleBackButton();
            else engine.handleCommand(Cmd::SENSOR_CANCEL_SEARCH, state.webSearchId);
            assert(!sm->searchActive() && !sm->calibScanPending && !sm->calibCheckPending);
            assert(cmd(start) == Reply::ERROR_INVALID_STATE && !powered());
            if (mode == "lost") temp[3] = -127;
            tick(8000);
            if (mode == "lost") {
                assert(cmd(start) == Reply::ERROR_INVALID_STATE && !powered());
                temp[3] = 23;
                tick(4000);
                assert(cmd(start) == Reply::ERROR_INVALID_STATE);
                tick(2100);
            }
            assert(logger.count("polling suspended") == 1 && logger.count("polling resumed") == 1);
            assert(cmd(start) == Reply::SHOW_WATER_TEST);
            engine.update(); // Показать диалог проверки воды до ответа.
            assert(!state.webCalibStatus && !sm->searchActive());
            assert(cmd(Cmd::DIALOG_YES) == Reply::SHOW_PROCESS_SCREEN);
            engine.update();
            assert(engine.currentStage == Stage::RAZGON && powered());
        } else {
            // Команда создана в ожидании, а исполняется уже после запуска.
            CommandMessage delayed(Cmd::IDENTIFY_TANK, 0);
            assert(cmd(start) == Reply::SHOW_WATER_TEST);
            engine.update();
            if (mode != "water") {
                cmd(Cmd::DIALOG_YES);
                engine.update();
                if (mode == "cool" || mode == "ended") cmd(Cmd::STOP_PROCESS);
                if (mode == "ended") {
                    cmd(Cmd::NEXT_STAGE);
                    engine.update();
                    assert(!engine.processRunning && !powered());
                    assert(cmd(Cmd::IDENTIFY_TSAR) == Reply::OK && sm->isCalibrating(SENSOR_TSAR));
                    out << 1;
                    return 0;
                }
                if (mode == "take") {
                    cmd(Cmd::NEXT_STAGE);
                    engine.update();
                    cmd(Cmd::NEXT_STAGE);
                    engine.update();
                    if (rect) engine.changeStage(Stage::TELO);
                    engine.update();
                    assert(engine.currentStage == (rect ? Stage::TELO : Stage::OTBOR));
                }
            }
            const auto stage = engine.currentStage;
            const auto saved = EEPROM.bytes;
            const auto before = millis();
            engine.executeQueued(delayed);
            for (auto action : {Cmd::IDENTIFY_TSA, Cmd::IDENTIFY_TANK, Cmd::IDENTIFY_TSAR, Cmd::IDENTIFY_AQUA})
                assert(cmd(action) == Reply::ERROR_BUSY);
            menu.display();
            menu.handleSetButton();
            sm->confirmCalibrationSave(SENSOR_TSA);
            assert(!sm->searchActive() && !state.webCalibStatus && saved == EEPROM.bytes);
            tick(10000);
            for (auto channel : {SENSOR_TSA, SENSOR_AQUA, SENSOR_TSAR, SENSOR_TANK}) {
                assert(sm->isReady(channel) && sm->lastReadingMs(channel) > before);
            }
            assert(!state.sensorLoss.active && engine.currentStage == stage);
            assert(logger.count("search rejected, process active") == 6);
            if (mode == "alarm") {
                temp[0] = 95;
                tick(6000);
                assert(engine.alarmTSA_Active);
                assert(cmd(Cmd::IDENTIFY_TSA) == Reply::ERROR_BUSY);
            }
            cmd(Cmd::STOP_PROCESS);
            assert(!powered() && engine.currentStage == Stage::FINISHING_WORK);
        }
        out << 1;
        return 0;
    }

    if (test.rfind("dual.", 0) == 0) {
        // А06. Два независимых канала на общей линии. Часы и показания только стендовые.
        using Loss = SensorLossState;
        using Reply = EngineResponse;
        const string mode = test.substr(test.find_last_of('.') + 1);
        const bool take = test.find(".take.") != string::npos;
        cfg.valveuse = true;
        cfg.bodyValveNC = rect;
        cfg.bakStopTemp = 99;
        cfg.midterm = 920;
        cfg.headsManualMl = 100;
        cfg.speedGolovyBase = 50;
        cfg.headsTypeKSS = false;
        cfg.teloRefDelayMin = 0;
        cfg.valve_body_capacity = 290;
        outputs.begin(cfg.bodyValveNC);
        cmd(rect ? Cmd::START_RECT : Cmd::START_DIST);
        engine.update();
        cmd(Cmd::DIALOG_YES);
        engine.update();
        if (take) {
            cmd(Cmd::NEXT_STAGE);
            engine.update();
            cmd(Cmd::NEXT_STAGE);
            engine.update();
            if (rect) {
                // Подготовка голов проверяется отдельно. Переход к телу штатный.
                engine.changeStage(Stage::GOLOVY);
                tick(1000);
                cmd(Cmd::NEXT_STAGE);
                cmd(Cmd::DIALOG_YES);
                engine.update();
                assert(engine.teloRefCaptured);
            }
        }
        const Stage stage = !take ? Stage::RAZGON : rect ? Stage::TELO : Stage::OTBOR;
        const auto& loss = state.sensorLoss;
        const int pair = Loss::TANK | Loss::TSA;
        const int mask = mode == "all" ? pair | Loss::AQUA | Loss::TSAR : pair;
        auto running = [&]() {
            assert(engine.currentStage == stage && !state.isPaused);
            assert(outputs.isHeaterOn() && pins.at(CONTACTOR_PIN));
            assert(outputs.isWaterValveOpen() == take);
            if (take) assert(rect ? outputs.isBodyValveCycling() : outputs.isBodyValveOpen());
        };
        auto cooling = [&]() {
            assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            assert(outputs.isWaterValveOpen() && !outputs.isBodyValveOpen());
            assert(!outputs.isBodyValveCycling() && !outputs.isHeadValveCycling());
            assert(!loss.pending && !loss.questionId);
            assert(logger.count("FINISHING: Start cooling") == 1);
        };
        running();
        logger.messages.clear();
        const bool alarm = mode == "deadline" || mode == "alarmContinue" || mode == "normal" || mode == "exact";
        if (alarm) {
            temp[0] = 95;
            tick(5000);
            assert(engine.alarmTSA_Active);
        }
        const auto since = engine.alarmStartTime;
        if (mode == "tankFirst" || mode == "tsaFirst" || mode == "added") {
            const bool tank = mode == "tankFirst";
            temp[tank ? 3 : 0] = -127;
            tick(3000);
            const int old = loss.questionId;
            assert(old && loss.pending == (tank ? Loss::TANK : Loss::TSA));
            if (mode == "added")
                assert(engine.handleCommand(Cmd::SENSOR_CONTINUE, old) == Reply::OK);
            temp[tank ? 0 : 3] = -127;
            tick(3000);
            assert(loss.questionId != old);
            assert(engine.handleCommand(Cmd::SENSOR_FINISH, old) == Reply::ERROR_INVALID_STATE);
        } else {
            temp[3] = temp[0] = -127;
            if (mode == "all") temp[1] = temp[2] = -127;
            tick(8000);
        }
        running();
        const int id = loss.questionId;
        // После ответа про TSA новый вопрос касается только добавившегося TANK.
        assert(id && loss.pending == (mode == "added" ? Loss::TANK : mask) && loss.active == mask);
        assert(state.sensorErrorMsg.find("TANK") != string::npos && state.sensorErrorMsg.find("TSA") != string::npos);
        assert(logger.count("потеря:") == (mode == "all" ? 4 : 2));
        assert(engine.alarmTSA_Active == alarm);
        if (mode == "continue" || mode == "alarmContinue") {
            assert(engine.handleCommand(Cmd::SENSOR_CONTINUE, id) == Reply::OK);
            tick(100);
            running();
            assert(!loss.pending && loss.active == pair && !loss.questionId);
            assert(logger.count("выбор: Продолжить") == 2 && logger.count("результат: сообщение подтверждено") == 2);
        }
        // При разных фазах опроса ждём новый ответ, затем один проход движка.
        auto sample = [&](int n) {
            auto& sensor = n == 0 ? data.tsa : data.tank;
            const auto old = sensor.readAt;
            for (int j = 0; j < 210 && sensor.readAt == old; ++j) tick(10);
            assert(sensor.readAt != old);
            tick(10);
        };
        if (mode == "added") {
            assert(engine.handleCommand(Cmd::SENSOR_CONTINUE, id) == Reply::OK);
            tick(200);
            running();
            assert(loss.active == pair && !loss.pending && logger.count("выбор: Продолжить") == 2);
        } else if (mode == "tankLimit") {
            // TSA ещё нет. В DIST первое подтверждение TANK на пороге должно остановить отбор.
            assert(take && !rect);
            temp[3] = 99;
            sample(3);
            sample(3);
            running();
            sample(3);
            assert(engine.currentStage == Stage::BAKSTOP && !outputs.isHeaterOn());
            assert(loss.active == Loss::TSA && loss.pending == pair && loss.questionId == id);
            tick(5100);
            cooling();
        } else if (mode == "exact") {
            // Опрос стенда раз в 2 с. Движок получает третий ответ в момент истечения VREAC.
            const auto deadline = since + cfg.emergencyTime * 60000UL;
            tick(deadline - millis() - 6010);
            temp[0] = 20;
            tick(6000);
            assert(millis() + 10 == deadline && data.isTsaValid() && !data.isTankValid());
            assert(engine.alarmTSA_Active && engine.alarmStartTime == since);
            running();
            tick(10);
            cooling();
            assert(logger.count("VREAC time elapsed") == 1);
        } else if (mode == "stop" || mode == "finish") {
            if (mode == "stop") cmd(Cmd::STOP_PROCESS);
            else assert(engine.handleCommand(Cmd::SENSOR_FINISH, id) == Reply::SHOW_PROCESS_SCREEN);
            cooling();
            tick(100);
            cooling();
            if (mode == "finish") assert(logger.count("результат: начато охлаждение") == 2);
        } else if (mode == "deadline" || mode == "alarmContinue") {
            // Не перепрыгиваем срок: проверяем последний шаг до и первый на границе.
            const auto deadline = since + cfg.emergencyTime * 60000UL;
            assert(engine.alarmTSA_Active && engine.alarmStartTime == since && deadline > millis());
            tick(deadline - millis() - 10);
            running();
            assert(engine.alarmStartTime == since && state.alarmTimerSec == 1);
            tick(10);
            cooling();
            assert(logger.count("VREAC time elapsed") == 1);
        } else if (mode == "hot") {
            // Первый горячий ответ после очистки фильтра начинает тревогу до серии 3/3.
            temp[0] = 95;
            sample(0);
            assert(engine.alarmTSA_Active && !data.isTsaValid() && loss.active == pair);
            const auto first = engine.alarmStartTime;
            temp[0] = -127;
            tick(3000);
            assert(engine.alarmTSA_Active && engine.alarmStartTime == first && loss.questionId == id);
            tick(first + cfg.emergencyTime * 60000UL - millis());
            cooling();
        } else if (mode == "wait" || mode == "continue" || mode == "all") {
            // Наблюдение действующего режима, а не допустимое время нагрева.
            tick(200000);
            running();
            assert(!engine.alarmTSA_Active && loss.active == mask);
            assert(loss.questionId == (mode == "continue" ? 0 : id));
            assert(logger.count("потеря:") == (mode == "all" ? 4 : 2));
            assert(!logger.count("восстановлен 3/3") && !logger.count("VREAC time elapsed"));
        } else {
            // При раздельном возврате каждый датчик получает свою серию и длительность.
            const bool tank = mode == "tankFirst" || mode == "tankBack";
            const int first = tank ? 3 : 0, last = tank ? 0 : 3;
            temp[first] = tank ? 23 : 20;
            for (int i = 0; i < 2; ++i) {
                sample(first);
                assert(loss.active == pair && engine.alarmTSA_Active == alarm);
            }
            sample(first);
            assert(loss.active == (tank ? Loss::TSA : Loss::TANK));
            assert(!engine.alarmTSA_Active && loss.pending == pair && loss.questionId == id);
            assert(logger.count("восстановлен 3/3") == 1);
            temp[last] = tank ? 20 : 23;
            for (int i = 0; i < 3; ++i) sample(last);
            running();
            assert(!loss.active && loss.pending == pair && loss.questionId == id);
            assert(logger.count("восстановлен 3/3") == 2 && logger.count("длительность мс=") == 2);
            // Для каждого канала сверяем время восстановления с его собственной потерей.
            for (string name : {"TANK", "TSA"}) {
                unsigned long lostAt = 0;
                int restored = 0;
                for (const auto& msg : logger.messages) {
                    if (msg.find("DS18B20 " + name + " ") != 0) continue;
                    const auto ms = std::stoul(msg.substr(msg.find("ms=") + 3));
                    if (msg.find("потеря:") != string::npos) lostAt = ms;
                    if (msg.find("восстановлен 3/3") != string::npos) {
                        assert(lostAt && ms > lostAt);
                        assert(msg.find("длительность мс=" + std::to_string(ms - lostAt)) != string::npos);
                        ++restored;
                    }
                }
                assert(restored == 1);
            }
            assert(engine.handleCommand(Cmd::SENSOR_CONTINUE, id) == Reply::OK);
            tick(100);
            assert(!loss.pending && !loss.active);
            temp[first] = -127;
            tick(3000);
            assert(loss.questionId && loss.questionId != id && loss.pending == (tank ? Loss::TANK : Loss::TSA));
            assert(logger.count("потеря:") == 3);
        }
        assert(!logger.count("пропущено событий"));
        out << 1;
        return 0;
    }

    if (test.rfind("tankDist.", 0) == 0) {
        const string mode = test.substr(test.find_last_of('.') + 1);
        const bool second = test.find(".after.") != string::npos;
        cfg.valveuse = mode != "noValve";
        if (mode == "induction") cfg.heaterType = 1;
        cfg.bodyValveNC = false; // В DIST используется нормально открытый клапан.
        cfg.midterm = 920;
        cfg.bakStopTemp = 99;
        cfg.bakstopDelaySec = 5;
        outputs.begin(cfg.bodyValveNC);
        cmd(Cmd::START_DIST);
        engine.update();
        cmd(Cmd::DIALOG_YES);
        engine.update();
        auto next = [&]() { cmd(Cmd::NEXT_STAGE); engine.update(); };
        next();
        next();
        tick(1000);
        assert(engine.currentStage == Stage::OTBOR && outputs.isHeaterOn() == (cfg.heaterType == 0));
        assert(outputs.isWaterValveOpen());
        if (cfg.valveuse) assert(outputs.isBodyValveOpen());
        if (test.find(".limit.") != string::npos) {
            // Порог может быть достигнут при отборе или во время ожидания ответа.
            if (mode == "yes" || mode == "no" || mode == "set" || mode == "rise" ||
                mode == "lost" || mode == "stale" || mode == "below") {
                next();
                tick(6000); // Дольше задержки контактора, но ещё до входа в BAKSTOP.
                assert(engine.currentStage == Stage::REPLACEMENT && !outputs.isBodyValveOpen());
            }
            logger.messages.clear();
            const auto writes = pinWrites.at(VALVE_BODY_PIN);
            if (mode == "lost") {
                temp[3] = -127;
                tick(3000);
                assert(state.sensorLoss.questionId);
                temp[3] = 100;
                tick(4000);
                assert(engine.currentStage == Stage::REPLACEMENT && !data.isTankValid());
                for (int n = 0; n < 250 && !data.isTankValid(); ++n) tick(10);
                assert(data.isTankValid());
            } else {
                data.tank.value = mode == "below" ? 98.9375f : 99;
            }
            if (mode == "stale") data.tank.readAt = millis() - 4001;
            if (mode == "yes") cmd(Cmd::DIALOG_YES);
            else if (mode == "no") cmd(Cmd::DIALOG_NO);
            else if (mode == "set") engine.handleUiSet();
            else if (mode == "skip") next();
            else engine.update();
            if (mode == "stale" || mode == "below") {
                assert(engine.currentStage == Stage::REPLACEMENT && outputs.isHeaterOn());
                assert(!outputs.isBodyValveOpen() && !logger.count("bakStop reached"));
                out << 1;
                return 0;
            }
            assert(engine.currentStage == Stage::BAKSTOP && !outputs.isHeaterOn());
            assert(outputs.isWaterValveOpen() && !engine.skipStageRequested);
            assert(pins.at(CONTACTOR_PIN) == (cfg.heaterType == 0));
            assert(!outputs.isBodyValveOpen());
            // Только команда закрытия, без краткого открытия по запоздалому «Да».
            assert(pinWrites.at(VALVE_BODY_PIN) == writes + (cfg.valveuse ? 1 : 0));
            assert(!logger.count("Resuming OTBOR") && !logger.count("midterm reached"));
            assert(logger.count("bakStop reached") == 1);
            tick(4990);
            assert(engine.currentStage == Stage::BAKSTOP);
            assert(pins.at(CONTACTOR_PIN) == (cfg.heaterType == 0));
            tick(10);
            assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            assert(outputs.isWaterValveOpen() && logger.count("Stage change: BAKSTOP") == 1);
            out << 1;
            return 0;
        }
        if (second) {
            next();
            assert(engine.currentStage == Stage::REPLACEMENT && !outputs.isBodyValveOpen());
            cmd(Cmd::DIALOG_YES);
            engine.update();
            assert(engine.currentStage == Stage::OTBOR && outputs.isBodyValveOpen());
        }
        // А17. После смены тары сравниваем TANK с точным порогом BAKSTOP.
        if (test.find(".threshold.") != string::npos) {
            cfg.bakStopTemp = std::stoi(mode);
            data.tank.value = cfg.bakStopTemp - 0.1f;
            engine.handleDistOtbor();
            assert(engine.currentStage == Stage::OTBOR && outputs.isHeaterOn());
            data.tank.value = cfg.bakStopTemp;
            engine.handleDistOtbor();
            assert(engine.currentStage == Stage::BAKSTOP && !outputs.isHeaterOn());
            assert(!outputs.isBodyValveOpen() && outputs.isWaterValveOpen());
            out << 1;
            return 0;
        }
        logger.messages.clear();
        const auto& loss = state.sensorLoss;
        if (mode == "manual") {
            // Оператор пропускает этап раньше порога при исправном TANK.
            next();
            assert(engine.currentStage == (second ? Stage::BAKSTOP : Stage::REPLACEMENT));
            assert(logger.count("skipped by operator") == 1 && !logger.count("reached."));
            out << 1;
            return 0;
        }
        if (mode == "stale") {
            data.tank.value = 100;
            data.tank.readAt = millis() - 4001;
            engine.update();
            assert(loss.active == SensorLossState::TANK && engine.currentStage == Stage::OTBOR);
            assert(outputs.isBodyValveOpen() && outputs.isHeaterOn());
            out << 1;
            return 0;
        }
        temp[3] = -127;
        if (mode == "pair") temp[0] = -127;
        tick(3000);
        const int id = loss.questionId;
        assert(id && (loss.active & SensorLossState::TANK));
        assert(engine.currentStage == Stage::OTBOR && outputs.isHeaterOn());
        assert(outputs.isWaterValveOpen() && outputs.isBodyValveOpen());
        if (mode == "stop" || mode == "finish" || mode == "alarm") {
            if (mode == "stop") cmd(Cmd::STOP_PROCESS);
            else if (mode == "finish") engine.handleCommand(Cmd::SENSOR_FINISH, id);
            else {
                data.tsa.value = 95;
                engine.update();
                assert(engine.alarmTSA_Active);
                clockms = engine.alarmStartTime + cfg.emergencyTime * 60000UL;
                data.tsa.readAt = millis();
                engine.update();
            }
            assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            assert(!outputs.isBodyValveOpen() && outputs.isWaterValveOpen() && !loss.pending);
            out << 1;
            return 0;
        }
        if (mode != "wait") {
            assert(engine.handleCommand(Cmd::SENSOR_CONTINUE, id) == EngineResponse::OK);
            tick(100);
            assert(!loss.pending && (loss.active & SensorLossState::TANK));
        }
        if (mode == "next") {
            next();
            tick(100);
            assert(!logger.count("reached.") && !logger.count("T760 0."));
            assert(logger.count("skipped by operator (TANK unavailable)") == 1);
            if (!second) {
                assert(engine.currentStage == Stage::REPLACEMENT && !outputs.isBodyValveOpen());
                cmd(Cmd::DIALOG_YES);
                tick(100);
                assert(engine.currentStage == Stage::OTBOR && outputs.isBodyValveOpen());
                assert(logger.count("OTBOR: start. TANK: --") == 1);
            } else {
                assert(engine.currentStage == Stage::BAKSTOP && !outputs.isHeaterOn());
                assert(logger.count("BAKSTOP: start. TANK: --") == 1);
            }
        } else {
            temp[3] = mode == "both" ? 100 : mode == "low" ? 80 : second ? 99 : 93;
            tick(4000);
            assert(!data.isTankValid() && engine.currentStage == Stage::OTBOR);
            if (mode == "repeat") {
                temp[3] = -127;
                tick(2000);
                temp[3] = second ? 99 : 93;
                tick(4000);
                assert(!data.isTankValid() && engine.currentStage == Stage::OTBOR);
            }
            tick(2100);
            assert(data.isTankValid() && !(loss.active & SensorLossState::TANK));
            assert(logger.count("потеря:") == (mode == "pair" ? 2 : 1));
            assert(logger.count("восстановлен 3/3") == 1 && logger.count("длительность мс=") == 1);
            if (mode == "pair") assert(loss.active == SensorLossState::TSA);
            if (mode == "wait") assert(loss.questionId == id && loss.pending == SensorLossState::TANK);
            if (mode == "both") {
                assert(engine.currentStage == Stage::BAKSTOP && !outputs.isHeaterOn());
                assert(!logger.count("midterm reached") && !logger.count("Stage change: REPLACEMENT"));
                tick(30000);
                assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            }
            if (mode == "low") assert(engine.currentStage == Stage::OTBOR && outputs.isBodyValveOpen());
            else if (mode != "both") {
                assert(engine.currentStage == (second ? Stage::BAKSTOP : Stage::REPLACEMENT));
                assert(!outputs.isBodyValveOpen() && outputs.isWaterValveOpen());
                assert(outputs.isHeaterOn() == !second);
            }
            if (mode == "repeat") assert(logger.count("сброс серии 2/3") == 1);
            if (mode != "low" && mode != "both") {
                assert(logger.count(second ? "bakStop reached." : "midterm reached.") == 1);
                if (second) {
                    assert(pins.at(CONTACTOR_PIN));
                    tick(5100);
                    assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
                }
            }
        }
        out << 1;
        return 0;
    }

    const bool restabilize = test.rfind("restab.", 0) == 0;
    if (restabilize || test.rfind("after.", 0) == 0) {
        // Входим в ТЕЛО через штатное подтверждение и сохраняем исходную пару опор.
        const string mode = test.substr(test.find_last_of('.') + 1);
        const bool shpora = test.find(".shpora.") != string::npos;
        cfg.bodyValveNC = test.find(".no.") == string::npos;
        cfg.cycleLim = shpora ? 1 : 3;
        // А17. Фиксированные условия для проверки обоих порогов.
        const bool threshold = test.find(".limits.") != string::npos;
        if (threshold) {
            cfg.speedTeloBase = 500;
            cfg.shporaCorr = 1.13f;
            cfg.minBodySpeed = mode == "floor" ? 450 : 300;
        }
        cfg.teloRefDelayMin = restabilize && mode == "delay" ? 5 : 0;
        if (restabilize) cfg.reklapTime = 1;
        cfg.speedBodyCorr = 100;
        cfg.valve_body_capacity = 290;
        cfg.headsManualMl = 100;
        cfg.speedGolovyBase = 50;
        cfg.headsTypeKSS = false;
        cfg.useHeadValve = true;
        cfg.valve_head_capacity = 220;
        cfg.delta = .06f;
        cfg.histeresis = .24f;
        cfg.shporaStabMs = 60000;
        // 500 / 1,13 ниже 450. При залёте проверка минимума не должна скрыть причину.
        if (mode == "minimum") cfg.minBodySpeed = 450;
        int base = 0, percent = 0;
        if (mode.rfind("base",0) == 0) {
            assert(sscanf(mode.c_str(), "base%d_%d", &base, &percent) == 2);
            cfg.speedTeloBase = base;
            cfg.speedBodyCorr = percent;
            cfg.minBodySpeed = 100;
            cfg.shporaCorr = 1.25f;
        }
        if (mode.rfind("speed23",0)==0 || mode.rfind("delta26",0)==0) {
            cfg.speedTeloBase=500; cfg.power=1000;
            cfg.shporaCorr=1.25f; cfg.minBodySpeed=300;
        }
        outputs.begin(cfg.bodyValveNC);
        cmd(Cmd::START_RECT);
        engine.update();
        cmd(Cmd::DIALOG_YES);
        engine.update();
        engine.changeStage(Stage::GOLOVY);
        tick(1000);
        cmd(Cmd::NEXT_STAGE);
        cmd(Cmd::DIALOG_YES);
        engine.update();
        if (cfg.teloRefDelayMin) tick(300010);
        assert(engine.currentStage == Stage::TELO && engine.teloRefCaptured && engine.teloBmeReferenceCaptured);
        // Один цикл с двумя разными клапанами. Метод берём из журнала движка.
        if (mode == "cycleMethod") {
            out << logger.count("TELO Start. Method: SPORA") << "/" << logger.count("TELO Start. Method: STANDARD");
            return 0;
        }
        const float ref = engine.rtsarM, pressure = engine.adPressM;
        const auto& loss = state.sensorLoss;
        auto taking = [&]() {
            return cfg.bodyValveNC ? outputs.isBodyValveCycling() : outputs.isBodyValveOpen();
        };
        auto unchanged = [&]() {
            assert(engine.rtsarM == ref && engine.adPressM == pressure);
            assert(engine.teloRefCaptured && engine.teloBmeReferenceCaptured);
            assert(logger.count("TELO: Reference captured") == 1);
        };
        // Отличаем новое измерение с тем же числом от очередного прохода loop.
        auto freshTsar=[&]() { ++clockms; data.tsar.readAt=millis(); };
        if (mode.rfind("delta26",0)==0) {
            const int n=std::stoi(mode.substr(7));
            cfg.shporaCorr=1.25f;cfg.minBodySpeed=100;
            engine.lastShporaAdjustTime=millis()-60000;
            auto sample=[&](float rise) {
                freshTsar();data.tsar.value=ref+rise;
                engine.handleTelo();engine.updateRectWebInfo();
            };
            auto check=[&](int count) {
                assert(engine.shporaReductionCount==count && logger.count("Delta breach")==count);
            };
            sample(.10f);check(0);
            for (int i=0;i<25;i++) engine.handleTelo();
            check(0);
            if (n==0) { sample(.03f);sample(.11f);check(0); }
            if (n==1 || n==2) { sample(n==1?.11f:.10f);check(1); }
            if (n==3) {
                data.tsar.status=SensorStatus::OFF;engine.handleTelo();
                data.tsar.status=SensorStatus::OK;sample(.10f);check(0);sample(.10f);check(1);
            }
            if (n==4) {
                sample(.10f);check(1);
                clockms+=60000;engine.handleTelo();check(1);
                sample(.10f);check(1);sample(.10f);check(2);
                assert(std::abs(state.bodySpeed-320)<.01f);
            }
            if (n==5) {
                sample(.25f);check(0);assert(engine.currentStage==Stage::FINISHING_WORK && !powered());
            }
            if (n==6) {
                engine.lastShporaAdjustTime=millis()-59998;
                sample(.10f);check(0);
                ++clockms;engine.handleTelo();check(1);
                engine.handleTelo();check(1);
            }
            if (n==7) {
                cfg.cycleLim=3;sample(0);cfg.cycleLim=1;sample(.1f);check(0);sample(.1f);check(1);
            }
            if (n>=8) {
                sample(.1f);check(1);
                assert(std::abs(state.bodySpeed-400)<.01f);
                cfg.cycleLim=3;sample(0);assert(state.bodySpeed==500);
                for (int k=0;k<(n==11?2:1);k++) {
                    sample(.30f);assert(engine.currentStage==Stage::NASEBYA);
                    const float old=engine.bodyVolDone;
                    clockms+=65000;freshTsar();data.tsar.value=ref;
                    engine.skipStageRequested=true;engine.handleNasebya();
                    assert(engine.currentStage==Stage::TELO);
                    if (n==9) cfg.speedTeloBase=700;
                    if (n==10) { cfg.power=1400;cfg.speedBodyCorr=80; }
                    sample(0);unchanged();check(1);
                    assert(std::abs(engine.bodyVolDone-old)<.001f);
                    assert(std::abs(state.bodySpeed-(n==9?700:n==10?560:500))<.01f);
                }
                cfg.cycleLim=1;sample(0);check(1);
                const float expected=n==9?560:n==10?448:400;
                assert(std::abs(state.bodySpeed-expected)<.01f);
                if (n==12) {
                    cmd(Cmd::STOP_PROCESS);clockms=engine.stageStartTime+300000;
                    engine.handleFinishingWork();
                    tick(10000); // После скачка времени нужен свежий опрос всех датчиков.
                    assert(cmd(Cmd::START_RECT)==EngineResponse::SHOW_WATER_TEST);
                    assert(!engine.shporaReductionCount && engine.shporaFraction==1 && !engine.deltaSamples);
                }
            }
            out<<1;return 0;
        }
        // А24. Ожидания заданы по исходной таблице, независимо от формулы прошивки.
        if (mode.rfind("pulse24",0)==0) {
            const int n=std::stoi(mode.substr(7));
            struct Case { int power,corr,cap,minOpen,requested,current,closed,limit; };
            const Case cases[]={
                {3500,100,100,100,1750,1750,243,0},{6000,100,100,100,3000,3000,100,0},
                {6100,100,100,100,3050,3000,100,2},{6000,160,100,100,4800,3000,100,2},
                {6000,160,100,50,4800,2000,100,2},{6000,160,100,200,4800,4000,100,2},
                {6000,160,100,400,4800,4800,100,0},{6000,160,100,2000,4800,4800,500,0},
                {3500,100,50,100,1750,1500,100,2},{6000,200,100,2000,6000,5400,222,2},
                {1000,10,1000,100,50,60,99900,1},{1000,12,1000,100,60,60,99900,0},
                {1000,15,1000,100,75,75,79900,0},{1000,0,100,100,0,0,0,3},
                {1000,100,0,100,500,0,0,4}
            };
            const Case c=cases[n];
            cfg.speedTeloBase=500; cfg.power=c.power;cfg.speedBodyCorr=c.corr;
            cfg.valve_body_capacity=c.cap;cfg.minOpenTime=c.minOpen;cfg.minBodySpeed=300;
            auto run=[&](unsigned long ms) { clockms+=ms; engine.handleTelo(); engine.updateRectWebInfo(); };
            const auto before=engine.bodyVolDone;
            run(0);
            if (shpora && n==10) {
                assert(engine.currentStage==Stage::FINISHING_WORK && !outputs.isBodyValveCycling());
                out<<1;return 0;
            }
            assert(state.bodyLimit==c.limit && std::abs(state.bodySpeedCalc-c.requested)<.01f);
            assert(std::abs(state.bodySpeed-c.current)<.01f);
            if (c.current) {
                assert(outputs.isBodyValveCycling() && outputs.bodyValveOpenMs==c.minOpen && outputs.bodyValveCloseMs==c.closed);
                const float left=cfg.asVolume*.85f-engine.headsVolDone-before;
                assert(std::abs(state.rectTimeRemaining-int(left*3600/c.current))<=1);
            } else assert(!outputs.isBodyValveCycling() && !outputs.isBodyValveOpen() && outputs.isHeadValveCycling());
            run(360000);
            assert(std::abs(engine.bodyVolDone-before-c.current*.1f)<.01f);
            assert(logger.count("TELO: pulse ")==(c.limit?1:0));
            cfg.power=1000;cfg.speedBodyCorr=100;cfg.valve_body_capacity=100;
            run(36000);
            assert(!state.bodyLimit && state.bodySpeed==500 && outputs.isBodyValveCycling());
            assert(std::abs(engine.bodyVolDone-before-c.current*.11f)<.01f);
            out<<1;return 0;
        }
        // А23. Два разных интервала вокруг смены команды. Прежний объём сохраняется.
        if (mode.rfind("speed23",0)==0) {
            const int n=std::stoi(mode.substr(7));
            auto step=[&](unsigned long ms) {
                clockms+=ms;
                engine.handleTelo();
                engine.updateRectWebInfo();
            };
            assert(std::abs(state.bodySpeed-500)<.01f);
            if (shpora) {
                engine.lastShporaAdjustTime=millis()-60000;
                data.tsar.value=ref+.10f;
                freshTsar(); step(0);assert(!engine.shporaReductionCount);
                freshTsar(); step(0);
                assert(std::abs(state.bodySpeed-400)<.01f);
                data.tsar.value=ref;
            }
            if (n==3) { cfg.speedTeloBase=700; step(0); }
            const float previous=(n==3?700.f:500.f)*(shpora?.8f:1.f);
            const float before=engine.bodyVolDone;
            if (n==0) cfg.speedTeloBase=700;
            if (n==1) cfg.power=1400;
            if (n==2 || n==3) cfg.speedBodyCorr=80;
            if (n==4) cfg.cycleLim=shpora?3:1;
            if (n==5) cfg.speedBodyCorr=75;
            if (n==6) cfg.speedBodyCorr=74;
            step(12000);
            const float atChange=before+previous/300;
            assert(std::abs(engine.bodyVolDone-atChange)<.001f);
            if (n==6) {
                assert(engine.currentStage==Stage::FINISHING_WORK && logger.count("Min actual speed")==1);
                out<<1; return 0;
            }
            const float initial[]={700,700,400,560,500,375};
            const float reduced[]={560,560,320,448,500,300};
            const float actual=shpora?reduced[n]:initial[n];
            assert(engine.currentStage==Stage::TELO && taking());
            assert(std::abs(state.bodySpeedCalc-initial[n])<.01f && std::abs(state.bodySpeed-actual)<.01f);
            int open,closed;
            engine.calcValveTiming(actual,cfg.valve_body_capacity,open,closed);
            assert(outputs.bodyValveOpenMs==open && outputs.bodyValveCloseMs==closed);
            step(18000);
            assert(std::abs(engine.bodyVolDone-atChange-actual/200)<.001f);
            const float left=cfg.asVolume*.85f-engine.headsVolDone-engine.bodyVolDone;
            assert(std::abs(state.rectTimeRemaining-int(left*3600/actual))<=1);
            out<<1; return 0;
        }
        // Обе скорости, прогноз и реально заданные импульсы при разных базах.
        if (base) {
            const float target = base * percent / 100.f;
            auto verify = [&](float initial, float actual) {
                int open, closed;
                engine.calcValveTiming(actual, cfg.valve_body_capacity, open, closed);
                assert(outputs.bodyValveOpenMs == open && outputs.bodyValveCloseMs == closed);
                assert(std::abs(state.bodySpeedCalc - initial) < .01f && std::abs(state.bodySpeed - actual) < .01f);
                const float left = cfg.asVolume * .85f - engine.headsVolDone - engine.bodyVolDone;
                assert(std::abs(state.rectTimeRemaining - int(left / actual * 3600)) <= 1);
            };
            verify(target, target);
            assert(logger.count("Initial Speed: " + std::to_string(target) + "ml/h") == 1);
            const float before = engine.bodyVolDone;
            engine.lastVolCalcTime = millis() - 3600000;
            engine.handleTelo();
            assert(std::abs(engine.bodyVolDone - before - target) < .01f);
            if (base == 500 && percent == 100) {
                if (shpora) {
                    engine.lastShporaAdjustTime = millis() - 60000;
                    data.tsar.value = ref + .1f;
                    freshTsar();engine.handleTelo();assert(!engine.shporaReductionCount);
                    freshTsar();engine.handleTelo();
                    engine.updateRectWebInfo();
                    verify(500,400);
                }
                data.tsar.value = ref;
                for (int power : {1000,1400}) {
                    cfg.speedTeloBase = power == 1000 ? 700 : 500;
                    cfg.power = power;
                    engine.handleTelo();
                    engine.updateRectWebInfo();
                    verify(700,shpora ? 560 : 700);
                }
                cfg.cycleLim = shpora ? 3 : 1;
                engine.handleTelo();
                engine.updateRectWebInfo();
                verify(700,700);
                assert(std::abs(engine.bodyVolDone - before - target) < .01f);
            }
            out << 1; return 0;
        }
        // А17. Вводим показание непосредственно в обработчик без округления датчиком.
        if (threshold) {
            engine.rtsarM = 78.0f;
            data.pressure = pressure;
            engine.lastShporaAdjustTime = millis() - (mode.find("early") == 0 ? 59000 : 60000);
            logger.messages.clear();
            // Независимое ожидание до границы, затем ровно одно снижение.
            if (mode.rfind("press",0) == 0 && mode != "pressure") {
                const int coef = std::stoi(mode.substr(5));
                cfg.pressureCoeff = coef / 1000.f;
                data.pressure = engine.adPressM + 10;
                data.tsar.value = 78.24f;
                engine.handleTelo();
                assert(engine.currentStage == Stage::TELO && !engine.shporaReductionCount);
                assert(std::abs(state.pressureCorrection - coef / 100.f) < .0001f);
                engine.teloBmeReferenceCaptured = false;
                data.tsar.value = 78;
                engine.handleTelo();
                assert(state.pressureCorrection == 0);
                out << 1; return 0;
            }
            if (mode.rfind("timer", 0) == 0) {
                int ms, factor;
                assert(sscanf(mode.c_str(), "timer%d_%d", &ms, &factor) == 2);
                cfg.shporaCorr = factor / 100.f;
                cfg.shporaStabMs = ms;
                const int delayMs = ms ? ms : 60000;
                const float divisor = factor ? factor / 100.f : 1.13f;
                data.tsar.value = 78.10f;
                freshTsar();
                engine.lastShporaAdjustTime = millis() - (delayMs - 1);
                engine.handleTelo();
                assert(!engine.shporaReductionCount);
                freshTsar();
                engine.handleTelo();
                assert(engine.shporaReductionCount == 1);
                engine.handleTelo();
                assert(engine.shporaReductionCount == 1 && logger.count("Delta breach") == 1);
                assert(std::abs(engine.speedShpora - 500.f / divisor) < .01f);
                assert(engine.currentStage == Stage::TELO && taking());
                out << 1; return 0;
            }
            const bool reduce = mode == "reduce";
            const bool floor = mode == "floor";
            const int closeBefore = outputs.bodyValveCloseMs;
            if (mode == "pressure") {
                data.pressure += 10;
                cfg.pressureCoeff = 0.03f;
            }
            // При росте давления прежние 78,24 уже ниже скорректированного HISTER.
            if (mode == "pressure") {
                data.tsar.value = 78.24f;
                engine.handleTelo();
                assert(engine.currentStage == Stage::TELO && !engine.shporaReductionCount);
            }
            data.tsar.value = reduce || floor ? 78.06f : mode == "pressure" ? 78.55f :
                mode.find("Above") != string::npos ? 78.40f : 78.24f;
            if (reduce || floor) {
                freshTsar();engine.handleTelo();
                assert(!engine.shporaReductionCount && engine.currentStage==Stage::TELO);
                freshTsar();
            }
            engine.handleTelo();
            if (reduce) {
                assert(engine.currentStage == Stage::TELO && taking());
                assert(std::abs(engine.speedShpora - 500.f / 1.13f) < .01f);
                assert(outputs.bodyValveCloseMs > closeBefore);
                data.tsar.value = 78.24f;
                engine.handleTelo();
            }
            assert(engine.currentStage == Stage::FINISHING_WORK && !taking());
            assert(engine.shporaReductionCount == (reduce ? 1 : 0));
            assert(logger.count("Delta breach") == (reduce ? 1 : 0));
            assert(logger.count("HYSTERESIS BREACH") == (floor ? 0 : 1));
            assert(logger.count("Next reduction would drop") == (floor ? 1 : 0));
            if (!reduce) assert(outputs.bodyValveCloseMs == closeBefore);
            out << 1; return 0;
        }
        // А17. Смена метода не изменяет настройки температур.
        if (test.find(".switch.") != string::npos) {
            const bool valve = test.find(".valve.") != string::npos;
            const bool keep = mode == "keep";
            const bool nextShpora = valve || keep || mode == "profile" ? shpora : !shpora;
            if (mode == "lcd") {
                RectSetupMenu rectMenu(&lcd, &configManager);
                editItem(rectMenu, valve ? 7 : 2, valve ? 1 : shpora ? 2 : -2, false);
            } else if (!keep) {
                const String payload = valve ? R"({"bodyValveNC":false})" :
                    shpora ? R"({"cycleLim":3})" : R"({"cycleLim":1})";
                if (mode == "profile") {
                    profileRequest(&http, payload);
                    assert(http.code == 409 && cfg.bodyValveNC && cfg.cycleLim == (shpora ? 1 : 3));
                }
                else {
                    http.body = payload;
                    settingsRequest(&http, [](){});
                }
                if (mode != "profile") assert(http.code == (valve ? 409 : 200));
            }
            if (valve) {
                // В1. Тип и выбранный метод сохраняются при отклонённой правке.
                assert(cfg.bodyValveNC && cfg.cycleLim==1);
            }
            engine.update();
            assert(engine.currentStage == Stage::TELO && cfg.histeresis == .24f && cfg.delta == .06f);
            assert(state.bodyMethodName == (nextShpora ? "Шпора" : "Стандарт"));
            assert(outputs.bodyIsNC() == cfg.bodyValveNC && taking());
            data.tsar.value = ref + .40f;
            engine.update();
            assert(engine.currentStage == (nextShpora ? Stage::FINISHING_WORK : Stage::NASEBYA));
            out << 1; return 0;
        }
        // К моменту восстановления минимальный интервал между снижениями истёк.
        tick(60000);
        assert(taking() && !engine.shporaReductionCount);
        if (restabilize) {
            // В повторную стабилизацию входит сам движок по превышению HISTER.
            const auto originalTimer = engine.teloRefTimerStart;
            data.tsar.value = ref + 1;
            engine.update();
            assert(engine.currentStage == Stage::NASEBYA && engine.counter == 1);
            const float volume = engine.bodyVolDone;
            const auto start = engine.stageStartTime;
            auto closed = [&]() {
                assert(!taking() && !outputs.isHeadValveCycling() && !outputs.isHeadValveOpen());
                assert(engine.bodyVolDone == volume && volume > 0);
            };
            temp[2] = -127;
            tick(3000);
            const int id = loss.questionId;
            assert(id && loss.active == SensorLossState::TSAR && outputs.isWaterValveOpen());
            closed();
            unchanged();
            if (mode == "stop" || mode == "finish" || mode == "alarm") {
                if (mode == "stop") cmd(Cmd::STOP_PROCESS);
                else if (mode == "finish") engine.handleCommand(Cmd::SENSOR_FINISH, id);
                else {
                    data.tsa.value = 95;
                    engine.update();
                    assert(engine.alarmTSA_Active);
                    clockms = engine.alarmStartTime + cfg.emergencyTime * 60000UL;
                    data.tsa.readAt = millis();
                    engine.update();
                }
                assert(engine.currentStage == Stage::FINISHING_WORK && !powered() && !loss.pending);
                closed();
                assert(!logger.count("Resuming TELO"));
                out << 1;
                return 0;
            }
            if (mode != "wait")
                assert(engine.handleCommand(Cmd::SENSOR_CONTINUE, id) == EngineResponse::OK);
            if (mode == "skip")
                assert(cmd(Cmd::NEXT_STAGE) == EngineResponse::ERROR_INVALID_STATE);
            const bool early = mode == "early" || mode == "skip" || mode == "force";
            if (!early) {
                tick(60000);
                assert(engine.currentStage == Stage::NASEBYA && !engine.skipStageRequested);
                assert(logger.count("blocked: TSAR") == 1 && !logger.count("Resuming TELO"));
                closed();
                unchanged();
            }
            // Ни старое число, ни первые два ответа не дают разрешения на отбор.
            if (mode == "pressure") pressurePa += 200;
            temp[2] = ref + ((mode == "high" || mode == "force") ? 1.f : .125f);
            tick(4000);
            assert(!data.isTsarValid() && engine.currentStage == Stage::NASEBYA);
            closed();
            // Останавливаемся на первом проходе движка после третьего замера.
            for (int n = 0; n < 250 && !data.isTsarValid(); ++n) tick(10);
            tick(10);
            assert(data.isTsarValid() && logger.count("восстановлен 3/3") == 1);
            assert(logger.count("потеря:") == 1 && logger.count("длительность мс=") == 1);
            if (early) {
                assert(engine.currentStage == Stage::NASEBYA && !engine.skipStageRequested);
                closed();
                if (mode == "force") {
                    cmd(Cmd::NEXT_STAGE);
                    engine.update();
                    assert(engine.currentStage == Stage::TELO && logger.count("forced by operator") == 1);
                    assert(!logger.count("TSAR normalized"));
                    out << 1;
                    return 0;
                }
                tick(60000 - (millis() - start) - 10);
                assert(engine.currentStage == Stage::NASEBYA);
                closed();
                tick(20);
            }
            if (mode == "high") {
                assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
                assert(logger.count("TSAR still high after stabilization") == 1);
                closed();
            } else {
                assert(engine.currentStage == Stage::TELO && millis() == engine.stageStartTime);
                assert(engine.bodyVolDone == volume);
                tick(10);
                assert(engine.currentStage == Stage::TELO && taking() && engine.counter == 1);
                assert(engine.bodyVolDone >= volume && engine.bodyVolDone - volume < .003f);
                assert(logger.count("TSAR normalized") == 1);
                if (mode == "wait") assert(loss.questionId == id && !loss.active);
            }
            if (mode == "threshold") {
                // Выше исходного HISTER, но ниже порога, сдвинутого новой опорой.
                temp[2] = ref + .3125f;
                tick(5000);
                out << (engine.currentStage == Stage::NASEBYA && engine.counter == 2);
                return 0;
            }
            if (mode == "twice") {
                temp[2] = ref + 1;
                tick(5000);
                assert(engine.currentStage == Stage::NASEBYA && engine.counter == 2);
                const float secondVolume = engine.bodyVolDone;
                temp[2] = ref - .125f;
                tick(50000);
                assert(engine.bodyVolDone == secondVolume && !taking());
                for (int n = 0; n < 1100 && engine.currentStage == Stage::NASEBYA; ++n) tick(10);
                assert(engine.currentStage == Stage::TELO && engine.bodyVolDone == secondVolume);
                tick(10);
                assert(taking());
            }
            if (mode == "twice" || mode == "zero" || mode == "delay" || mode == "pressure") {
                if (mode == "pressure") assert(data.pressure > pressure + 1);
                // А26: исходная опора должна оставаться готовой без нового отсчёта.
                out << (engine.teloRefCaptured && engine.teloBmeReferenceCaptured &&
                        engine.rtsarM == ref && engine.adPressM == pressure &&
                        engine.teloRefTimerStart == originalTimer && logger.count("TELO: Reference captured") == 1);
            } else out << 1;
            return 0;
        }
        const float before = engine.bodyVolDone;
        if (mode == "stale") {
            data.tsar.value = ref + 1;
            data.tsar.readAt = millis() - 4001;
            engine.update();
            assert(loss.active & SensorLossState::TSAR);
            assert(taking() && engine.currentStage == Stage::TELO && !engine.shporaReductionCount);
            unchanged();
            out << 1;
            return 0;
        }
        temp[2] = -127;
        if (mode == "pair") temp[3] = -127;
        tick(3000);
        const int id = loss.questionId;
        assert(id && (loss.active & SensorLossState::TSAR));
        assert(engine.currentStage == Stage::TELO && taking() && !state.isPaused);
        assert(engine.bodyVolDone > before && !engine.counter && !engine.shporaReductionCount);
        unchanged();
        if (mode == "stop" || mode == "finish" || mode == "next" || mode == "alarm") {
            if (mode == "stop") cmd(Cmd::STOP_PROCESS);
            else if (mode == "finish") engine.handleCommand(Cmd::SENSOR_FINISH, id);
            else if (mode == "next") cmd(Cmd::NEXT_STAGE);
            else {
                data.tsa.value = 95;
                engine.update();
                assert(engine.alarmTSA_Active);
                clockms = engine.alarmStartTime + cfg.emergencyTime * 60000UL;
                data.tsa.readAt = millis();
                engine.update();
            }
            assert(engine.currentStage == Stage::FINISHING_WORK && !powered() && !taking());
            assert(!outputs.isHeadValveCycling() && !loss.pending);
            assert(!logger.count("HYSTERESIS BREACH") && !logger.count("Delta breach"));
            out << 1;
            return 0;
        }
        if (mode != "wait") {
            assert(engine.handleCommand(Cmd::SENSOR_CONTINUE, id) == EngineResponse::OK);
            assert(!loss.pending && (loss.active & SensorLossState::TSAR));
        }
        // Сильное превышение, только DELTA или возврат ниже обоих порогов.
        const bool high = mode == "high" || mode == "priority" || mode == "minimum";
        temp[2] = ref + (high ? 1.f : mode == "delta" || mode == "first" ? .125f : -.125f);
        tick(4000);
        assert(!data.isTsarValid() && taking() && engine.currentStage == Stage::TELO);
        assert(!engine.shporaReductionCount && !engine.counter);
        unchanged();
        tick(2010);
        assert(data.isTsarValid() && !(loss.active & SensorLossState::TSAR));
        unchanged();
        assert(logger.count("восстановлен 3/3") == 1 && logger.count("длительность мс=") == 1);
        assert(logger.count("потеря:") == (mode == "pair" ? 2 : 1));
        if (mode == "pair") assert(loss.active == SensorLossState::TANK);
        if (mode == "wait") assert(loss.questionId == id && loss.pending == SensorLossState::TSAR);
        if (mode == "minimum") {
            assert(engine.currentStage == Stage::FINISHING_WORK && !powered() && !taking());
            out << logger.count("HYSTERESIS BREACH") << "/" << logger.count("Next reduction would drop");
            return 0;
        }
        if (high) {
            assert(engine.currentStage == (shpora ? Stage::FINISHING_WORK : Stage::NASEBYA));
            assert(!taking() && !outputs.isHeadValveCycling() && logger.count("HYSTERESIS BREACH") == 1);
            if (shpora) assert(!powered());
            else assert(engine.counter == 1);
        } else {
            assert(engine.currentStage == Stage::TELO && taking() && !engine.counter);
            if (mode == "delta") {
                tick(2000); // Второе свежее подтверждение после восстановления.
                assert(engine.shporaReductionCount == (shpora ? 1 : 0));
            } else if (mode != "first") assert(!engine.shporaReductionCount);
        }
        if (mode == "repeat") {
            temp[2] = -127;
            tick(3000);
            assert(loss.questionId && loss.questionId != id && taking());
            assert(engine.handleCommand(Cmd::SENSOR_FINISH, id) == EngineResponse::ERROR_INVALID_STATE);
            temp[2] = ref;
            tick(7000);
            assert(data.isTsarValid() && engine.currentStage == Stage::TELO);
            assert(logger.count("потеря:") == 2 && logger.count("восстановлен 3/3") == 2);
            assert(logger.count("длительность мс=") == 2);
            unchanged();
        }
        if (mode == "first" || mode == "priority") {
            out << engine.shporaReductionCount << "/" << logger.count("Delta breach");
        } else out << 1;
        return 0;
    }

    if (test.rfind("ref.", 0) == 0) {
        // Один и тот же отказ на трёх штатных конфигурациях отбора.
        const auto mode = test.substr(test.find_last_of('.') + 1);
        cfg.bodyValveNC = test.find(".no.") == string::npos;
        cfg.cycleLim = test.find(".shpora.") == string::npos ? 3 : 1;
        cfg.teloRefDelayMin = 1;
        cfg.speedBodyCorr = 100;
        cfg.valve_body_capacity = 290;
        cfg.headsManualMl = 100;
        cfg.speedGolovyBase = 50;
        cfg.headsTypeKSS = false;
        cfg.useHeadValve = true;
        cfg.valve_head_capacity = 220;
        outputs.begin(cfg.bodyValveNC);
        cmd(Cmd::START_RECT);
        engine.update();
        cmd(Cmd::DIALOG_YES);
        engine.update();
        engine.changeStage(Stage::GOLOVY);
        tick(1000);
        cmd(Cmd::NEXT_STAGE);
        cmd(Cmd::DIALOG_YES);
        engine.update();
        assert(engine.currentStage == Stage::TELO && !engine.teloRefCaptured);
        const auto start = engine.teloRefTimerStart;
        if (mode == "shorter" || mode == "longer") {
            cfg.teloRefDelayMin = mode == "shorter" ? 0 : 60;
            clockms = start + 59999;
            data.tsar.readAt = millis();
            engine.handleTelo();
            assert(!engine.teloRefCaptured);
            ++clockms;
            engine.handleTelo();
            assert(engine.teloRefCaptured);
            const float ref = engine.rtsarM;
            cfg.teloRefDelayMin = 5;
            data.tsar.value -= .125f;
            engine.handleTelo();
            assert(engine.rtsarM == ref && logger.count("TELO: Reference captured") == 1);
            out << 1; return 0;
        }
        const auto& loss = state.sensorLoss;
        auto taking = [&]() {
            return cfg.bodyValveNC ? outputs.isBodyValveCycling() : outputs.isBodyValveOpen();
        };
        assert(taking());
        logger.messages.clear();
        if (mode == "brief") {
            // Связь вернулась раньше таймера. Вопрос остаётся, а задержка не сокращается.
            temp[2] = -127;
            tick(3000);
            const int question = loss.questionId;
            assert(question && taking());
            temp[2] = 24;
            tick(7000);
            assert(data.isTsarValid() && !loss.active && loss.questionId == question);
            tick(49990);
            assert(!engine.teloRefCaptured && taking());
            tick(10);
            assert(engine.teloRefCaptured && loss.questionId == question);
            assert(logger.count("потеря:") == 1 && logger.count("восстановлен 3/3") == 1);
            assert(logger.count("TELO: Reference captured") == 1);
            out << 1;
            return 0;
        }
        if (mode == "deadline" || mode == "stopAt" || mode == "alarmAt" || mode == "stale") {
            // Подставляем состояние на входе того самого прохода, когда истекает задержка.
            if (mode == "alarmAt") {
                cfg.emergencyTime = 1;
                data.tsa.value = 95;
                engine.update();
                assert(engine.alarmTSA_Active && engine.alarmStartTime == start);
            }
            clockms = start + 60000;
            data.tank.readAt = data.aqua.readAt = data.tsa.readAt = millis();
            if (mode != "stale") {
                data.tsar.readAt = millis();
                data.tsar.status = SensorStatus::OFF; // Старое число остаётся в памяти.
            }
            if (mode == "stopAt") cmd(Cmd::STOP_PROCESS);
            engine.update();
            assert(!engine.teloRefCaptured && !engine.teloBmeReferenceCaptured);
            assert(!logger.count("TELO: Reference captured"));
            if (mode == "stopAt" || mode == "alarmAt") {
                assert(engine.currentStage == Stage::FINISHING_WORK && !powered() && !taking());
            } else {
                assert(engine.currentStage == Stage::TELO && taking());
                assert(loss.pending & SensorLossState::TSAR);
            }
            out << 1;
            return 0;
        }
        tick(56000);
        const auto volume = engine.bodyVolDone;
        temp[2] = -127;
        if (mode == "pair") temp[3] = -127;
        tick(3000);
        const int id = loss.questionId;
        assert(id && (loss.active & SensorLossState::TSAR));
        assert(!engine.teloRefCaptured && !engine.teloBmeReferenceCaptured);
        assert(taking() && engine.bodyVolDone > volume && !state.isPaused);
        if (mode == "continue" || mode == "pair") {
            assert(engine.handleCommand(Cmd::SENSOR_CONTINUE, id) == EngineResponse::OK);
            assert(!loss.pending && (loss.active & SensorLossState::TSAR));
        }
        tick(1000);
        assert(millis() - start == 60000 && engine.currentStage == Stage::TELO);
        assert(!engine.teloRefCaptured && !engine.teloBmeReferenceCaptured && taking());
        assert(!logger.count("TELO: Reference captured"));
        assert(logger.count("потеря:") == (mode == "pair" ? 2 : 1));
        if (mode == "finish" || mode == "stop" || mode == "alarm") {
            if (mode == "stop") cmd(Cmd::STOP_PROCESS);
            else if (mode == "finish") engine.handleCommand(Cmd::SENSOR_FINISH, id);
            else {
                data.tsa.value = 95;
                engine.update();
                assert(engine.alarmTSA_Active);
                clockms = engine.alarmStartTime + cfg.emergencyTime * 60000UL;
                data.tsa.readAt = millis();
                engine.update();
            }
            assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            assert(!taking() && !outputs.isHeadValveCycling() && !loss.pending);
            assert(!engine.teloRefCaptured && !logger.count("TELO: Reference captured"));
        } else {
            // Два новых измерения не дают права записать опору. Повторный сбой обнуляет серию.
            temp[2] = 24;
            tick(4000);
            assert(!data.isTsarValid() && !engine.teloRefCaptured && !engine.teloBmeReferenceCaptured);
            if (mode == "repeat") {
                temp[2] = -127;
                tick(2000);
                temp[2] = 24;
                tick(4000);
                assert(!engine.teloRefCaptured && !data.isTsarValid());
            }
            tick(2000);
            // В конце шага датчик уже обновлён. Движок читает его на следующем обороте.
            assert(data.isTsarValid() && !engine.teloRefCaptured);
            tick(10);
            assert(data.isTsarValid() && engine.teloRefCaptured && engine.teloBmeReferenceCaptured);
            assert(engine.rtsarM == data.tsar.value && engine.adPressM == data.pressure);
            assert(taking() && engine.currentStage == Stage::TELO);
            assert(logger.count("восстановлен 3/3") == 1 && logger.count("длительность мс=") == 1);
            assert(logger.count("TELO: Reference captured") == 1);
            if (mode == "pair") assert(loss.active == SensorLossState::TANK);
            if (mode == "wait" || mode == "repeat") {
                assert(loss.questionId == id && loss.pending == SensorLossState::TSAR);
                assert(engine.handleCommand(Cmd::SENSOR_CONTINUE, id) == EngineResponse::OK);
            }
            tick(2000);
            assert(logger.count("выбор: Продолжить") == (mode == "pair" ? 2 : 1));
            assert(logger.count("TELO: Reference captured") == 1);
        }
        out << 1;
        return 0;
    }
    if (test.rfind("entry.", 0) == 0) {
        const string mode = test.substr(6);
        cfg.teloRefDelayMin = 0;
        cfg.reklapTime = 3;
        cfg.useHeadValve = true;
        cfg.valve_head_capacity = 120;
        cfg.headsManualMl = 1;
        cfg.speedGolovyBase = 360;
        cfg.speedHeadCorr = 100;
        cfg.headsTypeKSS = false;
        cmd(rect ? Cmd::START_RECT : Cmd::START_DIST);
        engine.update();
        cmd(Cmd::DIALOG_YES);
        engine.update();
        if (mode == "delay" || mode == "zero") {
            cfg.teloRefDelayMin = mode == "delay" ? 1 : 0;
            engine.changeStage(Stage::GOLOVY_OK);
            cmd(Cmd::DIALOG_YES);
            if (mode == "delay") { engine.update(); clockms += 60000; }
            data.tsar.status = SensorStatus::OFF;
            engine.update();
            assert(!engine.teloRefCaptured && !engine.teloBmeReferenceCaptured);
            assert(!logger.count("TELO: Reference captured"));
        } else if (mode == "closed" || mode == "alarm") {
            engine.changeStage(Stage::GOLOVY);
            tick(11000);
            assert(engine.currentStage == Stage::GOLOVY_OK);
            if (mode == "closed") {
                outputs.stopValveCycling();
                outputs.closeHeadValve();
                outputs.closeBodyValve();
                const auto before = engine.headsVolDone;
                tick(10000);
                assert(engine.headsVolDone == before);
                outputs.startHeadValveCycling(100, 1900);
                tick(1000);
                assert(fabs(engine.headsVolDone - before - .1) < .002);
            } else {
                data.tsar.status = SensorStatus::OFF;
                data.tsa.value = 95;
                engine.update();
                assert(engine.alarmTSA_Active);
                clockms = engine.alarmStartTime + cfg.emergencyTime * 60000UL;
                data.tsa.readAt = millis();
                engine.update();
                assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            }
        } else if (mode == "spit" || mode == "kss" || mode == "aka" || mode == "shared") {
            // Досрочный переход сохраняет режим последнего подэтапа и его поправку.
            cfg.useHeadValve = mode != "shared";
            cfg.headsTypeKSS = true;
            cfg.speedHeadCorr = 80;
            cfg.speedBodyCorr = 90;
            cfg.valve_body_capacity = 100;
            engine.changeStage(Stage::GOLOVY);
            engine.speedGolovy = 360;
            engine.speedTelo = 700;
            if (mode == "spit") engine.startKssSpit(cfg);
            else if (mode == "aka") engine.startKssAkaTelo(cfg);
            else engine.startKssStandard(cfg);
            cmd(Cmd::NEXT_STAGE);
            const auto before = engine.headsVolDone;
            tick(10000);
            const float speed = mode == "spit" ? 7200 : mode == "aka" ? 630 : 288;
            assert(engine.currentStage == Stage::GOLOVY_OK);
            assert(fabs(engine.headsVolDone - before - speed / 360) < .002);
            assert(mode == "spit" ? outputs.isHeadValveOpen() :
                   mode == "shared" ? outputs.isBodyValveCycling() : outputs.isHeadValveCycling());
        } else if (mode == "waiting" || mode == "manual" || mode == "valid") {
            engine.changeStage(Stage::WAITING);
            engine.update();
            data.tsar.value = engine.initialTsarTemp + 6;
            if (mode != "valid") data.tsar.status = SensorStatus::OFF;
            if (mode == "manual") cmd(Cmd::NEXT_STAGE);
            engine.update();
            assert(engine.currentStage == (mode == "waiting" ? Stage::WAITING :
                   rect ? Stage::NASEBYA : Stage::OTBOR));
        } else if (mode == "auto" || mode == "force" || mode == "race") {
            data.tsar.value = 78;
            engine.changeStage(Stage::TELO);
            engine.update();
            data.tsar.value = 79;
            engine.update();
            assert(engine.currentStage == Stage::NASEBYA);
            if (mode == "race") cmd(Cmd::NEXT_STAGE);
            if (mode == "auto") {
                data.tsar.value = 78;
                clockms = engine.stageStartTime + 180000; // старое число ниже порога
            } else data.tsar.status = SensorStatus::OFF;
            if (mode == "force") assert(cmd(Cmd::NEXT_STAGE) == EngineResponse::ERROR_INVALID_STATE);
            for (int i = 0; i < 5; ++i) engine.update();
            assert(engine.currentStage == Stage::NASEBYA && !engine.skipStageRequested);
            assert(!logger.count("Resuming TELO") && logger.count("blocked: TSAR") == 1);
            assert(!outputs.isBodyValveCycling());
            data.tsar.status = SensorStatus::OK;
            data.tsar.readAt = millis();
            engine.update();
            assert(engine.currentStage == (mode == "auto" ? Stage::TELO : Stage::NASEBYA));
        } else {
            engine.changeStage(Stage::GOLOVY);
            tick(1000);
            if (mode == "early") cmd(Cmd::NEXT_STAGE);
            tick(10000);
            assert(engine.currentStage == Stage::GOLOVY_OK);
            const auto target = state.rectVolumeTarget;
            temp[2] = -127;
            if (mode == "pair") temp[3] = -127;
            tick(3000);
            assert(state.sensorLoss.questionId);
            engine.handleCommand(Cmd::SENSOR_CONTINUE, state.sensorLoss.questionId);
            const auto before = engine.headsVolDone;
            tick(10000);
            assert(fabs(engine.headsVolDone - before - 1) < .002 && state.rectVolumeTarget == target);
            if (mode == "one") { temp[2] = 23; tick(2000); }
            assert(!data.isTsarValid());
            if (mode == "set") engine.handleUiSet();
            else cmd(mode == "next" ? Cmd::NEXT_STAGE : Cmd::DIALOG_YES);
            assert(engine.currentStage == Stage::GOLOVY_OK && !engine.teloRefCaptured);
            assert(outputs.isHeadValveCycling() && logger.count("blocked: TSAR") == 1);
            if (mode == "stop") {
                cmd(Cmd::STOP_PROCESS);
                assert(engine.currentStage == Stage::FINISHING_WORK && !outputs.isHeadValveCycling());
            } else {
                temp[2] = 23;
                tick(7000);
                assert(data.isTsarValid() && engine.currentStage == Stage::GOLOVY_OK);
                cmd(Cmd::DIALOG_YES);
                engine.update();
                assert(engine.currentStage == Stage::TELO && engine.teloRefCaptured && !engine.bodyVolDone);
            }
        }
        out << 1;
        return 0;
    }

    if (test == "waterPair" || test == "waterReady" || test == "waterMixer" || test == "waterSecond") {
        cfg.mixerEnabled = true;
        const auto start = rect ? Cmd::START_RECT : Cmd::START_DIST;
        assert(cmd(start) == EngineResponse::SHOW_WATER_TEST);
        engine.update();
        assert(!powered() && outputs.isWaterValveOpen());
        if (test != "waterMixer") {
            temp[2] = temp[3] = -127;
            tick(2000);
            assert(!data.isTankValid() && !data.isTsarValid());
            if (test != "waterPair") {
                temp[2] = temp[3] = 23;
                tick(test == "waterReady" ? 6000 : 4000);
            }
        }
        const auto result = cmd(Cmd::DIALOG_YES);
        engine.update();
        if (test == "waterReady" || test == "waterMixer") {
            assert(result == EngineResponse::SHOW_PROCESS_SCREEN && engine.currentStage == Stage::RAZGON);
            assert(outputs.isMixerCycling() == !rect && outputs.isHeaterOn());
        } else {
            assert(result == EngineResponse::ERROR_INVALID_STATE && !engine.processRunning);
            assert(state.sensorErrorMsg.find("TANK") != string::npos);
            assert(state.sensorErrorMsg.find("TSAR") != string::npos);
            assert(!outputs.isWaterValveOpen() && !powered() && !outputs.isMixerCycling());
        }
        out << 1;
        return 0;
    }
    if (test == "sensorQueue") {
        // Имитируем занятую SD. СТОП должен отработать до чтения очереди.
        assert(cmd(Cmd::START_DIST) == EngineResponse::SHOW_WATER_TEST);
        engine.update();
        logger.messages.clear();
        for (unsigned i=0; i<engine.SENSOR_EVENTS+1; ++i) engine.postSensorEvent("probe-event");
        assert(logger.count("probe-event") == 0 && engine.missedEvents.load() == 1);
        cmd(Cmd::STOP_PROCESS);
        assert(!powered() && outputs.isWaterValveOpen() && engine.currentStage == Stage::FINISHING_WORK);
        for (unsigned i=0; i<engine.SENSOR_EVENTS+2; ++i) engine.flushSensorEvent();
        assert(logger.count("probe-event") == engine.SENSOR_EVENTS && logger.count("пропущено") == 1);
        out << 1;
        return 0;
    }
    if (test == "sensorWeb" || test == "sensorWebStop") {
        const auto start = rect ? Cmd::START_RECT : Cmd::START_DIST;
        cmd(start);
        engine.update();
        cmd(Cmd::DIALOG_YES);
        data.tank.status = SensorStatus::OFF;
        engine.update();
        ProcessFrame frame;
        assert(engine.getFrame(frame));
        const auto loss = frame.status.sensorLoss;
        assert(loss.pending == SensorLossState::TANK && loss.questionId > 0);
        String json;
        appendSensorLoss(json, loss);
        assert(json == String("\"sensorLoss\":{\"id\":") + String(loss.questionId) + ",\"pending\":8,\"active\":8},");
        const String suffix = frame.bootId + ":" + String(loss.questionId);
        auto post = [&](String text) {
            http.body = String("{\"cmd\":\"") + text + "\",\"requestId\":\"aa12\"}";
            CommandEndpoint{}.handleApiCommand();
            return http.code;
        };
        assert(post("SENSOR_CONTINUE:old:1") == 409);
        assert(post(String("SENSOR_FINISH:") + suffix + "0") == 409 && queue.empty());
        assert(post(String("SENSOR_CONTINUE:") + suffix) == 200 && queue.size() == 1);
        auto msg = queue.back();
        assert(msg.param == loss.questionId && msg.command == Cmd::SENSOR_CONTINUE);
        UiCommand cloud;
        int id = 0;
        assert(engine.decodeSensorAnswer(String("SENSOR_FINISH:") + suffix, cloud, id));
        assert(cloud == Cmd::SENSOR_FINISH && id == msg.param);
        if (test == "sensorWebStop") {
            engine.executeQueued(CommandMessage(cloud, id));
            engine.executeQueued(msg);
            assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            assert(msg.receipt->result.load() == int(EngineResponse::ERROR_BUSY));
        } else {
            engine.executeQueued(msg);
            assert(msg.receipt->result.load() == int(EngineResponse::OK));
            engine.executeQueued(CommandMessage(cloud, id));
            assert(engine.currentStage == Stage::RAZGON);
        }
        engine.update();
        assert(engine.getFrame(frame) && !frame.status.sensorLoss.pending);
        String after;
        appendSensorLoss(after, frame.status.sensorLoss);
        assert(!after.length() && post(String("SENSOR_FINISH:") + suffix) == 409);
        out << 1;
        return 0;
    }
    if (test == "sensorLcd" || test == "sensorKeys" || test == "sensorScreenStop" ||
        test == "sensorScreenChange" || test == "sensorWizard" || test == "sensorBackWater") {
        using Loss = SensorLossState;
        const auto& loss = state.sensorLoss;
        const auto start = rect ? Cmd::START_RECT : Cmd::START_DIST;
        assert(cmd(start) == EngineResponse::SHOW_WATER_TEST);
        engine.update();
        auto release = [&]() {
            held = false;
            arrowPin = -1;
            checkButtons();
            clockms += DEBOUNCE_DELAY;
            checkButtons();
        };
        if (test == "sensorLcd") {
            char top[21], bottom[21], header[21];
            SensorLossState sample;
            sample.pending = 31;
            sample.active = Loss::TSA | Loss::TANK | Loss::BME;
            SensorLossLcd::sensorRows(sample, top, bottom);
            assert(string(top) == "-TSA +TSAR -TANK" && string(bottom) == "+AQUA -BME280:BOX/P");
            sample.pending = Loss::BME;
            SensorLossLcd::sensorRows(sample, top, bottom);
            assert(string(top) == "-BME280:BOX/P" && !bottom[0]);
            state.safety = SafetyState::WARNING_TSA;
            state.alarmTimerSec = 130;
            SensorLossLcd::title(state, header);
            assert(string(header) == "ALARM TSA 02:10");
            state.safety = SafetyState::WARNING_BOX;
            SensorLossLcd::title(state, header);
            assert(string(header) == "ALARM BOX");
        } else {
            if (test == "sensorWizard") {
                cmd(Cmd::DIALOG_YES);
                engine.changeStage(Stage::VALVE_CAL);
            }
            data.tank.status = SensorStatus::OFF;
            engine.update();
            held = true;
            checkButtons();
            const int first = loss.questionId;
            assert(first && sensorLossLcd.visible() && !presses);
            clockms += DEBOUNCE_DELAY;
            checkButtons();
            assert(loss.pending && !presses);
            release();
            if (test == "sensorBackWater") {
                arrowPin = BUTTON_BACK_PIN;
                checkButtons();
                assert(!engine.processRunning && !outputs.isWaterValveOpen() && !loss.pending);
            } else if (test == "sensorScreenStop") {
                arrowPin = BUTTON_DOWN_PIN;
                checkButtons();
                arrowPin = -1;
                held = true;
                checkButtons();
                assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            } else if (test == "sensorScreenChange") {
                data.tsar.status = SensorStatus::OFF;
                engine.update();
                held = true;
                checkButtons();
                assert(first != loss.questionId && loss.pending == (Loss::TANK | Loss::TSAR));
                cmd(Cmd::STOP_PROCESS);
            } else {
                if (test == "sensorWizard") {
                    assert(engine.valveCalMenu->lcdCovered && engine.setPwAsMenu->lcdCovered);
                    engine.handleCommand(Cmd::CALIB_START_DRY, 1);
                    assert(engine.valveCalMenu->isTestRunning());
                    arrowPin = BUTTON_BACK_PIN;
                    checkButtons();
                    assert(!engine.valveCalMenu->isTestRunning() && loss.pending);
                    release();
                }
                arrowPin = BUTTON_DOWN_PIN;
                checkButtons();
                arrowPin = BUTTON_UP_PIN;
                checkButtons();
                assert(loss.pending);
                arrowPin = -1;
                held = true;
                checkButtons();
                assert(!loss.pending && loss.active == Loss::TANK);
                assert(engine.currentStage == (test == "sensorWizard" ? Stage::VALVE_CAL : Stage::WATER_TEST));
            }
            checkButtons();
            assert(!sensorLossLcd.visible() && !presses);
            if (test == "sensorWizard")
                assert(!engine.valveCalMenu->lcdCovered && !engine.setPwAsMenu->lcdCovered);
            release();
            assert(!presses);
        }
        out << 1;
        return 0;
    }
    if (test == "answerWater" || test == "answerPair" || test == "answerAlarm" ||
        test == "answerFinish" || test == "answerStop" || test == "answerStage") {
        using Loss = SensorLossState;
        using Reply = EngineResponse;
        const auto& loss = state.sensorLoss;
        auto answer = [&](Cmd action, int id) { return engine.handleCommand(action, id); };
        assert(answer(Cmd::SENSOR_FINISH, 0) == Reply::ERROR_NO_PROCESS);
        const auto start = rect ? Cmd::START_RECT : Cmd::START_DIST;
        assert(cmd(start) == Reply::SHOW_WATER_TEST);
        engine.update();
        assert(answer(Cmd::SENSOR_CONTINUE, 0) == Reply::ERROR_INVALID_STATE);
        if (test == "answerWater") {
            temp[1] = -127;
            tick(2000);
            const int id = loss.questionId;
            assert(id && answer(Cmd::SENSOR_CONTINUE, id) == Reply::OK);
            assert(engine.currentStage == Stage::WATER_TEST && engine.dialogPending && !powered());
            assert(!loss.pending && loss.active == Loss::AQUA);
            cmd(Cmd::DIALOG_NO);
            temp[1] = 23;
            tick(6000);
            assert(cmd(start) == Reply::SHOW_WATER_TEST);
            temp[1] = -127;
            tick(2000);
            assert(loss.questionId && loss.questionId != id);
            assert(answer(Cmd::SENSOR_FINISH, id) == Reply::ERROR_INVALID_STATE);
            assert(engine.currentStage == Stage::WATER_TEST && loss.pending == Loss::AQUA);
        } else {
            assert(cmd(Cmd::DIALOG_YES) == Reply::SHOW_PROCESS_SCREEN);
            engine.update();
            if (test == "answerAlarm") {
                data.tsa.value = 95;
                engine.update();
                assert(engine.alarmTSA_Active);
                const auto since = engine.alarmStartTime;
                data.tsa.status = SensorStatus::OFF;
                engine.update();
                assert(answer(Cmd::SENSOR_CONTINUE, loss.questionId) == Reply::OK);
                assert(engine.alarmTSA_Active && engine.alarmStartTime == since);
                clockms = since + cfg.emergencyTime * 60000UL;
                engine.update();
                assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
            } else {
                temp[2] = -127;
                tick(2000);
                const int id = loss.questionId;
                assert(id && loss.pending == Loss::TSAR);
                if (test == "answerPair") {
                    temp[3] = -127;
                    tick(2000);
                    const int next = loss.questionId;
                    assert(next != id && next);
                    assert(answer(Cmd::SENSOR_CONTINUE, id) == Reply::ERROR_INVALID_STATE);
                    assert(loss.pending == (Loss::TANK | Loss::TSAR));
                    temp[2] = 23;
                    tick(6000);
                    assert(loss.questionId == next && loss.active == Loss::TANK);
                    logger.messages.clear();
                    assert(answer(Cmd::SENSOR_CONTINUE, next) == Reply::OK);
                    tick(2000);
                    assert(!loss.pending && !loss.questionId && loss.active == Loss::TANK);
                    assert(logger.count("выбор: Продолжить") == 2);
                    assert(logger.count("результат: сообщение подтверждено") == 2);
                    assert(answer(Cmd::SENSOR_FINISH, next) == Reply::ERROR_INVALID_STATE);
                    temp[3] = 23;
                    tick(6000);
                    temp[3] = -127;
                    tick(2000);
                    assert(loss.questionId && loss.questionId != next && loss.pending == Loss::TANK);
                } else if (test == "answerStage") {
                    const auto target = rect ? Stage::GOLOVY_OK : Stage::REPLACEMENT;
                    engine.changeStage(target);
                    assert(answer(Cmd::SENSOR_CONTINUE, id) == Reply::OK);
                    assert(engine.currentStage == target && loss.active == Loss::TSAR);
                } else {
                    CommandReceipt receipt;
                    CommandMessage msg(Cmd::SENSOR_FINISH, id);
                    msg.receipt = &receipt;
                    if (test == "answerStop") {
                        cmd(Cmd::STOP_PROCESS);
                        engine.executeQueued(msg);
                        assert(receipt.result.load() == int(Reply::ERROR_BUSY));
                    } else {
                        engine.executeQueued(msg);
                        assert(receipt.result.load() == int(Reply::SHOW_PROCESS_SCREEN));
                    }
                    assert(!loss.pending && !loss.questionId && !powered());
                    assert(engine.currentStage == Stage::FINISHING_WORK);
                    const auto since = engine.stageStartTime;
                    tick(100);
                    assert(answer(Cmd::SENSOR_CONTINUE, id) == Reply::ERROR_BUSY);
                    assert(engine.currentStage == Stage::FINISHING_WORK && engine.stageStartTime == since);
                }
            }
        }
        out << 1;
        return 0;
    }
    if (test == "pendingLoss" || test == "pendingBme" || test == "pendingCancel") {
        using Loss = SensorLossState;
        const auto& loss = state.sensorLoss;
        const auto start = rect ? Cmd::START_RECT : Cmd::START_DIST;
        if (test == "pendingBme") data.bmeStatus = SensorStatus::NOT_FOUND;
        assert(cmd(start) == EngineResponse::SHOW_WATER_TEST);
        engine.update();
        assert(!loss.pending);
        if (test == "pendingCancel") {
            temp[1] = -127;
            tick(2000);
            assert(loss.pending == Loss::AQUA);
            cmd(Cmd::DIALOG_NO);
            assert(!engine.processRunning && !loss.pending && !loss.active);
        } else {
            assert(cmd(Cmd::DIALOG_YES) == EngineResponse::SHOW_PROCESS_SCREEN);
            if (test == "pendingBme") {
                assert(loss.active == Loss::BME);
                data.bmeStatus = SensorStatus::OK;
                engine.update();
                assert(!loss.active && !loss.pending);
                data.bmeStatus = SensorStatus::NOT_FOUND;
                engine.update();
                assert(loss.pending == Loss::BME && loss.active == Loss::BME);
                data.bmeStatus = SensorStatus::OK;
                engine.update();
                assert(!loss.active && loss.pending == Loss::BME);
            } else {
                temp[3] = -127;
                tick(2000);
                assert(loss.active == Loss::TANK && loss.pending == Loss::TANK);
                temp[3] = 23;
                tick(4000);
                assert(loss.active == Loss::TANK);
                tick(2000);
                assert(!loss.active && !state.sensorErrorMsg.length() && loss.pending == Loss::TANK);
                temp[3] = temp[2] = -127;
                tick(2000);
                assert(loss.active == (Loss::TANK | Loss::TSAR) && loss.pending == loss.active);
                temp[3] = 23;
                tick(6000);
                assert(loss.active == Loss::TSAR && loss.pending == (Loss::TANK | Loss::TSAR));
            }
            assert(cmd(Cmd::STOP_PROCESS) == EngineResponse::SHOW_PROCESS_SCREEN);
            tick(100);
            assert(!loss.pending && !loss.active);
        }
        out << 1;
        return 0;
    }
    if (test == "repeatLoss") {
        logger.messages.clear();
        for (int i = 1; i <= 2; ++i) {
            temp[1] = -127;
            tick(2000);
            assert(!data.isAquaValid() && data.isTankValid());
            temp[1] = 28;
            tick(4000);
            assert(!data.isAquaValid());
            tick(2000);
            assert(data.isAquaValid());
            assert(logger.count("AQUA") == 2*i);
            assert(logger.count("длительность мс=6000") == i);
        }
        out << 1;
        return 0;
    }
    if (test == "age" || test == "lateRead" || test == "sameValue" || test == "waterLoss"
            || test == "recoverySeries" || test == "firstHot" || test == "filterBoundary") {
        const auto start = rect ? Cmd::START_RECT : Cmd::START_DIST;
        if (test == "age") {
            assert(dsFresh(2998u, UINT32_MAX-1000u));
            assert(!dsFresh(2999u, UINT32_MAX-1000u));
            clockms = data.tank.readAt + 3999;
            assert(data.isTankValid() && sm->isReady(SENSOR_TANK));
            ++clockms;
            assert(!data.isTankValid() && !sm->isReady(SENSOR_TANK));
            assert(cmd(start) == EngineResponse::ERROR_INVALID_STATE);
            ++clockms;
            assert(!data.isTankValid() && !powered());
        } else if (test == "lateRead") {
            const auto prior = data.tank.readAt;
            if (!sm->conversionInProgress) tick(1000);
            assert(sm->conversionInProgress);
            clockms += 5000;
            sensors.update();
            assert(!data.isTankValid() && data.tank.readAt == prior);
        } else if (test == "sameValue") {
            const auto prior = data.tank.readAt;
            tick(126000);
            assert(data.isTankValid() && data.tank.readAt != prior);
            temp[3] = 26;
            tick(4000);
            assert(!logger.count("подвисание") && !logger.count("SIGNAL:"));
        } else if (test == "waterLoss") {
            cfg.mixerEnabled = true;
            const auto writes = pinWrites.at(MIXER_PIN);
            assert(cmd(start) == EngineResponse::SHOW_WATER_TEST);
            engine.update();
            assert(!outputs.isMixerCycling() && pinWrites.at(MIXER_PIN) == writes);
            clockms = data.tank.readAt + 4000;
            assert(cmd(Cmd::DIALOG_YES) == EngineResponse::ERROR_INVALID_STATE);
            assert(!engine.processRunning && !powered() && !outputs.isWaterValveOpen());
            tick(10000);
            assert(!engine.processRunning && !powered());
            assert(cmd(start) == EngineResponse::SHOW_WATER_TEST);
        } else if (test == "recoverySeries") {
            temp[3] = temp[2] = -127;
            tick(2000);
            temp[3] = temp[2] = 23;
            tick(4000);
            assert(!data.isTsarValid() && !data.isTankValid());
            temp[3] = -127;
            tick(2000);
            assert(data.isTsarValid() && !data.isTankValid());
            temp[3] = 23;
            tick(4000);
            assert(!data.isTankValid());
            tick(2000);
            assert(data.isTankValid() && data.isTsarValid());
            assert(logger.count("TANK") == 3 && logger.count("TSAR") == 2);
        } else if (test == "filterBoundary") {
            auto& tank = sm->sensorData[SENSOR_TANK];
            const auto last = tank.lastValidRead;
            temp[3] = -127;
            clockms = last + 5000;
            sm->lastConversionStart = clockms - 900;
            sm->updateSensorData();
            assert(tank.filteredTemperature != -127);
            ++clockms;
            sm->updateSensorData();
            assert(tank.filteredTemperature == -127);
        } else {
            temp[0] = -127;
            tick(8000);
            temp[0] = 95;
            tick(2000);
            assert(!data.isTsaValid() && data.tsa.fresh() && engine.alarmTSA_Active);
        }
        out << 1;
        return 0;
    }
    if (test == "bch.oldProfile" || test == "bch.oldSettings") {
        // Реальный разбор старого поля и полного запроса, включая сохранение.
        configManager.begin();
        cfg.calibFlushSec = 27;
        configManager.saveConfig();
        const char* payload = R"({"valve_body_capacity_heads":999,"valve_body_capacity":290})";
        if (test == "bch.oldProfile") profileRequest(&http, payload);
        else {
            http.body = payload;
            settingsRequest(&http, [](){});
        }
        assert(http.code == 200 && cfg.valve_body_capacity == 290 && cfg.calibFlushSec == 27);
        assert(menuJson().find("valve_body_capacity_heads") == string::npos);
        cfg = SystemConfig{};
        configManager.loadConfig();
        out << cfg.valve_body_capacity << "/" << cfg.calibFlushSec;
        return 0;
    }
    if (test.rfind("range.", 0) == 0) {
        rangeProbe(test.substr(6), argv[2]);
        return 0;
    }
    if (test.rfind("overlap.", 0) == 0) {
        overlapProbe(test.substr(8), argv[2]);
        return 0;
    }
    auto saveBmeLog = [&] {
        for (unsigned i=0; i<engine.SENSOR_EVENTS; ++i) engine.flushSensorEvent();
        // Сопоставляем все вызовы с фактически записанными строками, включая их порядок.
        std::ifstream log("system.log", std::ios::binary);
        char bom[3];
        log.read(bom, 3);
        assert(log && !memcmp(bom, "\xef\xbb\xbf", 3));
        string line;
        for (const auto& event : logger.messages) {
            assert(std::getline(log, line) && line.front() == '[');
            assert(line.substr(line.find("] ") + 2) == event + "\r");
        }
        assert(!std::getline(log, line));
    };
    if (test == "bmeUsb") {
        // После успешного запуска старый ID не должен имитировать ответ на адрес.
        assert(data.isBmeValid() && bmeUsb.size() == 2);
        assert(bmeUsb[0].find(" addr=0x77 NO_ACK\n") != string::npos);
        assert(bmeUsb[1].find(" addr=0x76 INIT_OK\n") != string::npos);
        bmeAddress = -1;
        tick(2500);
        assert(!data.isBmeValid() && bmeUsb.size() == 2);
        // Без ответа, затем ответ с неподтверждённым ID, затем исправный датчик.
        auto retry = [&](const char* result, bool found) {
            const size_t count = bmeUsb.size();
            tick(30000 - (millis() - sensors.lastBmeRetryMs) - 100);
            assert(bmeUsb.size() == count);
            tick(100);
            const string prefix = "[BME280] ms=" + std::to_string(millis()) + " addr=";
            assert(bmeUsb.size() == count + (found ? 1 : 2));
            assert(bmeUsb[count] == prefix + "0x76 " + result + "\n");
            if (!found) assert(bmeUsb.back() == prefix + "0x77 NO_ACK\n");
            assert(bmeAttempts.size() == bmeUsb.size());
            assert(!data.isBmeValid() && !logger.count("BME280 restored"));
        };
        retry("NO_ACK", false);
        bmeAddress = 0x76;
        bmeChipId = 0xFF;
        retry("ID_CHECK_FAILED", false);
        bmeChipId = 0x60;
        retry("INIT_OK", true);
        tick(2000);
        assert(data.isBmeValid() && bmeUsb.size() == 7);
        // В tick() движок выполняется перед опросом. Новое чтение он увидит на следующем такте.
        assert(!logger.count("BME280 restored"));
        tick(10);
        saveBmeLog();
        assert(logger.count("BME280 no I2C reply") == 1 && logger.count("BME280 restored") == 1);
        assert(!logger.count("[BME280]"));
        out << 1; return 0;
    }
    if (test == "bmeBounds") {
        // Физические границы включены. Отказ любого канала сохраняет весь предыдущий комплект.
        auto check = [&](float t, float p, float h, bool good) {
            const auto prior = data;
            boxReading = t; pressurePa = p; humidityReading = h;
            sensors.lastBmeRetryMs = millis() - 30000;
            tick(2100);
            assert(data.isBmeValid() == good && sensors.isBME280Available() == good);
            if (good) assert(data.bmeReadAt != prior.bmeReadAt && data.boxTemp == t &&
                             data.pressure == p/100 && data.humidity == h);
            else assert(data.bmeReadAt == prior.bmeReadAt && prior.boxTemp == data.boxTemp &&
                        prior.pressure == data.pressure && prior.humidity == data.humidity);
        };
        check(-40,30000,0,true);
        check(85,110000,100,true);
        assert(engine.alarmBOX_Active);
        check(-41,99000,50,false);
        check(86,99000,50,false);
        check(20,29999,50,false);
        check(20,110001,50,false);
        check(20,99000,-1,false);
        check(20,99000,101,false);
        check(INFINITY,99000,50,false);
        check(20,INFINITY,50,false);
        check(20,99000,INFINITY,false);
        check(25,99000,50,true);
        assert(!engine.alarmBOX_Active);
        out << 1; return 0;
    }
    if (test == "bme76" || test == "bme77" || test == "bmeAbsent" || test == "bmeZero") {
        if (test == "bme77") assert(bmeAttempts.size() == 1 && logger.count("BME280 found at 0x77") == 1);
        if (test == "bme76") assert(bmeAttempts.size() == 2 && logger.count("BME280 found at 0x76") == 1);
        if (test == "bmeAbsent") assert(logger.count("BME280 absent at startup") == 1);
        if (test == "bmeZero") assert(logger.count("BME280 read error: pressure") == 1);
        out << data.isBmeValid() << "/" << (bmeReads > 0);
        return 0;
    }
    if (test == "bmeLate") {
        assert(!data.isBmeValid() && !bmeReads);
        bmeAddress = 0x76;
        tick(35000);
        saveBmeLog();
        out << data.isBmeValid() << "/" << (bmeReads > 0);
        return 0;
    }
    if (test == "codes") {
        for (auto v : {SafetyState::NORMAL, SafetyState::WARNING_BOX,
                       SafetyState::WARNING_TSA, SafetyState::EMERGENCY})
            emitCodes(v);
        return 0;
    }
    if (test == "reserve") {
        for (int i = 0; i < 31; ++i) assert(enqueueCommand(CommandMessage(Cmd::UP, 0)));
        assert(!enqueueCommand(CommandMessage(Cmd::START_DIST, 0)));
        assert(enqueueCommand(CommandMessage(Cmd::STOP_PROCESS, 0)));
        assert(queue.size() == 32 && queue.back().command == Cmd::STOP_PROCESS);
        out << 1; return 0;
    }
    // А33. Настоящая очередь движка, номера запуска и смена контекста.
    if(test.rfind("pipe82.",0)==0 || test=="wire82") {
        const int n=test=="wire82"?0:std::stoi(test.substr(7));
        String s="2222222222222222";
        String id="aaaaaaaaaaaaaaaaaaaaaaaa";
        const String start=s+"|"+id+"|START_DIST|"+engine.bootId+"|-|"+String(engine.stageVisit)+"|-|15000";
        const String stop=s+"|bbbbbbbbbbbbbbbbbbbbbbbb|STOP|"+engine.bootId+"|-|1|"+id+"|0";
        auto& processEngine=engine;
        struct CloudStub { uint32_t commandVersion() {return 1;} } cloudManager;
        auto callback=[&](const String& command,CloudOrder& order) {
            #include "dispatch82.inc"
        };
        CloudPipe82 pipe;
        int sent=0;
        auto deliver=[&](CloudOrder& order,const char* name,bool isStop) {
            sent++;
            if(n==3 && !isStop) return false;
            callback(String(name),order);
            return true;
        };
        auto receive=[&](String data,CloudOrder* ack=nullptr){
            return pipe.receive(data,s,millis(),ack,deliver);
        };
        if(test=="wire82") {
            string first,retry;
            getline(std::cin,first);getline(std::cin,retry);
            s=first.substr(0,16);
            engine.bootId="0123456789abcdef";
            assert(receive(first) && receive(retry) && sent==1 && queue.size()==1);
            commandDequeued(queue.front());
            engine.executeQueued(queue.front());
            assert(pipe.completed() && engine.currentStage==Stage::WATER_TEST);
            out<<pipe.completed()->reply.result.load();return 0;
        }
        if(n==1 || n==2 || n==8) {
            assert(!receive(n==1?String("0")+start:n==2?start.substring(0,start.length()-5):start+"x"));
            assert(!sent && !pipe.completed());
        } else {
            full=n==4;
            assert(receive(start) && receive(start) && sent==1);
            full=false;
            if(n==3 || n==4) {
                assert(pipe.completed() && pipe.completed()->reply.result.load()==CloudOrder::FULL);
                assert(receive(stop) && queue.size()==1);
            } else {
                if(n==5) clockms+=15000;
                if(n==6) assert(receive(stop) && queue.size()==2);
                for(auto& m:queue){commandDequeued(m);engine.executeQueued(m);}
                auto* done=pipe.completed();
                assert(done && string(done->reply.id)==id);
                if(n==5) assert(done->reply.result.load()==CloudOrder::EXPIRED && !engine.processRunning);
                else assert(done->reply.result.load()==int(EngineResponse::SHOW_WATER_TEST));
                if(n==6) assert(engine.currentStage==Stage::FINISHING_WORK);
                if(n==7) {
                    assert(!receive("broken",done) && pipe.completed()==done);
                    assert(receive(start) && sent==1);
                }
                assert(receive(s+"|-",done));
                assert(bool(pipe.completed())==(n==6));
            }
        }
        out<<1;return 0;
    }
    if (test.rfind("proof81.",0)==0) {
        const int n=std::stoi(test.substr(8));
        CloudOrder start, next;
        auto fill=[&](CloudOrder& o,const char* id) {
            strcpy(o.reply.id,id);
            strcpy(o.boot,engine.bootId.c_str());
            strcpy(o.run,engine.runId.c_str());
            o.visit=engine.stageVisit;
            o.requestMs=millis();
            o.remainingMs=15000;
        };
        auto execute=[&](CloudOrder& o,Cmd c) {
            CommandMessage m(c,0);
            m.cloudVersion=1;m.cloudOrder=&o;m.receipt=&o.reply;
            assert(enqueueCommand(m));
            auto copied=queue.back();
            commandDequeued(copied);
            engine.executeQueued(copied);
            return o.reply.result.load();
        };
        fill(start,"aaaaaaaaaaaaaaaaaaaaaaaa");
        if(n==0) start.requestMs-=14999; // Возраст запроса без потери свежести датчиков.
        if(n==1) clockms+=15000;
        if(n==2) start.remainingMs=0;
        if(n==3) start.remainingMs=15001;
        if(n==4) start.boot[0]='x';
        if(n==5) ++start.visit;
        if(n==6) {start.requestMs=UINT32_MAX-9;clockms=10;start.remainingMs=20;}
        const auto first=execute(start,Cmd::START_DIST);
        if(n>=1 && n<=6) {
            assert(first==((n==4||n==5)?CloudOrder::STALE:CloudOrder::EXPIRED));
            assert(!engine.processRunning && !powered());
            out<<1;return 0;
        }
        assert(first==int(EngineResponse::SHOW_WATER_TEST));
        assert(string(engine.cloudStartId)==start.reply.id);
        engine.update();
        fill(next,"bbbbbbbbbbbbbbbbbbbbbbbb");
        if(n>=7 && n<=12) {
            clockms+=(n==7?20000:70000);
            if(n==9 || n==10) strcpy(next.startId,start.reply.id);
            if(n==10) next.startId[0]='d';
            if(n==11) strcat(next.run,"0");
            if(n==12) next.boot[0]='x';
            const auto code=execute(next,Cmd::STOP_PROCESS);
            if(n>=10) assert(code==CloudOrder::STALE && engine.currentStage==Stage::WATER_TEST);
            else assert(code==int(EngineResponse::SHOW_PROCESS_SCREEN) && engine.currentStage==Stage::FINISHING_WORK);
        }
        if(n==13) {
            engine.changeStage(Stage::RAZGON);
            engine.changeStage(Stage::WATER_TEST);
            assert(execute(next,Cmd::DIALOG_YES)==CloudOrder::STALE);
        }
        if(n==14 || n==15 || n==18 || n==19) {
            engine.activeProcess=PROCESS_RECT;
            engine.changeStage(Stage::VALVE_CAL);
            auto& w=engine.valveCalMenu->getWizardState();
            w.active=true;
            engine.publishStatus();
            next.visit=engine.stageVisit;
            if(n>=18) {
                w.active=false;
                assert(engine.checkCloudOrder(Cmd::NEXT_STAGE,next)==int(EngineResponse::ERROR_INVALID_STATE));
                engine.publishStatus();
                if(n==18) {
                    assert(execute(next,Cmd::NEXT_STAGE)==CloudOrder::STALE);
                    assert(engine.currentStage==Stage::VALVE_CAL);
                } else {
                    next.visit=engine.stageVisit;
                    assert(execute(next,Cmd::NEXT_STAGE)==int(EngineResponse::SHOW_PROCESS_SCREEN));
                    assert(engine.currentStage==Stage::SET_PW_AS);
                }
                out<<1;return 0;
            }
            assert(execute(next,n==14?Cmd::NEXT_STAGE:Cmd::DIALOG_YES)==int(EngineResponse::ERROR_INVALID_STATE));
            assert(engine.currentStage==Stage::VALVE_CAL);
        }
        if(n==16) {
            next.remainingMs=500;
            clockms+=500;
            assert(execute(next,Cmd::DIALOG_YES)==CloudOrder::EXPIRED);
        }
        if(n==17) {
            strcpy(next.startId,start.reply.id);
            cmd(Cmd::DIALOG_NO);
            assert(cmd(Cmd::START_DIST)==EngineResponse::SHOW_WATER_TEST);
            assert(!engine.cloudStartId[0] && execute(next,Cmd::STOP_PROCESS)==CloudOrder::STALE);
        }
        out<<1;return 0;
    }
    if (test == "receipt") {
        http.body = R"({"cmd":"STOP","requestId":"b2a1"})";
        CommandEndpoint{}.handleApiCommand();
        CommandEndpoint{}.handleApiCommand();
        assert(queue.size() == 1 && queue[0].receipt && string(queue[0].receipt->id) == "b2a1");
        assert(queue[0].receipt->result.load() == -1);
        engine.executeQueued(queue[0]);
        assert(queue[0].receipt->result.load() == int(EngineResponse::ERROR_NO_PROCESS));
        CommandEndpoint{}.handleApiCommand();
        assert(queue.size() == 1);
        out << 1; return 0;
    }
    if (test == "order") {
        for (Cmd c : {Cmd::START_RECT, Cmd::STOP_PROCESS, Cmd::START_DIST}) assert(enqueueCommand(CommandMessage(c, 0)));
        for (auto& msg : queue) {
            commandDequeued(msg);
            engine.executeQueued(msg);
            if (msg.command == Cmd::START_RECT) assert(engine.currentStage == Stage::WATER_TEST);
        }
        assert(reports == 1 && engine.currentStage == Stage::FINISHING_WORK && !powered());
        assert(outdatedStart(queue.back()));
        out << 1; return 0;
    }
    if (test == "frame") {
        ProcessFrame before, after;
        assert(engine.getFrame(before));
        const auto initial = statusMutex;
        statusMutex = 0;
        assert(!engine.getFrame(after));
        statusMutex = initial;
        blockedMutex = statusMutex;
        assert(!engine.getFrame(after));
        engine.update();
        blockedMutex = -1;
        cfg.power++;
        data.tank.value += 3;
        assert(engine.getFrame(after));
        assert(after.number == before.number && after.config.power == before.config.power);
        assert(after.sensors.tank.value == before.sensors.tank.value);
        engine.update();
        assert(engine.getFrame(after) && after.number > before.number);
        assert(after.config.power == cfg.power && after.status.currentTank == after.sensors.tank.value);
        outputs.setBodyValveType(false);
        outputs.powerOffBodyValve();
        assert(outputs.isBodyValveOpen() && !pins.at(VALVE_BODY_PIN));
        out << 1; return 0;
    }
    if (test == "bodyTypeLow" || test == "bodyTypeHigh") {
        // RECT здесь задаёт исходный НЗ, DIST — НО. Проверяем оба уровня реле.
        const bool high = test == "bodyTypeHigh";
        outputs.setBodyValveType(rect);
        if (high == rect) outputs.openBodyValve();
        else outputs.closeBodyValve();
        const auto writes = pinWrites.at(VALVE_BODY_PIN);
        bool ok = true;
        for (bool nc : {rect, !rect, !rect, rect}) {
            outputs.setBodyValveType(nc);
            ok &= pins.at(VALVE_BODY_PIN) == int(high);
            ok &= pinWrites.at(VALVE_BODY_PIN) == writes;
            ok &= outputs.isBodyValveOpen() == (high == nc);
        }
        out << ok;
        return 0;
    }
    if (test == "legacyValve") {
        for (auto name : {"TEST_HEAD", "TEST_BODY", "STOP_TEST", "CALC_VALVE"}) {
            http.body = String("{\"cmd\":\"") + name + "\"}";
            http.code = 0;
            CommandEndpoint{}.handleApiCommand();
            assert(http.code == 400 && attempts == 0 && queue.empty());
        }
        out << 1; return 0;
    }
    if (test == "wizardGuard") {
        // Ни одного действия вне активной RECT на этапе мастера.
        const auto saved = EEPROM.bytes;
        const auto writes = pinWrites;
        auto rejected = [&]() {
            for (Cmd c : {Cmd::CALIB_START_DRY, Cmd::CALIB_START_FLUSH, Cmd::CALIB_START_CAPACITY,
                          Cmd::CALIB_SET_VOLUME, Cmd::CALIB_SAVE_ANYWAY, Cmd::CALIB_REDOMEASURE,
                          Cmd::CALIB_CANCEL, Cmd::FINISH_CALIBRATION}) {
                assert(engine.handleCommand(c, 1) == EngineResponse::ERROR_BUSY);
                assert(!engine.valveCalMenu->getWizardState().isTestRunning);
                assert(!outputs.headValveCycling && !outputs.bodyValveCycling);
                assert(saved == EEPROM.bytes && writes == pinWrites);
            }
        };
        rejected();
        engine.activeProcess = rect ? PROCESS_RECT : PROCESS_DIST;
        engine.processRunning = true;
        for (Stage stage : {Stage::WATER_TEST, Stage::RAZGON, Stage::NASEBYA, Stage::GOLOVY,
                            Stage::TELO, Stage::FINISHING_WORK}) {
            engine.currentStage = stage;
            rejected();
        }
        engine.currentStage = Stage::VALVE_CAL;
        if (!rect) rejected();
        engine.processRunning = false;
        rejected();
        out << 1; return 0;
    }
    if (test == "outletCycle") {
        // Пауза между импульсами не завершает отбор.
        ProcessFrame f;
        if (rect) outputs.startHeadValveCycling(100, 900);
        else outputs.startBodyValveCycling(100, 900);
        clockms += 500;
        outputs.update();
        engine.publishStatus();
        assert(engine.getFrame(f));
        bool ok = f.headCycling == rect && f.bodyCycling == !rect &&
                  !(rect ? f.head : f.body);
        outputs.stopValveCycling();
        engine.publishStatus();
        assert(engine.getFrame(f));
        out << (ok && !f.headCycling && !f.bodyCycling);
        return 0;
    }
    if (test == "bodyAfterDist") {
        // Последовательность с платы. Охлаждение завершаем по времени.
        cfg.bodyValveNC = true;
        assert(cmd(Cmd::START_DIST) == EngineResponse::SHOW_WATER_TEST);
        engine.update();
        cmd(Cmd::STOP_PROCESS);
        engine.update();
        tick(cfg.coolingDurationSec * 1000UL); // охлаждение с обычным опросом
        engine.update();
        assert(!engine.processRunning && !pins.at(VALVE_BODY_PIN) && outputs.isBodyValveOpen());
        assert(cmd(Cmd::START_RECT) == EngineResponse::SHOW_WATER_TEST);
        engine.update();
        ProcessFrame frame;
        assert(engine.getFrame(frame));
        const bool closedAtStart = !frame.body && !pins.at(VALVE_BODY_PIN);
        cmd(Cmd::DIALOG_NO);
        engine.update();
        assert(engine.getFrame(frame));
        out << (closedAtStart && !engine.processRunning && !frame.body && !pins.at(VALVE_BODY_PIN));
        return 0;
    }
    if (test == "restart" || test == "repeat" || test == "cancelTwice") {
        const auto first = rect ? Cmd::START_RECT : Cmd::START_DIST;
        assert(cmd(first) == EngineResponse::SHOW_WATER_TEST);
        engine.update();
        auto id = engine.runId;
        if (test == "cancelTwice") {
            cmd(Cmd::DIALOG_NO);
            cmd(first);
            engine.update();
            cmd(Cmd::DIALOG_NO);
            assert(reports == 0 && !engine.processRunning && id != engine.runId);
            out << 1; return 0;
        }
        engine.bodyVolDone = state.bodyVolDone = rect ? 225 : 0;
        engine.headsVolDone = state.headsVolDone = rect ? 10 : 0;
        tick(14000); // во время ожидания датчики продолжают измерять
        engine.update();
        assert(cmd(first) == EngineResponse::ERROR_BUSY && id == engine.runId);
        cmd(Cmd::STOP_PROCESS);
        assert(rows.back().volumesValid == rect && rows.back().tSec >= 14);
        cmd(Cmd::NEXT_STAGE);
        engine.update();
        assert(!engine.processRunning && state.bodyVolDone == (rect ? 225 : 0));
        cfg.processRunning = true;
        assert(cmd(first) == EngineResponse::ERROR_BUSY && engine.runId == id);
        cfg.processRunning = false;
        const bool nextRect = test == "repeat" ? rect : !rect;
        cmd(nextRect ? Cmd::START_RECT : Cmd::START_DIST);
        assert(!rows.empty() && rows[0].tSec == 0 && !rows[0].volBody && !rows[0].volHeads);
        assert(rows[0].volumesValid == nextRect && engine.runId != id);
        engine.update();
        ProcessFrame frame;
        assert(engine.getFrame(frame) && frame.runId == engine.runId);
        assert(frame.status.isRunning && !frame.status.bodyVolDone && !frame.status.processTimeSec);
        out << 1; return 0;
    }
    if (test == "queue" || test == "full") {
        full = test == "full";
        CommandEndpoint{}.handleApiCommand();
        assert(attempts == 1 && http.code != 0);
        if (!queue.empty()) assert(queue[0].command == Cmd::STOP_PROCESS);
        out << queue.size() << "/" << http.code;
        return 0;
    }
    if (test == "hold" || test == "two") {
        held = true;
        checkButtons();
        assert(presses == 1);
        held = test == "hold";
        for (int i = 0; i < 10; ++i) { clockms += 100; checkButtons(); }
        if (!held) { held = true; checkButtons(); }
        out << presses;
        return 0;
    }
    if (test == "badScan" || test == "webSave" || test == "noRise") {
        // Предыдущая привязка отличается от свободного адреса на шине.
        memset(cfg.tsaAddress, 9, 8);
        memset(sm->sensorData[SENSOR_TSA].address, 9, 8);
        configManager.saveSensorAddress(ADDR_TSA_ADDRESS, cfg.tsaAddress);
        assert(EEPROM.read(ADDR_TSA_ADDRESS) == 9);
        if (test == "badScan") temp[0] = -127;
        cmd(Cmd::IDENTIFY_TSA);
        clockms += 1000;
        sensors.update();
        engine.update();
        assert(sm->isCalibrating(SENSOR_TSA));
        temp[0] = test == "webSave" ? 30 : 24;
        clockms += 1000;
        engine.update();
        const bool found = state.webCalibStatus == 2;
        engine.handleCommand(Cmd::SENSOR_CANCEL_SEARCH, state.webSearchId);
        out << found << "/" << int(cfg.tsaAddress[0]) << "/" << int(EEPROM.read(ADDR_TSA_ADDRESS));
        return 0;
    }
    if (test == "idle") {
        const auto result = cmd(Cmd::STOP_PROCESS);
        engine.update();
        out << (result == EngineResponse::ERROR_NO_PROCESS) << "/" << outputs.isWaterValveOpen();
        return 0;
    }
    if (test == "missingStart") {
        temp[3] = -127;
        tick(7000);
        assert(!data.isTankValid());
    }
    if (test.rfind("water", 0) == 0) {
        const int n = std::stoi(test.substr(5));
        cfg.heaterType = n / 4;
        cmd(rect ? Cmd::START_RECT : Cmd::START_DIST);
        if (n % 4) engine.update();
        if (n % 4 == 3) {
            cmd(Cmd::DIALOG_NO);
            assert(!engine.processRunning && !outputs.isWaterValveOpen() && !reports);
        } else {
            if (n % 4 == 2) cmd(Cmd::DIALOG_YES);
            cmd(Cmd::STOP_PROCESS);
            const auto start = engine.stageStartTime;
            assert(!powered() && outputs.isWaterValveOpen() && !engine.dialogPending);
            assert(reports == 1 && rows.back().waterOpen && !rows.back().heaterOn);
            cmd(Cmd::STOP_PROCESS);
            cmd(Cmd::DIALOG_YES);
            engine.update();
            assert(engine.stageStartTime == start && reports == 1 && !powered());
            cmd(Cmd::NEXT_STAGE);
            engine.update();
            assert(!engine.processRunning && outputs.isWaterValveOpen() == bool(n / 4));
        }
        out << 1;
        return 0;
    }
    cmd(rect ? Cmd::START_RECT : Cmd::START_DIST);
    engine.update();
    if (test == "missingStart") {
        out << engine.processRunning << "/" << powered();
        return 0;
    }
    assert(engine.currentStage == Stage::WATER_TEST && !powered());
    cmd(Cmd::DIALOG_YES);
    engine.update();
    assert(engine.currentStage == Stage::RAZGON && outputs.isHeaterOn() && powered());

    if (test.rfind("vreac.", 0) == 0) {
        // Непрерывная тревога TSA при исправных датчиках в DIST и RECT.
        const int minutes = std::stoi(test.substr(6));
        cfg.emergencyTime = minutes;
        auto hot = [&]() {
            data.tsa.value = 95;
            data.tsa.readAt = data.tank.readAt = data.tsar.readAt = data.aqua.readAt = millis();
            engine.update();
        };
        hot();
        assert(engine.alarmTSA_Active && state.alarmTimerSec == minutes * 60);
        const auto start = engine.alarmStartTime;
        for (int sec = 1; sec < minutes * 60; ++sec) {
            clockms = start + sec * 1000UL;
            hot();
            assert(engine.currentStage == Stage::RAZGON && state.alarmTimerSec == minutes * 60 - sec);
        }
        clockms = start + minutes * 60000UL - 1;
        hot();
        assert(engine.currentStage == Stage::RAZGON && state.alarmTimerSec == 1);
        ++clockms;
        hot();
        assert(engine.currentStage == Stage::FINISHING_WORK && !powered() && !state.alarmTimerSec);
        hot();
        std::ofstream log("vreac.log");
        for (const auto& line : logger.messages) log << line << "\n";
        log.close();
        assert(log.good());
        out << 1; return 0;
    }
    if (test.rfind("minutes.", 0) == 0) {
        int first, repeat, action;
        assert(sscanf(test.c_str(), "minutes.%d.%d.%d", &first, &repeat, &action) == 3);
        cfg.nasebTime = first;
        cfg.reklapTime = repeat;
        cfg.calibration = true;
        cfg.teloRefDelayMin = 0;
        data.tsar.value = 78;
        const bool again = action >= 2;
        const bool manual = action == 1 || action == 4;
        if (again) {
            // Повторную стабилизацию вызывает превышение HISTER в Стандарте.
            engine.changeStage(Stage::TELO);
            engine.update();
            data.tsar.value = 79;
            engine.update();
            assert(engine.counter == 1 && engine.nasebTimeOverride == repeat);
            if (action == 2) data.tsar.value = 78;
        } else engine.changeStage(Stage::NASEBYA);
        assert(engine.currentStage == Stage::NASEBYA);
        const auto start = engine.stageStartTime;
        const int duration = (again ? repeat : first) * 60;
        auto sample = [&](int sec) {
            clockms = start + sec * 1000UL;
            data.tsa.readAt = data.tank.readAt = data.tsar.readAt = data.aqua.readAt = millis();
            engine.update();
            engine.update();
        };
        const int elapsed = manual ? 1 : duration - 1;
        sample(elapsed);
        SystemStatus frame;
        engine.getStatusCopy(frame);
        assert(engine.currentStage == Stage::NASEBYA && frame.stabilizationRemainSec == duration - elapsed);
        if (manual) cmd(Cmd::NEXT_STAGE);
        sample(manual ? elapsed : duration);
        assert(engine.currentStage == (!again ? Stage::VALVE_CAL : action == 3 ? Stage::FINISHING_WORK : Stage::TELO));
        assert(cfg.nasebTime == first && cfg.reklapTime == repeat);
        out << 1; return 0;
    }

    if (test == "bmeRetry") {
        assert((bmeAttempts == std::vector<int>{0x77,0x76}));
        const auto first = data.bmeReadAt;
        bmeAddress = -1;
        tick(2500);
        assert(!data.isBmeValid() && data.bmeReadAt == first);
        bmeAddress = 0x77;
        pressurePa = 0;
        tick(22000);
        assert((bmeAttempts == std::vector<int>{0x77,0x76,0x76,0x77}));
        assert(!data.isBmeValid() && !logger.count("BME280 restored"));
        pressurePa = 99000;
        tick(31000);
        assert(data.isBmeValid() && data.pressure == 990 && bmeAttempts.size() == 5 && bmeAttempts.back() == 0x77);
        // Новый краткий отказ у самой границы поиска. Успех поиска не снимает отказ.
        bmeAddress = -1;
        tick(2100);
        bmeAddress = 0x77;
        sensors.lastBmeRetryMs = millis() - 30000;
        tick(2000);
        assert(!data.isBmeValid() && logger.count("BME280 restored") == 1);
        tick(100);
        assert(data.isBmeValid());
        saveBmeLog();
        out << 1; return 0;
    }
    if (test == "bmePair" || test == "bmeFinish") {
        // Совместная потеря TSA и двух каналов BME. Проверяем ответ до и после восстановления.
        const bool finish = test == "bmeFinish";
        temp[0] = -127; pressurePa = 0; humidityReading = 101;
        tick(6000);
        const auto& loss = state.sensorLoss;
        const int id = loss.questionId;
        assert(id && loss.active == (SensorLossState::TSA | SensorLossState::BME));
        if (!finish) assert(engine.handleCommand(Cmd::SENSOR_CONTINUE,id) == EngineResponse::OK);
        temp[0] = 20; pressurePa = 99000; humidityReading = 51;
        sensors.lastBmeRetryMs = millis() - 30000;
        tick(11000);
        assert(!loss.active && data.isBmeValid() && data.isTsaValid());
        if (finish) {
            assert(engine.handleCommand(Cmd::SENSOR_FINISH,id) == EngineResponse::SHOW_PROCESS_SCREEN);
            assert(!powered() && engine.currentStage == Stage::FINISHING_WORK);
        } else assert(engine.currentStage == Stage::RAZGON && powered());
        saveBmeLog();
        out << 1; return 0;
    }
    if (test == "bmeMidterm") {
        // 89°C ниже уставки 90°C при нормальном давлении. После восстановления при 950 гПа порог достигнут.
        cfg.midterm = 900; cfg.bakStopTemp = 99;
        engine.changeStage(Stage::OTBOR);
        engine.update();
        pressurePa = 0;
        tick(2500);
        assert(!data.isBmeValid());
        data.tank.value = 89;
        engine.update();
        assert(engine.currentStage == Stage::OTBOR);
        temp[3] = 89; pressurePa = 95000;
        sensors.lastBmeRetryMs = millis() - 30000;
        tick(6000);
        assert(data.isBmeValid() && engine.currentStage == Stage::REPLACEMENT);
        out << 1; return 0;
    }
    if (test == "alarmFrames") {
        // Реальные снимки модели и тот же JSON, который уходит в оба канала.
        auto capture = [&] {
            ProcessFrame frame;
            assert(engine.getFrame(frame));
            String json = "{";
            appendSafety(json, frame);
            out << json << "\"tsa\":" << frame.sensors.tsa.value << ",\"box_temp\":"
                << frame.sensors.boxTemp << "}\n";
        };
        capture();
        boxReading = 70;
        tick(4000);
        capture();
        temp[0] = 95;
        tick(6000);
        capture();
        const auto since = engine.alarmStartTime;
        temp[0] = -127;
        boxReading = NAN;
        bmeAddress = -1;
        tick(7000);
        capture();
        temp[0] = 20;
        tick(4000);
        assert(!data.isTsaValid());
        capture();
        tick(2200);
        capture();
        // А12. Ускоряем только срок поиска, сам опрос возобновляет адаптер.
        bmeAddress = 0x76;
        sensors.lastBmeRetryMs = millis() - 30000;
        boxReading = 25;
        tick(3000);
        capture();
        temp[0] = 95;
        tick(6000);
        assert(engine.alarmStartTime != since);
        capture();
        clockms = engine.alarmStartTime + 180000;
        engine.update();
        assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
        capture();
        return 0;
    }

    if (test.rfind("safety.", 0) == 0) {
        const string mode = test.substr(7);
        const auto tsa = AlarmType::ALARM_TSA, box = AlarmType::ATTENTION_BOX;
        logger.messages.clear();
        // Статус LCD, опубликованный снимок и выбранный звук должны совпадать.
        auto expect = [&](AlarmType sound) {
            ProcessFrame frame;
            assert(engine.getFrame(frame));
            const auto safety = sound == tsa ? SafetyState::WARNING_TSA :
                                sound == box ? SafetyState::WARNING_BOX : SafetyState::NORMAL;
            assert(frame.status.safety == safety && frame.status.alarm == sound);
            assert(outputs.currentAlarm == sound);
            if (sound == tsa) {
                assert(frame.status.line2.find("ALARMTSA") != string::npos);
                assert(frame.status.alarmTimerSec > 0);
                assert(outputs.bsm.totalCount == 3);
            } else {
                assert(frame.status.line2.find(sound == box ? "ATTENT" : "NORMA") != string::npos);
                assert(!frame.status.alarmTimerSec);
                if (sound == box) assert(outputs.bsm.totalCount == 2);
            }
        };
        auto step = [&] {
            clockms += 10;
            if (data.tsa.status == SensorStatus::OK) data.tsa.readAt = millis();
            engine.update();
            engine.flushSensorEvent();
        };
        auto hot = [&] { data.tsa.value = cfg.tsaLimit + 1; step(); expect(tsa); };
        auto setBox = [&](float t) { data.boxTemp = t; step(); };
        // Обе границы, обычные значения и возврат звука BOX после TSA.
        if (mode == "lowLimits" || mode == "midLimits" || mode == "highLimits") {
            cfg.boxMaxTemp = mode == "lowLimits" ? 50 : mode == "highLimits" ? 70 : 60;
            cfg.tsaLimit = mode == "lowLimits" ? 40 : mode == "highLimits" ? 55 : 45;
            const auto stage = engine.currentStage;
            for (float offset : {-0.1f, 0.0f}) {
                data.tsa.value = cfg.tsaLimit + offset;
                setBox(cfg.boxMaxTemp + offset);
                expect(AlarmType::NONE);
            }
            setBox(cfg.boxMaxTemp + 0.1f);
            expect(box);
            data.tsa.value = cfg.tsaLimit + 0.1f;
            step();
            expect(tsa);
            assert(engine.alarmBOX_Active && state.alarmTimerSec == 180);
            data.tsa.value = cfg.tsaLimit;
            step();
            expect(box);
            setBox(cfg.boxMaxTemp);
            expect(AlarmType::NONE);
            assert(engine.currentStage == stage);
        } else if (mode == "stop" || mode == "deadline" || mode == "finish" || mode == "next") {
            if (mode == "finish" || mode == "next") engine.changeStage(Stage::VALVE_CAL);
            data.boxTemp = 70;
            data.tsa.value = 95;
            step();
            const auto since = engine.alarmStartTime;
            assert(engine.alarmBOX_Active && engine.alarmTSA_Active);
            clockms += 50000;
            data.tsa.status = SensorStatus::OFF;
            engine.update();
            assert(state.alarmTimerSec == 130);
            if (mode == "stop") {
                cmd(Cmd::STOP_PROCESS);
                engine.update();
                assert(!powered() && engine.currentStage == Stage::FINISHING_WORK);
            }
            if (mode == "finish" || mode == "next") {
                cmd(mode == "finish" ? Cmd::FINISH_CALIBRATION : Cmd::NEXT_STAGE);
                engine.update();
                assert(engine.currentStage != Stage::VALVE_CAL && state.alarmTimerSec == 130);
                assert(engine.alarmStartTime == since && outputs.currentAlarm == tsa);
            }
            clockms = since + 180000;
            engine.update();
            assert(!powered() && engine.currentStage == Stage::FINISHING_WORK);
            assert(reports == 1 && engine.alarmBOX_Active && engine.alarmTSA_Active);
            assert(logger.count("VREAC time elapsed") == (mode == "stop" ? 0 : 1));
            if (mode != "stop") assert(state.safety == SafetyState::EMERGENCY);
        } else if (mode == "tsaLoss" || mode == "bothLoss" || mode == "boxLoss") {
            // Реальный путь ошибки через адаптер. При ошибке BME не подтверждаем
            // остывание старым числом, даже если на шине снова ответил его адрес.
            boxReading = 70;
            temp[0] = 95;
            tick(6000);
            expect(tsa);
            const auto since = engine.alarmStartTime;
            if (mode != "boxLoss") temp[0] = -127;
            if (mode != "tsaLoss") {
                boxReading = NAN;
                bmeAddress = -1;
            }
            tick(7000);
            assert(engine.alarmBOX_Active && engine.alarmStartTime == since);
            assert(state.alarmTimerSec == 180 - (millis() - since)/1000);
            expect(tsa);
            temp[0] = 20;
            if (mode != "boxLoss") {
                tick(4000);
                assert(!data.isTsaValid());
                expect(tsa);
            }
            tick(6100);
            expect(box);
            if (mode != "tsaLoss") {
                assert(!sensors.hasBoxSample() && !logger.count("BOX Normal"));
                bmeAddress = 0x76;
                boxReading = 25;
                sensors.lastBmeRetryMs = millis() - 30000;
                tick(20);
                assert(!sensors.hasBoxSample());
                expect(box);
                assert(sensors.bmeInitialized && !data.isBmeValid());
            }
            boxReading = 25;
            tick(3000);
            expect(AlarmType::NONE);
        } else {
            // Оба порядка, одновременное появление и снятие в разных порядках.
            if (mode == "boxFirst") {
                setBox(70);
                expect(box);
            }
            if (mode == "same") data.boxTemp = 70;
            hot();
            const auto since = engine.alarmStartTime;
            const auto beep = outputs.bsm.stepStart;
            setBox(70);
            assert(engine.alarmBOX_Active && engine.alarmStartTime == since);
            expect(tsa);
            assert(outputs.bsm.stepStart == beep);
            if (mode == "boxClears" || mode == "short") {
                setBox(cfg.boxMaxTemp);
                expect(tsa);
                assert(!engine.alarmBOX_Active && outputs.bsm.stepStart == beep);
                if (mode == "short") {
                    setBox(70);
                    expect(tsa);
                    setBox(25);
                }
            }
            data.tsa.value = cfg.tsaLimit;
            step();
            expect((mode == "boxClears" || mode == "short") ? AlarmType::NONE : box);
            const auto after = outputs.bsm.stepStart;
            step();
            assert(outputs.bsm.stepStart == after);
            setBox(25);
            expect(AlarmType::NONE);
        }
        for (int i=0; i<20; ++i) engine.flushSensorEvent();
        std::ofstream log("safety.log");
        for (const auto& line : logger.messages) log << line << "\n";
        assert(log.good());
        out << 1;
        return 0;
    }

    if (test == "alarmDeadline" || test == "staleHeat" || test == "staleTank") {
        if (test == "alarmDeadline") {
            data.tsa.value = 95;
            engine.update();
            assert(engine.alarmTSA_Active);
            const auto deadline = engine.alarmStartTime + cfg.emergencyTime*60000UL;
            // После обрыва третье нормальное чтение попало точно на границу.
            data.tsa.status = SensorStatus::OFF;
            clockms = deadline - 1;
            engine.update();
            assert(engine.currentStage == Stage::RAZGON);
            clockms = deadline;
            data.tsa.status = SensorStatus::OK;
            data.tsa.readAt = millis();
            data.tsa.value = 24;
            engine.update();
            assert(engine.currentStage == Stage::FINISHING_WORK && !powered());
        } else if (test == "staleTank") {
            data.tank.value = 99;
            clockms = data.tank.readAt + 4000;
            engine.update();
            assert(engine.currentStage == Stage::RAZGON && !state.strengthBakValid);
            cmd(Cmd::STOP_PROCESS);
            assert(!powered() && engine.currentStage == Stage::FINISHING_WORK);
        } else {
            // Позднее редактирование старого кадра без нового чтения не создаёт тревогу.
            data.tsa.value = 95;
            clockms = data.tsa.readAt + 4000;
            engine.update();
            assert(!engine.alarmTSA_Active && !data.isTsaValid());
        }
        out << 1;
        return 0;
    }
    if (test == "fallbackStop") {
        engine.emergencyStop();
        auto start = engine.stageStartTime;
        engine.emergencyStop();
        cmd(Cmd::STOP_PROCESS);
        assert(start == engine.stageStartTime && !powered() && reports == 1);
        assert(outputs.isWaterValveOpen() && engine.processRunning);
        cmd(Cmd::NEXT_STAGE);
        engine.update();
        assert(!engine.processRunning && !configManager.isProcessRunning());
        out << 1;
        return 0;
    }
    // Снимки длительностей на старте и точное истечение по модельным часам.
    if (test.rfind("endTime.",0) == 0) {
        int delay, cool;
        assert(sscanf(test.c_str(),"endTime.%d.%d",&delay,&cool)==2);
        cfg.bakstopDelaySec = delay;
        cfg.coolingDurationSec = cool;
        engine.changeStage(Stage::BAKSTOP);
        cfg.bakstopDelaySec = delay == 0 ? 30 : 0;
        if (delay) {
            clockms = engine.stageStartTime + delay*1000 - 1;
            engine.handleDistBakstop();
            assert(engine.currentStage == Stage::BAKSTOP);
            ++clockms;
        }
        engine.handleDistBakstop();
        assert(engine.currentStage == Stage::FINISHING_WORK && state.finishingRemainSec == cool);
        cfg.coolingDurationSec = cool == 60 ? 600 : 60;
        clockms = engine.stageStartTime + cool*1000 - 1;
        engine.handleFinishingWork();
        assert(state.finishingRemainSec == 1 && outputs.isWaterValveOpen());
        ++clockms;
        engine.handleFinishingWork();
        assert(!engine.processRunning && !outputs.isWaterValveOpen());
        out << 1; return 0;
    }
    // Ввод с корпуса. Ноль и превышение диапазона сохраняют прежнюю калибровку.
    // Часы стенда сами не переключают клапан. Имитируем реальные команды на границах импульсов.
    auto runValvePulses=[&](const CalibWizardState& w) {
        for(int s=1;s<w.testDurationSec;s++){
            clockms=w.testStartTime+s*1000;
            outputs.update();
        }
        clockms=w.testStartTime+w.testDurationSec*1000;
    };
    if (test.rfind("timing21.",0)==0) {
        int valve,mode;
        assert(sscanf(test.c_str(),"timing21.%d.%d",&valve,&mode)==2);
        engine.changeStage(Stage::VALVE_CAL);
        auto& menu=*engine.valveCalMenu;
        auto& w=menu.getWizardState();
        outputs.setBodyValveType(valve!=3);
        cfg.calibCapacitySec=60;
        const auto old=EEPROM.persisted;
        for(Cmd action:{Cmd::CALIB_START_DRY,Cmd::CALIB_START_FLUSH}){
            assert(engine.handleCommand(action,valve)==EngineResponse::OK);
            runValvePulses(w); menu.update();
            assert(!w.measuredMs && !w.openedMs);
        }
        assert(engine.handleCommand(Cmd::CALIB_START_CAPACITY,valve)==EngineResponse::OK);
        cfg.calibCapacitySec=30;
        unsigned opened=30000, total=60000;
        if(mode==0) runValvePulses(w);
        if(mode==1 || mode==2){
            // Задержка первого закрытия и неполный последний импульс.
            clockms=w.testStartTime+1250; outputs.update();
            for(int i=2;i<=60;i++){clockms=w.testStartTime+i*1000; outputs.update();}
            total=mode==1?60000:60400;
            opened=total-29750;
        }
        if(mode==3) opened=60000; // Между стартом и концом не было команды закрытия.
        if(mode==4){
            // 30 мл за минуту при 6 с открытия.
            for(int i=1;i<=11;i++){clockms=w.testStartTime+i*1000; outputs.update();}
            opened=6000;
        }
        if(mode==5){outputs.cancelValveTiming(); opened=total=0;}
        if(mode==6){
            menu.handleBackButton();
            assert(!w.measuredMs && !w.openedMs && !menu.hasResults() && EEPROM.persisted==old);
            out<<1;return 0;
        }
        clockms=w.testStartTime+(total?total:60000);
        menu.update();
        assert(w.measuredMs==total && w.openedMs==opened);
        const auto result=engine.handleCommand(Cmd::CALIB_SET_VOLUME,30,valve,w.measurementId);
        if(!total) assert(result==EngineResponse::ERROR_INVALID_STATE && !menu.hasResults());
        else {
            assert(result==EngineResponse::OK);
            assert(fabs(w.calculatedCapacity-1800000.0/opened)<0.001);
            assert(fabs(w.averageMlHour-108000000.0/total)<0.001);
            assert(w.pending[valve-1]==int(1800000.0/opened+0.5));
        }
        assert(EEPROM.persisted==old);
        out<<1;return 0;
    }
    // А20. Оба выхода при каждом активном шаге. Проверяем журнал и запоздалый ввод.
    if(test.rfind("owner.",0)==0) {
        int v,stage,finish;
        assert(sscanf(test.c_str(),"owner.%d.%d.%d",&v,&stage,&finish)==3);
        engine.changeStage(Stage::VALVE_CAL);
        auto& menu=*engine.valveCalMenu;
        auto& w=menu.getWizardState();
        const auto old=EEPROM.persisted;
        const Cmd starts[]={Cmd::CALIB_START_DRY,Cmd::CALIB_START_FLUSH,Cmd::CALIB_START_CAPACITY};
        assert(engine.handleCommand(Cmd::CALIB_SET_VOLUME,77,v,0)==EngineResponse::ERROR_INVALID_STATE);
        for(int i=0;i<3;i++){
            assert(engine.handleCommand(starts[i],v)==EngineResponse::OK);
            if(i==stage) break;
            runValvePulses(w);
            menu.update();
        }
        if(stage>=4) assert(engine.handleCommand(Cmd::CALIB_SET_VOLUME,stage==4?1:77,v,w.measurementId)==EngineResponse::OK);
        const int id=w.measurementId;
        const Cmd exit=finish?Cmd::FINISH_CALIBRATION:Cmd::NEXT_STAGE;
        const auto writes=pinWrites;
        assert(engine.handleCommand(exit,0)==EngineResponse::ERROR_INVALID_STATE);
        assert(engine.currentStage==Stage::VALVE_CAL && w.active && pinWrites==writes);
        assert(logger.count("Закончите или отмените калибровку")==1);
        assert(w.isTestRunning==(stage<3));
        if(stage!=3) assert(engine.handleCommand(Cmd::CALIB_SET_VOLUME,77,v,id)==EngineResponse::ERROR_INVALID_STATE);
        if(stage!=5) menu.handleBackButton();
        assert(!w.isTestRunning && w.step==CalibStep::RESULT);
        assert(!outputs.isHeadValveCycling() && !outputs.isBodyValveCycling());
        assert(!outputs.isHeadValveOpen() && !outputs.isBodyValveOpen());
        assert(menu.finishReview(false));
        assert(engine.handleCommand(Cmd::CALIB_SET_VOLUME,77,v,id)==EngineResponse::ERROR_INVALID_STATE);
        assert(EEPROM.persisted==old && !cfg.calibrationActive);
        assert(engine.handleCommand(exit,0)==EngineResponse::SHOW_PROCESS_SCREEN);
        assert(engine.currentStage==Stage::SET_PW_AS);
        out<<1; return 0;
    }
    if(test.rfind("table.",0)==0) {
        const int v=test[6]-'0', other=v%3+1;
        const string mode=test.substr(8);
        engine.changeStage(Stage::VALVE_CAL);
        auto& menu=*engine.valveCalMenu;
        auto& w=menu.getWizardState();
        int* caps[]={&cfg.valve_head_capacity,&cfg.valve_body_capacity,&cfg.valve0_body_capacity};
        for(int i=0;i<3;i++) *caps[i]=101+i;
        cfg.calibCapacitySec=60;
        configManager.saveConfig();
        const auto old=EEPROM.persisted;
        auto press=[&](Cmd c,int param=0){return engine.handleCommand(c,param,int(w.valve)+1,w.measurementId);};
        auto complete=[&](){
            assert(w.isTestRunning);
            runValvePulses(w);
            menu.update();
            assert(!w.isTestRunning);
        };
        auto measure=[&](int valve,int ml) {
            assert(engine.handleCommand(Cmd::CALIB_START_DRY,valve)==EngineResponse::OK);
            assert(cfg.calibrationActive && w.active);
            assert(engine.handleCommand(Cmd::CALIB_START_DRY,valve)==EngineResponse::ERROR_INVALID_STATE);
            complete();
            assert(engine.handleCommand(Cmd::CALIB_START_FLUSH,valve%3+1)==EngineResponse::ERROR_INVALID_STATE);
            assert(engine.handleCommand(Cmd::CALIB_START_FLUSH,valve)==EngineResponse::OK);
            complete();
            assert(engine.handleCommand(Cmd::CALIB_START_CAPACITY,valve)==EngineResponse::OK);
            complete();
            assert(press(Cmd::CALIB_SET_VOLUME,ml)==EngineResponse::OK);
            assert(w.step==CalibStep::RESULT && w.pending[valve-1]==2*ml);
            assert(EEPROM.persisted==old);
        };
        menu.startWizard(CalibValve(v-1));
        menu.handleBackButton();
        assert(!w.active && !cfg.calibrationActive);
        assert(engine.handleCommand(Cmd::CALIB_START_CAPACITY,v)==EngineResponse::ERROR_INVALID_STATE);
        for(int bad:{0,4}) assert(engine.handleCommand(Cmd::CALIB_START_DRY,bad)==EngineResponse::ERROR_INVALID_STATE);
        measure(v,70);
        const int first=w.measurementId;
        assert(press(Cmd::NEXT_STAGE)==EngineResponse::ERROR_INVALID_STATE);
        assert(press(Cmd::FINISH_CALIBRATION)==EngineResponse::ERROR_INVALID_STATE);
        assert(engine.currentStage==Stage::VALVE_CAL);
        if(mode=="back" || mode=="cancel" || mode=="stop") {
            assert(engine.handleCommand(Cmd::CALIB_START_DRY,other)==EngineResponse::OK);
            assert(engine.handleCommand(Cmd::CALIB_CANCEL,0,v,first)==EngineResponse::ERROR_INVALID_STATE);
            if(mode=="stop") {
                cmd(Cmd::STOP_PROCESS);
                assert(!w.active && !cfg.calibrationActive && !menu.hasResults() && *caps[v-1]==100+v);
                out<<1; return 0;
            }
            if(mode=="back") menu.handleBackButton(); else assert(press(Cmd::CALIB_CANCEL)==EngineResponse::OK);
            assert(!w.isTestRunning && w.step==CalibStep::RESULT && !outputs.isHeadValveOpen() && !outputs.isBodyValveOpen());
            assert(w.pending[v-1]==140 && !w.pending[other-1]);
        }
        if(mode=="lock") {
            RectSetupMenu rect(&lcd,&configManager);
            for(int i=0;i<10;i++) rect.handleDownButton();
            for(int i=0;i<3;i++) {
                rect.handleSetButton(); rect.handleUpButton(); rect.handleSetButton();
                assert(*caps[i]==101+i);
                rect.handleBackButton(); rect.handleDownButton();
            }
            for(auto key:{"valve_head_capacity","valve_body_capacity","valve0_body_capacity"}) {
                String reason;
                assert(!configManager.saveChanges(SettingsUpdate(String("{\"")+key+"\":240,\"power\":2000}",false),&reason));
                assert(reason.length() && EEPROM.persisted==old);
            }
        }
        if (mode=="redo" || mode=="invalid" || mode=="warning") {
            assert(press(Cmd::CALIB_REDOMEASURE)==EngineResponse::OK);
            assert(w.step==CalibStep::CAPACITY);
            assert(engine.handleCommand(Cmd::CALIB_START_CAPACITY,v)==EngineResponse::OK);
            complete();
            if(mode=="invalid") {
                assert(press(Cmd::CALIB_SET_VOLUME,501)==EngineResponse::ERROR_INVALID_STATE);
                menu.handleBackButton();
            } else if(mode=="warning") {
                assert(press(Cmd::CALIB_SET_VOLUME,1)==EngineResponse::OK && w.sanityWarn);
                menu.handleBackButton();
            } else assert(press(Cmd::CALIB_SET_VOLUME,70)==EngineResponse::OK);
            assert(w.step==CalibStep::RESULT && w.pending[v-1]==140 && EEPROM.persisted==old);
        }
        if(mode=="multi" || mode=="repeat") measure(other,80);
        if(mode=="repeat") measure(v,90);
        if(mode=="failed" || mode=="readback") {
            EEPROM.failCommit=mode=="failed"; EEPROM.badReadback=mode=="readback";
            assert(press(Cmd::CALIB_COMMIT)==EngineResponse::ERROR_INVALID_STATE);
            assert(w.active && w.writeError && w.pending[v-1]==140 && EEPROM.persisted==old);
            EEPROM.failCommit=EEPROM.badReadback=false;
        }
        if(mode=="discard") {
            assert(press(Cmd::CALIB_DISCARD)==EngineResponse::OK);
            assert(EEPROM.persisted==old);
        } else if(mode=="lcd") {
            menu.handleSetButton(); menu.handleUpButton(); menu.handleSetButton();
        } else {
            assert(press(Cmd::CALIB_COMMIT)==EngineResponse::OK);
        }
        assert(!w.active && !cfg.calibrationActive && !menu.hasResults() && !menu.isReadyToExit());
        assert(engine.currentStage==Stage::VALVE_CAL);
        EEPROM.bytes=EEPROM.persisted;
        configManager.loadConfig();
        for(int i=1;i<=3;i++) {
            int expected=100+i;
            if(i==v && mode!="discard") expected=mode=="repeat"?180:140;
            if(i==other && (mode=="multi"||mode=="repeat")) expected=160;
            assert(*caps[i-1]==expected);
        }
        assert(press(Cmd::NEXT_STAGE)==EngineResponse::SHOW_PROCESS_SCREEN);
        assert(engine.currentStage==Stage::SET_PW_AS);
        out<<1; return 0;
    }
    if (test.rfind("capInput.",0) == 0) {
        int valve, ml;
        assert(sscanf(test.c_str(),"capInput.%d.%d",&valve,&ml)==2);
        engine.changeStage(Stage::VALVE_CAL);
        auto& menu = *engine.valveCalMenu;
        auto& w = menu.getWizardState();
        int* caps[] = {&cfg.valve_head_capacity,&cfg.valve_body_capacity,&cfg.valve0_body_capacity};
        for (int i=0;i<3;i++) *caps[i] = 123+i;
        cfg.calibCapacitySec = 60;
        configManager.saveConfig();
        const auto old = EEPROM.persisted;
        menu.startWizard(CalibValve(valve-1));
        for (int step=0; step<3; ++step) {
            menu.handleSetButton();
            assert(w.isTestRunning);
            runValvePulses(w);
            menu.update();
        }
        assert(w.step == CalibStep::INPUT_VOLUME && !w.enteredVolume && !w.sanityWarn);
        assert(engine.handleCommand(Cmd::CALIB_SET_VOLUME,30,valve%3+1,w.measurementId)==EngineResponse::ERROR_INVALID_STATE && EEPROM.persisted==old);
        if (ml) {
            menu.handleUpButton();
            assert(w.enteredVolume == 1);
            w.enteredVolume = ml;
        }
        if (ml==30 || ml==31) {
            int first = w.measurementId;
            assert(first>0);
            assert(engine.handleCommand(Cmd::CALIB_REDOMEASURE,0,valve,first)==EngineResponse::OK);
            menu.handleSetButton();
            runValvePulses(w);
            menu.update();
            assert(w.step==CalibStep::INPUT_VOLUME && w.measurementId>0 && w.measurementId!=first);
            for (auto cmd : {Cmd::CALIB_SET_VOLUME,Cmd::CALIB_REDOMEASURE,Cmd::CALIB_SAVE_ANYWAY})
                assert(engine.handleCommand(cmd,ml,valve,first)==EngineResponse::ERROR_INVALID_STATE);
            assert(EEPROM.persisted==old && w.step==CalibStep::INPUT_VOLUME);
            http.body = String("{\"cmd\":\"CALIB_SET_VOLUME\",\"valve\":")+String(valve)+",\"volume\":30}";
            CommandEndpoint{}.handleApiCommand();
            assert(http.code==400 && queue.empty());
            http.body = String("{\"cmd\":\"CALIB_SET_VOLUME\",\"valve\":")+String(valve)+",\"volume\":"+String(ml)+",\"measurementId\":"+String(w.measurementId)+"}";
            CommandEndpoint{}.handleApiCommand();
            assert(http.code==200 && queue.size()==1 && queue.back().measuredValve==valve);
            auto msg=queue.back();
            engine.executeQueued(msg);
            assert(engine.handleCommand(msg.command,msg.param,msg.measuredValve,msg.measurementId)==EngineResponse::ERROR_INVALID_STATE);
        } else menu.handleSetButton();
        int expected = 122+valve;
        if (ml<=0 || ml>500) {
            assert(w.invalidMeasure && !w.sanityWarn && EEPROM.persisted == old);
            menu.handleBackButton();
            assert(w.step == CalibStep::RESULT && !menu.hasResults());
        } else {
            if (ml < 10) {
                assert(w.sanityWarn && EEPROM.persisted == old);
                menu.handleSetButton();
            }
            assert(w.step == CalibStep::RESULT);
            expected = 2*ml;
            assert(w.pending[valve-1]==expected && EEPROM.persisted==old);
            menu.handleBackButton();
            assert(w.step==CalibStep::RESULT && menu.finishReview(true));
            assert(w.step == CalibStep::IDLE);
        }
        EEPROM.bytes = EEPROM.persisted;
        configManager.loadConfig();
        for (int i=0;i<3;i++) assert(*caps[i] == (i==valve-1 ? expected : 123+i));
        out << 1; return 0;
    }
    if (test.rfind("calTime.",0) == 0) {
        int item,valve,sec;
        assert(sscanf(test.c_str(),"calTime.%d.%d.%d",&item,&valve,&sec)==3);
        engine.changeStage(Stage::VALVE_CAL);
        auto& menu = *engine.valveCalMenu;
        auto& w = menu.getWizardState();
        const Cmd starts[] = {Cmd::CALIB_START_DRY,Cmd::CALIB_START_FLUSH,Cmd::CALIB_START_CAPACITY};
        int* timers[] = {&cfg.calibDrySec,&cfg.calibFlushSec,&cfg.calibCapacitySec};
        *timers[item] = sec;
        // Проходим обязательные шаги перед проверкой нужного таймера или СТОП.
        for(int i=0;i<item;i++){
            auto& m=*engine.valveCalMenu;
            engine.handleCommand(i?Cmd::CALIB_START_FLUSH:Cmd::CALIB_START_DRY,valve);
            auto& step=m.getWizardState();
            assert(step.isTestRunning);
            clockms=step.testStartTime+step.testDurationSec*1000;
            m.update();
        }
        engine.handleCommand(starts[item],valve);
        *timers[item] = sec == 30 ? 60 : 30;
        assert(w.isTestRunning && w.testDurationSec == sec);
        clockms = w.testStartTime + sec*1000 - 1;
        menu.update();
        assert(w.isTestRunning);
        ++clockms;
        menu.update();
        assert(!w.isTestRunning);
        out << 1; return 0;
    }
    if (test.rfind("abort", 0) == 0) {
        const int n = std::stoi(test.substr(5));
        engine.changeStage(Stage::VALVE_CAL);
        auto& menu = *engine.valveCalMenu;
        auto& w = menu.getWizardState();
        const int valve = n % 3 + 1;
        const auto capacity = cfg.valve_head_capacity;
        if (n / 3 < 3) {
            const Cmd starts[] = {Cmd::CALIB_START_DRY, Cmd::CALIB_START_FLUSH, Cmd::CALIB_START_CAPACITY};
            // Проходим обязательные шаги перед проверкой нужного таймера или СТОП.
        for(int i=0;i<n/3;i++){
            auto& m=*engine.valveCalMenu;
            engine.handleCommand(i?Cmd::CALIB_START_FLUSH:Cmd::CALIB_START_DRY,valve);
            auto& step=m.getWizardState();
            assert(step.isTestRunning);
            clockms=step.testStartTime+step.testDurationSec*1000;
            m.update();
        }
        engine.handleCommand(starts[n / 3], valve);
            assert(w.isTestRunning);
        } else {
            menu.currentState = CalibState(n / 3 - 3);
            w.valve = CalibValve(valve - 1);
            w.enteredVolume = w.pendingVolume = 123;
            w.sanityWarn = true;
        }
        cmd(Cmd::STOP_PROCESS);
        engine.handleCommand(Cmd::CALIB_SET_VOLUME, 234);
        cmd(Cmd::CALIB_SAVE_ANYWAY);
        engine.handleCommand(Cmd::CALIB_START_CAPACITY, valve);
        clockms += 150000;
        cmd(Cmd::STOP_PROCESS);
        engine.update();
        assert(!w.isTestRunning && w.step == CalibStep::IDLE && !w.sanityWarn && !w.pendingVolume);
        assert(!outputs.isHeadValveOpen() && !outputs.isBodyValveOpen() && !powered());
        assert(reports == 1 && cfg.valve_head_capacity == capacity && state.finishingRemainSec <= 150);
        out << 1;
        return 0;
    }
    if (test == "returnAbsent" || test == "returnValid") {
        // Стандарт. TSAR возвращается к опоре до истечения повторной стабилизации.
        cfg.teloRefDelayMin = 0;
        cfg.reklapTime = 3;
        data.tsar.value = 78;
        engine.changeStage(Stage::TELO);
        engine.update();
        assert(engine.teloRefCaptured && engine.teloBmeReferenceCaptured == (test == "returnValid"));
        ProcessFrame frame;
        assert(engine.getFrame(frame) && (frame.referencePressure > 0) == engine.teloBmeReferenceCaptured);
        data.tsar.value = 79;
        engine.update();
        assert(engine.currentStage == Stage::NASEBYA && engine.counter == 1);
        data.tsar.value = 78;
        clockms = engine.stageStartTime + cfg.reklapTime * 60000UL;
        data.tsar.readAt = millis(); // новый замер после скачка часов для проверки BME
        for (int i = 0; i < 3; ++i) engine.update();
        out << (engine.currentStage == Stage::TELO) << "/" << (engine.currentStage == Stage::FINISHING_WORK);
    } else if (test == "bmeTemp" || test == "bmePress" || test == "bmeHum" || test == "bmeLog") {
        assert(data.isBmeValid() && bmeReads);
        if (test == "bmeTemp") boxReading = NAN;
        else if (test == "bmeHum") humidityReading = NAN;
        else pressurePa = NAN;
        tick(2500);
        assert(!data.isBmeValid());
        int before = bmeReads;
        boxReading = 31;
        pressurePa = 99000;
        humidityReading = 51;
        bool premature = false, stale = false;
        // Проходим две границы автоповтора, проверяем и момент записи в журнал.
        for (int i = 0; i < 6500; ++i) {
            tick(10);
            if (bmeReads == before) {
                premature |= logger.count("BME280 restored") > 0;
                stale |= data.isBmeValid();
            }
        }
        saveBmeLog();
        if (test == "bmeLog") {
            out << logger.count("BME280 read error") << "/" << logger.count("BME280 restored")
                << "/" << premature;
        } else {
            out << (bmeReads > before) << "/" << data.isBmeValid() << "/"
                << (data.boxTemp == 31 && data.pressure == 990 && data.humidity == 51)
                << "/" << stale;
        }
    } else if (test.rfind("timer.", 0) == 0) {
        timerProbe(test.substr(6));
    } else if (test == "activeValve") {
        engine.changeStage(Stage::VALVE_CAL);
        // Проходим обязательные шаги перед проверкой нужного таймера или СТОП.
        for(int i=0;i<2;i++){
            auto& m=*engine.valveCalMenu;
            engine.handleCommand(i?Cmd::CALIB_START_FLUSH:Cmd::CALIB_START_DRY,1);
            auto& step=m.getWizardState();
            assert(step.isTestRunning);
            clockms=step.testStartTime+step.testDurationSec*1000;
            m.update();
        }
        engine.handleCommand(Cmd::CALIB_START_CAPACITY, 1);
        engine.update();
        assert(engine.valveCalMenu->getWizardState().isTestRunning);
        cmd(Cmd::STOP_PROCESS);
        engine.update();
        out << engine.valveCalMenu->getWizardState().isTestRunning << "/"
            << (outputs.isHeadValveOpen() || outputs.isBodyValveOpen()) << "/" << powered();
    } else if (test == "signal") {
        // Реальное обновление датчиков, включая очистку фильтра и обратное подключение.
        temp[0] = 95;
        tick(6000);
        assert(engine.alarmTSA_Active);
        temp[0] = -127;
        tick(8000);
        assert(!data.isTsaValid() && data.tsa.value == -127);
        const bool kept = engine.alarmTSA_Active && state.alarmTimerSec > 0;
        temp[0] = 20;
        tick(4990);
        assert(!data.isTsaValid() && engine.alarmTSA_Active); // только два ответа
        tick(10);
        assert(data.isTsaValid());
        engine.update(); // после третьего чтения решение принимает следующий проход loop
        out << kept << "/" << engine.alarmTSA_Active << "/"
            << logger.count("TSA LIMIT") << "/" << logger.count("TSA Normal");
    } else if (test == "recover") {
        logger.messages.clear();
        temp[3] = -127;
        tick(8000);
        assert(!data.isTankValid());
        const int loss = logger.count("TANK");
        temp[3] = 23;
        tick(6000);
        assert(data.isTankValid());
        out << loss << "/" << logger.count("TANK") - loss;
    } else if (test == "stop" || test == "twice" || test == "wizard" || test == "late") {
        if (test == "wizard") engine.changeStage(Stage::VALVE_CAL);
        cmd(Cmd::STOP_PROCESS);
        if (test == "twice") cmd(Cmd::STOP_PROCESS);
        engine.update();
        if (test == "late") {
            clockms += 150000;
            engine.update();
            const auto before = state.finishingRemainSec;
            assert(before > 0 && before < 300);
            cmd(Cmd::STOP_PROCESS);
            engine.update();
            out << (state.finishingRemainSec <= before);
        } else {
            out << (engine.currentStage == Stage::FINISHING_WORK)
                << "/" << powered() << "/" << outputs.isWaterValveOpen();
        }
    } else if (test == "report" || test == "timeoutReport" || test == "lastRow") {
        tick(12000);
        if (test == "timeoutReport") {
            data.tsa.value = 95;
            engine.update();
            clockms += 180000;
            engine.update();
        } else cmd(Cmd::STOP_PROCESS);
        engine.update();
        assert(reports == 1 && !rows.empty());
        if (test == "lastRow") out << rows.back().heaterOn;
        else out << reportPowered;
    } else if (test == "scan") {
        cmd(Cmd::IDENTIFY_TSA);
        clockms += 1100;
        sensors.update();
        engine.update();
        out << (sm->isCalibrating(SENSOR_TSA) || state.webCalibStatus == 1);
    } else if (test == "loss" || test == "pair") {
        temp[3] = -127;
        if (test == "pair") temp[2] = -127;
        tick(8000);
        assert(!data.isTankValid() && (test != "pair" || !data.isTsarValid()));
        out << (state.sensorErrorMsg.find("TANK") != string::npos);
        if (test == "pair") out << "/" << (state.sensorErrorMsg.find("TSAR") != string::npos);
    } else if (test == "box" || test == "overlap" || test == "brief") {
        if (test != "brief") {
            boxReading = 70;
            tick(5000);
            assert(engine.alarmBOX_Active);
        }
        if (test != "box") {
            temp[0] = 95;
            tick(6000);
            assert(engine.alarmTSA_Active);
        }
        if (test == "brief") {
            boxReading = 70;
            tick(5000);
            boxReading = 25;
            tick(5000);
            out << logger.count("BOX OVERHEAT") << "/" << logger.count("BOX Normal");
        } else {
            temp[0] = 20;
            tick(5000);
            out << (state.safety == SafetyState::WARNING_BOX) << "/"
                << (outputs.currentAlarm == AlarmType::ATTENTION_BOX);
        }
    } else if (test == "next" || test == "exit" || test == "lostExit" || test == "lossTimer") {
        engine.changeStage(Stage::VALVE_CAL);
        data.tsa.value = 95;
        engine.update();
        assert(engine.alarmTSA_Active && state.alarmTimerSec == 180);
        clockms += 50000;
        // В exit/next температура всё ещё превышена, а не просрочена.
        if (test == "exit" || test == "next") data.tsa.readAt = millis();
        if (test == "lostExit" || test == "lossTimer") {
            data.tsa.status = SensorStatus::OFF;
            data.tsa.value = -127;
        }
        engine.update();
        assert(state.alarmTimerSec == 130);
        if (test != "lossTimer") cmd(test == "next" ? Cmd::NEXT_STAGE : Cmd::FINISH_CALIBRATION);
        engine.update();
        const auto active = engine.alarmTSA_Active;
        const auto left = state.alarmTimerSec;
        clockms += 130000;
        engine.update();
        out << active << "/" << left << "/" << (engine.currentStage == Stage::FINISHING_WORK);
    } else if (test == "limit") {
        data.tsa.value = cfg.tsaLimit;
        engine.update();
        out << engine.alarmTSA_Active;
    } else return 2;
    return 0;
}
