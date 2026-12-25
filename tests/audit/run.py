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
    shutil.copy(HERE / "engine.cpp", tmp)
    (tmp / "freertos").mkdir()
    for module in ("LiquidCrystal_I2C", "EEPROM", "FS", "SD", "SDLogger", "Wire", "OneWire",
                   "Adafruit_BME280", "DallasTemperature", "freertos/FreeRTOS",
                   "freertos/queue", "freertos/semphr"):
        (tmp / (module + ".h")).write_text('#include "Arduino.h"\n', encoding="utf-8")

    ino = (ROOT / "BuhloWar.ino").read_text(encoding="utf-8")
    network = (ROOT / "AppNetwork.cpp").read_text(encoding="utf-8")
    buttons = extract(ino, r"^void checkButtons\(\)\s*\{.*?^\}")
    endpoint = extract(network, r"^void AppNetwork::handleApiCommand\(\)\s*\{.*?^\}")
    endpoint = endpoint.replace("AppNetwork::handleApiCommand", "CommandEndpoint::handleApiCommand")
    local = extract(network, r'^ +int safetyCode = .*?^ +json \+= .*?\\"safety_code\\"[^\n]+')
    cloud = extract(network, r'^ +json \+= [^\n]*\\"safety\\"[^\n]+')
    # Проверяем значения в реально сформированных полях, а не только порядок enum.
    wrapper = """
void emitCodes(SafetyState value) {
    SystemStatus status;
    status.safety = value;
    auto& sensors = ::sensors.currentData;
    auto* configManager = &::configManager;
    String json;
""" + local + "\n" + cloud + """
    std::cout << json;
}
"""
    # А13. Исполняем фрагменты сохранения и перечитывания с заданным входным cfg.
    # До setConfig находятся разбор HTTP/JSON и чтение SD, их здесь не моделируем.
    for name in ("handleApiSettings", "handleLoadProfile"):
        handler = extract(network, rf"^void AppNetwork::{name}\(\)\s*\{{.*?^\}}")
        sequence = extract(handler, r"^ +configManager->setConfig\(cfg\);.*?^ +configManager->loadConfig\(\);")
        wrapper += (f"\nvoid {name}Probe(SystemConfig cfg) {{\n"
                    "    auto* configManager = &::configManager;\n" + sequence + "\n}\n")
    (tmp / "extracted.inc").write_text(buttons + "\n" + endpoint + wrapper, encoding="utf-8")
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
stale = "1/3/2/4/920/430|1200/3000/2000/4000/92/43"
old_threshold = "1/3/2/4/920/430|1/3/2/4/92/43"
CASES = [
    ("A01", "stop", BOTH, "1/0/1", None),
    ("A01", "twice", BOTH, "1/0/1", "1/1/0"),
    ("A01", "late", BOTH, "1", "0"),
    ("A01", "idle", ONCE, "1/0", "0/1"),
    ("A02", "wizard", RECT, "1/0/1", "0/1/0"),
    ("A02", "activeValve", RECT, "0/0/0", "1/1/1"),
    ("A03", "report", BOTH, "0", "1"),
    ("A03", "timeoutReport", BOTH, "0", "1"),
    ("A03", "lastRow", BOTH, "0", "1"),
    ("A04", "queue", ONCE, "1/200", None),
    # Проверяем отказ очереди. Конкретный HTTP-код уточнить при реализации.
    ("A04", "full", ONCE, "0/4xx-5xx", "0/200"),
    ("A05", "two", ONCE, "2", None),
    ("A05", "hold", ONCE, "1", "6"),
    ("A06", "missingStart", BOTH, "0/0", None),
    ("A06", "loss", BOTH, "1", "0"),
    ("A06", "pair", BOTH, "1/1", "0/0"),
    ("A06", "recover", BOTH, "1/1", "0/0"),
    ("A07", "scan", BOTH, "0", "1"),
    ("A08", "noRise", ONCE, "0/9/9", None),
    ("A08", "badScan", ONCE, "0/9/9", "1/1/1"),
    ("A08", "webSave", ONCE, "1/9/9", "1/1/1"),
    ("A09", "box", BOTH, "1/1", None),
    ("A09", "overlap", BOTH, "1/1", "0/0"),
    ("A09", "brief", BOTH, "1/1", "0/0"),
    ("A09", "signal", BOTH, "1/0/1/1", None),
    ("A09", "next", RECT, "1/130/1", None),
    ("A09", "lossTimer", RECT, "1/130/1", None),
    ("A09", "exit", RECT, "1/130/1", "1/180/0"),
    ("A09", "lostExit", RECT, "1/130/1", "0/130/0"),
    ("A10", "limit", BOTH, "0", None),
    ("A10", "codes", ONCE, "00/11/22/33", "00/12/21/33"),
    ("A12", "bme76", ONCE, "1/1", None),
    ("A12", "bme77", ONCE, "1/1", "0/0"),
    ("A12", "bmeAbsent", ONCE, "0/0", None),
    ("A12", "bmeZero", ONCE, "0/1", "1/1"),
    ("A12", "bmeEarly", ONCE, "0", "1"),
    ("A12", "bmeLate", ONCE, "1/1", "0/0"),
    ("A12", "bmeTemp", BOTH, "1/1/1/0", "0/0/0/0"),
    ("A12", "bmePress", BOTH, "1/1/1/0", "0/0/0/0"),
    ("A12", "bmeHum", BOTH, "1/1/1/0", "0/0/0/0"),
    ("A12", "bmeLog", BOTH, "1/1/0", "0/2/1"),
    ("A12", "returnValid", RECT, "1/0", None),
    ("A12", "returnAbsent", RECT, "1/0", "0/1"),
    ("A13", "mem.layout", ONCE, "1", "0"),
    ("A13", "mem.ambiguous", ONCE, "0", "1"),
    ("A13", "mem.blank", ONCE, "0/15|0/15", None),
    ("A13", "mem.dist", ONCE, "0/15|0/15", None),
    ("A13", "mem.equal", ONCE, "15/15|15/15", None),
    ("A13", "mem.neighbors", ONCE, "234/7|234/7", None),
    ("A13", "mem.zero", ONCE, "0/15|0/15", "15/15|15/15"),
    ("A13", "mem.full", ONCE, "125/15|125/15", "15/15|15/15"),
    ("A13", "mem.rect", ONCE, "125/15|125/15", "125/125|125/125"),
    ("A13", "mem.pw", ONCE, "125/15|125/15", "125/125|125/125"),
    ("A13", "mem.web", ONCE, "125/15|125/15", "125/125|125/125"),
    ("A13", "mem.profile", ONCE, "125/15|125/15", "125/125|125/125"),
    ("A13", "mem.flush", ONCE, "15", "125"),
    ("A13", "mem.control", RECT, "100/11900", None),
    ("A13", "mem.standard", RECT, "100/11900", "100/1700"),
    ("A13", "mem.kss", RECT, "100/11900", "100/1700"),
    # А14. Четыре времени клапанов, температура и крепость в десятых долях.
    ("A14", "mig.blank", ONCE, "1/10/2/10/350/0|1/10/2/10/350/0", "1/10/2/10/350/0|1/10/2/10/35/0"),
    ("A14", "mig.old", ONCE, corrected, stale),
    ("A14", "mig.v1", ONCE, corrected, old_threshold),
    ("A14", "mig.current", ONCE, corrected, None),
    ("A14", "mig.small", ONCE, "1/3/2/4/92/43|1/3/2/4/92/43", None),
    ("A14", "mig.full", ONCE, corrected, None),
    ("A14", "mig.dist", ONCE, corrected, "1/3/2/4/920/430|1200/3000/2000/4000/920/430"),
    ("A14", "mig.rect", ONCE, corrected, old_threshold),
    ("A14", "mig.both", ONCE, corrected, None),
    ("A14", "mig.commits", ONCE, "1/1/1", "1/0/0"),
    ("A14", "mig.untouched", ONCE, "1", None),
    ("A14", "mig.repeat", ONCE, "1", None),
    ("A14", "mig.threshold1", ("DIST",), "0", None),
    ("A14", "mig.threshold2", ("DIST",), "0", "1"),
    ("A14", "mig.head1", ONCE, "1000/3000/0", None),
    ("A14", "mig.head2", ONCE, "1000/3000/0", "1200000/3000000/0"),
]


# А11: цель этапа, известная ошибка индикатора, режимы.
# В случае alarm основной индикатор должен показывать VREAC.
# На горизонтальной шкале проверяем отдельно остаток самого этапа.
TIMERS = {
    "cool": ("04:00", "01:00", BOTH),
    "coolEnd": ("00:10", "04:50", BOTH),
    "first": ("08:00", None, RECT),
    "short": ("01:00", "08:00", RECT),
    "long": ("06:00", "00:00", RECT),
    "same": ("08:00", None, RECT),
    "alarm": ("08:00", None, RECT),
}


def timer_checks(tmp, exe, frames):
    for case, (remaining, _, modes) in TIMERS.items():
        for mode in modes:
            key = mode + "." + case
            row = execute([str(exe), "timer." + case, mode], tmp)
            stage, elapsed, cool, alarm, tsa, first, repeat, lcd1, lcd2 = row.split("|")
            # Передаём значения из публикуемого снимка. Транспорт не участвует.
            frames[key] = dict(stage=stage, process=2 if mode == "RECT" else 1,
                               stageTimeSec=int(elapsed), finishingRemainSec=int(cool),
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


def native_checks(tmp, groups, frames):
    exe = build(tmp)
    if "A11" in groups:
        yield from timer_checks(tmp, exe, frames)
    for group, test, modes, target, known in CASES:
        if group not in groups:
            continue
        for mode in modes:
            actual = execute([str(exe), test, mode], tmp)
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
                    target, known = "02:10", "08:00"
                yield "A11", file + "." + key, pages[file][key], target, known
                if file == "index_landscape_knob.html":
                    # Время шкалы должно соответствовать этапу, независимо от тревоги.
                    target, known, _ = TIMERS[case]
                    yield "A11", "timeline." + key, pages[file][key + ".scale"], target, known
            old_code = None
            if channel == "cloud":
                old_code = "0/2/1/3" if file == "index.html" else "0/0/0/0"
            for group, case, target, known in [
                ("A04", "stop100", "START_RECT/STOP", "START_RECT"),
                ("A04", "stop1000", "START_RECT/STOP", None),
                ("A10", "box", "ВНИМАНИЕ/06:57/0", None),
                ("A10", "hot", "АВАРИЯ/02:10/1", None),
                ("A10", "lost", "АВАРИЯ/02:03/0", "НОРМА/06:57/0"),
                ("A10", "limit", "НОРМА/06:57/0", "АВАРИЯ/00:00/1"),
                ("A10", "codes", "0/1/2/3", old_code),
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("items", nargs="*", help="Например A01 А04 A09. Без номеров — весь набор.")
    parser.add_argument("--strict", action="store_true", help="Код 1 также при известных ошибках")
    parser.add_argument("-v", "--verbose", action="store_true", help="Все наблюдения и цели")
    args = parser.parse_args()
    available = {row[0] for row in CASES} | {"A11"}
    groups = {item.upper().replace("А", "A") for item in args.items} or available
    if groups - available:
        parser.error("Неизвестный пункт: " + ", ".join(sorted(groups - available)))
    with tempfile.TemporaryDirectory(prefix="buhlowar-") as folder:
        frames = {}
        checks = list(native_checks(Path(folder), groups, frames))
        if groups.intersection({"A04", "A10", "A11"}):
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
