#pragma once
#include "preferences.h"
#include <optional>

// А16. Разбираем запрос до захвата блокировки. Пустое поле optional означает,
// что ключа не было. Переданные 0 и false остаются полноценными изменениями.
struct SettingsUpdate {
  std::optional<int> emergencyTime, nasebTime, reklapTime, boxMaxTemp;
  std::optional<int> power, asVolume, headsManualMl, chekwifi;
  std::optional<int> razgonTemp, bakStopTemp, heaterType, mixerOnTime;
  std::optional<int> mixerOffTime, tsaLimit, cycleLim, valve_head_capacity;
  std::optional<int> valve_body_capacity, valve0_body_capacity, minOpenTime, speedHeadCorr;
  std::optional<int> speedBodyCorr, speedGolovyBase, speedTeloBase, distHeadsSpeed;
  std::optional<int> shporaStabMs, minBodySpeed, coolingDurationSec, bakstopDelaySec;
  std::optional<int> calibDrySec, calibCapacitySec, calibFlushSec, teloRefDelayMin;
  std::optional<float> histeresis, delta, shporaCorr, headsShareStd;
  std::optional<float> headsShareKssSpit, headsShareKssStd, headsShareKssAkatelo, pressureCoeff;
  std::optional<bool> fullPwr, valveuse, mixerEnabled, useHeadValve;
  std::optional<bool> bodyValveNC, headsTypeKSS, calibration;
  std::optional<float> midterm, midterm_abv;
  std::optional<String> cloudUrl, cloudApiKey;
  bool profile;

  // Профиль принимает только предусмотренный прежним форматом набор полей.
  SettingsUpdate(const String& body, bool fromProfile) : profile(fromProfile) {
    auto getInt = [&](const char* key) -> std::optional<int> {
        String searchKey = "\"" + String(key) + "\":";
        int pos = body.indexOf(searchKey);
        if (pos != -1) {
            int start = pos + searchKey.length();
            int end = body.indexOf(',', start);
            if (end == -1) end = body.indexOf('}', start);
            String valStr = body.substring(start, end);
            valStr.trim();
            if (valStr.equalsIgnoreCase("true")) return 1;
            if (valStr.equalsIgnoreCase("false")) return 0;
            return valStr.toInt();
        }
        return std::nullopt;
    };

    auto getFloat = [&](const char* key) -> std::optional<float> {
        String searchKey = "\"" + String(key) + "\":";
        int pos = body.indexOf(searchKey);
        if (pos != -1) {
            int start = pos + searchKey.length();
            int end = body.indexOf(',', start);
            if (end == -1) end = body.indexOf('}', start);
            String valStr = body.substring(start, end);
            return valStr.toFloat();
        }
        return std::nullopt;
    };

    auto getBool = [&](const char* key) -> std::optional<bool> {
        String searchKey = "\"" + String(key) + "\":";
        int pos = body.indexOf(searchKey);
        if (pos != -1) {
            int start = pos + searchKey.length();
            int end = body.indexOf(',', start);
            if (end == -1) end = body.indexOf('}', start);
            String valStr = body.substring(start, end);
            valStr.trim();
            if (valStr == "1" || valStr.equalsIgnoreCase("true")) return true;
            return false;
        }
        return std::nullopt;
    };
    emergencyTime = getInt("emergencyTime");
    nasebTime = getInt("nasebTime");
    reklapTime = getInt("reklapTime");
    boxMaxTemp = getInt("boxMaxTemp");
    power = getInt("power");
    asVolume = getInt("asVolume");
    headsManualMl = getInt("headsManualMl");
    razgonTemp = getInt("razgonTemp");
    bakStopTemp = getInt("bakStopTemp");
    heaterType = getInt("heaterType");
    fullPwr = getBool("fullPwr");
    valveuse = getBool("valveuse");
    mixerEnabled = getBool("mixerEnabled");
    mixerOnTime = getInt("mixerOnTime");
    mixerOffTime = getInt("mixerOffTime");
    tsaLimit = getInt("tsaLimit");
    cycleLim = getInt("cycleLim");
    histeresis = getFloat("histeresis");
    delta = getFloat("delta");
    useHeadValve = getBool("useHeadValve");
    bodyValveNC = getBool("bodyValveNC");
    headsTypeKSS = getBool("headsTypeKSS");
    calibration = getBool("calibration");
    valve_head_capacity = getInt("valve_head_capacity");
    valve_body_capacity = getInt("valve_body_capacity");
    valve0_body_capacity = getInt("valve0_body_capacity");
    minOpenTime = getInt("minOpenTime");
    speedHeadCorr = getInt("speedHeadCorr");
    speedBodyCorr = getInt("speedBodyCorr");
    midterm = getFloat("midterm");
    midterm_abv = getFloat("midterm_abv");
    if (profile) return;

    // Параметры, которых нет в файле профиля.
    chekwifi = getInt("chekwifi");
    speedGolovyBase = getInt("speedGolovyBase");
    speedTeloBase = getInt("speedTeloBase");
    distHeadsSpeed = getInt("distHeadsSpeed");
    shporaCorr = getFloat("shporaCorr");
    shporaStabMs = getInt("shporaStabMs");
    minBodySpeed = getInt("minBodySpeed");
    headsShareStd = getFloat("headsShareStd");
    headsShareKssSpit = getFloat("headsShareKssSpit");
    headsShareKssStd = getFloat("headsShareKssStd");
    headsShareKssAkatelo = getFloat("headsShareKssAkatelo");
    pressureCoeff = getFloat("pressureCoeff");
    coolingDurationSec = getInt("coolingDurationSec");
    bakstopDelaySec = getInt("bakstopDelaySec");
    calibDrySec = getInt("calibDrySec");
    calibCapacitySec = getInt("calibCapacitySec");
    calibFlushSec = getInt("calibFlushSec");
    teloRefDelayMin = getInt("teloRefDelayMin");

    auto getString = [&](const char* key) -> std::optional<String> {
      String prefix = "\"" + String(key) + "\":\"";
      int pos = body.indexOf(prefix);
      if (pos == -1) return std::nullopt;
      int start = pos + prefix.length();
      int end = body.indexOf('"', start);
      if (end < 0) return std::nullopt;
      String value = body.substring(start, end);
      value.trim();
      return value;
    };
    cloudUrl = getString("cloudUrl");
    cloudApiKey = getString("cloudApiKey");
    // Маска, которую видит браузер, не заменяет настоящий ключ.
    if (cloudApiKey && (!cloudApiKey->length() || cloudApiKey->indexOf('*') != -1))
      cloudApiKey.reset();
  }

  // Применяем ровно переданные поля к текущей конфигурации, без служебного состояния.
  void apply(SystemConfig& cfg, ConfigManager& manager) const {
    if (emergencyTime) cfg.emergencyTime = SettingRanges::vreac.bounded(*emergencyTime);
    if (nasebTime) cfg.nasebTime = SettingRanges::stabilization.bounded(*nasebTime);
    if (reklapTime) cfg.reklapTime = SettingRanges::stabilization.bounded(*reklapTime);
    if (boxMaxTemp) cfg.boxMaxTemp = SettingRanges::boxLimit.bounded(*boxMaxTemp);
    if (power) cfg.power = SettingRanges::power.bounded(*power);
    if (asVolume) cfg.asVolume = SettingRanges::asVolume.bounded(*asVolume);
    if (headsManualMl) cfg.headsManualMl = limit(*headsManualMl, 0, 3000);
    if (chekwifi) cfg.chekwifi = SettingRanges::wifiCheck.bounded(*chekwifi);
    if (razgonTemp) cfg.razgonTemp = SettingRanges::razgon.bounded(*razgonTemp);
    if (bakStopTemp) cfg.bakStopTemp = SettingRanges::bakStop.bounded(*bakStopTemp);
    if (heaterType) cfg.heaterType = *heaterType;
    if (fullPwr) cfg.fullPwr = *fullPwr;
    if (valveuse) cfg.valveuse = *valveuse;
    if (mixerEnabled) cfg.mixerEnabled = *mixerEnabled;
    if (mixerOnTime) cfg.mixerOnTime = SettingRanges::mixerOn.bounded(*mixerOnTime);
    if (mixerOffTime) cfg.mixerOffTime = SettingRanges::mixerOff.bounded(*mixerOffTime);
    if (tsaLimit) cfg.tsaLimit = SettingRanges::tsaLimit.bounded(*tsaLimit);
    if (cycleLim) cfg.cycleLim = SettingRanges::cycle.bounded(*cycleLim);
    // А17. Проверяем одиночную правку по действующему соседнему порогу.
    // Два переданных поля рассматриваем вместе, без зависимости от порядка в JSON.
    if (histeresis && delta) {
      cfg.histeresis = *histeresis;
      cfg.delta = *delta;
      SettingRanges::boundRectPair(cfg.histeresis, cfg.delta);
    } else if (histeresis) {
      cfg.histeresis = SettingRanges::boundHister(*histeresis, cfg.delta);
    } else if (delta) {
      cfg.delta = SettingRanges::boundDelta(*delta, cfg.histeresis);
    }
    if (useHeadValve) cfg.useHeadValve = *useHeadValve;
    if (bodyValveNC) cfg.bodyValveNC = *bodyValveNC;
    if (headsTypeKSS) cfg.headsTypeKSS = *headsTypeKSS;
    if (calibration) cfg.calibration = *calibration;
    if (valve_head_capacity) cfg.valve_head_capacity = *valve_head_capacity;
    if (valve_body_capacity) cfg.valve_body_capacity = *valve_body_capacity;
    if (valve0_body_capacity) cfg.valve0_body_capacity = *valve0_body_capacity;
    if (minOpenTime) cfg.minOpenTime = SettingRanges::minOpen.bounded(*minOpenTime);
    if (speedHeadCorr) cfg.speedHeadCorr = SettingRanges::speedCorr.bounded(*speedHeadCorr);
    if (speedBodyCorr) cfg.speedBodyCorr = SettingRanges::speedCorr.bounded(*speedBodyCorr);
    if (speedGolovyBase) cfg.speedGolovyBase = limit(*speedGolovyBase, 10, 200);
    if (speedTeloBase) cfg.speedTeloBase = limit(*speedTeloBase, 100, 2000);
    if (distHeadsSpeed) cfg.distHeadsSpeed = limit(*distHeadsSpeed, 10, 200);
    if (shporaCorr) cfg.shporaCorr = SettingRanges::boundShpora(*shporaCorr);
    if (shporaStabMs) cfg.shporaStabMs = SettingRanges::shporaPause.bounded(*shporaStabMs);
    if (minBodySpeed) cfg.minBodySpeed = limit(*minBodySpeed, 100, 800);
    if (headsShareStd) cfg.headsShareStd = limitFloat(*headsShareStd, 0.05f, 0.2f);
    if (headsShareKssSpit) cfg.headsShareKssSpit = limitFloat(*headsShareKssSpit, 0.01f, 0.1f);
    if (headsShareKssStd) cfg.headsShareKssStd = limitFloat(*headsShareKssStd, 0.01f, 0.1f);
    if (headsShareKssAkatelo) cfg.headsShareKssAkatelo = limitFloat(*headsShareKssAkatelo, 0.05f, 0.3f);
    if (pressureCoeff) cfg.pressureCoeff = limitFloat(*pressureCoeff, 0.02f, 0.04f);
    if (coolingDurationSec) cfg.coolingDurationSec = limit(*coolingDurationSec, 60, 600);
    if (bakstopDelaySec) cfg.bakstopDelaySec = limit(*bakstopDelaySec, 0, 30);
    if (calibDrySec) cfg.calibDrySec = limit(*calibDrySec, 5, 30);
    if (calibCapacitySec) cfg.calibCapacitySec = limit(*calibCapacitySec, 30, 120);
    if (calibFlushSec) cfg.calibFlushSec = limit(*calibFlushSec, 5, 60);
    if (teloRefDelayMin) cfg.teloRefDelayMin = limit(*teloRefDelayMin, 0, 60);
    if (cloudUrl) cloudUrl->toCharArray(cfg.cloudUrl, sizeof(cfg.cloudUrl));
    if (cloudApiKey) cloudApiKey->toCharArray(cfg.cloudApiKey, sizeof(cfg.cloudApiKey));
    applyMidterm(cfg, manager);
  }

  void applyMidterm(SystemConfig& cfg, ConfigManager& manager) const {
    // Профиль хранит пару как есть. Отсутствующая часть не подменяется.
    if (profile) {
      if (midterm) cfg.midterm = SettingRanges::midTemp.bounded((int)round(*midterm * 10.0f));
      if (midterm_abv) cfg.midterm_abv = SettingRanges::midAbv.bounded((int)round(*midterm_abv * 10.0f));
      return;
    }
    // А15. Сравнение с актуальными десятыми. Приоритет у температуры.
    const int temp = midterm ? SettingRanges::midTemp.bounded((int)round(*midterm * 10.0f)) : -1;
    // А15. Нулевая крепость в обычном запросе не задаёт новую температуру.
    const int abv = midterm_abv && *midterm_abv > 0 ? SettingRanges::midAbv.bounded((int)round(*midterm_abv * 10.0f)) : -1;
    if (temp >= 0 && temp != cfg.midterm) {
      manager.setMidtermTemperature(cfg, temp);
    } else if (abv > 0 && abv != cfg.midterm_abv) {
      cfg.midterm_abv = abv;
      cfg.midterm = SettingRanges::midTemp.bounded((int)round(manager.getTempForOutputABV(cfg.midterm_abv * 0.1f, 760.0f) * 10.0f));
    }
  }

private:
  // Сохраняем существующие пределы. Общая таблица ограничений относится к А17.
  // Доли и поправка давления приходят в единицах движка, без округления к шагу кнопки.
  static float limitFloat(float value, float lo, float hi) {
    return value < lo ? lo : (value > hi ? hi : value);
  }
  static int limit(int value, int lo, int hi) {
    return value < lo ? lo : (value > hi ? hi : value);
  }
};
