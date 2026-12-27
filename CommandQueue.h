#pragma once
#include "ProcessCommon.h"

// Два отправителя (веб и облако), один получатель. Резервируем место
// до постановки, чтобы отправители не заняли последний слот одновременно.
static std::atomic<unsigned> ordinaryPending{0};
static std::atomic<uint32_t> stopGeneration{0};

bool enqueueCommand(CommandMessage msg) {
    if (!commandQueue) return false;
    const bool ordinary = msg.command != UiCommand::STOP_PROCESS;
    if (ordinary && ordinaryPending.fetch_add(1) >= 31) {
        ordinaryPending.fetch_sub(1);
        return false;
    }
    msg.queuedMs = millis();
    msg.generation = stopGeneration.load();
    if (xQueueSend(commandQueue, &msg, 0) == pdTRUE) return true;
    if (ordinary) ordinaryPending.fetch_sub(1);
    return false;
}

void commandDequeued(const CommandMessage& msg) {
    if (msg.command != UiCommand::STOP_PROCESS) ordinaryPending.fetch_sub(1);
}

// СТОП не обгоняет более ранний START. Уже ожидающий за СТОП запуск
// не должен ожить после завершения охлаждения.
void invalidateQueuedStarts() { ++stopGeneration; }
bool outdatedStart(const CommandMessage& msg) {
    return (msg.command == UiCommand::START_DIST || msg.command == UiCommand::START_RECT)
        && msg.generation != stopGeneration.load();
}
