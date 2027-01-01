#pragma once
// А29. Включается после заголовков SD, dirent и NVS. Все обходы под одним замком SD.
namespace Archive29 {
struct List {
    uint32_t highest=0;
    unsigned count=0;
    uint64_t first=UINT64_MAX;
    String oldest;
    bool unknown=false, tied=false;
};

// Только десятичные числа. При переполнении не переходить через ноль.
static bool digits(const char* p, unsigned len, uint64_t& value) {
    value=0;
    if (!len || len>12) return false;
    for (unsigned i=0;i<len;i++) {
        if (p[i]<'0' || p[i]>'9') return false;
        value=value*10+(p[i]-'0');
    }
    return true;
}

// У старых файлов без даты и у совпавших минут нет надёжного порядка.
static uint64_t dateKey(const char* p, unsigned len) {
    uint64_t date, hm, suffix;
    if (len<13 || p[8]!='_' || !digits(p,8,date) || !digits(p+9,4,hm)) return 0;
    if (len>13 && (p[13]!='_' || !digits(p+14,len-14,suffix) || suffix<2)) return 0;
    unsigned year=date/10000, month=date/100%100, day=date%100;
    const unsigned days[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    bool leap=year%4==0 && (year%100!=0 || year%400==0);
    if (year<2021 || !month || month>12 || !day || day>days[month]+(month==2 && leap) ||
        hm/100>23 || hm%100>59) return 0;
    return date*10000+hm;
}

static void add(List& list, const char* name, bool report) {
    const char* prefix=report?"report_":"run_";
    const char* ext=report?".html":".csv";
    size_t len=strlen(name);
    if (len<=strlen(prefix)+strlen(ext) || strncmp(name,prefix,strlen(prefix)) ||
        strcmp(name+len-strlen(ext),ext)) return;
    const char* body=name+strlen(prefix);
    const char* end=name+len-strlen(ext);
    const char* tail=strrchr(body,'_');
    uint64_t id=0, key=0;
    if (tail && tail[1]=='N' && digits(tail+2,end-tail-2,id) && id && id<=UINT32_MAX) {
        if (id>list.highest) list.highest=id;
        end=tail;
        key=(1ULL<<48)+id; // Нумерованные файлы появились после старого формата.
    }
    if (report) return;
    ++list.count;
    if (end-body<=5 || (strncmp(body,"RECT_",5) && strncmp(body,"DIST_",5))) {
        list.unknown=true;
        return;
    }
    body+=5;
    uint64_t seconds;
    auto date=dateKey(body,end-body);
    if (!key) key=date;
    else if (!date && !digits(body,end-body,seconds)) key=0;
    if (!key) list.unknown=true;
    else if (key<list.first) {
        list.first=key;
        list.oldest=name;
        list.tied=false;
    } else if (key==list.first) list.tied=true;
}

// SD.begin с обычной точкой подключения /sd. Не принимать ошибку обхода за конец.
static bool scan(List& list, bool reports) {
    DIR* dir=opendir(reports?"/sd/report":"/sd/data");
    if (!dir) return false;
    bool ok=false;
    while (true) {
        errno=0;
        auto* entry=readdir(dir);
        if (!entry) { ok=errno==0; break; }
        if (entry->d_type==DT_REG) add(list,entry->d_name,reports);
        else if (entry->d_type!=DT_DIR) break;
    }
    return closedir(dir)==0 && ok;
}

// Отдельное пространство NVS. Ни EEPROM, ни идентификатор веб-снимка не меняются.
static uint32_t reserve(uint32_t highest) {
    nvs_handle_t handle;
    if (nvs_open("bw_archive",NVS_READWRITE,&handle)!=ESP_OK) return 0;
    uint32_t last=0;
    auto result=nvs_get_u32(handle,"last",&last);
    uint32_t next=0;
    if (result==ESP_OK || result==ESP_ERR_NVS_NOT_FOUND) {
        if (last<highest) last=highest;
        if (last<UINT32_MAX && nvs_set_u32(handle,"last",last+1)==ESP_OK &&
            nvs_commit(handle)==ESP_OK) next=last+1;
    }
    nvs_close(handle);
    return next;
}

static String pairName(const String& csv) {
    return "/report/report_"+csv.substring(4,csv.length()-4)+".html";
}

// Новый файл уже создан. При первом отказе остановиться, не удалять более свежие пары.
static String rotate(List& list) {
    while (list.count>CSV_KEEP_SESSIONS) {
        if (list.unknown || list.tied || !list.oldest.length())
            return "CSV: порядок не определён, старые файлы сохранены";
        String path="/data/"+list.oldest;
        String html=pairName(list.oldest);
        if (!SD.remove(path)) return "CSV: не удалён "+path;
        if (SD.exists(html) && !SD.remove(html)) return "CSV удалён, остался отчёт "+html;
        unsigned before=list.count;
        if (before==CSV_KEEP_SESSIONS+1) break;
        list=List();
        if (!scan(list,false) || list.count!=before-1) return "CSV: ошибка повторного чтения каталога";
    }
    return "";
}
}
