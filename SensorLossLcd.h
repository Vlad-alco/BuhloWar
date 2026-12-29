#pragma once
#include "ProcessEngine.h"

// Один вопрос для DIST и RECT. Все надписи однобайтовые, как в остальных меню LCD.
class SensorLossLcd {
    int shown = 0;
    bool finish = false;
    bool locked = false;
    bool releasing = false;
    uint32_t releasedAt = 0;
    uint8_t lastActive = 0;
    SafetyState lastSafety = SafetyState::NORMAL;
    int lastTimer = 0;

    // Печатаем только изменившиеся строки. Пробелы стирают остаток старого текста.
    static void line(LiquidCrystal_I2C& lcd, int row, const char* text) {
        char padded[21];
        snprintf(padded, sizeof(padded), "%-20.20s", text);
        lcd.setCursor(0, row);
        lcd.print(padded);
    }

    static void names(char* buf, const SensorLossState& loss, uint8_t bit, const char* name) {
        if (!(loss.pending & bit)) return;
        const size_t used = strlen(buf);
        snprintf(buf + used, 21 - used, "%s%c%s", used ? " " : "",
                 (loss.active & bit) ? '-' : '+', name);
    }

public:
    bool visible() const { return shown != 0; }

    // Размещаем пять датчиков в двух строках. BME измеряет температуру корпуса и давление.
    static void sensorRows(const SensorLossState& loss, char (&top)[21], char (&bottom)[21]) {
        top[0] = bottom[0] = 0;
        names(top, loss, SensorLossState::TSA, "TSA");
        names(top, loss, SensorLossState::TSAR, "TSAR");
        names(top, loss, SensorLossState::TANK, "TANK");
        names(bottom, loss, SensorLossState::AQUA, "AQUA");
        names(bottom, loss, SensorLossState::BME, "BME280:BOX/P");
        // При единственном отказе второй группы не оставляем пустую строку над именами.
        if (!top[0]) {
            strcpy(top, bottom);
            bottom[0] = 0;
        }
    }

    static void title(const SystemStatus& s, char (&buf)[21]) {
        if (s.safety == SafetyState::WARNING_TSA)
            snprintf(buf, sizeof(buf), "ALARM TSA %02d:%02d", s.alarmTimerSec / 60, s.alarmTimerSec % 60);
        else if (s.safety == SafetyState::WARNING_BOX) strcpy(buf, "ALARM BOX");
        else if (s.safety == SafetyState::EMERGENCY) strcpy(buf, "EMERGENCY");
        else strcpy(buf, "SENSORS -LOST +OK");
    }

    // Возвращаем true, пока кнопки принадлежат вопросу или ещё не отпущены.
    bool update(ProcessEngine& engine, LiquidCrystal_I2C& lcd, uint32_t now) {
        const auto& s = engine.getStatus();
        const auto& loss = s.sensorLoss;
        if (!loss.questionId && !shown && !locked) return false;

        const bool fresh = shown != loss.questionId;
        if (fresh) {
            shown = loss.questionId;
            finish = false;
            engine.coverSensorMenus(visible());
            // Удержание от предыдущего экрана не отвечает на новый вопрос и наоборот.
            locked = true;
            releasing = false;
        }
        const bool up = digitalRead(BUTTON_UP_PIN) == LOW;
        const bool down = digitalRead(BUTTON_DOWN_PIN) == LOW;
        const bool ok = digitalRead(BUTTON_SET_PIN) == LOW;
        const bool back = digitalRead(BUTTON_BACK_PIN) == LOW;
        if (locked) {
            if (up || down || ok || back) releasing = false;
            else if (!releasing) { releasing = true; releasedAt = now; }
            else if (uint32_t(now - releasedAt) >= DEBOUNCE_DELAY) locked = false;
        }
        if (!shown) return true;

        if (fresh || s.safety != lastSafety ||
            (s.safety == SafetyState::WARNING_TSA && s.alarmTimerSec != lastTimer)) {
            char buf[21];
            title(s, buf);
            line(lcd, 0, buf);
            lastSafety = s.safety;
            lastTimer = s.alarmTimerSec;
        }
        if (fresh || lastActive != loss.active) {
            char top[21], bottom[21];
            sensorRows(loss, top, bottom);
            line(lcd, 1, top);
            line(lcd, 2, bottom);
            lastActive = loss.active;
        }
        const bool previous = finish;
        if (!locked) {
            // BACK снимает выбор завершения. Не передаём нажатия скрытому диалогу.
            if (back) {
                engine.sensorScreenBack();
                locked = true;
                releasing = false;
                finish = false;
            } else if (up) finish = false;
            else if (down) finish = true;
            if (ok) {
                locked = true;
                releasing = false;
                // Не принимаем комбинацию стрелки и OK за подтверждение.
                if (!up && !down && !back)
                    engine.handleCommand(finish ? UiCommand::SENSOR_FINISH : UiCommand::SENSOR_CONTINUE, shown);
            }
        }
        if (fresh || finish != previous)
            line(lcd, 3, finish ? " Continue  >Finish" : ">Continue   Finish");
        return true;
    }
};
