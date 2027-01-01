#pragma once
#include <detail/mimetable.h>
#include <new>

// П5. В очереди только указатели. WebServer остаётся у сетевой задачи.
// Фоновый исполнитель владеет копией соединения и не вызывает handleClient.
namespace SdWeb {
enum class Kind { Home, Asset, Report, Journal };
struct Request {
    NetworkClient client;
    String path;
    Kind kind;
};
static QueueHandle_t jobs=nullptr;
// Предварительно для испытаний. Уточнить по времени владения SD и памяти на ESP32.
static uint8_t buffer[2048];

static String contentType(const String& path) {
    for (unsigned i=0;i<mime::none;i++)
        if (path.endsWith(mime::mimeTable[i].endsWith)) return mime::mimeTable[i].mimeType;
    return mime::mimeTable[mime::none].mimeType;
}

// Ограничиваем путь каталогом /www, включая закодированные разделители.
static bool safePath(const String& path) {
    if (!path.startsWith("/") || path.indexOf('\\')>=0) return false;
    for (unsigned i=0;i<path.length();i++) {
        if ((unsigned char)path[i]<32) return false;
        if (path[i]!='/' || i+1>=path.length() || path[i+1]!='.') continue;
        unsigned stop=i+2;
        if (stop<path.length() && path[stop]=='.') ++stop;
        if (stop==path.length() || path[stop]=='/') return false;
    }
    return true;
}

static void enqueue(WebServer* server, Kind kind, const String& path) {
    Request* req=jobs ? new(std::nothrow) Request{server->client(),path,kind} : nullptr;
    if (req && req->path==path && xQueueSend(jobs,&req,0)==pdTRUE) return;
    delete req;
    // Очередь заполнена. Не ждём завершения чужой загрузки.
    server->send(503,"text/plain","File service busy");
}

static void asset(WebServer* server) {
    String uri=server->uri();
    if (server->method()!=HTTP_GET || !safePath(uri) || !safePath(WebServer::urlDecode(uri))) {
        server->send(404,"text/plain","Not Found");
        return;
    }
    if (uri.endsWith("/")) uri+="index.htm";
    enqueue(server,Kind::Asset,"/www"+uri);
}

static bool sendText(NetworkClient& client,const String& text) {
    return client.write((const uint8_t*)text.c_str(),text.length())==text.length();
}

// HTML и журнал открываем заново для каждой порции, чтобы медленный клиент
// не мешал удалению отчёта и смене system.log. Неизменные файлы /www читаем
// последовательно с одного дескриптора. В сеть под замком не пишем.
static void transfer(Request& req) {
    const bool log=req.kind==Kind::Journal;
    const bool resource=req.kind==Kind::Asset;
    const bool reopen=log || req.kind==Kind::Report;
    String type=log?"text/plain; charset=utf-8":req.kind==Kind::Report?
                "text/html; charset=utf-8":resource?contentType(req.path):String("text/html");
    size_t total=0,sent=0;
    uint32_t generation=0,peakUs=0;
    int error=0;
    bool compressed=false,started=false;
    File file;
    do {
        size_t count=0;
        for (int attempt=0;attempt<3;attempt++) {
            if (attempt) delay(10);
            SDScopeLock lock;
            if (!lock.locked) { error=503; break; }
            int64_t begin=esp_timer_get_time();
            if (!file) {
                if (resource && !compressed && !req.path.endsWith(".gz") &&
                    !SD.exists(req.path) && SD.exists(req.path+".gz")) {
                    req.path+=".gz";
                    compressed=true;
                }
                file=SD.open(req.path,"r");
            }
            if (!file) { error=404; continue; }
            error=0;
            if (file.isDirectory()) error=404;
            if (!sent) total=file.size();
            if (log) {
                uint32_t now=logger.logGenerationLocked();
                if (!sent) generation=now;
                if (!now || now!=generation || file.size()<total) error=503;
            }
            if (!error && reopen && sent && (file.size()<total || !file.seek(sent))) error=503;
            count=total-sent;
            if (count>sizeof(buffer)) count=sizeof(buffer);
            if (!error && count && file.read(buffer,count)!=count) error=503;
            if (error || reopen || sent+count==total) file.close();
            uint32_t elapsed=uint32_t(esp_timer_get_time()-begin);
            if (elapsed>peakUs) peakUs=elapsed;
            break;
        }
        if (error) break;
        if (!started) {
            String head="HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: "+type+
                        "\r\nContent-Length: "+String(total)+"\r\n";
            if (resource) head+="Cache-Control: max-age=86400\r\n";
            if (compressed && type!=mime::mimeTable[mime::none].mimeType)
                head+="Content-Encoding: gzip\r\n";
            if (log) head+="Content-Disposition: attachment; filename=\"system.log\"\r\n";
            head+="\r\n";
            started=true;
            if (!sendText(req.client,head)) { error=499; break; }
        }
        if (count && req.client.write(buffer,count)!=count) { error=499; break; }
        sent+=count;
    } while (sent<total);
    // При обрыве закрываем оставшийся дескриптор в фоновой задаче.
    while (file) {
        SDScopeLock lock;
        if (lock.locked) file.close();
        else delay(1);
    }
    if (error && !started) {
        String code=error==404?"404 Not Found":"503 Service Unavailable";
        sendText(req.client,"HTTP/1.1 "+code+"\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    }
    // При короткой выдаче соединение закрывается раньше объявленной длины.
    req.client.stop();
    if (error && (started || error!=404)) logger.log("SD web: transfer failed "+String(error));
    if (req.kind!=Kind::Asset || req.path.endsWith(".html"))
        Serial.printf("[SD web] sent=%u total=%u peak_us=%u heap=%u error=%d\n",
                      (unsigned)sent,(unsigned)total,(unsigned)peakUs,ESP.getFreeHeap(),error);
}

static void worker(void*) {
    Request* req=nullptr;
    for (;;) {
        if (xQueueReceive(jobs,&req,portMAX_DELAY)==pdTRUE) {
            transfer(*req);
            delete req;
        }
    }
}

static void begin() {
    if (jobs) return;
    jobs=xQueueCreate(2,sizeof(Request*));
    if (jobs && xTaskCreatePinnedToCore(worker,"SD web",6144,nullptr,0,nullptr,0)!=pdPASS) {
        vQueueDelete(jobs);
        jobs=nullptr;
    }
}
}
