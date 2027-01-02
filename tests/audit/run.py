#!/usr/bin/env python3
"""Повторяемые проверки реальных модулей BuhloWar. Сборка только во временной папке."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def execute(args, cwd):
    proc = subprocess.run(args, cwd=cwd, encoding="utf-8", capture_output=True, timeout=60)
    if proc.returncode:
        raise RuntimeError(f"{args} (код {proc.returncode})\n{proc.stderr[:2400]}")
    return proc.stdout.strip()


def extract(source, pattern):
    """Если структура функции изменилась, требуем пересмотра проверки."""
    matches = re.findall(pattern, source, re.M | re.S)
    if len(matches) != 1:
        raise ValueError(f"Ожидался один участок кода, найдено {len(matches)}: {pattern}")
    return matches[0]


def build(tmp):
    # Исходники всегда берём из текущей рабочей папки. Никаких старых копий.
    for name in ("ProcessEngine", "SensorManager", "SensorAdapter", "OutputManager", "preferences"):
        shutil.copy(ROOT / (name + ".cpp"), tmp)
    for header in ROOT.glob("*.h"):
        if header.name not in ("SDLogger.h", "AppNetwork.h"):
            shutil.copy(header, tmp)
    shutil.copy(HERE / "host.h", tmp / "Arduino.h")
    # А12/А31. Запись, сдвиг архивов и чтение из текущей версии.
    sd = (ROOT / "SDLogger.h").read_text(encoding="utf-8")
    (tmp / "system_log.inc").write_text("\n".join(
        extract(sd,r"^    (?:bool|void|String|uint32_t|int) "+name+r"\([^)]*\) \{\n.*?^    \}")
        for name in ("log","openLog","appendLocked","rotateLogs","readNewLog","recoverLog","generation","prepareLog","cloudChunk")),encoding="utf-8")
    delivery=(ROOT / "LogDelivery.h").read_text(encoding="utf-8")
    (tmp / "delivery.inc").write_text(delivery[delivery.index("class LogDelivery"):],encoding="utf-8")
    # С56-75. Проверяем три пути к общей подготовке HTTPS до заголовка с ключом.
    cloud=(ROOT/"CloudManager.h").read_text(encoding="utf-8")
    (tmp/"https75.inc").write_text(cloud[cloud.index("class CloudHttps {"):cloud.index("class CloudManager {")],encoding="utf-8")
    # С56-76. Методы сеанса исполняются с очередями в памяти без сети и SD.
    methods=[extract(cloud,r"^    (?:bool|void) "+fn+r"\([^)]*\) \{\n.*?^    \}") for fn in ("syncCloud","stop","isConfigured")]
    methods.append(extract(cloud,r"^    bool current\(\) const \{[^\n]*"))
    (tmp/"session76.inc").write_text("\n".join(methods),encoding="utf-8")
    main76=(ROOT/"BuhloWar.ino").read_text(encoding="utf8")
    dispatch=main76.split("cloudManager.onCommandReceived(",1)[1].split("  });",1)[0].split("\n",1)[1]
    (tmp/"dispatch82.inc").write_text(dispatch,encoding="utf8")
    (tmp/"queued76.inc").write_text(extract(main76,r"^      if \(msg.cloudVersion[^\n]*"),encoding="utf8")
    shutil.copy(HERE / "engine.cpp", tmp)
    (tmp / "freertos").mkdir()
    for module in ("LiquidCrystal_I2C", "EEPROM", "FS", "SD", "SDLogger", "Wire", "OneWire",
                   "Adafruit_BME280", "DallasTemperature", "freertos/FreeRTOS",
                   "freertos/queue", "freertos/semphr"):
        (tmp / (module + ".h")).write_text('#include "Arduino.h"\n', encoding="utf-8")

    ino = (ROOT / "BuhloWar.ino").read_text(encoding="utf-8")
    network = (ROOT / "AppNetwork.cpp").read_text(encoding="utf-8")
    # П5. Проверяем те же четыре варианта главной страницы и все пути выдачи.
    worker=(ROOT/"SdWeb.h").read_text(encoding="utf-8")
    home=network.split('server->on("/", HTTP_GET, [this]() {',1)[1].split('    });',1)[0]
    handlers=worker[worker.index("namespace SdWeb {"):]+"\nvoid home(){"+home+"}\n"
    for name in ("handleReportFile","handleApiLogFile"):
        handlers+=extract(network,r"^void AppNetwork::"+name+r"\(\) \{.*?^\}").replace("AppNetwork::","")+"\n"
    (tmp/"web_handlers.inc").write_text(handlers,encoding="utf-8")
    shutil.copy(HERE/"sd_web.inc",tmp)
    # А27. Подключаем настоящие диспетчеры кнопок и главное меню без сетевой библиотеки.
    main = (ROOT / "menu_main.h").read_text(encoding="utf-8")
    keys = [extract(ino, r"^void handle"+key+r"Button\(\)\s*\{.*?^\}") for key in ("Set","Back")]
    (tmp / "lcd27.inc").write_text(main[main.index("class MainMenu {"):main.rindex("#endif")] +
        '\n#include "menu_rect.h"\nnamespace screen27 {\n' + """
struct Other { int getState(){return 0;} void handleSetButton(){} void handleBackButton(){} };
Other *distMenu=nullptr,*sensorsMenu=nullptr;
constexpr int DIST_PROCESS_SCREEN=99;
AppState currentState=STATE_MAIN_MENU;
MainMenu* mainMenu;
RectMenu* rectMenu;
SettingsMenu* settingsMenu;
""" + "\n".join(keys),encoding="utf-8")
    assert (ROOT/"ProcessEngine.cpp").read_text(encoding="utf-8").count("valveCalMenu->update();")==1
    buttons = extract(ino, r"^void checkButtons\(\)\s*\{.*?^\}")
    buttons += "\n" + extract(network, r"^static void appendSensorLoss\(.*?^\}")
    endpoint = extract(network, r"^void AppNetwork::handleApiCommand\(\)\s*\{.*?^\}")
    endpoint = endpoint.replace("AppNetwork::handleApiCommand", "CommandEndpoint::handleApiCommand")
    # Исполняем общий формирователь JSON. Отдельно проверяем подключение обоих каналов.
    if network.count("appendFrameInfo(json, frame);") != 2 or network.count("appendSafety(json, f);") != 1:
        raise ValueError("Нужно проверить оба пути передачи тревог")
    safety = extract(network, r'^static void appendSafety\(.*?^\}')
    wrapper = safety + """
void emitCodes(SafetyState value) {
    ProcessFrame frame;
    frame.status.safety = value;
    frame.sensors = ::sensors.currentData;
    frame.status.currentTsa = frame.sensors.tsa.value;
    frame.boxValid = ::sensors.hasBoxSample();
    String json;
    appendSafety(json, frame);
    std::cout << json;
}
"""
    # А13. Подготовленные значения уже в живых настройках. Обе ветви пишут через saveChanges.
    wrapper += """
void handleApiSettingsProbe(const SystemConfig& cfg) {
    assert(&cfg == &configManager.getConfig());
    assert(configManager.saveChanges(SettingsUpdate("{}", false)));
}
void handleLoadProfileProbe(const SystemConfig& cfg) {
    SettingsUpdate change("{}", true);
    change.mixerEnabled = cfg.mixerEnabled;
    assert(configManager.saveChanges(change));
}
"""
    # А15. Формируем поля настроек и пересчитываем MIDTERM кодом HTTP-обработчика.
    for fragment in ("cfg.headsTargetMl()", "String(status.pressureCorrection, 4)", "String(status.bodySpeedCalc, 1)"):
        if network.count(fragment) != 2:
            raise ValueError("Проверить оба канала статуса: " + fragment)
    cfg_fn = extract(network, r"^String AppNetwork::buildCfgJson\(const SystemConfig& cfg\)\s*\{.*?^\}")
    fields = extract(cfg_fn, r'^ +json \+= .*?\\"emergencyTime\\".*?^ +json \+= .*?\\"speedBodyCorr\\"[^\n]+')
    initial = extract(network, r"^void AppNetwork::handleInitialReview\(\)\s*\{.*?^\}")
    wrapper += initial.replace("void AppNetwork::handleInitialReview() {",
        "void initialRequest(FakeServer* server) { auto* configManager = &::configManager;") + "\n"
    settings = extract(network, r"^void AppNetwork::handleApiSettings\(\)\s*\{.*?^\}")
    wrapper += """
String menuJson() {
    SystemConfig cfg;
    configManager.getConfigCopy(cfg);
    String json = "{";
""" + fields + """
    assert(json.back() == ',');
    json.back() = '}';
    return json;
}
void applyMidterm(SystemConfig& cfg, String body) {
    SettingsUpdate(body, false).applyMidterm(cfg, configManager);
}
"""
    # А16. Между разбором запроса и его применением выполняем действие на корпусе.
    snapshot = 'const SettingsUpdate changes(body, false);'
    if settings.count(snapshot) != 1:
        raise ValueError("Проверить место получения настроек в handleApiSettings")
    wrapper += settings.replace("void AppNetwork::handleApiSettings() {", """
template<class Event>
void settingsRequest(FakeServer* server, Event afterSnapshot) {
    auto* configManager = &::configManager;
    auto constrain = [](int v, int lo, int hi) { return std::clamp(v, lo, hi); };
""").replace(snapshot, snapshot + "\n    afterSnapshot();") + "\n"
    reset = extract(ino, r"^  if \(configManager\.isProcessRunning\(\)\) \{.*?^  \}")
    wrapper += "void clearOnBoot() {\n" + reset + "\n}\n"
    # А17. Из сетевой задачи берём выбор интервала и условие запуска проверки.
    interval = extract(network, r"^    unsigned long safeInterval;.*?^    if \(networkInitialized && \(now - lastCheckTime > safeInterval \|\| lastCheckTime == 0\)\) \{")
    wrapper += """
bool wifiDue(bool ap, unsigned long now, unsigned long lastCheckTime) {
    enum class NetworkMode {AP_MODE, STA_MODE};
    const auto networkMode = ap ? NetworkMode::AP_MODE : NetworkMode::STA_MODE;
    auto* configManager = &::configManager;
    const int checkIntervalMs = 300000;
    const bool networkInitialized = true;
""" + interval + "\n        return true;\n    }\n    return false;\n}\n"
    # Из реального формирователя профиля берём обе строки MIDTERM.
    writer = extract(network, r"^void AppNetwork::handleSaveProfile\(\)\s*\{.*?^\}")
    if any(key in writer for key in ("speedGolovyBase", "speedTeloBase", "distHeadsSpeed", "minBodySpeed")):
        raise ValueError("Инженерные скорости попали в профиль")
    if any(key in writer for key in ('headsShareStd', 'headsShareKssSpit', 'headsShareKssStd', 'headsShareKssAkatelo', 'pressureCoeff')):
        raise ValueError("Инженерные поля попали в профиль")
    if any(key in writer for key in ('coolingDurationSec', 'bakstopDelaySec', 'calibDrySec', 'calibCapacitySec', 'calibFlushSec', 'teloRefDelayMin')):
        raise ValueError("Инженерные поля попали в профиль")
    if "shporaCorr" in writer or "shporaStabMs" in writer:
        raise ValueError("Инженерные параметры Шпоры попали в профиль")
    if "chekwifi" in writer:
        raise ValueError("Глобальная настройка WIFI CHK попала в профиль")
    pair = extract(writer, r'^    json \+= "\\"midterm\\"[^\n]+\n    json \+= "\\"midterm_abv\\"[^\n]+')
    wrapper += 'String midProfileJson(const SystemConfig& cfg) {\n    String json = "{";\n' + pair + "\n    json.back() = '}'; return json;\n}\n"
    # А17. Подменяем только чтение файла с SD и окружение обработчика.
    profile = extract(network, r"^void AppNetwork::handleLoadProfile\(\)\s*\{.*?^\}")
    wrapper += """
void profileRequest(FakeServer* server, String content) {
    auto* configManager = &::configManager;
    auto constrain = [](int v, int lo, int hi) { return std::clamp(v, lo, hi); };
    String filename = "test";
""" + extract(profile, r"^    const SettingsUpdate changes\(content, true\);.*?^\}") + "\n"
    card = network[network.index("static bool profileKey("):network.index("// === С45-2",network.index("static bool profileKey("))]
    wrapper += "\nnamespace profileSD {\n" + (card+profile).replace("AppNetwork::","Endpoint::") + "\n}\n"
    # А14. Дисплей и строки журнала из фактической загрузки, без запуска сети.
    wrapper += "\nnamespace migrationScreen {\n" + extract(ino, r"^static void showConfigReview\(\) \{.*?^\}") + "\n"
    wrapper += "void logReview() {\n" + extract(ino, r"^  const auto& review = configManager.startupReview\(\);\n  if \(review.count\).*?^  if \(!review.failed\).*?;") + "\n}\n}\n"
    (tmp / "extracted.inc").write_text(buttons + "\n" + endpoint + wrapper, encoding="utf-8")
    # А25. Исполняем сборку настоящей строки CSV и чтение последнего итога отчётом.
    csv = (ROOT / "TelemetryLogger.cpp").read_text(encoding="utf-8")
    report = (ROOT / "ReportGenerator.cpp").read_text(encoding="utf-8")
    (tmp / "begin29.inc").write_text(extract(csv,r"^void TelemetryLogger::beginProcess\(.*?^\}"),encoding="utf-8")
    header=(ROOT/"ReportGenerator.h").read_text(encoding="utf-8")
    (tmp/"report29.inc").write_text(header[header.index("class ReportGenerator {"):header.rindex("#endif")] +
        report[report.index("// ====="):] + "\n" + extract(csv,r"^void TelemetryLogger::appendLine\(.*?^\}"),encoding="utf-8")
    row = extract(csv, r"^    String row = String\(s.tSec\);.*?^    appendLine\(row\);")
    result = extract(report, r"^        if \(parseF\(fl\[10\], v\)\) \{[^\n]*\n            if \(v > sc.volMax\).*?^        \}")
    parser = extract(report,r"^static bool parseF\(const String& s, float& v\) \{.*?^\}")
    parser = parser.replace("s.charAt(0)","s[0]").replace("isDigit(c)","std::isdigit(c)").replace("s.toFloat()", "String(s).toFloat()")
    (tmp / "csv25.inc").write_text(parser.replace("parseF(","parseF25(") + "\nstatic String csv25(const TelemetrySample& s) {\n" +
        row.replace("appendLine(row);","return row;") +
        "\n}\nstatic float report25(String* fl) { float v; struct { float volMax=0,volHeadsLast=-1; bool hasHeads=false; } sc;\n" +
        result.replace("parseF(","parseF25(") + "\n return sc.volHeadsLast;\n}\n",encoding="utf-8")
    exe = tmp / "model"
    execute([os.environ.get("CXX", "g++"), "-std=c++17", "-I.", "engine.cpp", "-o", str(exe)], tmp)
    return exe


# Группа, опыт, режимы, цель и точное наблюдение до исправления.
# Последнее поле не выставляется автоматически. Изменение требует разбора.
BOTH = ("DIST", "RECT")
RECT = ("RECT",)
ONCE = ("host",)
# А14. До и после повторного чтения данных старой платы.
corrected = "1/3/2/4/920/430|1/3/2/4/920/430"
CASES = [
    *[("A04", t, ONCE, "1", None) for t in ("reserve", "receipt", "order")],
    *[("A28", t, BOTH, "1", None) for t in ("restart", "repeat", "cancelTwice")],
    *[("A17", f"live.{n}", ONCE, "1", None) for n in range(11)],
    *[("A18", "first18."+case, BOTH, "1", None) for case in
      ("confirm","cancel","missing","invalid","stale","failed","readback","partial","existing","migration","profile")],
    *[("A30","card30."+case,ONCE,"1",None) for case in
      ("limits","occupied","pages","load","shortRead","bad","path","active","update","busy","shortWrite","rename","cancel")],
    *[("A33", f"mig.cloud33.{n}", ONCE, "1", None) for n in range(20)],
    *[("A33", f"mig.gate33.{n}", ONCE, "1", None) for n in range(32)],
    *[("A33", f"mig.tls75.{n}", ONCE, "1", None) for n in range(12)],
    *[("A33", f"mig.session76.{n}", ONCE, "1", None) for n in range(21)],
    *[("A33",f"pipe82.{n}",ONCE,"1",None) for n in range(9)],
    *[("A33",f"proof81.{n}",ONCE,"1",None) for n in range(20)],
    ("A33","mig.visit78",ONCE,"1",None),
    ("A33","mig.dialog77",ONCE,"1",None),
    ("A18", "blank18", ONCE, "1", None),
    *[("A18", f"slot18.{n}", BOTH, "1", None) for n in range(8)],
    *[("A22",f"cap22.{v}.{mode}",RECT,"1",None)
      for v in (1,2,3) for mode in range(6) if (v!=3 or mode in (2,3,4))],
    *[("A22",f"typeLock.{n}",ONCE,"1",None) for n in range(24)],
    ("A17", "kssLock", RECT, "1", None),
    *[("A35",f"sdweb.{n}",ONCE,"1",None) for n in range(21)],
    *[("A31",f"log31.{n}",ONCE,"1",None) for n in range(26)],
    *[("A29",f"report29.{n}",ONCE,"1",None) for n in range(26)],
    *[("A29",f"archive29.{n}",ONCE,"1",None) for n in range(25)],
    ("A28", "legacyValve", ONCE, "1", None),
    ("A28", "wizardGuard", BOTH, "1", None),
    ("A28", "outletCycle", BOTH, "1", None),
    ("A32", "frame", ONCE, "1", None),
    ("A32", "bodyTypeLow", BOTH, "1", None),
    ("A32", "bodyTypeHigh", BOTH, "1", None),
    ("A32", "bodyAfterDist", ONCE, "1", None),
    *[("A02", f"abort{i}", RECT, "1", None) for i in range(30)],
    *[("A03", f"water{i}", BOTH, "1", None) for i in range(8)],
    ("A32", "fallbackStop", BOTH, "1", None),
    ("A01", "stop", BOTH, "1/0/1", None),
    ("A01", "twice", BOTH, "1/0/1", None),
    ("A01", "late", BOTH, "1", None),
    ("A01", "idle", ONCE, "1/0", None),
    ("A02", "wizard", RECT, "1/0/1", None),
    ("A02", "activeValve", RECT, "0/0/0", None),
    ("A03", "report", BOTH, "0", None),
    ("A03", "timeoutReport", BOTH, "0", None),
    ("A03", "lastRow", BOTH, "0", None),
    ("A04", "queue", ONCE, "1/200", None),
    # Проверяем отказ очереди. Конкретный HTTP-код уточнить при реализации.
    ("A04", "full", ONCE, "0/4xx-5xx", None),
    ("A05", "two", ONCE, "2", None),
    ("A05", "hold", ONCE, "1", None),
    ("A06", "dual.take.tankLimit", ("DIST",), "1", None),
    *[("A06", f"dual.{stage}.{mode}", BOTH, "1", None)
      for stage in ("heat", "take")
      for mode in ("exact", "added", "wait", "continue", "all", "stop", "finish", "deadline", "alarmContinue",
                   "hot", "normal", "tankFirst", "tsaFirst", "tankBack", "tsaBack")],
    *[("A17", f"tankDist.after.threshold.{temp}", ("DIST",), "1", None)
      for temp in (40, 50, 99, 100)],
    ("A06", "tankDist.before.both", ("DIST",), "1", None),
    *[("A06", "tankDist.limit." + mode, ("DIST",), "1", None)
      for mode in ("equal", "rise", "lost", "stale", "below", "skip", "yes", "no", "set", "noValve", "induction")],
    *[("A06", f"tankDist.{phase}.{mode}", ("DIST",), "1", None)
      for phase in ("before", "after")
      for mode in ("manual", "stale", "stop", "finish", "alarm", "next", "low", "wait", "repeat", "pair")],
    *[("A06", f"restab.{valve}.{mode}", RECT, "1", None)
      for valve in ("nc", "no")
      for mode in ("early", "skip", "force", "wait", "high", "finish", "stop", "alarm")],
    *[("A17", f"endTime.{delay}.{cool}", ("DIST",), "1", None)
      for delay in (0,5,30) for cool in (60,300,600)],
    *[("A21",f"timing21.{v}.{mode}",RECT,"1",None) for v in (1,2,3) for mode in range(7)],
    *[("A20",f"owner.{v}.{stage}.{finish}",RECT,"1",None)
      for v in (1,2,3) for stage in range(6) for finish in range(2)],
    *[("A19",f"table.{v}.{mode}",RECT,"1",None) for v in (1,2,3) for mode in
      ("save","lcd","back","cancel","stop","lock","multi","repeat","failed","readback","discard","redo","invalid","warning")],
    *[("A17", f"capInput.{valve}.{ml}", RECT, "1", None)
      for valve in (1,2,3) for ml in (0,1,4,9,10,30,31,499,500,501)],
    *[("A17", f"calTime.{item}.{valve}.{sec}", RECT, "1", None)
      for item, periods in enumerate(((5,10,30),(5,15,60),(30,60,120)))
      for valve in (1,2,3) for sec in periods],
    *[("A17", f"ref.{valve}.{mode}", RECT, "1", None)
      for valve in ("nc","no","shpora") for mode in ("shorter","longer")],
    *[("A26", f"restab.{valve}.{mode}", RECT, "1", None)
      for valve in ("nc", "no") for mode in ("zero", "delay", "pressure", "threshold", "twice")],
    *[("A06", f"after.{valve}.{mode}", RECT, "1", None)
      for valve in ("nc", "no", "shpora")
      for mode in ("repeat", "wait", "pair", "stale", "delta", "high", "stop", "finish", "next", "alarm")],
    # Независимые критерии при выходе из отказа: HISTER раньше DELTA и два новых замера.
    *[("A17", "mig.limits." + row, ONCE, "1", None) for row in (
        "18.18.18.12.3.0.0", "18.13.18.12.3.0.0", "18.24.18.12.3.0.0",
        "18.12.18.12.3.0.0", "24.18.24.18.3.0.0", "10.5.18.6.3.0.0",
        "510.20.500.18.3.0.0", "18.18.18.12.3.1.0", "18.18.18.12.2.1.0",
        "18.18.18.12.3.0.1")],
    *[("A17", f"vreac.{minutes}", BOTH, "1", None) for minutes in (1, 3, 10)],
    *[("A17", f"minutes.{first}.{repeat}.{action}", RECT, "1", None)
      for first, repeat in [(1, 30), (10, 3), (3, 10), (30, 1), (10, 10)]
      for action in (0, 1, 2, 3, 4)],
    ("A17", "after.shpora.nc.cycleMethod", RECT, "1/0", None),
    ("A17", "after.shpora.no.cycleMethod", RECT, "0/1", None),
    ("A17", "after.shpora.priority", RECT, "0/0", None),
    *[("A17", "mig.shpora." + mode, ONCE, "1", None)
      for mode in ("blank", "valid", "old", "corr", "nan", "pause", "both")],
    *[("A25",f"extra25.{n}",RECT,"1",None) for n in range(16)],
    *[("A25",f"heads25.{n}",RECT,"1",None) for n in range(46)],
    *[("A24",f"ready24.{n}",RECT,"1",None) for n in range(12)],
    *[("A24",f"reset24.{n}",RECT,"1",None) for n in range(14)],
    *[("A24",f"after.{method}.pulse24{n}",RECT,"1",None)
      for method in ("nc","shpora") for n in (range(15) if method=="nc" else (3,10))],
    *[("A23",f"after.{method}.speed23{n}",RECT,"1",None)
      for method in ("nc","shpora") for n in range(7 if method=="shpora" else 5)],
    *[("A17", f"after.{method}.base{base}_{corr}", RECT, "1", None)
      for method in ("nc","shpora") for base in (300,500,700) for corr in (80,100)],
    *[("A17", f"after.shpora.limits.press{coef}", RECT, "1", None) for coef in (20,28,40)],
    *[("A17", f"after.shpora.limits.timer{ms}_{factor}", RECT, "1", None)
      for ms in (0, 10000, 60000, 65536, 300000) for factor in (0, 105, 113, 150)],
    *[("A17", "after.shpora.limits." + mode, RECT, "1", None)
      for mode in ("early", "earlyAbove", "exact", "lateAbove", "pressure", "reduce", "floor")],
    *[("A17", f"after.{method}.switch.{mode}", RECT, "1", None)
      for method in ("nc", "shpora") for mode in ("keep", "lcd", "settings", "profile")],
    *[("A17", "after.shpora.switch.valve." + mode, RECT, "1", None)
      for mode in ("lcd", "settings", "profile")],
    ("A17", "after.shpora.minimum", RECT, "1/0", None),
    *[("A27",f"screen27.{n}",RECT,"1",None) for n in range(19)],
    ("A26", "after.shpora.first", RECT, "0/0", None),
    *[("A26",f"after.shpora.delta26{n}",RECT,"1",None) for n in range(13)],
    *[("A06", f"ref.{valve}.{mode}", RECT, "1", None)
      for valve in ("nc", "no", "shpora")
      for mode in ("brief", "deadline", "stale", "stopAt", "alarmAt", "wait", "continue", "repeat", "pair", "finish", "stop", "alarm")],
    *[("A06", "entry." + mode, RECT, "1", None)
      for mode in ("zero", "delay", "closed", "alarm", "spit", "kss", "aka", "shared", "yes", "set", "next", "one", "early", "stop", "pair", "auto", "force", "race")],
    *[("A06", "entry." + mode, BOTH, "1", None) for mode in ("waiting", "manual", "valid")],
    ("A06", "sensorLcd", BOTH, "1", None),
    ("A06", "sensorKeys", BOTH, "1", None),
    ("A06", "sensorScreenChange", BOTH, "1", None),
    ("A06", "sensorScreenStop", BOTH, "1", None),
    ("A06", "sensorWizard", RECT, "1", None),
    ("A06", "sensorWeb", BOTH, "1", None),
    ("A06", "sensorWebStop", BOTH, "1", None),
    ("A06", "sensorBackWater", BOTH, "1", None),
    ("A06", "answerWater", BOTH, "1", None),
    ("A06", "answerPair", BOTH, "1", None),
    ("A06", "answerAlarm", BOTH, "1", None),
    ("A06", "answerFinish", BOTH, "1", None),
    ("A06", "answerStop", BOTH, "1", None),
    ("A06", "answerStage", BOTH, "1", None),
    ("A06", "pendingLoss", BOTH, "1", None),
    ("A06", "pendingBme", BOTH, "1", None),
    ("A06", "pendingCancel", BOTH, "1", None),
    ("A06", "sensorQueue", ONCE, "1", None),
    ("A06", "alarmDeadline", BOTH, "1", None),
    ("A06", "staleHeat", BOTH, "1", None),
    ("A06", "staleTank", BOTH, "1", None),
    ("A06", "waterPair", BOTH, "1", None),
    ("A06", "waterSecond", BOTH, "1", None),
    ("A06", "waterReady", BOTH, "1", None),
    ("A06", "waterMixer", BOTH, "1", None),
    ("A06", "repeatLoss", ONCE, "1", None),
    ("A06", "age", BOTH, "1", None),
    ("A06", "waterLoss", BOTH, "1", None),
    ("A06", "lateRead", ONCE, "1", None),
    ("A06", "sameValue", ONCE, "1", None),
    ("A06", "recoverySeries", ONCE, "1", None),
    ("A06", "firstHot", ONCE, "1", None),
    ("A06", "filterBoundary", ONCE, "1", None),
    ("A06", "missingStart", BOTH, "0/0", None),
    ("A06", "loss", BOTH, "1", None),
    ("A06", "pair", BOTH, "1/1", None),
    ("A06", "recover", BOTH, "1/1", None),
    *[("A07", "identify." + mode, BOTH, "1", None)
      for mode in ("pending", "active", "timeout", "lcd", "abandoned", "lost", "found",
                   "water", "heat", "take", "cool", "ended", "alarm")],
    ("A07", "scan", BOTH, "0", None),
    *[("A08", "restartBind." + action + str(slot), ONCE, "1", None)
      for action in ("save", "cancel") for slot in range(4)],
    *[("A08", "bind." + mode, ONCE, "1", None)
      for mode in ("save", "closed", "cancel", "retry", "process", "address", "busy", "boundary",
                   "invalid", "range", "multiple", "lcd", "lcdError", "lcdMultiple", "reorder",
                   "initialLoss", "repeatLoss", "writeError", "occupied", "unplug")],
    ("A08", "noRise", ONCE, "0/9/9", None),
    ("A08", "badScan", ONCE, "0/9/9", None),
    ("A08", "webSave", ONCE, "1/9/9", None),
    *[("A17", "safety." + mode, BOTH, "1", None)
      for mode in ("lowLimits", "midLimits", "highLimits")],
    *[("A09", "safety." + mode, BOTH, "1", None)
      for mode in ("boxFirst", "tsaFirst", "same", "boxClears", "short",
                   "boxLoss", "tsaLoss", "bothLoss", "stop", "deadline")],
    *[("A09", "safety." + mode, RECT, "1", None) for mode in ("next", "finish")],
    ("A09", "box", BOTH, "1/1", None),
    ("A09", "overlap", BOTH, "1/1", None),
    ("A09", "brief", BOTH, "1/1", None),
    ("A09", "signal", BOTH, "1/0/1/1", None),
    ("A09", "next", RECT, "1/130/1", None),
    ("A09", "lossTimer", RECT, "1/130/1", None),
    ("A09", "exit", RECT, "1/130/1", None),
    ("A09", "lostExit", RECT, "1/130/1", None),
    ("A10", "limit", BOTH, "0", None),
    ("A10", "codes", ONCE, "00/11/22/33", None),
    ("A12", "bmeUsb", ONCE, "1", None),
    ("A12", "bmeBounds", ONCE, "1", None),
    ("A12", "bmeRetry", BOTH, "1", None),
    ("A12", "bmePair", BOTH, "1", None),
    ("A12", "bmeFinish", BOTH, "1", None),
    ("A12", "bmeMidterm", ("DIST",), "1", None),
    ("A12", "bme76", ONCE, "1/1", None),
    ("A12", "bme77", ONCE, "1/1", None),
    ("A12", "bmeAbsent", ONCE, "0/0", None),
    ("A12", "bmeZero", ONCE, "0/1", None),
    ("A12", "bmeEarly", ONCE, "0", None),
    ("A12", "bmeLate", ONCE, "1/1", None),
    ("A12", "bmeTemp", BOTH, "1/1/1/0", None),
    ("A12", "bmePress", BOTH, "1/1/1/0", None),
    ("A12", "bmeHum", BOTH, "1/1/1/0", None),
    ("A12", "bmeLog", BOTH, "1/1/0", None),
    ("A12", "returnValid", RECT, "1/0", None),
    ("A12", "returnAbsent", RECT, "1/0", None),
    ("A13", "bch.oldProfile", ONCE, "290/27", None),
    ("A13", "bch.oldSettings", ONCE, "290/27", None),
    ("A13", "mem.cloudStrings", ONCE, "1", None),
    # С55-03. BCH удалён. Теперь сверяем основную производительность и время слива.
    ("A13", "mem.layout", ONCE, "1", None),
    ("A13", "mem.ambiguous", ONCE, "290/27", None),
    ("A13", "mem.equal", ONCE, "290/27", None),
    ("A13", "mem.zero", ONCE, "290/27", None),
    ("A13", "mem.neighbors", ONCE, "234/7|234/7", None),
    *(("A13", "mem." + name, ONCE, "100/15|100/15", None)
      for name in ("blank", "dist", "full", "rect", "pw", "web", "profile")),
    ("A13", "mem.flush", ONCE, "15", None),
    ("A13", "mem.control", RECT, "100/11900", None),
    ("A13", "mem.standard", RECT, "100/11900", None),
    ("A13", "mem.kss", RECT, "100/11900", None),
    # А14. Для новой памяти по А17 пороги 92,0 °C и 56,0%.
    *[("A14", f"mig.mid.{t}.{a}.{expected}", ONCE, "1", None)
      for t, a, expected in [(920, 0, 560), (785, 945, 944), (980, 286, 287), (970, 350, 350),
                             (350, 0, 0), (784, 940, 940), (981, 0, 0), (920, 43, 43)]],
    ("A14", "mig.midFailure", ONCE, "1", None),
    ("A17", "mig.midTable", ONCE, "196/658", None),
    ("A14", "mig.blank", ONCE, "1/10/2/10/920/560|1/10/2/10/920/560", None),
    ("A14", "mig.powerCut", ONCE, "1", None),
    ("A14", "mig.review", ONCE, "1", None),
    ("A14", "mig.writeError", ONCE, "1", None),
    ("A14", "mig.readError", ONCE, "1", None),
    ("A14", "mig.old", ONCE, corrected, None),
    ("A14", "mig.v1", ONCE, corrected, None),
    ("A14", "mig.current", ONCE, corrected, None),
    ("A14", "mig.small", ONCE, "1/3/2/4/92/43|1/3/2/4/92/43", None),
    ("A14", "mig.full", ONCE, corrected, None),
    ("A14", "mig.dist", ONCE, corrected, None),
    ("A14", "mig.rect", ONCE, corrected, None),
    ("A14", "mig.both", ONCE, corrected, None),
    ("A14", "mig.commits", ONCE, "1/1/1", None),
    ("A14", "mig.untouched", ONCE, "1", None),
    ("A14", "mig.repeat", ONCE, "1", None),
    ("A14", "mig.threshold1", ("DIST",), "0", None),
    ("A14", "mig.threshold2", ("DIST",), "0", None),
    ("A14", "mig.head1", ONCE, "1/3", None),
    ("A14", "mig.head2", ONCE, "1/3", None),
]


# А11: цель этапа, известная ошибка индикатора, режимы.
# В случае alarm основной индикатор должен показывать VREAC.
# На горизонтальной шкале проверяем отдельно остаток самого этапа.
TIMERS = {
    "cool": ("04:00", None, BOTH),
    "coolEnd": ("00:10", None, BOTH),
    "first": ("08:00", None, RECT),
    "short": ("01:00", None, RECT),
    "long": ("06:00", None, RECT),
    "same": ("08:00", None, RECT),
    "alarm": ("08:00", None, RECT),
}


def timer_checks(tmp, exe, frames):
    for case, (remaining, _, modes) in TIMERS.items():
        for mode in modes:
            key = mode + "." + case
            row = execute([str(exe), "timer." + case, mode], tmp)
            stage, elapsed, stable, cool, alarm, tsa, first, repeat, lcd1, lcd2 = row.split("|")
            # Передаём значения из публикуемого снимка. Транспорт не участвует.
            frames[key] = dict(stage=stage, process=2 if mode == "RECT" else 1,
                               stabilizationRemainSec=int(stable), stageTimeSec=int(elapsed), finishingRemainSec=int(cool),
                               alarmTimerSec=int(alarm), tsa=float(tsa),
                               cfg=dict(nasebTime=int(first), reklapTime=int(repeat),
                                        tsaLimit=92, boxMaxTemp=60))
            if case.startswith("cool"):
                actual = f"{int(cool)//60:02}:{int(cool)%60:02}"
                if stage not in ("FINISHING", "FINISHING_WORK"):
                    raise ValueError(f"Неизвестный этап охлаждения: {stage}")
            else:
                # На LCD — целые минуты. Выбраны точки на границе минут.
                actual = f"{int(extract(lcd1, r'NASEBYA +([0-9]+)')):02}:00"
            yield "A11", key, actual, remaining, None
            if case == "alarm":
                yield "A11", key + ".lcd", lcd2.split()[-1], "02:10", None


# По одному изменению на каждый пункт. Порядок соответствует пунктам LCD.
# Формат строки — имя в JSON, число нажатий (минус означает вниз), ожидаемое значение.
MENUS = {
    "D": [("razgonTemp", 1, 79), ("bakStopTemp", 1, 100), ("midterm", 20, 94),
          ("heaterType", 1, 1), ("fullPwr", -1, False), ("valveuse", 1, True),
          ("mixerEnabled", -1, False), ("mixerOnTime", 1, 35), ("mixerOffTime", -1, 295)],
    "R": [("tsaLimit", 1, 51), ("razgonTemp", 1, 79), ("cycleLim", -1, 2),
          ("histeresis", 1, 0.30), ("delta", 1, 0.12), ("heaterType", 1, 1),
          ("useHeadValve", 1, False), ("bodyValveNC", 1, False),
          ("headsTypeKSS", 1, True), ("calibration", 1, False),
          ("valve_head_capacity", 1, 105),
          ("valve_body_capacity", 1, 105), ("valve0_body_capacity", 1, 105)],
    "S": [("emergencyTime", 1, 4), ("nasebTime", 1, 11), ("reklapTime", 1, 11),
          ("boxMaxTemp", 1, 61), ("power", 1, 1100), ("asVolume", 1, 5100),
          ("minOpenTime", 1, 110), ("speedHeadCorr", 1, 101),
          ("speedBodyCorr", 1, 101), ("chekwifi", -1, 4)],
    "P": [("power", 1, 1100), ("asVolume", 1, 5100)],
}


# А15/А17. Стенд String(float, 1) выводит шесть знаков. Проверяем сетку
# десятых с допуском только на погрешность преобразования float в текст.
def tenth(v):
    value = round(v, 1)
    if abs(v - value) > 0.00001:
        raise ValueError(f"Вне сетки десятых: {v}")
    return value


def menu_checks(tmp, exe):
    import json

    def read(name, arg=0):
        raw = execute([str(exe), "lcd." + name, str(arg)], tmp)
        before, live, first, second = map(json.loads, raw.splitlines())
        return before, [live, first, second]

    def series(rows, key):
        return "/".join(str(round(r[key], 2)) if isinstance(r[key], float)
                        else str(r[key]) for r in rows)

    samples = {}
    for menu, items in MENUS.items():
        for i, (key, steps, target) in enumerate(items):
            name = menu + str(i)
            before, rows = read(name, steps)
            if before[key] == target:
                raise ValueError("Исходное значение совпало с целью: " + key)
            expected = series([{key: float(target) if isinstance(before[key], float)
                                else target}] * 3, key)
            yield "A15", name + "." + key, series(rows, key), expected, None
            if key == "midterm":
                yield "A15", "abv", series(rows, "midterm_abv"), "49.2/49.2/49.2", None
                samples["mid"] = rows[-1]
            if key == "fullPwr":
                samples["power"] = rows[-1]

    for name in ("cancel", "reverse", "blank", "masked", "powerExit"):
        target = name in ("cancel", "reverse")
        yield "A15", name, series(read(name)[1], "fullPwr"), "/".join([str(target)] * 3), None
    yield "A15", "heater2", "/".join(map(str, read("heater")[1])), "0/0/0", None

    def pairs(rows):
        return [(tenth(r["midterm"]), tenth(r["midterm_abv"])) for r in rows]

    for name, target in [
        ("webAbv", (94, 49.2)), ("webBoth", (94, 49.2)), ("lower", (78.5, 94.4)),
        ("oldCancel", (35, 94.4)), ("oldOther", (35, 94.4)), ("oldConfirm", (92, 56)),
        ("manual", (97, 35)), ("manualSame", (97, 35)), ("rounded", (97, 35)), ("zeroAbv", (97, 35)),
    ]:
        rows = read(name)[1]
        yield "A15", name, pairs(rows), [target] * 3, None
        if name in ("manual", "lower"):
            samples[name] = rows[-1]
    samples["web"] = read("web")[1][-1]
    samples["low"] = read("low")[1][-1]
    pages = json.loads(execute(["node", str(HERE / "web.cjs"), "menu", json.dumps(samples)], ROOT))
    for page in ("index.html", "index_landscape_knob.html"):
        data = pages[page]
        yield "A15", page + ".power", data["power"]["full"], "NO", None
        yield "A15", page + ".web", data["web"]["pair"], "94.0/49.2", None
        yield "A15", page + ".lcd", data["mid"]["pair"], "94.0/49.2", None
        for which, name, target in [
            ("mid", "post", (94, 49.2)), ("low", "lowpost", (35, 94.4)),
            ("manual", "manualPost", (97, 35)), ("lower", "lowerPost", (78.5, 94.4)),
        ]:
            rows = read(name, data[which]["payload"])[1]
            yield "A15", page + "." + name, pairs(rows), [target] * 3, None


def overlap_checks(tmp, exe):
    import json

    def run(case, arg="host"):
        return execute([str(exe), "overlap." + case, arg], tmp)

    frames = [json.loads(row) for row in run("frames").splitlines()]
    if [frame["razgonTemp"] for frame in frames] != [78, 79]:
        raise ValueError("Исходные значения RAZGON на стенде изменились")
    pages = json.loads(execute(["node", str(HERE / "web.cjs"), "overlap", json.dumps(frames)], ROOT))
    for file in ("index.html", "index_landscape_knob.html"):
        for case in ("fresh", "draft"):
            row = pages[file][case]
            key = file + "." + case
            yield "A16", key + ".shown", str(row["shown"]), "79", None
            yield "A16", key + ".saved", run("browser", row["payload"]), "79/0/79/0", None
    for name, target, known in [
        ("patch", "79/0/79/0", None),
        ("duringEdit", "79/0/79/0", None),
        # Последняя запись 81 °C ограничивается согласованными 80 °C по А17.
        ("sameField", "80/80", None),
        ("busyStorage", "0/0", None),
        ("failedStart", "0/0", None),
        ("delayedStop", "0/0", None),
        ("newStart", "1/1", None),
        ("finish", "0/0/1/1", None),
        ("busyRead", "1/1", None),
        ("busyWrite", "1/1", None),
        ("slowCommit", "1/1/1/1", None),
        ("calibration", "1/1/1/1", None),
        ("before", "1/1/1/1", None),
        ("after", "1/1/1/1", None),
        ("start", "1/1/1/1", None),
        ("cancel", "0/0/1/1", None),
        ("restart", "1/1/1/1/RECT", None),
        ("boot", "0/0", None),
        ("profile", "1/1/1/1", None),
    ]:
        yield "A16", name, run(name), target, known


def range_checks(tmp, exe):
    import json

    def read(mode, payload, key):
        data = json.dumps(payload, separators=(",", ":"))
        raw = execute([str(exe), "range." + mode, data], tmp)
        first, second = map(json.loads, raw.splitlines())
        values = []
        for code, cfg, corr in (first, second):
            expected_code = 409 if mode == "active" else 400 if isinstance(payload,dict) and key == "power" and "power" in payload and not isinstance(payload["power"],int) else 200
            if mode in {"settings", "profile", "active"} and code != expected_code:
                raise ValueError(f"{mode} {payload} вернул {code}, проверить обработку отказа")
            engineering = ("shporaCorr","shporaStabMs","speedGolovyBase","speedTeloBase","distHeadsSpeed","minBodySpeed","headsShareStd","headsShareKssSpit","headsShareKssStd","headsShareKssAkatelo","pressureCoeff","goal","coolingDurationSec","bakstopDelaySec","calibDrySec","calibCapacitySec","calibFlushSec","teloRefDelayMin")
            if key in engineering:
                values.append(corr[engineering.index(key)])
            elif key in ("midterm", "midterm_abv"):
                values.append(tenth(cfg[key]))
            else:
                values.append(cfg[key])
        return values

    # Отказы проверяются вместе с содержимым памяти, ответом и журналом в rangeProbe.
    invalid = ['{"power":'+v+'}' for v in ('null','"4200"','true','4200.9','4200abc','2147483648',
               '-2147483649','NaN','Inf','01','+1','1e','[]','{}')]
    invalid += ['{"histeresis":'+v+'}' for v in ('null','"0.48"','0.48abc','1e100','1e-100','false')]
    invalid += ['{"fullPwr":'+v+'}' for v in ('2','null','"true"','-1','1.2')]
    invalid += ['{"power":4200,"power":4500}',r'{"power":4200,"po\u0077er":1}',
                '{"power":4200,"histeresis":null}', '[{"power":4200}]','{"power":4200',
                '{"power":4200,}', '{"power":4200}x','{"other":[1,]}','{"other":{"x":1,"x":2}}',
                '{"cloudApiKey":"private-demo","power":false}', 'null', '']
    for mode in ("jsonSettings","jsonProfile"):
        for i, body in enumerate(invalid):
            row = execute([str(exe),"range."+mode,body],tmp)
            yield "A17", f"{mode}.bad.{i}", row.split("/")[:2], ["400","3500"], None
        for i, (body, power) in enumerate([('{}',3500),('{"unknown":5}',3500),
                ('{"other":{"power":4200}}',3500),('{"power":4200}',4200),
                (' { "power" : 4200 , "histeresis" : 0.48 } ',4200),
                (r'{"po\u0077er":4000,"other":[{},null,"a,b"]}',4000)]):
            row = execute([str(exe),"range."+mode,body],tmp)
            yield "A17", f"{mode}.ok.{i}", row.split("/")[:2], ["200",str(power)], None
        for v in ("0","1","false","true"):
            row = execute([str(exe),"range."+mode,'{"fullPwr":'+v+'}'],tmp)
            yield "A17", f"{mode}.bool.{v}", row, "200/3500/"+str(int(v in ("true","1"))), None

    # Ориентиры для сравнения по №14. Спорные границы уточняются в А17.
    def pair(mode, payload):
        raw = execute([str(exe), "range." + mode, json.dumps(payload, separators=(",", ":"))], tmp)
        rows = [json.loads(line) for line in raw.splitlines()]
        assert len(rows) == 2 and (mode == "midLcd" or all(row[0] == 200 for row in rows))
        return [(tenth(cfg["midterm"]), tenth(cfg["midterm_abv"])) for _, cfg, _ in rows]

    def thresholds(mode, cycle, h, d, first=0, second=0, body=None):
        data = json.dumps([cycle, h, d, first, second, body or {}], separators=(",", ":"))
        rows = execute([str(exe), "range." + mode, data], tmp).splitlines()
        return [(round(json.loads(row)[1]["histeresis"], 2), round(json.loads(row)[1]["delta"], 2)) for row in rows]

    yield "A17", "bounds.all", thresholds("bounds", 3, 24, 6), [(0.24, 0.06)] * 2, None
    for cycle in (1, 3):
        for h, d, first, second, eh, ed in [
            (24, 6, -10, 3, 18, 12), (24, 6, 2, -20, 24, 18),
            (18, 12, 10, 1, 24, 18), (24, 18, -1, -10, 18, 12),
            (120, 6, 10, 0, 126, 6), (120, 6, -10, 0, 114, 6), (498, 6, 20, 0, 500, 6),
        ]:
            yield "A17", f"rect.{cycle}.{h}.{first}.{second}", thresholds("rectPair", cycle, h, d, first, second), [(eh/100, ed/100)] * 2, None
        for mode in ("webPair", "profilePair"):
            for h, d, body, eh, ed in [
                (18, 12, {"delta": .13}, 18, 12), (24, 18, {"histeresis": .23}, 24, 18),
                (24, 18, {"histeresis": .05}, 24, 18), (18, 6, {"delta": .24}, 18, 12),
                (18, 6, {"delta": .18, "histeresis": .24}, 24, 18),
                (24, 6, {"delta": .25, "histeresis": 5.01}, 500, 18),
                (24, 6, {"histeresis": .18, "delta": .18}, 18, 12),
                (24, 6, {"delta": .18, "histeresis": .18}, 18, 12),
                (24, 6, {"delta": .13, "histeresis": .18}, 18, 12),
                (24, 6, {"histeresis": .18, "delta": .25}, 18, 12),
                (24, 6, {"delta": .01, "histeresis": .10}, 18, 6),
                (24, 18, {"histeresis": .18, "delta": .12}, 18, 12),
                (24, 6, {"histeresis": 5.01}, 500, 6), (24, 6, {"delta": .05}, 24, 6),
            ]:
                yield "A17", f"{mode}.{cycle}.{body}", thresholds(mode, cycle, h, d, body=body), [(eh/100, ed/100)] * 2, None

    for temp, abv in [(78.5, 94.4), (98, 28.7), (97, 35)]:
        payload = {"midterm": temp, "midterm_abv": abv}
        yield "A17", f"profile.pair.{temp}", pair("midProfile", payload), [(temp, abv)] * 2, None
    for start, target in [(-785, (78.5, 94.4)), (980, (98, 28.7)), (970, (97.1, 34.4))]:
        yield "A17", f"lcd.mid.{start}", pair("midLcd", start), [target] * 2, None
    for field, cases in [("midterm", [(78.4, 78.5, 94.4), (78.5, 78.5, 94.4), (98, 98, 28.7), (98.1, 98, 28.7)]),
                         ("midterm_abv", [(28.6, 98, 28.7), (28.7, 98, 28.7), (94.4, 78.5, 94.4), (94.5, 78.5, 94.4)])]:
        for value, temp, abv in cases:
            yield "A17", f"pair.{field}.{value}", pair("settings", {field: value}), [(temp, abv)] * 2, None

    for mode in ("settings", "profile"):
        # Вместо границ удалённых полей проверяем, что их игнорируют в старых данных.
        # С56-37. Удалённая длительность отдельно от четырёх времён клапанов.
        for value in (0, 29, 30, 60, 300, 301, None):
            old = {"active_test": value, "valve_head_capacity": 145}
            yield "A17", f"{mode}.testtime.{value}", read(mode, old, "valve_head_capacity"), [145, 145], None
        for value in (0, 1, 60, 61):
            old = dict.fromkeys(("headOpenMs", "headCloseMs", "bodyOpenMs", "bodyCloseMs", "active_test"), value)
            old["valve_head_capacity"] = 145
            yield "A17", f"{mode}.legacy.{value}", read(mode, old, "valve_head_capacity"), [145, 145], None
        for key, lo, hi, protected in [
            ("emergencyTime", 1, 10, True), ("nasebTime", 1, 30, True), ("reklapTime", 1, 30, True),
            ("mixerOnTime", 1, 300, True), ("mixerOffTime", 1, 300, True),
            ("power", 100, 7000, True), ("asVolume", 1000, 10000, True),
            ("cycleLim", 1, 3, True), ("razgonTemp", 30, 80, True), ("bakStopTemp", 50, 100, True),
            ("minOpenTime", 50, 2000, True), ("speedHeadCorr", 10, 200, True),
            ("speedBodyCorr", 10, 200, True), ("headsManualMl", 0, 3000, True),
            ("midterm", 78.5, 98, True), ("midterm_abv", 28.7, 94.4, True),
        ]:
            step = 0.1 if key.startswith("midterm") else 1
            for v in (lo - step, lo, hi, hi + step):
                target = min(hi, max(lo, v))
                known = None if protected or v == target else [v, v]
                yield "A17", f"{mode}.{key}.{v}", read(mode, {key: v}, key), [target] * 2, known
        for label, payload, target, known in [
            # А17. Ошибочный ввод отклоняется целиком до записи.
            ("missing", {}, 3500, None),
            ("null", {"power": None}, 3500, None), ("text", {"power": "ошибка"}, 3500, None),
            ("zero", {"power": 0}, 100, None), ("exact", {"power": 4251}, 4251, None)
        ]:
            yield ("A17", f"{mode}.power.{label}", read(mode, payload, "power"),
                   [target] * 2, None if known is None else [known] * 2)
        for value in (None, 0, 5051):
            payload = {} if value is None else {"asVolume": value}
            target = 5000 if value is None else max(1000, value)
            yield "A17", f"{mode}.volume.{value}", read(mode, payload, "asVolume"), [target] * 2, None
        # Отдельные и совместные запросы не должны перезаписывать отсутствующее поле.
        for label, payload, heat, stop in [
            ("missing", {}, 78, 99), ("heat", {"razgonTemp": 0}, 30, 99),
            ("stop", {"bakStopTemp": 0}, 78, 50),
            ("both", {"razgonTemp": 81, "bakStopTemp": 49}, 80, 50),
            ("inside", {"razgonTemp": 65, "bakStopTemp": 98}, 65, 98),
        ]:
            for field, expected in (("razgonTemp", heat), ("bakStopTemp", stop)):
                yield "A17", f"{mode}.{label}.{field}", read(mode, payload, field), [expected] * 2, None
        # Проверяем все три числа в одном снимке и после повторного чтения.
        fields = ("emergencyTime", "nasebTime", "reklapTime")
        for label, payload, expected in [
            ("absent", {}, (7, 12, 23)), ("alarm", {"emergencyTime": 3}, (3, 12, 23)),
            ("first", {"nasebTime": 0}, (7, 1, 23)), ("repeat", {"reklapTime": 0}, (7, 12, 1)),
            ("both", {"nasebTime": 3, "reklapTime": 10}, (7, 3, 10)),
            ("all", dict(zip(fields, (11, 0, 31))), (10, 1, 30))
        ]:
            raw = execute([str(exe), "range." + mode, json.dumps(payload, separators=(",", ":"))], tmp)
            rows = [json.loads(line) for line in raw.splitlines()]
            assert all(code == 200 for code, _, _ in rows)
            actual = [tuple(cfg[k] for k in fields) for _, cfg, _ in rows]
            yield "A17", f"{mode}.minutes.{label}", actual, [expected] * 2, None
        # Отдельные поправки и совместная передача на противоположных границах.
        for label, payload, head, body in [
            ("absent", {}, 73, 126), ("head", {"speedHeadCorr": 0}, 10, 126),
            ("body", {"speedBodyCorr": 0}, 73, 10),
            ("both", {"speedHeadCorr": 201, "speedBodyCorr": 9}, 200, 10),
            ("inside", {"speedHeadCorr": 81, "speedBodyCorr": 117}, 81, 117),
        ]:
            for field, expected in (("speedHeadCorr", head), ("speedBodyCorr", body)):
                yield "A17", f"{mode}.{label}.{field}", read(mode, payload, field), [expected] * 2, None
        # Старые профили с пятью циклами, точные миллисекунды и независимость полей.
        for label, payload, cycles, opening in [
            ("absent", {}, 3, 100), ("two", {"cycleLim": 2}, 2, 100),
            ("old", {"cycleLim": 5}, 3, 100), ("exact", {"minOpenTime": 1497}, 3, 1497),
            ("both", {"cycleLim": 0, "minOpenTime": 2001}, 1, 2000)
        ]:
            for field, expected in (("cycleLim", cycles), ("minOpenTime", opening)):
                yield "A17", f"{mode}.{label}.{field}", read(mode, payload, field), [expected] * 2, None
        # Шаг кнопки не округляет введённые целые секунды.
        for value in (-5, 2, 299, 305):
            target = min(300, max(1, value))
            yield "A17", f"{mode}.pause.{value}", read(mode, {"mixerOffTime": value}, "mixerOffTime"), [target] * 2, None
            yield "A17", f"{mode}.work.{value}", read(mode, {"mixerOnTime": value}, "mixerOnTime"), [target] * 2, None
        yield "A17", mode + ".pause", read(mode, {"mixerOffTime": 295}, "mixerOffTime"), [295] * 2, None

    for key, lo, hi, initial in (("speedGolovyBase",10,200,50), ("speedTeloBase",100,2000,500),
                                 ("distHeadsSpeed",10,200,50), ("minBodySpeed",100,800,300)):
        for mode in ("settings", "profile"):
            for value in (0,lo-1,lo,lo+1,hi-1,hi,hi+1,None):
                body = {} if value is None else {key:value}
                target = initial if mode == "profile" or not body else min(hi,max(lo,value))
                yield "A17", f"{mode}.{key}.{value}", read(mode,body,key), [target]*2, None
    for key, lo, hi, initial, unit in [('headsShareStd', 0.05, 0.2, 0.1, 100), ('headsShareKssSpit', 0.01, 0.1, 0.02, 100), ('headsShareKssStd', 0.01, 0.1, 0.03, 100), ('headsShareKssAkatelo', 0.05, 0.3, 0.15, 100), ('pressureCoeff', 0.02, 0.04, 0.028, 1)]:
        for mode in ("settings", "profile"):
            for value in (-1,0,round(lo-(.001 if hi < .05 else 1/unit),6),lo,initial,hi,round(hi+(.001 if hi < .05 else 1/unit),6),None):
                if value is not None and unit == 1 and hi >= 1: value = int(value)
                body = {} if value is None else {key:value}
                target = initial if mode == "profile" or not body else min(hi,max(lo,value))
                yield "A17", f"{mode}.{key}.{value}", read(mode,body,key), [target]*2, None
    for mode in ("settings","profile"):
        for value in (None, 1, 321, 2999):
            body = {} if value is None else {"headsManualMl":value}
            yield "A17", f"{mode}.manual.{value}", read(mode,body,"headsManualMl"), [value or 0]*2, None
    for i, key in enumerate(("valve_head_capacity","valve_body_capacity","valve0_body_capacity")):
        for mode in ("settings","profile"):
            for value in (None,-1,0,1,5,100,321,499,500,501,995,999,1000,1001):
                payload = {} if value is None else {key:value}
                target = 100 if value is None else min(1000,max(0,value))
                yield "A17", f"{mode}.{key}.{value}", read(mode,payload,key), [target]*2, None
        for start, target in ((0,0),(-1,0),(100,105),(-100,95),(995,1000),(999,1000),(1000,1000),(-1000,995)):
            yield "A17", f"capMenu.{i}.{start}", read("capMenu"+str(i),start,key), [target]*2, None
    for case, expected in enumerate((500,600,321,1000,1500,1500)):
        yield "A17", f"headsGoal.{case}", read("headsGoal",case,"goal"), [expected]*2, None
    for key, lo, hi, initial, unit in [('coolingDurationSec', 60.0, 600.0, 300.0, 1), ('bakstopDelaySec', 0.0, 30.0, 5.0, 1), ('calibDrySec', 5.0, 30.0, 10.0, 1), ('calibCapacitySec', 30.0, 120.0, 60.0, 1), ('calibFlushSec', 5.0, 60.0, 15.0, 1), ('teloRefDelayMin', 0.0, 60.0, 5.0, 1)]:
        for mode in ("settings", "profile"):
            # При минимуме 0 соседнее число уже входит в пару −1 и 0.
            for value in dict.fromkeys((-1, 0, int(lo)-1, int(lo), int(lo)+1, int(initial), int(hi)-1, int(hi), int(hi)+1, None)):
                body = {} if value is None else {key:value}
                target = initial if mode == "profile" or not body else min(hi,max(lo,value))
                yield "A17", f"{mode}.{key}.{value}", read(mode,body,key), [target]*2, None
    for key, initial, lo, hi, inputs in (
        ("shporaCorr", 1.13, 1.05, 1.50, [-1, 0, 1, 1.04, 1.05, 1.13, 1.50, 1.51]),
        ("shporaStabMs", 60000, 10000, 300000, [-1, 0, 9999, 10000, 60000, 65535, 65536, 65537, 131072, 196608, 262144, 300000, 300001])):
        for v in inputs + [None]:
            payload = {} if v is None else {key:v}
            target = initial if v is None else min(hi, max(lo, v))
            for mode in ("settings", "profile"):
                expected = initial if mode == "profile" else target
                yield "A17", f"{mode}.{key}.{v}", read(mode, payload, key), [expected]*2, None
    yield "A17", "profile.water", read("active", {"power": 4200}, "power"), [3500] * 2, None
    yield "A17", "work.blank", read("blankOn", {}, "mixerOnTime"), [30, 30], None
    yield "A17", "pause.blank", read("blankPause", {}, "mixerOffTime"), [300, 300], None
    yield "A17", "lcd.mixer", read("mixer", {}, "mixerOffTime"), [295] * 2, None
    mixer_steps = [(1, 1), (5, 1), (6, 1), (10, 15), (299, 300), (300, 300)]
    for start, target in mixer_steps:
        yield "A17", f"lcd.work.{start}", read("work", start, "mixerOnTime"), [target] * 2, None
        yield "A17", f"lcd.pause.{start}", read("pause", start, "mixerOffTime"), [target] * 2, None
    for field, expected in (("razgonTemp", 30), ("bakStopTemp", 40)):
        yield "A17", "empty." + field, read("blankTemps", {}, field), [expected] * 2, None
    for field, expected in (("cycleLim", 3), ("minOpenTime", 100)):
        yield "A17", "empty." + field, read("blankCycleOpen", {}, field), [expected] * 2, None
    for field in ("speedHeadCorr", "speedBodyCorr"):
        yield "A17", "empty." + field, read("blankCorr", {}, field), [100, 100], None
    corr_steps = [(-9, 10), (-10, 10), (10, 11), (-100, 99), (100, 101), (199, 200), (200, 200)]
    for label, value, expected in (("absent", None, 5), ("zero", 0, 1), ("one", 1, 1),
                                   ("three", 3, 3), ("five", 5, 5), ("six", 6, 5)):
        payload = {} if value is None else {"chekwifi": value}
        yield "A17", "settings.wifi." + label, read("settings", payload, "chekwifi"), [expected] * 2, None
        yield "A17", "profile.wifi." + label, read("profile", payload, "chekwifi"), [5, 5], None
    for value in (None, "ошибка"):
        yield "A17", f"profile.wifi.ignore.{value}", read("profile", {"chekwifi": value}, "chekwifi"), [5, 5], None
    for scenario in ("wifiMenu", "wifiWeb", "wifiFailure", "wifiBlank"):
        yield "A17", scenario, read(scenario, {}, "chekwifi"), [5, 5], None
    for field, initial in (("emergencyTime", 3), ("nasebTime", 10), ("reklapTime", 10)):
        yield "A17", "empty." + field, read("blankMinutes", {}, field), [initial] * 2, None
    stabilization = [(-1, 1), (1, 2), (-10, 9), (10, 11), (29, 30), (30, 30), (-32, 30)]
    for field, initial in (("boxMaxTemp", 60), ("tsaLimit", 40)):
        yield "A17", "blank." + field, read("blankLimits", {}, field), [initial] * 2, None
    for mode in ("settings", "profile"):
        for key, inputs in (("boxMaxTemp", [(0,50),(49,50),(50,50),(60,60),(70,70),(71,70)]),
                            ("tsaLimit", [(0,40),(39,40),(40,40),(45,45),(55,55),(56,55)])):
            for value, expected in inputs + [(None, None)]:
                payload = {} if value is None else {key: value}
                for field, old in (("boxMaxTemp", 71), ("tsaLimit", 56)):
                    target = expected if field in payload else old
                    yield "A17", f"{mode}.{key}.{value}.{field}", read(mode, payload, field), [target] * 2, None
        for field, target in (("boxMaxTemp", 50), ("tsaLimit", 55)):
            yield "A17", f"{mode}.limits.{field}", read(mode, {"boxMaxTemp":49,"tsaLimit":56}, field), [target]*2, None
    menu_cases = {
        "boxLimit": ("boxMaxTemp", [(-50,50),(50,51),(-60,59),(60,61),(70,70),(-71,70)]),
        "tsaLimit": ("tsaLimit", [(-40,40),(40,41),(-45,44),(45,46),(55,55),(-56,55)]),
        "wifi": ("chekwifi", [(-1, 1), (1, 2), (-3, 2), (3, 4), (5, 5), (-7, 5)]),
        "vreac": ("emergencyTime", [(-1, 1), (1, 2), (-3, 2), (3, 4), (9, 10), (10, 10), (-12, 10)]),
        "naseb": ("nasebTime", stabilization),
        "vklap": ("reklapTime", stabilization),
        "headCorr": ("speedHeadCorr", corr_steps),
        "bodyCorr": ("speedBodyCorr", corr_steps),
        "cycles": ("cycleLim", [(-1, 1), (1, 2), (-2, 1), (2, 3), (3, 3), (-5, 3)]),
        "opening": ("minOpenTime", [(-50, 50), (50, 60), (-1500, 1490), (1999, 2000), (2000, 2000)]),
        "distHeat": ("razgonTemp", [(-30, 30), (30, 31), (-78, 77), (79, 80), (80, 80), (-99, 80)]),
        "distStop": ("bakStopTemp", [(40, 50), (-50, 50), (50, 51), (-99, 98), (99, 100), (100, 100)])
    }
    menu_cases["rectHeat"] = menu_cases["distHeat"]
    for mode, (field, cases) in menu_cases.items():
        for start, target in cases:
            yield "A17", f"lcd.{mode}.{start}", read(mode, start, field), [target] * 2, None
    buttons = {
        "power": [(-100, 100), (3500, 3600), (-4200, 4100), (4200, 4300), (6900, 7000), (7000, 7000)],
        "asVolume": [(-1000, 1000), (-5000, 4900), (5000, 5100), (9900, 10000), (10000, 10000)]
    }
    for key, cases in buttons.items():
        for menu in ("general", "stage"):
            mode = menu + ("AS" if key == "asVolume" else "")
            for start, target in cases:
                yield "A17", f"lcd.{mode}.{start}", read(mode, start, key), [target] * 2, None

    menu_cases["manual"] = ("headsManualMl", [(0,0),(3000,3000),(-321,271),(321,371)])
    pages = json.loads(execute(["node", str(HERE / "web.cjs"), "range"], ROOT))
    rows = pages["index_landscape_knob.html"]["engineering"]
    for i, ((key, shown, body), target) in enumerate(zip(rows, [1.05,1.50,1.12,1.14,10,300,50,70,10,200,45,55,100,2000,475,525,10,200,45,55,100,800,250,350,5,20,9,11,1,10,1,3,1,10,2,4,5,30,14,16,0.02,0.04,0.027,0.029,60,600,270,330,0,30,4,6,5,30,5,15,30,120,50,70,5,60,10,20,0,60,4,6], strict=True)):
        sent = target / 100 if key.startswith("headsShare") else target * (1000 if key == "shporaStabMs" else 1)
        yield "A17", f"engineering.{key}.{i}", [shown, body, read("settings", body, key)], [target, {key:sent}, [sent]*2], None
    for file in ("index.html", "index_landscape_knob.html"):
        for i, (cycle, h, d, body, eh, ed) in enumerate(pages[file]["thresholds"]):
            result = thresholds("webPair", cycle, h, d, body=body)
            yield "A17", f"{file}.thresholds.{i}", result, [(eh/100, ed/100)] * 2, None
        for group, key, steps in [
            ("tempPair", "midterm", [(-78.5, 78.5), (78.5, 78.6), (97, 97.1), (97.9, 98), (98, 98)]),
            ("abvPair", "midterm_abv", [(-28.7, 28.7), (28.7, 28.8), (34.9, 35), (94.3, 94.4), (94.4, 94.4)])
        ]:
            for start, expected in steps:
                row = pages[file][group][str(start)]
                yield "A17", f"{file}.{group}.{start}", row["shown"], expected, None
                if abs(start) != expected:
                    yield "A17", f"{file}.{group}.save.{start}", read("settings", row["body"], key), [expected] * 2, None
        for group, (field, cases) in menu_cases.items():
            for start, target in cases:
                row = pages[file][group][str(start)]
                yield "A17", f"{file}.{group}.{start}", row["shown"], target, None
                if "body" in row or abs(start) != target:
                    yield "A17", f"{file}.{group}.saved.{start}", read("settings", row["body"], field), [target] * 2, None
        for key, cases in buttons.items():
            for start, target in cases:
                row = pages[file][key + "Buttons"][str(start)]
                yield "A17", f"{file}.{key}.{start}", row["shown"], target, None
                if "body" in row or abs(start) != target:
                    yield "A17", f"{file}.{key}.saved.{start}", read("settings", row["body"], key), [target] * 2, None
        for group, field in (("pause", "mixerOffTime"), ("work", "mixerOnTime")):
            for start, target in mixer_steps:
                row = pages[file][group][str(start)]
                yield "A17", f"{file}.{group}.{start}", row["shown"], target, None
                if start != target:
                    yield "A17", f"{file}.{group}.saved.{start}", read("settings", row["body"], field), [target] * 2, None
        payload = json.loads(pages[file]["payload"])
        saved = read("settings", payload, "mixerOffTime")
        yield "A17", file + ".saved", saved, [295, 295], None
        for key, target, portrait, landscape in [
            ("mixerOffTime", 295, None, None), ("power", 100, None, None),
            ("cycleLim", 1, None, None), ("speedBodyCorr", 10, None, None),
            ("minOpenTime", 1500, None, None),
        ]:
            known = portrait if file == "index.html" else landscape
            yield "A17", file + "." + key, pages[file][key], target, known


def safety_checks(tmp, exe):
    import json
    # PHP не должен рассылать автоматические уведомления при получении измерений.
    api = (ROOT / "api.php").read_text(encoding="utf-8")
    post = api.split("// ========== TELEMETRY ==========")[1].split("exit;", 1)[0]
    if "normalizeSafety($data)" not in post or "checkAndSendAlerts" in api or "broadcastNotification" in post:
        raise ValueError("Проверить приём телеметрии и А10.1")
    yield "A10", "php.telemetry", str(api.count("normalizeSafety($telemetry['data'] ?? null)")), "2", None
    # При наличии PHP проверяем синтаксис всего файла и запускаем только преобразование.
    # Нет обращения к рабочему серверу, базе, ключам или отправке сообщений.
    php = os.getenv("PHP_CLI") or shutil.which("php")
    if php:
        execute([php, "-n", "-l", str(ROOT / "api.php")], tmp)
        probe = tmp / "safety.php"
        probe.write_text("<?php\n" + extract(api, r"^function normalizeSafety\(.*?^\}") +
                         "\nforeach (json_decode(file_get_contents('cases.json'), true) as $row) "
                         "echo json_encode(normalizeSafety(normalizeSafety($row))), PHP_EOL;\n",
                         encoding="utf-8")
        cases = [({"safety": i}, c) for i, c in enumerate([0, 2, 1, 3])]
        cases += [({"safety_code": i, "safety": 3-i}, i) for i in range(4)]
        cases += [({"safety_code": x, "safety": 0}, None) for x in (None, -1, 4, "1", True, 1.5)]
        cases += [({}, None), ({"safety": 12}, None)]
        inputs = [dict(row, safety_detail="test", alarmTimerSec=123,
                       sensorValid={"tsa": False, "box": True}) for row, _ in cases]
        (tmp / "cases.json").write_text(json.dumps(inputs), encoding="utf-8")
        output = execute([php, "-n", str(probe)], tmp).splitlines()
        if len(output) != len(cases):
            raise ValueError("PHP: неполный набор ответов")
        for i, line in enumerate(output):
            value, expected = json.loads(line), cases[i][1]
            title = "Статус неизвестен" if expected is None else [
                "НОРМА", "ВНИМАНИЕ: BOX", "АВАРИЯ: TSA", "АВАРИЯ: VREAC"][expected]
            if (value["safety_code"] != expected or value["safety"] != expected
                    or value["safety_text"] != title or value["alarmTimerSec"] != 123
                    or value["safety_detail"] != ("test" if expected else "")
                    or value["sensorValid"] != inputs[i]["sensorValid"]):
                raise ValueError("PHP: " + line)
        yield "A10", "php.convert", str(len(output)), "16", None
    samples = {}
    for mode in BOTH:
        rows = execute([str(exe), "alarmFrames", mode], tmp).splitlines()
        samples[mode] = [json.loads(row) for row in rows]
        for field in ("safety_code", "safety"):
            yield "A10", mode + "." + field, "".join(str(r[field]) for r in samples[mode]), "012221023", None
        values = samples[mode]
        flags = "/".join(str(int(r["sensorValid"]["tsa"])) + str(int(r["sensorValid"]["box"])) for r in values)
        yield "A10", mode + ".valid", flags, "11/11/11/00/00/10/11/11/01", None
        if not (values[2]["alarmTimerSec"] > values[3]["alarmTimerSec"] > values[4]["alarmTimerSec"] > 0):
            raise ValueError(mode + " VREAC")
        if "недоступен" not in values[3]["safety_detail"] or "недоступен" not in values[5]["safety_detail"]:
            raise ValueError(mode + " safety_detail")
    pages = json.loads(execute(["node", str(HERE / "web.cjs"), "alarms", json.dumps(samples)], ROOT))
    for page in ("index.html", "index_landscape_knob.html"):
        for case in ("DIST", "RECT", "legacy", "unknown", "switch", "repeat"):
            yield "A10", page + "." + case, pages[page][case], "ok", None


def native_checks(tmp, groups, frames):
    if "A31" in groups:
        php = os.getenv("PHP_CLI") or shutil.which("php")
        if php:
            execute([php,"-n","-l",str(ROOT/"api.php")],tmp)
            api=(ROOT/"api.php").read_text(encoding="utf-8")
            probe=tmp/"cloud31.php"
            probe.write_text("<?php\n"+api[api.index("function bw31Read"):api.index("// ========== TELEMETRY")] +
                (HERE/"cloud31.php.txt").read_text(encoding="utf-8"),encoding="utf-8")
            names=execute([php,"-n",str(probe)],tmp).splitlines()
            if len(names)!=19: raise ValueError(f"A31: неполный запуск PHP {names}")
            for name in names: yield "A31","php."+name,"ok","ok",None
    exe = build(tmp)
    if "A10" in groups:
        yield from safety_checks(tmp, exe)
    if "A17" in groups:
        yield from range_checks(tmp, exe)
    if "A16" in groups:
        yield from overlap_checks(tmp, exe)
    if "A15" in groups:
        yield from menu_checks(tmp, exe)
    if "A11" in groups:
        yield from timer_checks(tmp, exe, frames)
    for group, test, modes, target, known in CASES:
        if group not in groups:
            continue
        for mode in modes:
            actual = execute([str(exe), test, mode], tmp)
            if test.startswith("vreac."):
                log = (tmp / "vreac.log").read_text(encoding="utf-8")
                assert log.count("ALARM! TSA LIMIT") == 1 and log.count("VREAC time elapsed!") == 1, test
            if test.startswith("bind.") and test != "bind.process":
                log = (tmp / "bind.log").read_text(encoding="utf-8")
                if test in ("bind.initialLoss", "bind.repeatLoss"):
                    events = re.findall(r"scan (lost|restored) 0101010101010101", log)
                    if events != ["lost", "restored"] or not re.search(r"restored \w+ ms=[1-9]\d*", log):
                        raise ValueError(test + ": " + log)
                if test == "bind.save":
                    events = re.findall(r"DS18B20: (detected|confirmed|saved slot=0)", log)
                    if events != ["detected", "confirmed", "saved slot=0"] or "0909090909090909 -> 0101010101010101" not in log:
                        raise ValueError(test + ": " + log)
                for case, event in (("cancel", "discarded, cancelled"), ("closed", "discarded, timeout"),
                                    ("writeError", "write failed"), ("multiple", "multiple candidates")):
                    if test == "bind." + case and (log.count(event) != 1 or "saved slot=" in log):
                        raise ValueError(test + ": " + log)
            if test in ("bmeUsb", "bmePair", "bmeFinish", "bmeRetry", "bmeLate", "bmeTemp", "bmePress", "bmeHum"):
                # Журнал модели после выгрузки очереди. Не считаем кадры измерениями.
                log = (tmp / "system.log").read_text(encoding="utf-8-sig")
                reason = {"bmeLate": "absent at startup", "bmeTemp": "read error: BOX",
                          "bmePress": "read error: pressure", "bmeHum": "read error: humidity",
                          "bmeUsb": "no I2C reply", "bmeRetry": "no I2C reply"}.get(test, "read error: pressure humidity")
                periods = 2 if test == "bmeRetry" else 1
                if (log.count("BME280 " + reason) != periods or log.count("BOX: data lost") != periods
                        or log.count("BME280 restored") != periods
                        or len(re.findall(r"BOX: monitoring resumed, ms=[1-9]\d* BOX=.* hPa RH=", log)) != periods):
                    raise ValueError(test + ": " + log)
                if test in ("bmePair", "bmeFinish"):
                    choice = "Продолжить" if test == "bmePair" else "Завершить"
                    result = "сообщение подтверждено, этап сохранён" if test == "bmePair" else "начато охлаждение"
                    for role in ("TSA", "BME280"):
                        for event in ("выбор: " + choice, "результат: " + result):
                            if len(re.findall(r"A06 #\d+ " + role + " .*" + event, log)) != 1:
                                raise ValueError(test + ": " + log)
                    if len(re.findall(r"DS18B20 TSA .*потеря:", log)) != 1 or len(re.findall(
                            r"DS18B20 TSA .*восстановлен 3/3.*длительность мс=[1-9]\d*", log)) != 1:
                        raise ValueError(test + ": " + log)
            if test.startswith("safety."):
                log = (tmp / "safety.log").read_text(encoding="utf-8")
                case = test.split(".")[1]
                periods = 2 if case == "short" else 1
                active = case in ("deadline", "stop", "next", "finish")
                expected = {"BOX OVERHEAT": periods, "BOX Normal": 0 if active else periods,
                            "ALARM! TSA LIMIT": 1, "ALARM CLEARED: TSA Normal": int(not active)}
                if case in ("boxLoss", "bothLoss"):
                    expected.update({"BOX: data lost, warning held": 1, "BOX: monitoring resumed": 1})
                    if not re.search(r"BOX: monitoring resumed, ms=[1-9]\d*", log):
                        raise ValueError(test + ": " + log)
                if case in ("tsaLoss", "bothLoss"):
                    if not re.search(r"DS18B20 TSA .*восстановлен 3/3.*длительность мс=[1-9]\d*", log):
                        raise ValueError(test + ": " + log)
                if any(log.count(event) != count for event, count in expected.items()):
                    raise ValueError(test + ": " + log)
            if test == "codes":
                pairs = re.findall(r'"safety_code":(\d+),"safety":(\d+),', actual)
                if len(pairs) != 4:
                    raise ValueError(f"Формат кода изменён: {actual}")
                actual = "/".join(a + b for a, b in pairs)
            if test == "full" and re.fullmatch(r"0/[45]\d\d", actual):
                actual = target
            yield group, mode + "." + test, actual, target, known


def web_checks(groups, frames):
    import json
    pages = json.loads(execute(["node", str(HERE / "web.cjs"), json.dumps(frames)], ROOT))
    for file in ("index.html", "index_landscape_knob.html"):
        for channel in ("local", "cloud"):
            for name in frames:
                case = name.split(".")[-1]
                target, known, _ = TIMERS[case]
                key = channel + "." + name
                if case == "alarm":
                    target, known = "02:10", None
                yield "A11", file + "." + key, pages[file][key], target, known
                if file == "index_landscape_knob.html":
                    # Время шкалы должно соответствовать этапу, независимо от тревоги.
                    target, known, _ = TIMERS[case]
                    yield "A11", "timeline." + key, pages[file][key + ".scale"], target, known
            for group, case, target, known in [
                ("A04", "stop100", "START_RECT/STOP", None),
                ("A04", "stop1000", "START_RECT/STOP", None),
                ("A09", "priority", "ВНИМАНИЕ/06:57/0|АВАРИЯ/02:10/1|АВАРИЯ/02:09/0|"
                 "АВАРИЯ/02:08/0|ВНИМАНИЕ/06:57/0|НОРМА/06:57/0", None),
                ("A10", "box", "ВНИМАНИЕ/06:57/0", None),
                ("A10", "hot", "АВАРИЯ/02:10/1", None),
                ("A10", "lost", "АВАРИЯ/02:03/0", None),
                ("A10", "limit", "НОРМА/06:57/0", None),
                ("A10", "codes", "0/1/2/3", None),
            ]:
                if group in groups:
                    key = channel + "." + case
                    yield group, file + "." + key, pages[file][key], target, known


def classify(actual, target, known):
    if actual == target:
        return "PASS" if known is None else "XPASS"
    if known is not None and actual == known:
        return "XFAIL"
    return "FAIL"


def clock_checks(tmp):
    # Исполняем фрагменты скетча. Вместо микросхемы считаем чтения и записи.
    ino = (ROOT / "BuhloWar.ino").read_text(encoding="utf-8")
    tick = ino[ino.index("static uint32_t lastRtcCheck"):].split("\n  }", 1)[0] + "\n  }"
    zone = ino[ino.index("char timezoneRule"):ino.index("setenv(", ino.index("char timezoneRule"))]
    source = """
#include <atomic>
#include <cstdint>
#include <cstdio>
struct DateTime {
    uint32_t value;
    DateTime(uint32_t n):value(n){}
    int year() const {return 2026;}
    uint32_t unixtime() const {return value;}
};
struct Clock {
    int reads=0, writes=0;
    uint32_t value=1800000000;
    DateTime now(){++reads; return value;}
    void adjust(DateTime d){++writes; value=d.value;}
} rtc;
struct Log { void log(const char*){} } logger;
std::atomic<bool> networkTimeReceived{false};
bool rtcAvailable=true;
uint32_t ms=60000, second=1800000010;
uint32_t millis(){return ms;}
#define time(x) second
void step(){
""" + tick + """
}
int main(){
    for(int offsetHours: {3,-5,0}){
""" + zone + """
        puts(timezoneRule);
    }
    step(); printf("%d ",rtc.reads);
    networkTimeReceived=true; rtcAvailable=false; step(); printf("%d ",rtc.reads);
    rtcAvailable=true; ms=59999; step(); printf("%d ",rtc.reads);
    for(int delta: {-2,2,-3,3,0}){
        ms+=60000; second=rtc.value+delta; step(); printf("%d ",rtc.writes);
    }
    printf("%u",rtc.value);
}
"""
    (tmp / "clock.cpp").write_text("#include <initializer_list>\n" + source, encoding="utf-8")
    exe = tmp / "clock"
    execute([os.environ.get("CXX", "g++"), "-std=c++17", "clock.cpp", "-o", str(exe)], tmp)
    actual = execute([str(exe)], tmp).split()
    names = "UTC+3 UTC-5 UTC0 offline absent early minus2 plus2 minus3 plus3 equal value".split()
    expected = "UTC-3 UTC+5 UTC+0 0 0 0 0 0 1 2 2 1800000000".split()
    if len(actual) != len(expected):
        raise ValueError("Неполный ответ модели часов")
    for name, result, goal in zip(names, actual, expected):
        yield "A35", name, result, goal, None


def diagnostics_checks(tmp, groups):
    for version in (2, 3):
        exe = tmp / f"diagnostics{version}"
        execute([os.environ.get("CXX", "g++"), "-std=c++17", "-I", str(ROOT),
                 f"-DESP_ARDUINO_VERSION_MAJOR={version}", str(HERE / "diagnostics.cpp"),
                 "-o", str(exe)], tmp)
        actual = execute([str(exe)], tmp).split()
        expected = "OK OK OK CONFIG ADD STATUS RESET CONFIG 0 1 0 0 101 900000 900000 1".split()
        names = ("start init subscribed config add status reset init_fail threshold "
                 "first hundred next count peak pending flush").split()
        expected += "1 2000 1 2 3 4 5 6 7 2011770 9 10 2011817 12000 0 2011817".split()
        names += ("late start_ms wdt_us rtc_us cmd_us net_us engine_us cloud_us lcd_us "
                  "sensors_us buttons_us menu_us total_us new_menu new_sensors all_time").split()
        if len(actual) != len(expected) or len(names) != len(expected):
            raise ValueError("Неполный ответ модели диагностики")
        for i, name in enumerate(names):
            group = "A34" if i < 8 else "A35"
            if group in groups:
                yield group, f"core{version}.{name}", actual[i], expected[i], None


def deployment_checks(tmp):
    # Первые четыре sdweb.* проверяют корневой маршрут на модели передачи.
    home = (ROOT / "index.html").read_text(encoding="utf-8")
    yield "A35", "LANDSCAPE", "window.location.href='index_landscape_knob.html'" in home, True, None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("items", nargs="*", help="Например A01 А04 A09. Без номеров — весь набор.")
    parser.add_argument("--strict", action="store_true", help="Код 1 также при известных ошибках")
    parser.add_argument("-v", "--verbose", action="store_true", help="Все наблюдения и цели")
    args = parser.parse_args()
    available = {row[0] for row in CASES} | {"A11", "A15", "A16", "A17", "A33", "A34", "A35"}
    groups = {item.upper().replace("А", "A") for item in args.items} or available
    if groups - available:
        parser.error("Неизвестный пункт: " + ", ".join(sorted(groups - available)))
    with tempfile.TemporaryDirectory(prefix="buhlowar-") as folder:
        frames = {}
        checks = list(native_checks(Path(folder), groups, frames))
        if groups.intersection({"A34", "A35"}):
            checks.extend(diagnostics_checks(Path(folder), groups))
        if "A08" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "bind"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A08", page + ".bind", pages[page], "ok", None))
        if "A07" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "search"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A07", page + ".search", pages[page], "ok", None))
        if "A06" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "sensor"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A06", page + ".sensor", pages[page], "ok", None))
        if "A32" in groups:
            import json
            pages=json.loads(execute(["node",str(HERE/"web.cjs"),"diag83"],ROOT))
            for page in ("index.html","index_landscape_knob.html"):
                checks.append(("A32",page+".diagnostics",pages[page],"ok",None))
        if "A33" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "settings33"], ROOT))
            cloud=(ROOT/"CloudManager.h").read_text(encoding="utf-8")
            for fn in ("sendTelemetry","checkCommands","checkSettings"):
                path=extract(cloud,r"^    bool "+fn+r"\([^)]*\) \{\n.*?^    \}")
                ready=path.index("if (!https.prepare(_client, http, url)) return false;")
                key=path.index('http.addHeader("Authorization"')
                request=path.index("http."+("POST" if fn=="sendTelemetry" else "GET")+"(")
                report=path.index("https.report(_client, httpCode)")
                checks.append(("A33",fn+".tls",str(ready<key<request<report and "setInsecure" not in cloud),"True",None))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A33",page+".readonly",pages[page],"ok",None))
            api=(ROOT/"api.php").read_text(encoding="utf8")
            post=api[api.index("if (isset($_GET['settings']) && $method === 'POST')"):].split("// ==========",1)[0]
            php=os.getenv("PHP_CLI") or shutil.which("php")
            if php:
                # А33.4. Исполняем обработчики без файла конфигурации сервера и рабочих ключей.
                # Работаем с временным файлом, без реквизитов и файлов хостинга.
                import json
                # Закрытый каталог и старый адрес статуса проверяем с временными ключами.
                private=api[api.index("function bw33PrivateDir("):api.index("// Config")]
                auth=api[api.index("function checkApiKey("):api.index("function getAccessToken(")]
                with tempfile.TemporaryDirectory() as test_dir:
                    root=Path(test_dir)
                    (root/"www").mkdir()
                    (root/"private").mkdir()
                    setup="""$_SERVER['DOCUMENT_ROOT']=getcwd().'/www';
putenv('BUHLOWAR_PRIVATE_DIR='.getcwd().'/private');
register_shutdown_function(function(){echo ' '.http_response_code();});
http_response_code(200);
"""
                    for i,(key,sent,code) in enumerate([(None,"old",503),("","old",503),("old","old",200),
                            ("fresh","old",401),("fresh","",401),("fresh","bad",401),("fresh","fresh",200)]):
                        if key is not None:
                            (root/"private/operator.key").write_text(key,encoding="utf8")
                        script=setup+private+auth+"$_SERVER['HTTP_AUTHORIZATION']='Bearer "+sent+"';checkApiKey(['api_key'=>bw33PrivateKey()]);"
                        # __DIR__ тестового сервера находится внутри каталога сайта.
                        probe=root/"www/auth.php"
                        probe.write_text("<?php\n"+script,encoding="utf8")
                        result=execute([php,"-n",str(probe)],root)
                        checks.append(("A33","key."+str(i),result.strip().split()[-1],str(code),None))
                    (root/"www/operator.key").write_text("fresh",encoding="utf8")
                    probe.write_text("<?php\n"+script.replace("getcwd().'/private'","getcwd().'/www'"),encoding="utf8")
                    checks.append(("A33","key.public",execute([php,"-n",str(probe)],root).strip().split()[-1],"503",None))
                    # Два независимых чтения настоящего обработчика с одним каталогом.
                    (root/"www/api.php").write_text(api,encoding="utf8")
                    session="2"*16
                    (root/"private/buhlo_data.json").write_text(json.dumps({"data":{"cloudSession":session}}))
                    (root/"private/queue33.json").write_text(json.dumps({"pending":{"a"*24:{"session":session,"command":"START_DIST"}},"done":[]}))
                    for i,(query,key,code) in enumerate([("status=1","","401"),("","","401"),("logs=1","wrong","401"),
                            ("status=1&shared33=1","bad","401"),("logs=1","fresh","200"),
                            ("status=1&shared33=1","fresh","200"),("status=1&shared33=1","fresh","200")]):
                        script=setup+"$_SERVER['REQUEST_METHOD']='GET';$_SERVER['HTTP_AUTHORIZATION']='Bearer "+key+"';parse_str('"+query+"',$_GET);require 'www/api.php';"
                        result=execute([php,"-n","-r",script],root).strip()
                        body,status=result.rsplit(" ",1)
                        if i>=5:
                            assert json.loads(body)["pendingStart79"]=={"id":"a"*24,"command":"START_DIST"}
                        checks.append(("A33","access."+str(i),status,code,None))
                    # С56-80. Открытые одноимённые файлы не должны попадать в ответы.
                    public=root/"www"
                    private_dir=root/"private"
                    for name in ("buhlo_data.json","buhlo_commands.json","buhlo_cloud.log","bw31_state.php"):
                        (public/name).write_text("PUBLIC",encoding="utf8")
                    (private_dir/"buhlo_cloud.log").write_text("PRIVATE",encoding="utf8")
                    (private_dir/"buhlo_commands.json").write_text(json.dumps({"pending":[{"command":"STOP","session":session}]}))
                    for i,(query,needle) in enumerate([("logs=1","PRIVATE"),("status=1",session),("",session),
                            ("commands33="+session,"STOP"),("logs=1","HISTORY")]):
                        if i==4:
                            (private_dir/"bw31_state.php").write_bytes(b'<?php exit; ?>\n{"text":"HISTORY"}')
                        script=setup+"$_SERVER['REQUEST_METHOD']='GET';$_SERVER['HTTP_AUTHORIZATION']='Bearer fresh';parse_str('"+query+"',$_GET);require 'www/api.php';"
                        result=execute([php,"-n","-r",script],root).strip()
                        checks.append(("A33","files."+str(i),str(needle in result and "PUBLIC" not in result and result.endswith(" 200")),"True",None))
                    (private_dir/"bw31_state.php").write_bytes(b"damaged")
                    broken=execute([php,"-n","-r",script],root).strip()
                    checks.append(("A33","files.damaged",str(broken.endswith(" 503") and "PUBLIC" not in broken and "PRIVATE" not in broken),"True",None))
                    (private_dir/"bw31_state.php").write_bytes(b'<?php exit; ?>\n{"text":"HISTORY"}')
                    checks.append(("A33","files.untouched",str((public/"buhlo_commands.json").read_text()=="PUBLIC" and
                        json.loads((private_dir/"buhlo_commands.json").read_text())["pending"]==[]),"True",None))
                    # Перенос выполняется только на вымышленных файлах.
                    dest=root/"transfer"
                    dest.mkdir()
                    old={"buhlo_data.json":b'{"data":{}}',"buhlo_commands.json":b'{"pending":[]}',
                         "buhlo_cloud.log":b'line\r\n',"bw31_state.php":(private_dir/"bw31_state.php").read_bytes(),
                         "bw31_before.php":b'<?php exit; ?>\n{"bytes":"YQ=="}'}
                    for name,data in old.items():
                        (public/name).write_bytes(data)
                    def migrate80(where):
                        return subprocess.run([php,"-n",str(ROOT/"tools/migrate80.php"),str(public),str(public)],
                            cwd=root,env=dict(os.environ,BUHLOWAR_PRIVATE_DIR=str(where)),capture_output=True).returncode
                    def migration80(label,ok):
                        checks.append(("A33","migration."+label,str(ok),"True",None))
                    migration80("public",migrate80(public)==1)
                    (public/"buhlo_commands.json").write_bytes(b'{"pending":[{"command":"START_DIST"}]}')
                    migration80("pending",migrate80(dest)==1 and not list(dest.iterdir()))
                    (public/"buhlo_commands.json").write_bytes(old["buhlo_commands.json"])
                    migration80("copy",migrate80(dest)==0 and all((dest/k).read_bytes()==v for k,v in old.items()))
                    migration80("repeat",migrate80(dest)==0 and all((public/k).read_bytes()==v for k,v in old.items()))
                    (dest/"bw31_before.php").write_bytes(b'other')
                    migration80("conflict",migrate80(dest)==1 and (dest/"bw31_before.php").read_bytes()==b'other')
                    # Тот же сервер и собранная модель для двух реальных функций отправки.
                    (public/"api.php").write_text(api.replace("php://input","php://stdin"),encoding="utf8")
                    (private_dir/"operator.key").write_text("test-only",encoding="utf8")
                    (root/"request.php").write_text("""<?php
$_SERVER['DOCUMENT_ROOT']=getcwd().'/www';
putenv('BUHLOWAR_PRIVATE_DIR='.getcwd().'/private');
$_SERVER['REQUEST_METHOD']=$argv[2];
$_SERVER['HTTP_AUTHORIZATION']='Bearer test-only';
parse_str($argv[1],$_GET);
require 'www/api.php';
""",encoding="utf8")
                    model=Path(folder)/("model.exe" if os.name=="nt" else "model")
                    flow=json.loads(execute(["node",str(HERE/"web.cjs"),"flow82",str(root),php,str(model)],ROOT))
                    for file in ("index.html","index_landscape_knob.html"):
                        checks.append(("A33","flow."+file,flow[file],"ok",None))
                ledger=api[api.index("function bw33Prune("):api.index("function bw33Session(")]
                script=r"""
// Время отсчитываем от ответа, а не от создания запроса.
$s='2222222222222222';
$id=str_repeat('a',32);
$stop=str_repeat('b',32);
$row=['session'=>$s];
$q=['pending'=>[$id=>$row,$stop=>$row],'done'=>[]];
$tests=[];
$tests[]=bw33Result($q,$s,$id,0)['state']==='pending';
$tests[]=!bw33Finish($q,'other',$id,0,500);
$tests[]=bw33Finish($q,$s,$id,0,1000);
$tests[]=bw33Result($q,$s,$id,121000)===['state'=>'done','result'=>0];
$tests[]=bw33Finish($q,$s,$id,0,500000);
$tests[]=!bw33Finish($q,$s,$id,1,599000);
$tests[]=bw33Result($q,$s,$id,600999)['state']==='done';
$tests[]=bw33Result($q,$s,$id,601000)['state']==='unknown';
$tests[]=bw33Result($q,'other',$id,1000)['state']==='unknown';
$tests[]=bw33Result($q,$s,$id,999)['state']==='unknown';
bw33Prune($q,601000);
$tests[]=!bw33Finish($q,$s,$id,0,601001) && !$q['done'];
$tests[]=bw33Result($q,$s,$stop,601001)['state']==='pending';
$file=getenv('BW_TEST_FILE');
bw33Transaction($file,function(&$q,$now)use($id,$row){$q['pending'][$id]=$row;});
$tests[]=bw33Transaction($file,function(&$q,$now)use($id,$s){return bw33Finish($q,$s,$id,7,$now);});
$tests[]=bw33Transaction($file,function(&$q,$now)use($id,$s){return bw33Result($q,$s,$id,$now);})===['state'=>'done','result'=>7];
file_put_contents($file,'{');
try {bw33Transaction($file,function(){});$tests[]=false;}
catch(RuntimeException $e){$tests[]=file_get_contents($file)==='{';}
// Два браузера с одним доступом видят один и тот же номер.
$q=['pending'=>[],'done'=>[]];
$a=str_repeat('a',24); $b=str_repeat('b',24); $c=str_repeat('c',24);
$ctx=['visit'=>7,'boot'=>'boot1'];
$tests[]=bw33StartRequest($q,$s,$a,'START_DIST',$ctx,15000,0)==='pending';
$tests[]=bw33WaitingStart($q,$s)===['id'=>$a,'command'=>'START_DIST'];
$tests[]=bw33WaitingStart($q,'other')===null;
$tests[]=bw33StartRequest($q,$s,$b,'START_RECT',$ctx,15000,1)==='busy';
$tests[]=bw33StartRequest($q,$s,$a,'START_DIST',$ctx,16000,1000)==='pending' && $q['pending'][$a]['until']===15000;
$tests[]=bw33StopStart($q,'other',$a,$c,1)==='check-result';
$tests[]=bw33StopStart($q,$s,$a,$c,2)==='start-cancelled' && !$q['pending'];
$tests[]=bw33StartRequest($q,$s,$a,'START_DIST',$ctx,15000,3)==='closed';
$tests[]=bw33StartRequest($q,$s,$b,'START_RECT',$ctx,15000,4)==='pending';
$d=str_repeat('d',24);
$tests[]=bw33StopStart($q,$s,$a,$d,5)==='check-result' && count($q['pending'])===1;
$tests[]=bw33OfferStart($q,$s,14999)['remaining']===1;
$tests[]=bw33OfferStart($q,$s,15000)===null && bw33WaitingStart($q,$s)['id']===$b;
$tests[]=bw33StopStart($q,$s,$b,$d,20000)==='pending';
$tests[]=bw33StopStart($q,$s,$b,$d,70000)==='pending' && $q['pending'][$d]['startId']===$b;
$tests[]=bw33StopStart($q,$s,$b,str_repeat('e',24),70001)==='already-stopping';
$tests[]=bw33OfferStart($q,$s,70002)===null && count($q['pending'])===2;
$q=['pending'=>[],'done'=>[]];
bw33StartRequest($q,$s,$a,'START_DIST',$ctx,15000,0);
$tests[]=bw33OfferStart($q,$s,15000)===null && bw33Result($q,$s,$a,15000)['result']==='expired';
echo json_encode($tests);
"""
                with tempfile.TemporaryDirectory() as queue_dir:
                    target=json.dumps(str(Path(queue_dir)/"queue.json").replace(chr(92),"/"),ensure_ascii=False)
                    result=execute([php,"-n","-r",ledger+script.replace("getenv('BW_TEST_FILE')",target)],ROOT)
                    rows=json.loads(result)
                    assert len(rows)==32
                    for i,value in enumerate(rows):
                        checks.append(("A33","ledger."+str(i),str(value),"True",None))
                protocol=api[api.index("function bw33Prune("):api.index("// Команды доступны только при новом формате")]
                script=r"""
// Путь от получения показаний до ответа, потери выдачи и повтора.
$s='2222222222222222'; $a=str_repeat('a',24); $b=str_repeat('b',24);
$d=['bootId'=>'0123456789abcdef','stageVisit'=>1,'process'=>0,'runId'=>''];
$q=['pending'=>[],'done'=>[]];
$req=['cmd'=>'START_DIST','id'=>$a,'boot'=>$d['bootId'],'visit'=>1,'run'=>'','ticket'=>bw82Ticket($q,$s,$d,1000)];
$tests=[];
$tests[]=bw82Submit($q,$s,$d,$req,1001)==='pending';
$tests[]=bw82Submit($q,$s,$d,$req,2000)==='pending';
$tests[]=bw82Submit($q,$s,$d,['id'=>$b]+$req,2000)==='busy';
$wire=bw82Poll($q,$s,'',2000);
$tests[]=$wire==="$s|$a|START_DIST|0123456789abcdef|-|1|-|14000";
$tests[]=bw82Poll($q,$s,'',15999)==="$s|$a|START_DIST|0123456789abcdef|-|1|-|1";
$tests[]=bw82Poll($q,$s,'',16000)==="$s|$a|START_DIST|0123456789abcdef|-|1|-|0";
$stop=['id'=>$b,'cmd'=>'STOP','startId'=>$a]+$req;
$tests[]=bw82Submit($q,$s,$d,$stop,21000)==='pending';
$tests[]=bw82Poll($q,$s,'',71000)==="$s|$b|STOP|0123456789abcdef|-|1|$a|0";
$tests[]=bw82Poll($q,$s,"$a:5",72000)==="$s|$b|STOP|0123456789abcdef|-|1|$a|0";
$tests[]=bw82Poll($q,$s,"$b:10",73000)==="$s|-";
$tests[]=bw82Poll($q,$s,"$b:10",74000)==="$s|-" && $q['done'][$b]['at']===73000;
$tests[]=bw82Submit($q,$s,$d,$req,75000)==='closed';
$q=['pending'=>[],'done'=>[]];
$req['ticket']=bw82Ticket($q,$s,$d,1000);
$tests[]=bw82Submit($q,$s,$d,$stop,1001)==='pending' && bw82Submit($q,$s,$d,$req,1002)==='closed';
$q=['pending'=>[],'done'=>[]];
$req['ticket']=bw82Ticket($q,$s,$d,1000);
$tests[]=bw82Submit($q,$s,$d,$req,16000)==='expired';
$tests[]=bw82Submit($q,$s,$d,['visit'=>2]+$req,1001)==='stale';
$tests[]=bw82Submit($q,$s,$d,['cmd'=>'WATER_OPEN']+$req,1001)==='invalid';
$d['runId']=$d['bootId'].'-1';$d['process']=1;
$req['ticket']=bw82Ticket($q,$s,$d,1000);$req['run']=$d['runId'];$req['cmd']='NEXT_STAGE';
for($i=0;$i<31;$i++) bw82Submit($q,$s,$d,['id'=>sprintf('c%023d',$i)]+$req,1001);
$tests[]=count($q['pending'])===31 && bw82Submit($q,$s,$d,$req,1002)==='full';
$tests[]=bw82Submit($q,$s,$d,['cmd'=>'STOP']+$req,1003)==='pending';
$tests[]=strpos(bw82Poll($q,$s,'',1004),"$s|$a|STOP|")===0;
bw82Sweep($q,$s,16000);
$tests[]=count($q['pending'])===1 && empty($q['tickets']);
bw82Sweep($q,'other',17000);
$tests[]=!$q['pending'] && $q['done'][$a]['result']==='session-changed';
echo json_encode($tests);
"""
                probe=Path(folder)/"protocol82.php"
                probe.write_text("<?php\n"+protocol+script,encoding="utf8")
                results=json.loads(execute([php,"-n",str(probe)],ROOT))
                assert len(results)==21
                for i,value in enumerate(results):
                    checks.append(("A33","protocol."+str(i),str(value),"True",None))
                server=api[api.index("function bw33Session("):api.index("function normalizeSafety(")]
                for i,(query,expect) in enumerate([
                    ("commands33=1111111111111111","409"),
                    ("commands=1","409"),
                    ("commands33=2222222222222222","STOP"),
                    ("cmd=START_RECT&session=1111111111111111","409"),
                    ("cmd=START_RECT","409"),
                    ("cmd=STOP&session=2222222222222222","accepted"),
                    ("commands33[]=wrong","409"),
                    *[("cmd="+cmd+"&session=2222222222222222","400") for cmd in
                      ("WATER_OPEN","WATER_CLOSE","UP","DOWN","CALIB_START_DRY","FINISH_CALIBRATION",
                       "IDENTIFY_TSA","SENSOR_CONTINUE:bad:1","UNKNOWN")],
                    *[("cmd="+cmd+"&session=2222222222222222","accepted") for cmd in
                      ("START_RECT","START_DIST","DIALOG_YES","DIALOG_NO","YES","NO","NEXT_STAGE",
                       "SENSOR_CONTINUE:0123456789abcdef:1","SENSOR_FINISH:0123456789abcdef:2")]]):
                    script=r"""
ob_start();
$config=['commands_file'=>'queue','db_file'=>'db'];
$method='POST';
$session2='2222222222222222';
$queue=['pending'=>[['command'=>'START_RECT','session'=>'1111111111111111'],['command'=>'START_DIST'],['command'=>'STOP','session'=>$session2]]];
function readJson($f){global $queue,$session2;return $f=='queue'?$queue:['data'=>['cloudSession'=>$session2]];}
function writeJson($f,$v){global $queue;$queue=$v;}
function checkApiKey($c){$GLOBALS['checked']=true;}
register_shutdown_function(function(){
    global $queue,$session2;
    $result=json_decode(ob_get_clean(),true);
    if(empty($GLOBALS['checked']))exit(2);
    if(http_response_code()===400 && count($queue['pending'])===3){echo '400';return;}
    if(http_response_code()===409 && count($queue['pending'])===3){echo '409';return;}
    if(($result['session']??'')===$session2){echo implode(',',array_column($result['commands'],'command'));return;}
    if(($result['success']??false) && end($queue['pending'])['session']===$session2)echo 'accepted';
});
"""
                    result=execute([php,"-n","-r",script+"parse_str('"+query+"',$_GET);"+server],ROOT)
                    checks.append(("A33","session.php."+str(i),result,expect,None))
                model=("ob_start(); $_GET=['settings'=>1]; $method='POST'; $config=[]; function checkApiKey($c){echo 'auth ';} "
                       "register_shutdown_function(function(){echo ' '.http_response_code();}); "+post)
                result=execute([php,"-n","-r",model],ROOT).strip()
                checks.append(("A33","server.reject",result,'auth {"error":"Изменение настроек доступно при локальном подключении"} 403',None))
            else:
                print("A33: PHP недоступен, POST settings не проверен")
            for name in ("AppNetwork.cpp","BuhloWar.ino"):
                checks.append(("A33",name+".noApply",str("onSettingsReceived(" in (ROOT/name).read_text(encoding="utf8")),"False",None))
        if "A29" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "archive29"], ROOT))
            checks.append(("A29","archive.names",pages["index_landscape_knob.html"],"ok",None))
        if "A25" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "heads25"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A25", page + ".heads", pages[page], "ok", None))
        if "A24" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "pulse24"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A24", page + ".pulse", pages[page], "ok", None))
        if "A22" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "capacities"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A22", page + ".capacities", pages[page], "ok", None))
        if "A19" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "wizardTable"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A19", page + ".table", pages[page], "ok", None))
        if "A30" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "profiles"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A30", page + ".profiles", pages[page], "ok", None))
        if "A18" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "initial"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A18", page + ".initial", pages[page], "ok", None))
        if "A14" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "review"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A14", page + ".review", pages[page], "ok", None))
        if "A12" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "bme"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A12", page + ".bme", pages[page], "ok", None))
        if "A28" in groups:
            import json
            pages = json.loads(execute(["node", str(HERE / "web.cjs"), "stage2"], ROOT))
            for page in ("index.html", "index_landscape_knob.html"):
                checks.append(("A28", page + ".frames", pages[page], "ok", None))
        if "A35" in groups:
            checks.extend(clock_checks(Path(folder)))
            checks.extend(deployment_checks(Path(folder)))
        if groups.intersection({"A04", "A09", "A10", "A11"}):
            checks.extend(web_checks(groups, frames))

    counts = dict.fromkeys(["PASS", "XFAIL", "XPASS", "FAIL"], 0)
    seen = set()
    for group, name, actual, target, known in sorted(checks):
        if (group, name) in seen or known == target:
            raise ValueError(f"Ошибка таблицы проверок: {group} {name}")
        seen.add((group, name))
        result = classify(actual, target, known)
        counts[result] += 1
        if args.verbose or result in ("FAIL", "XPASS"):
            print(f"{result} {group} {name}: {actual} (цель {target}, ранее {known})")
    if groups != {group for group, _ in seen}:
        raise ValueError("Отсутствуют результаты по одному из выбранных пунктов")
    print(f"{len(checks)} проверок:", " ".join(f"{key}={val}" for key, val in counts.items()))
    if counts["XFAIL"]:
        print("XFAIL — известные отклонения сохраняются. Подробности: -v")
    return int(bool(counts["FAIL"] or counts["XPASS"] or (args.strict and counts["XFAIL"])))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
        print("Стенд не завершил проверку:", error, file=sys.stderr)
        sys.exit(2)
