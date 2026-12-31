#pragma once
#include "ProcessCommon.h"

// Таблицей управляет один WebServer. Движок меняет лишь атомарный результат.
// Храним до 40 запросов, последний слот доступен только для СТОП.
static CommandReceipt receipts[40];
static bool submitLocal(UiCommand command, int param, const String& id, int measuredValve = 0, int measurementId = 0) {
    CommandMessage msg(command, param);
    msg.measuredValve = measuredValve;
    msg.measurementId = measurementId;
    if (!id.length()) return enqueueCommand(msg); // прежние клиенты
    if (id.length() > 32) return false;
    for (unsigned i = 0; i < id.length(); ++i) {
        const char c = id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    CommandReceipt* freeSlot = nullptr;
    const uint32_t now = millis();
    for (auto& r : receipts) {
        const bool pending = r.id[0] && r.result.load() < 0;
        const uint32_t age = now - r.receivedMs;
        if (id == r.id) return pending || age <= 60000;
        if (pending || (&r == &receipts[39] && command != UiCommand::STOP_PROCESS)) continue;
        if (!freeSlot || (freeSlot->id[0] && (!r.id[0] || age > uint32_t(now - freeSlot->receivedMs))))
            freeSlot = &r;
    }
    if (!freeSlot) return false;
    id.toCharArray(freeSlot->id, sizeof(freeSlot->id));
    freeSlot->receivedMs = now;
    freeSlot->result.store(-1);
    msg.receipt = freeSlot;
    if (enqueueCommand(msg)) return true;
    freeSlot->id[0] = 0;
    return false;
}
