#pragma once
#include "SDLogger.h"
#include <base64.h>

// Только фоновая задача облака. Ни чтение, ни передача не меняют позицию
// сервера. При потере ответа пакет остаётся тем же, показания обновляются.
class LogDelivery {
    String confirmed, expected, pending;
    bool offline=false;
public:
    String block() {
        if (!confirmed.length()) return "{\"hello\":1}";
        if (pending.length()) return pending;
        uint32_t gen=0;
        unsigned long pos=0;
        int split=confirmed.indexOf(':');
        auto previous=strtoul(confirmed.c_str(),nullptr,10);
        auto offset=strtoul(confirmed.c_str()+split+1,nullptr,10);
        uint8_t* bytes=(uint8_t*)malloc(2048);
        if (!bytes) return "";
        int n=logger.cloudChunk(previous,offset,gen,pos,bytes);
        String encoded;
        if (n>0) encoded=base64::encode(bytes,n);
        free(bytes);
        if (n<0) {
            offline=true;
            return "{\"unavailable\":1}";
        }
        if (!n) {
            if (offline) return "{\"available\":1}";
            return "";
        }
        if (encoded.length()!=4*((n+2)/3)) return "";
        expected=String(gen)+":"+String(pos);
        pending="{\"from\":\""+confirmed+"\",\"to\":\""+expected+"\",\"data\":\""+encoded+"\"}";
        return pending;
    }

    void accept(const String& reply) {
        const char* key="\"log31\":\"";
        int start=reply.indexOf(key);
        if (start<0) return;
        start+=strlen(key);
        int end=reply.indexOf('"',start);
        if (end<=start || end-start>21) return;
        String id=reply.substring(start,end);
        int colon=id.indexOf(':');
        if (colon<1 || colon>10 || colon+1>=int(id.length()) || id.length()-colon>11) return;
        for (int i=0;i<int(id.length());++i)
            if (i!=colon && (id[i]<'0' || id[i]>'9')) return;
        // При первом обмене берём подтверждённую позицию после перезагрузки.
        // Далее принимаем только ответ именно на ожидающий блок.
        if (confirmed.length() && id!=expected) {
            if (offline && !pending.length() && id==confirmed && reply.indexOf("\"available31\":true")>=0)
                offline=false;
            return;
        }
        confirmed=id;
        pending=expected="";
        offline=false;
    }
};
