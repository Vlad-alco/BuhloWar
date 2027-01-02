#pragma once
#include "ProcessCommon.h"
#include <cstring>

// А33. Только сетевая задача назначает записи и освобождает их после
// подтверждения сервером. Движок последним действием публикует результат.
class CloudPipe82 {
    CloudOrder slots[2]; // Обычная команда и независимый СТОП.
    static bool hexId(const char* p, size_t n) {
        return strlen(p)==n && strspn(p,"0123456789abcdef")==n;
    }
    static bool number(const char* p, uint32_t& v) {
        if (!*p || strlen(p)>10) return false;
        uint64_t n=0;
        for (;*p;++p) {
            if (*p<'0' || *p>'9') return false;
            n=n*10+(*p-'0');
        }
        if (n>UINT32_MAX) return false;
        v=uint32_t(n);
        return true;
    }
public:
    // После остановки прежней задачи, очистки очередей и смены сеанса.
    void reset() {
        for (auto& o:slots) o.reply.id[0]=0;
    }
    CloudOrder* completed() {
        for (auto& o:slots)
            if (o.reply.id[0] && o.reply.result.load()>=0) return &o;
        return nullptr;
    }
    // Ответ состоит из восьми полей с фиксированными пределами либо отметки пустой очереди.
    // При обрыве не освобождаем результат и не принимаем неполную команду.
    template<class Send>
    bool receive(const String& body,const String& session,uint32_t since,CloudOrder* ack,Send send) {
        char raw[200];
        if (body.length()>=sizeof(raw) || strlen(body.c_str())!=body.length()) return false;
        strcpy(raw,body.c_str());
        if (!hexId(session.c_str(),16) || strncmp(raw,session.c_str(),16) || raw[16]!='|') return false;
        if (!strcmp(raw+17,"-")) {
            if (ack) ack->reply.id[0]=0;
            return true;
        }
        char* f[8]={raw};
        for (int i=1;i<8;i++) {
            char* next=strchr(f[i-1],'|');
            if (!next) return false;
            *next=0; f[i]=next+1;
        }
        uint32_t visit,left,seq;
        if (!hexId(f[1],24) || !*f[2] || strlen(f[2])>64 || !hexId(f[3],16) ||
            (strcmp(f[4],"-") && (strncmp(f[4],f[3],16) || f[4][16]!='-' ||
                !number(f[4]+17,seq) || !seq)) ||
            !number(f[5],visit) || !visit || (strcmp(f[6],"-") && !hexId(f[6],24)) ||
            !number(f[7],left) || left>15000) return false;
        const bool stop=!strcmp(f[2],"STOP");
        if ((!stop && strcmp(f[6],"-")) || (stop && left)) return false;
        if (ack && !strcmp(ack->reply.id,f[1])) return false;
        if (ack) ack->reply.id[0]=0;
        CloudOrder& o=slots[stop?1:0];
        // При повторной выдаче не продлеваем срок и не ставим команду второй раз.
        if (o.reply.id[0]) return !strcmp(o.reply.id,f[1]);
        strcpy(o.reply.id,f[1]);
        strcpy(o.name,f[2]);
        strcpy(o.boot,f[3]);
        strcpy(o.run,strcmp(f[4],"-")?f[4]:"");
        strcpy(o.startId,strcmp(f[6],"-")?f[6]:"");
        o.visit=visit; o.remainingMs=left; o.requestMs=since;
        o.reply.result.store(-1);
        if (!send(o,f[2],stop)) o.reply.result.store(CloudOrder::FULL);
        return true;
    }
};
