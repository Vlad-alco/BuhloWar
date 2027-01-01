#pragma once
#include "preferences.h"
#include "SettingsJson.h"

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
  std::optional<bool> cloudEnabled;
  bool resetCloudBinding = false;
  std::optional<String> cloudUrl, cloudApiKey;
  bool profile;
  String error;

  // Профиль принимает только предусмотренный прежним форматом набор полей.
  SettingsUpdate(const String& body, bool fromProfile) : profile(fromProfile) {
    SettingsJson json(body, error);
    if (error.length()) return;
    emergencyTime = json.getInt("emergencyTime");
    nasebTime = json.getInt("nasebTime");
    reklapTime = json.getInt("reklapTime");
    boxMaxTemp = json.getInt("boxMaxTemp");
    power = json.getInt("power");
    asVolume = json.getInt("asVolume");
    headsManualMl = json.getInt("headsManualMl");
    razgonTemp = json.getInt("razgonTemp");
    bakStopTemp = json.getInt("bakStopTemp");
    heaterType = json.getBool("heaterType");
    fullPwr = json.getBool("fullPwr");
    valveuse = json.getBool("valveuse");
    mixerEnabled = json.getBool("mixerEnabled");
    mixerOnTime = json.getInt("mixerOnTime");
    mixerOffTime = json.getInt("mixerOffTime");
    tsaLimit = json.getInt("tsaLimit");
    cycleLim = json.getInt("cycleLim");
    histeresis = json.getFloat("histeresis");
    delta = json.getFloat("delta");
    useHeadValve = json.getBool("useHeadValve");
    bodyValveNC = json.getBool("bodyValveNC");
    headsTypeKSS = json.getBool("headsTypeKSS");
    calibration = json.getBool("calibration");
    valve_head_capacity = json.getInt("valve_head_capacity");
    valve_body_capacity = json.getInt("valve_body_capacity");
    valve0_body_capacity = json.getInt("valve0_body_capacity");
    minOpenTime = json.getInt("minOpenTime");
    speedHeadCorr = json.getInt("speedHeadCorr");
    speedBodyCorr = json.getInt("speedBodyCorr");
    midterm = json.getFloat("midterm");
    midterm_abv = json.getFloat("midterm_abv");
    if (profile) return;

    // Параметры, которых нет в файле профиля.
    chekwifi = json.getInt("chekwifi");
    speedGolovyBase = json.getInt("speedGolovyBase");
    speedTeloBase = json.getInt("speedTeloBase");
    distHeadsSpeed = json.getInt("distHeadsSpeed");
    shporaCorr = json.getFloat("shporaCorr");
    shporaStabMs = json.getInt("shporaStabMs");
    minBodySpeed = json.getInt("minBodySpeed");
    headsShareStd = json.getFloat("headsShareStd");
    headsShareKssSpit = json.getFloat("headsShareKssSpit");
    headsShareKssStd = json.getFloat("headsShareKssStd");
    headsShareKssAkatelo = json.getFloat("headsShareKssAkatelo");
    pressureCoeff = json.getFloat("pressureCoeff");
    coolingDurationSec = json.getInt("coolingDurationSec");
    bakstopDelaySec = json.getInt("bakstopDelaySec");
    calibDrySec = json.getInt("calibDrySec");
    calibCapacitySec = json.getInt("calibCapacitySec");
    calibFlushSec = json.getInt("calibFlushSec");
    teloRefDelayMin = json.getInt("teloRefDelayMin");

    // А33.4. Только локальные настройки, профиль уже разобран выше.
    cloudEnabled = json.getBool("cloudEnabled");
    cloudUrl = json.getString("cloudUrl");
    cloudApiKey = json.getString("cloudApiKey");
    // Маска, которую видит браузер, не заменяет настоящий ключ.
    if (cloudApiKey && (!cloudApiKey->length() || cloudApiKey->indexOf('*') != -1))
      cloudApiKey.reset();
    // А33.4. Только явное подтверждение снимает привязку. Пустое поле не является сбросом.
    resetCloudBinding = json.getBool("resetCloudBinding").value_or(false);
    if (resetCloudBinding && !error.length()) {
      if (cloudEnabled || cloudUrl || cloudApiKey) {
        error = "Сброс привязки выполняется отдельно от правки облака";
        return;
      }
      cloudUrl = String("");
      cloudApiKey = String("");
    }
  }

  // Вызывается под защитой текущих настроек. Сравниваем значения, а не наличие ключа.
  String blocked(const SystemConfig& cfg) const {
    // Полный запрос может повторять старые значения без изменения.
    if (cfg.calibrationActive &&
        ((valve_head_capacity && *valve_head_capacity!=cfg.valve_head_capacity) ||
         (valve_body_capacity && *valve_body_capacity!=cfg.valve_body_capacity) ||
         (valve0_body_capacity && *valve0_body_capacity!=cfg.valve0_body_capacity)))
      return "Сначала сохраните или отмените калибровку клапанов";
    // А33.4. Сравниваем с сохранёнными полями, включая запрос с маской ключа.
    if (cloudEnabled || cloudUrl || cloudApiKey) {
      const bool enabled = cloudEnabled.value_or(cfg.cloudEnabled);
      const char* url = cloudUrl ? cloudUrl->c_str() : cfg.cloudUrl;
      const char* key = cloudApiKey ? cloudApiKey->c_str() : cfg.cloudApiKey;
      const bool changed = enabled != cfg.cloudEnabled ||
                           strcmp(url, cfg.cloudUrl) || strcmp(key, cfg.cloudApiKey);
      if (changed && (cfg.processRunning || cfg.calibrationActive))
        return "Изменение облака доступно только в режиме ожидания";
      // Не обрезаем введённый адрес до другого адреса или ключ до неверного значения.
      if ((cloudUrl && cloudUrl->length() >= sizeof(cfg.cloudUrl)) ||
          (cloudApiKey && cloudApiKey->length() >= sizeof(cfg.cloudApiKey)))
        return "Слишком длинные данные облака: адрес до 127 байт, ключ до 63 байт";
      // Не отправляем старый ключ другому серверу. Проверка действует и при ВЫКЛ.
      if (resetCloudBinding && (cfg.cloudEnabled || cfg.processRunning || cfg.calibrationActive))
        return "Сброс привязки доступен в ожидании при выключенном облаке";
      if (!resetCloudBinding && cfg.cloudUrl[0] && cfg.cloudApiKey[0] && strcmp(url, cfg.cloudUrl)) {
        if (!url[0]) return "Для удаления адреса выключите облако и сбросьте привязку";
        if (!cloudApiKey) return "При смене адреса сервера введите ключ заново";
      }
      // При ВЫКЛ разрешён ввод по частям. Одни пробелы не являются реквизитами.
      if (enabled) {
        const bool noUrl = !url[strspn(url, " \t\r\n")];
        const bool noKey = !key[strspn(key, " \t\r\n")];
        if (noUrl && noKey) return "Для включения облака укажите адрес сервера и ключ";
        if (noUrl) return "Для включения облака укажите адрес сервера";
        if (noKey) return "Для включения облака укажите ключ";
      }
    }
    if (!cfg.processRunning) return "";
    // Проверяем все поля до записи запроса, включая будущие этапы.
    if (valve_head_capacity && cfg.blocksCapacityReset(SystemConfig::HeadCap,*valve_head_capacity))
      return "HCAP нужен для отбора или доотбора голов";
    if (valve_body_capacity && cfg.blocksCapacityReset(SystemConfig::BodyCap,*valve_body_capacity))
      return "BCAP нужен для отбора через клапан тела";
    if (valve0_body_capacity && cfg.blocksCapacityReset(SystemConfig::ManualCap,*valve0_body_capacity))
      return "B0CAP нужен для отбора голов";
    if (profile) return "Загрузка профиля доступна после завершения процесса";
    // В1. Тип установленного клапана неизменен до полного завершения DIST или RECT.
    if (bodyValveNC && *bodyValveNC!=cfg.bodyValveNC)
      return "VALVEBODY можно изменить только после завершения процесса";
    const char* field = nullptr;
    if (heaterType && *heaterType != cfg.heaterType) field = "NAGREV";
    else if (headsTypeKSS && *headsTypeKSS != cfg.headsTypeKSS) field = "HEADTYPE";
    else if (useHeadValve && *useHeadValve != cfg.useHeadValve) field = "HEADVALVE";
    else if (valveuse && *valveuse != cfg.valveuse) field = "VALVE USE";
    else if (calibration && *calibration != cfg.calibration) field = "CALIBRATE";
    if (field) return String(field) + " можно изменить только после завершения процесса";
    return "";
  }

  // Применяем ровно переданные поля к текущей конфигурации, без служебного состояния.
  void apply(SystemConfig& cfg, ConfigManager& manager) const {
    if (error.length()) return;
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
    if (valve_head_capacity) cfg.valve_head_capacity = limit(*valve_head_capacity, 0, 1000);
    if (valve_body_capacity) cfg.valve_body_capacity = limit(*valve_body_capacity, 0, 1000);
    if (valve0_body_capacity) cfg.valve0_body_capacity = limit(*valve0_body_capacity, 0, 1000);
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
    applyMidterm(cfg, manager);
  }

  // А33.4. Сначала готовим только копию для записи. Рабочие поля меняем после commit.
  void applyCloud(SystemConfig& cfg) const {
    if (cloudEnabled) cfg.cloudEnabled = *cloudEnabled;
    if (cloudUrl) cloudUrl->toCharArray(cfg.cloudUrl, sizeof(cfg.cloudUrl));
    if (cloudApiKey) cloudApiKey->toCharArray(cfg.cloudApiKey, sizeof(cfg.cloudApiKey));
  }

  void applyMidterm(SystemConfig& cfg, ConfigManager& manager) const {
    if (error.length()) return;
    // Ограничиваем до умножения, чтобы большое конечное число не переполнило int.
    auto tenths = [](float v) { return (int)round(limitFloat(v, 0.f, 100.f) * 10.f); };
    // Профиль хранит пару как есть. Отсутствующая часть не подменяется.
    if (profile) {
      if (midterm) cfg.midterm = SettingRanges::midTemp.bounded(tenths(*midterm));
      if (midterm_abv) cfg.midterm_abv = SettingRanges::midAbv.bounded(tenths(*midterm_abv));
      return;
    }
    // А15. Сравнение с актуальными десятыми. Приоритет у температуры.
    const int temp = midterm ? SettingRanges::midTemp.bounded(tenths(*midterm)) : -1;
    // А15. Нулевая крепость в обычном запросе не задаёт новую температуру.
    const int abv = midterm_abv && *midterm_abv > 0 ? SettingRanges::midAbv.bounded(tenths(*midterm_abv)) : -1;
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
