// П5. Вызываем реальные обработчики и передачу. Порядок переключения задач
// задаёт стенд: пока одно соединение ждёт, обслуживаем другой запрос.
namespace sdWebTest {
using QueueHandle_t=void*;
constexpr int HTTP_GET=1,pdPASS=1,portMAX_DELAY=-1;
bool locked=false,busy=false,closed=false,stopped=false;
int reads=0,opens=0,mode=0,limit=0;
String reply;
std::map<string,string> files;
std::vector<void*> waiting;
void* xQueueCreate(int size,int){limit=size;return &waiting;}
void vQueueDelete(void*){}
int xTaskCreatePinnedToCore(void(*)(void*),const char*,int,void*,int,void*,int){return pdPASS;}
int xQueueSend(void*,void* slot,int wait){
    assert(!wait && !locked);
    if(int(waiting.size())>=limit)return 0;
    waiting.push_back(*static_cast<void**>(slot));return pdTRUE;
}
int xQueueReceive(void*,void*,int){return 0;}
struct SDScopeLock {
    bool locked=!busy;
    SDScopeLock(){assert(!sdWebTest::locked);sdWebTest::locked=locked;}
    ~SDScopeLock(){sdWebTest::locked=false;}
};
struct File {
    string path;
    size_t pos=0;
    operator bool()const{return !path.empty();}
    bool isDirectory(){assert(locked);return false;}
    void close(){assert(locked);path.clear();closed=true;}
    size_t size(){assert(locked);return files.at(path).size();}
    bool seek(size_t at){assert(locked);pos=at;return mode!=15;}
    size_t read(uint8_t* dst,size_t count){
        assert(locked && pos+count<=size());
        ++reads;
        if(mode==12 && reads==2)return 0;
        memcpy(dst,files.at(path).data()+pos,count);
        pos+=count;
        return count;
    }
};
struct Card {
    bool exists(String name){assert(locked);return files.count(name);}
    File open(String path,const char*){assert(locked);++opens;return {exists(path)?path:String("")};}
} SD;
struct Log {
    int generation=6,errors=0;
    uint32_t logGenerationLocked(){assert(locked);return generation;}
    void log(String){assert(!locked);++errors;}
} logger;
namespace mime {
    enum {html,css,js,none};
    struct Entry {const char* endsWith;const char* mimeType;};
    Entry mimeTable[]={{".html","text/html"},{".css","text/css"},{".js","text/javascript"},{"","application/octet-stream"}};
}
struct Chip { unsigned getFreeHeap(){return 10000;} } ESP;
int64_t esp_timer_get_time(){return clockms*1000;}
struct NetworkClient {
    size_t write(const uint8_t* src,size_t n){
        assert(!locked);
        if(!reply.empty() && reads==1){
            if(mode==6)files["/system.log"]+="later";
            if(mode==7){logger.generation++;files["/system.log"]=string(5100,'X');}
            if(mode==8)files.erase("/report/report_RECT_1.html");

            if(mode==10 || mode==11){
                // Полная обычная очередь сохраняет резерв для СТОП.
                if(mode==10){
                    for(int i=0;i<31;i++)assert(enqueueCommand(CommandMessage(Cmd::UP,0)));
                    http.body=R"({"cmd":"STOP","requestId":"abcd"})";
                    CommandEndpoint{}.handleApiCommand();
                    assert(queue.size()==32 && queue.back().command==Cmd::STOP_PROCESS);
                    for(auto& msg:queue){commandDequeued(msg);engine.executeQueued(msg);}
                } else engine.handleCommand(Cmd::STOP_PROCESS,0);
                assert(engine.currentStage==Stage::FINISHING_WORK && !powered());
                stopped=true;
            }
        }
        if(mode==9 && reads==2){
            reply.append((const char*)src,n-1);
            return n-1;
        }
        reply.append((const char*)src,n);
        return n;
    }
    void stop(){assert(!locked);}
};
struct WebServer {
    String address="/index_landscape_knob.html",name="report_RECT_1.html";
    int code=0;
    NetworkClient client(){return {};}
    void send(int c,String,String){assert(!locked);code=c;}
    String uri(){return address;}
    bool hasArg(String){return true;}
    String arg(String){return name;}
    int method(){return HTTP_GET;}
    static String urlDecode(String path){path.replace("%2e",".");return path;}
} web,*server=&web;
#include "web_handlers.inc"
void check(int n){
    mode=n;
    SdWeb::begin();
    string content(5100,'A');
    content[2035]=0;
    const bool journal=n==6||n==7||n==15;
    if(journal)content.replace(0,3,"\xef\xbb\xbf");
    files["/www/index.html"]=content;
    files["/www/index_landscape_knob.html"]=content;
    files["/report/report_RECT_1.html"]=content;
    files["/system.log"]=content;
    if(n==1 || n==3)files.erase("/www/index.html");
    if(n==2 || n==3)files.erase("/www/index_landscape_knob.html");
    if(n==2)files["/www/index.html"]=string(5100,'B');
    if(n==4)web.address="/index_landscape_knob.html";
    if(n==5){web.address="/style.css";files["/www/style.css.gz"]=content;}
    if(n==10 || n==11){
        assert(engine.handleCommand(Cmd::START_DIST,0)==EngineResponse::SHOW_WATER_TEST);
        engine.changeStage(Stage::RAZGON);
    }
    if(n==13)busy=true;
    if(n==16)web.address="/%2e%2e/system.log";
    if(n==17)web.address="/../system.log";
    if(n==18)web.name="report_../1.html";
    if(n==19)files["/www/index.html"]=string(4096,'Q');
    if(n==4||n==5||n==16||n==17)SdWeb::asset(server);
    else if(journal)handleApiLogFile();
    else if(n==8||n==14||n==18)handleReportFile();
    else home();
    assert(!opens && !locked && reply.empty());
    if(n>=16 && n<=18){assert(waiting.empty() && web.code==(n==18?400:404));return;}
    if(n==20){home();home();assert(waiting.size()==2 && web.code==503);}
    assert(!waiting.empty());
    auto req=static_cast<SdWeb::Request*>(waiting.front());
    SdWeb::transfer(*req);
    for(auto p:waiting)delete static_cast<SdWeb::Request*>(p);
    if(n==1||n==3){assert(reply.startsWith("HTTP/1.1 404") && opens==3);return;}
    if(n==13){assert(reply.startsWith("HTTP/1.1 503") && !opens);return;}
    assert(closed && !locked && reply.startsWith("HTTP/1.1 200"));
    auto body=reply.substr(reply.find("\r\n\r\n")+4);
    if(n==7||n==8||n==9||n==12||n==15){
        size_t expected=n==9?4095:2048;
        assert(body.size()==expected && body==content.substr(0,expected) && logger.errors==1);
        assert(reply.indexOf("Content-Length: 5100")>0);return;
    }
    assert(body==(n==2||n==19?files["/www/index.html"]:content));
    if(n<=3)assert(opens==1 && reply.indexOf("text/html")>0);
    if(n==4||n==5)assert(reply.indexOf("Cache-Control: max-age=86400")>0);
    if(n==5)assert(reply.indexOf("text/css")>0 && reply.indexOf("Content-Encoding: gzip")>0);
    if(n==6)assert(reply.indexOf("filename=\"system.log\"")>0);
    if(n==10||n==11)assert(stopped);
    if(n==14)assert(reply.indexOf("text/html; charset=utf-8")>0);
}
}
