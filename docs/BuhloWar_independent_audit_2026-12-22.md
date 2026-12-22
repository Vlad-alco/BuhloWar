# Независимый аудит BuhloWar • 22 декабря 2026

**Срез** [main · ff7c249](https://github.com/Vlad-alco/BuhloWar/tree/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd) · ESP32-S3 · 36 рабочих файлов · 20 615 строк. Автор проверки — OpenAI Codex. Отчёт не изменяет прошивку и ранее принятые решения.

> **Главный вывод.** При двух командах STOP до очередного обновления движка состояние способно перейти в ENDED с сохранённой командой нагрева. На этапе VALVE_CAL даже одиночный STOP возвращает OK и оставляет этап прежним. В обоих случаях сбой воспроизведён на компьютере с исходным движком. До исправления и проверки на стенде с отключёнными силовыми нагрузками не рекомендую запускать эту ревизию с нагревом. Удержание ОК из краткой справки тоже нельзя считать способом остановки.

| Что читать сначала | Решение |
|---|---|
| A01–A05 · остановка | Обработать остановку до диспетчеризации меню. При первом входе выполнить действия с выходами до обращения к SD. Повторный STOP не должен менять срок охлаждения. |
| A06–A12 · датчики и тревоги | Проверять качество и возраст измерений. Разделить поиск датчика и сохранение привязки. Привести индикацию и облачные события к одному набору кодов. |
| A13–A18 · настройки | Развести ячейки памяти, проверить две последовательные загрузки, устранить потерю изменений между ядрами. |
| A19–A27 · процесс и интерфейс | Проверить переходы мастера, совместимость клапанов, объём и длительность следующего прогона. |
| A28–A35 · отчёты, связь и запуск | Убрать задержки SD из критического пути, не выдавать неполный отчёт за завершённый, проверить плату и время. |
| Разделы 6–9 | Сверка PDF, текстового разбора и FreeBuff, протокол опытов, карта исходников, порядок приёмки. |

## 1. Как проводилась проверка

Рабочий набор — 31 файл C++/Arduino (12 919 физических строк), PHP (414), три HTML (7 214) и SVG (68). Учитывается последняя строка и без завершающего перевода строки. Получены файлы из GitHub по одному SHA. Идентификаторы Git-объектов рабочих копий совпали с деревом репозитория. Ссылки на код закреплены за этой ревизией.

Проверка сочетает автоматический проход по строкам и ручной разбор функций, условий, переходов и пар «запись — чтение». Для каждого существенного вывода ниже указаны строки, механизм, последствие и способ проверки исправления. Вёрстка, комментарии и графика проверены структурно. Сплошной ручной экспертизы каждой строки оформления не проводилось. Дополнительно сверены руководство, план, настройки платы и предыдущие отчёты. Исторические версии, экспериментальная ветка, макеты из docs и точность физических моделей вне объёма проверки.

**Уровни доказательности.** Метка T означает выполненный опыт C++ на ПК, J — выполненный тест JavaScript. «Код» означает прослеженный путь в данной ревизии. «Стенд» означает зависимость от платы, планировщика или среды. P0 — блокирует мою рекомендацию к пуску с нагрузкой, P1 — существенный дефект управления, измерений или данных, P2 — диагностика, удобство и сопровождаемость. Это порядок работ, частота отказов на реальной установке неизвестна.

**Ограничения.** Arduino CLI и ядро ESP32 в среде проверки отсутствовали. Реальной сборки для ESP32-S3, измерений GPIO, времени SD, температуры, пропускной способности и испытаний с силовой частью не было. Проверка PHP статическая. Действующие облачные службы не вызывались. Значения ключей и закрытые настройки в отчёт не включены. Вопросы доступа из прежних аудитов учитываются только как ранее поставленные задачи по защите. Здесь проверялись функциональность и согласованность данных.

## 2. Завершение процесса, датчики и тревоги

### A01 · P0 · Два STOP до одного update пропускают отключение

**T0–T2, T14, T26, T37.** [BuhloWar.ino 349–367](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L349-L367) [BuhloWar.ino 404](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L404) [ProcessEngine.cpp 704–710](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L704-L710) [ProcessEngine.cpp 2134–2142](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2134-L2142) [ProcessEngine.cpp 1975–2030](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1975-L2030) [OutputManager.cpp 111–116](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.cpp#L111-L116)

1. Основной цикл вычитывает команды до опустошения очереди. Между двумя обработчиками команд вызова update нет.
2. Первый STOP меняет этап на FINISHING_WORK. Действия с выходами отложены до handleFinishingWork.
3. Второй STOP снова вызывает changeStage. В previousStage теперь записан сам FINISHING_WORK. При проверке первого входа условие ложно.
4. Пропущен весь блок с отключением нагрева, остановкой импульсов, закрытием клапанов и открытием воды. После таймера выполняется другая ветка, она эти действия полностью не повторяет. В T37 после ENDED остались активны команда нагрева и флаг циклического управления.

Возможна очередь от нескольких источников. Второй запрос может поступить и во время подготовки отчёта. Частота такого совпадения неизвестна. Если первое обновление уже прошло, повторный STOP перезапускает время охлаждения. В простое STOP тоже создаёт финиш.

**Исправление и приёмка.** Выделить единый вход в завершение, который синхронно приводит управляемые выходы в заданное состояние, останавливает обслуживающие их таймеры и отмечает один момент начала охлаждения. Повтор команды сохраняет этот момент. В IDLE возвращать явный результат без запуска процесса. Проверять состояния выходов и флаги циклов сразу, при следующем update и после завершения. Сохранить отдельное правило для ручного индукционного нагрева.

### A02 · P0 · На этапе калибровки STOP поглощается меню

**T3, T38, T42.** [ProcessEngine.cpp 604–608](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L604-L608) [ProcessEngine.cpp 704–710](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L704-L710) [ProcessEngine.cpp 1205–1212](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1205-L1212) [ProcessEngine.cpp 1945–1953](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1945-L1953) [ValveCalMenu.h 569–585](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L569-L585)

Ветка VALVE_CAL обрабатывает две команды диалога и завершает обработчик с OK для любой оставшейся команды. Общая ветка STOP расположена ниже. Этап достижим после первой стабилизации. BACK из главного экрана мастера ведёт к настройке мощности. На тесте с уже открытой водой одиночный STOP оставил и нагрев, и воду включёнными.

**Проверка.** Дать STOP безусловный приоритет перед меню. Прервать также тесты мастера. Для каждого шага мастера проверить, что ни таймер, ни запоздалый ввод не возобновляют цикл после STOP.

### A03 · P0 · Запись журнала и отчёт предшествуют отключению

**T1, T4, T13.** [ProcessEngine.cpp 266–291](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L266-L291) [ProcessEngine.cpp 704–709](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L704-L709) [ProcessEngine.cpp 1934–1942](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1934-L1942) [ProcessEngine.cpp 2144–2174](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2144-L2174) [ProcessEngine.cpp 1978–1989](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1978-L1989) [ReportGenerator.cpp 235–245](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ReportGenerator.cpp#L235-L245) [SDLogger.h 29–41](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SDLogger.h#L29-L41)

План работ в пункте 4.1 №9 считает, что к генерации отчёта нагрев уже снят. В ручной ветке и по истечении VREAC генератор вызывается на пути changeStage раньше setHeaterOff. Даже при закрытом CSV впереди остаются журнал и снимок. В finishTelo перед переходом закрываются клапаны, но нагрев там не отключается. У BAKSTOP свой предварительный вызов снятия мощности ([ProcessEngine.cpp 1163–1176](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1163-L1176)), переносить это наблюдение на все пути нельзя.

В readLine предусмотрено 20 попыток. Каждая может ждать до 500 мс захвата и ещё 50 мс при отказе. Расчётный бюджет одних неудачных повторов около 11 с, без учёта планирования. Это не замер и не верхняя граница длительности всего отчёта. Отсчёт охлаждения начинается до этой работы.

**Проверка.** Перед любой записью на SD явно выполнить обязательную последовательность выхода. Даже setHeaterOff пишет в журнал после переключения выводов. Важно, чтобы этот журнал не задерживал остальные действия. Снять отметки времени команд на выходы при отсутствующей, доступной и занятой карте. Фоновая генерация отчёта — отдельное решение.

### A04 · P0 · Клиент может не отправить STOP, а ответ OK не подтверждает исполнение

**J2, код.** [index.html 2016–2047](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index.html#L2016-L2047) [index_landscape_knob.html 3519–3526](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L3519-L3526) [AppNetwork.cpp 908–911](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L908-L911) [AppNetwork.cpp 926–929](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L926-L929) [AppNetwork.cpp 969–975](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L969-L975) [BuhloWar.ino 363–368](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L363-L368) [ProcessEngine.cpp 735–761](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L735-L761)

Обе страницы отбрасывают любую следующую команду в пределах 800 мс. В опыте START_RECT и немедленный STOP дали один вызов отправки START_RECT. Даже дошедший до платы запрос может получить HTTP 200 при неудачной постановке в очередь. Результат handleCommand теряется. Например, отказ запуска из-за датчика отображается локальным меню, но поле sensorErrorMsg отсутствует в ответе status.

**Проверка.** Вывести STOP из общего ограничения на нажатия. Различать «запрос принят», «исполнено», «отказано» и «состояние неизвестно». Проверить полный буфер и отказ датчика. Повторный STOP должен оставаться безопасным независимо от клиента, см. A01.

### A05 · P0 · Удержание ОК из справки не реализовано как остановка

**Код.** [help.html 321–322](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/help.html#L321-L322) [BuhloWar.ino 552–560](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L552-L560) [BuhloWar.ino 618–653](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L618-L653) [menu_dist.h 188–230](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_dist.h#L188-L230) [menu_rect.h 145–179](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_rect.h#L145-L179) [docs/USER_GUIDE.html 633](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/docs/USER_GUIDE.html#L633) [docs/USER_GUIDE.html 710](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/docs/USER_GUIDE.html#L710)

Аппаратные кнопки опрашиваются по уровню с задержкой между срабатываниями. Распознавания длительного удержания для STOP нет. SET выполняет действие текущего экрана, в диалоге может подтвердить выбор. Руководство оператора описывает отдельный пункт STOP, краткая справка обещает иной способ.

**Проверка.** Удалить неподтверждённое обещание из краткой справки. Пройти каждый диалог на обесточенном стенде и записать доступный путь остановки. Проверить, что удержание кнопки не подтверждает следующий экран автоматически.

### A06 · P0 · Показание может потерять достоверность, а решение продолжает приниматься

**T17, T18, T30, T40.** [SensorManager.cpp 157–177](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L157-L177) [SensorAdapter.cpp 182–244](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorAdapter.cpp#L182-L244) [ProcessEngine.cpp 232–293](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L232-L293) [ProcessEngine.cpp 351–389](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L351-L389) [ProcessEngine.cpp 966–982](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L966-L982) [ProcessEngine.cpp 1132–1157](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1132-L1157) [ProcessEngine.cpp 1221–1246](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1221-L1246) [ProcessEngine.cpp 1711–1729](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1711-L1729)

Первый сбой чтения снимает признак подключения. Старое число ещё доступно до сброса фильтра, затем возвращается −127. У WAITING есть проверка isTsarValid. Разгон, сравнение с порогами куба, захват опоры царги и проверка её снижения при возврате используют число без такой же проверки. В T17 недоступная царга прошла как «остыла», в T18 значение −127 стало опорным. Отсутствие TSA до первой тревоги само по себе тревогу не вызывает. Если тревога уже шла, потеря датчика сохраняет отсчёт, это проверено отдельно.

**Решение.** Разделить наличие подключения, корректность значения и возраст последнего успешного измерения. Исключить служебные числа из опор и переходов. Для каждой стадии согласовать реакцию на потерю обязательного канала с автором. Пункт FreeBuff №1 предусматривает только оповещение, что оставляет ошибочные сравнения возможными.

### A07 · P0 · Повторная идентификация может остановить обновление всех DS18B20

**T10.** [ProcessEngine.cpp 639–652](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L639-L652) [ProcessEngine.cpp 75–93](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L75-L93) [SensorManager.cpp 104–133](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L104-L133) [SensorManager.cpp 182–208](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L182-L208) [SensorManager.cpp 227–240](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L227-L240) [SensorManager.cpp 317–327](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L317-L327) [menu_sensors.h 115–146](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_sensors.h#L115-L146)

Обычное чтение останавливается, пока хотя бы один слот калибруется. Проверка таймаута привязана к вызову для конкретного слота. После начала поиска TSA и окончания его исходного сканирования второй поиск TANK заменил имя активного слота. После истечения таймаута TANK старый TSA остался занят. За 45,2 с модельного времени штатного чтения не было. Без вызова проверки старого слота 30 с не являются верхней границей. Команда доступна в процессе, а LCD-меню также допускает вход в датчики ([menu_main.h 178–188](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_main.h#L178-L188)).

**Проверка.** Один владелец поиска для LCD и веба. Явно отклонять второй поиск либо полностью завершать старый. Проверять таймаут независимо от экрана. Валидировать возраст данных перед стартом, при входе в процесс и при выходе из мастера.

### A08 · P1 · Подтверждение датчика запаздывает, ошибка чтения выглядит как нагрев

**T20, T41.** [SensorManager.cpp 212–228](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L212-L228) [SensorManager.cpp 263–305](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L263-L305) [SensorManager.cpp 329–352](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L329-L352) [ProcessEngine.cpp 655–682](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L655-L682) [docs/USER_GUIDE.html 334–337](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/docs/USER_GUIDE.html#L334-L337)

При обнаружении адрес уже записан в настройки и EEPROM. Веб-ответ «Нет» его не восстанавливает. Начальное и текущее чтения сравниваются без исключения значения отключённого датчика. В тесте восстановление с −127 до обычного значения было принято за нагрев. Сопоставление по индексу также требует неизменности порядка устройств между опросами.

**Проверка.** Сохранять кандидата отдельно до подтверждения вебом, оставить явно документированное автосохранение LCD. Сравнивать две достоверные выборки одного адреса, сбрасывать старый фильтр при смене привязки. Проверить отказ, повторный поиск и перезагрузку.

### A09 · P1 · Приоритет TSA подавляет BOX, а завершение калибровки перезапускает тревогу

**T11, T39, T40.** [ProcessEngine.cpp 237–335](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L237-L335) [ProcessEngine.cpp 461–478](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L461-L478) [OutputManager.cpp 198–209](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.cpp#L198-L209)

При последовательности перегрев корпуса → TSA → восстановление TSA флаг BOX остаётся активным. Зуммер останавливается, код остаётся TSA, повторного входа в BOX нет. Команда FINISH_CALIBRATION сбрасывает оба флага независимо от показаний. При сохраняющемся превышении после 50 с таймер в опыте вернулся к 180 с.

**Проверка.** Вычислять активные причины отдельно, выбирать индикацию по приоритету, сохранять момент начала непрерывного превышения. Выход из мастера не должен очищать активную причину.

### A10 · P1 · Облачные коды предупреждений расходятся с локальными

**J1, код.** [ProcessCommon.h 16–29](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessCommon.h#L16-L29) [AppNetwork.cpp 661–683](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L661-L683) [AppNetwork.cpp 825–841](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L825-L841) [api.php 316–361](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/api.php#L316-L361) [index.html 1190–1193](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index.html#L1190-L1193) [index_landscape_knob.html 2775–2797](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L2775-L2797)

| Смысл | Локальный safety_code | Облачный safety | Что выбирает PHP при таком safety |
|---|---:|---:|---|
| Норма | 0 | 0 | Нет оповещения |
| TSA | 2 | 1 | Предупреждение |
| Корпус | 1 | 2 | Авария с текстом о TSA |
| VREAC | 3 | 3 | В таблице интервалов нет 3 |

В портретной странице запасной текст выбирается по отсутствующему safety_code. Альбомная при отсутствии поля повторно берёт старое значение из currentData. На обеих страницах видимые индикаторы дополнительно пересчитывают тревогу из температур ([index.html 1442–1467](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index.html#L1442-L1467) [index_landscape_knob.html 2904–2911](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L2904-L2911)). Поэтому результат J1 относится к состоянию клиента. Он не означает, что все надписи на экранах всегда одинаково ошибочны. В частности, равенство пределу в браузере уже тревога, у движка ещё нет. При пропаже TSA возможна обратная ситуация.

**Проверка.** Ввести один явный код и причину в обоих каналах, единое отображение и таблицу оповещений для всех четырёх состояний. Прогнать переходы в обоих направлениях, потерю TSA во время отсчёта и смену источника данных.

### A11 · P1 · Не совпадают этапы и обратные отсчёты

**Код.** [ProcessEngine.cpp 1911–1916](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1911-L1916) [ProcessEngine.cpp 1975–1999](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1975-L1999) [ProcessEngine.cpp 2304–2316](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2304-L2316) [ProcessEngine.cpp 2408](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2408) [index.html 1459–1467](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index.html#L1459-L1467) [index_landscape_knob.html 2534–2543](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L2534-L2543) [index_landscape_knob.html 2905–2911](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L2905-L2911)

После входа в завершение движок публикует FINISHING. Обе ветки таймера ожидают FINISHING_WORK, хотя альбомная шкала уже учитывает оба варианта. При повторной стабилизации движок использует reklapTime, веб снова берёт nasebTime. Таймер стадии способен вытеснить отображение аварийного отсчёта. Проверять разные времена первого и повторного заходов, выводить рассчитанное устройством время и отдельный таймер тревоги.

### A12 · P1 · Адрес BME280 и готовность данных

**Код и зависимость от сборки.** [SensorAdapter.cpp 63–81](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorAdapter.cpp#L63-L81) [SensorAdapter.cpp 96–115](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorAdapter.cpp#L96-L115) [SensorAdapter.cpp 164–180](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorAdapter.cpp#L164-L180) [SensorAdapter.cpp 208–212](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorAdapter.cpp#L208-L212) [config.h 18](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/config.h#L18) [ProcessEngine.cpp 1218–1233](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1218-L1233) [ProcessEngine.cpp 1741–1759](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1741-L1759)

В официальном [заголовке Adafruit](https://adafruit.github.io/Adafruit_BME280_Library/html/_adafruit___b_m_e280_8h_source.html) BME280_ADDRESS_ALTERNATE равен 0x76. Версия фактически установленной библиотеки не закреплена. При таком заголовке в плане FreeBuff №15 адреса перепутаны. Сам факт одной попытки по одному адресу подтверждается. Локальный макрос BME280_ADDRESS не является аргументом вызова. При успешной переинициализации статус OK может появиться раньше первого свежего измерения.

Возврат из повторной стабилизации учитывает давление даже без захваченной опоры. T13 при нулевом давлении и подставленной опоре 1013,25 дал переход к финишу. Проверить два адреса, отсутствие датчика с включения и восстановление между отсчётами. Использовать одинаковую проверку опоры в обеих ветках.

## 3. Настройки и долговременная память

### A13 · P1 · Два параметра занимают одни четыре байта

**T8, T33.** [preferences.h 56–62](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.h#L56-L62) [preferences.h 88–94](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.h#L88-L94) [preferences.cpp 281](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L281) [preferences.cpp 313](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L313) [preferences.cpp 384](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L384) [preferences.cpp 414](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L414) [preferences.cpp 468](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L468) [AppNetwork.cpp 1190–1196](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1190-L1196)

BCH — пропускная способность клапана тела при отборе голов. Она хранится по тому же адресу 482–485, что и время слива перед калибровкой. Для тестовых BCH = 125 и времени = 15 результат зависит от последнего писателя.

| Последовательность | BCH после чтения | Слив после чтения |
|---|---:|---:|
| Полное сохранение | 15 | 15 |
| Сохранение RECT при BCH = 125 | 125 | 125 |
| Веб-порядок из трёх сохранений и загрузки | 125 | 125 |

Важное уточнение к FreeBuff №3. Адрес 486 занимает версия, 487–490 ручной объём, 491–494 задержка опоры. В текущей карте свободны 495–511. Закрепить непересекающиеся диапазоны с проверкой размеров. По одному старому числу невозможно однозначно восстановить оба значения. Нужна проверка оператором по сохранённому профилю или записям. Проверять каждый способ сохранения и два чтения после него.

### A14 · P1 · Миграция отмечается выполненной без записи результата

**T6, T7.** [preferences.cpp 203–228](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L203-L228) [preferences.cpp 247–275](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L247-L275) [preferences.cpp 376](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L376) [preferences.cpp 469–475](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L469-L475)

Миграции заменяют значения в currentConfig, а в соответствующем блоке EEPROM фиксируется только номер версии. При следующем чтении пересчёт пропускается. Повторный запуск loadConfig без промежуточного сохранения достаточен для воспроизведения.

| Начальные данные | Первое чтение | Второе чтение |
|---|---:|---:|
| Память заполнена FF, midterm в десятых долях | 350 | 35 |
| Старое значение midterm = 92 | 920 | 92 |
| Старое время открытия = 1200 мс, ожидаются секунды | 1 | 1200 |

Решение оставить пять запасных настроек из №16 сохраняет миграцию реально заполненной старой памяти. Записывать преобразованные поля вместе с версией, проверять результат сохранения и повторное чтение. Отдельно разобрать платы, уже помеченные версией 2. Повторное умножение всех значений подряд испортит корректно обновлённые конфигурации.

### A15 · P1 · Локальное меню сохраняет не всё, что меняет

**T32, код.** [menu_dist_setup.h 46–72](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_dist_setup.h#L46-L72) [menu_dist_setup.h 177–199](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_dist_setup.h#L177-L199) [preferences.cpp 195](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L195) [preferences.cpp 346](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L346) [preferences.cpp 432–447](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L432-L447) [AppNetwork.cpp 1066–1084](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1066-L1084)

FULL PWR изменяет fullPwr. В saveDistConfig этого поля нет. После изменения на false и сохранения только DIST чтение вернуло true на пустой памяти. Полное сохранение содержит запись. При правке midterm с LCD связанное midterm_abv не пересчитывается, хотя оба поля записываются. В веб-обработчике пересчёт есть. Проверять каждую настройку по маршруту «изменить только её → выйти → перечитать → сверить оба интерфейса».

### A16 · P1 · Снимок настроек устаревает до записи

**Код, конкурентность требует стенда.** [preferences.cpp 481–526](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L481-L526) [preferences.cpp 532–540](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L532-L540) [AppNetwork.cpp 995](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L995) [AppNetwork.cpp 1190–1199](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1190-L1199) [AppNetwork.cpp 1811](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1811) [AppNetwork.cpp 1905–1916](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1905-L1916) [BuhloWar.ino 135–136](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L135-L136) [ProcessEngine.cpp 806](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L806)

Веб берёт копию всей структуры, редактирует и возвращает её целиком. Между этими операциями ядро процесса может изменить флаг работы, время старта или калибровку. Обратная запись старой копии способна отменить изменение. Дополнительно loadConfig заполняет общую структуру по полям, а getConfig возвращает ссылку. Движок устанавливает свои флаги, но не проверяет отказ ConfigManager::startProcess.

Убрать повторное чтение после сохранения полезно, однако общий замок только вокруг commit не защищает изменения до него. Предпочтителен один владелец изменений. Передавать ему правки по полям, отделить состояние процесса от пользовательских настроек. Сравнить два совпадающих события, сохранение веб-формы и запуск с LCD, в обоих порядках. Проверить согласованность после перезагрузки.

### A17 · P1 · Проверки диапазонов зависят от источника

**Код.** [AppNetwork.cpp 997–1040](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L997-L1040) [AppNetwork.cpp 1104–1121](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1104-L1121) [AppNetwork.cpp 1163–1184](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1163-L1184) [AppNetwork.cpp 1856–1906](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1856-L1906) [menu_dist_setup.h 33–43](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_dist_setup.h#L33-L43) [menu_rect_setup.h 36–54](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_rect_setup.h#L36-L54) [menu_settings.h 32–41](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_settings.h#L32-L41) [SetPwAsMenu.h 78–102](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SetPwAsMenu.h#L78-L102) [index_landscape_knob.html 3535–3543](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L3535-L3543)

Разгон на LCD DIST ограничен 30–80, в альбомной форме 40–99. Для числа циклов RECT допускает 1–3, веб 1–5. Мощность в общем меню ограничена 7000, на этапе SET_PW_AS предел повышения 3500. Для части полей устройство ограничивает диапазон, для остальных принимает результат преобразования строки. Например, shporaCorr участвует в делении, а нулевой коэффициент скорости ещё не означает, что импульсов нет, см. A24.

Нужна общая таблица единиц, разрешённых границ и условий изменения на ходу. Применять её на плате и при загрузке профиля. Явно отмечать различия диапазонов, если они задуманы. Проверять нижнюю, верхнюю и соседние границы, отсутствие значения и повторное чтение. Не применять профиль целиком в середине процесса без согласованного перечня разрешённых изменений.

### A18 · P1 · Пустая память и первичная настройка

**T6, код.** [preferences.h 110–118](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.h#L110-L118) [preferences.h 146–155](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.h#L146-L155) [preferences.cpp 189–195](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L189-L195) [preferences.cpp 249–253](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L249-L253) [preferences.cpp 319–322](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L319-L322) [preferences.cpp 567–570](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L567-L570) [SensorManager.cpp 136–152](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L136-L152) [ProcessEngine.cpp 351–389](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L351-L389)

Пять различий из №16 подтверждены для razgonTemp, bodyValveNC, bakStopTemp, valveuse и midterm. Дополнительно при чтении пустого адреса датчика восемь байтов FF считаются заданным адресом, так как проверяется только отличие от нуля. В T6 isCalibrated был истинен. Это само по себе не даёт разрешения запуска, так как отдельно проверяется подключение.

Рекомендую явно отличать пустой слот, сохранённый адрес без ответа и действующее измерение. Предупреждать о незавершённой первичной настройке, сохранив решение автора о значениях по умолчанию.

## 4. Процесс, калибровка и интерфейс

### A19 · P1 · Выбранный клапан и состояние мастера расходятся

**T12, T25, T34, T35.** [ValveCalMenu.h 34–46](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L34-L46) [ValveCalMenu.h 534–568](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L534-L568) [ValveCalMenu.h 590–634](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L590-L634) [ValveCalMenu.h 664–668](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L664-L668) [ValveCalMenu.h 676–745](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L676-L745) [ProcessEngine.cpp 482–505](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L482-L505)

Прямой старт замера из веба для клапана 2 на чистом мастере оставил выбранным 1. В отличие от пролива и слива, startCapacityFromWeb не присваивает переданный номер. На LCD возврат из предупреждения и обычный BACK с ввода меняют экран, но оставляют шаг INPUT_VOLUME. После повторного замера таймер завершён, экран ещё CAPACITY, логический шаг INPUT_VOLUME. Веб-повтор вернулся к согласованной паре 4/4.

Определять клапан на каждом входе и переключать экран вместе с шагом. Испытать прямой запуск каждого из трёх вариантов и оба способа возврата на LCD.

### A20 · P1 · Мастер может работать после выхода, ввод принимается раньше измерения

**T21, T22, T29.** [ProcessEngine.cpp 95–145](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L95-L145) [ProcessEngine.cpp 398–448](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L398-L448) [ProcessEngine.cpp 531–568](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L531-L568) [ValveCalMenu.h 159–197](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L159-L197) [ValveCalMenu.h 645–657](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L645-L657) [ValveCalMenu.h 751–759](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L751-L759)

При «Далее» во время слива тест остаётся активным на SET_PW_AS. Ввод объёма во время слива сразу изменил калибровку, хотя измерение ещё не началось. Отдельный TEST_BODY во время GOLOVY также принят. Даже после добавления отказа тестам вне VALVE_CAL останется обратный случай, запуск процесса при активном тесте из простоя.

Ввести единственного владельца выходов. При выходе из мастера явно завершать его таймеры, а результат принимать только для завершённого измерения выбранного клапана. Проверять обе очередности «тест — старт» и «старт — тест», плюс прерывание на каждом шаге.

### A21 · P1 · Два алгоритма калибровки и несовместимый формат результата

**Код.** [ValveCalMenu.h 159–167](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L159-L167) [ValveCalMenu.h 201–224](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L201-L224) [AppNetwork.cpp 1952–1972](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1952-L1972) [index.html 2233–2249](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index.html#L2233-L2249) [index_landscape_knob.html 3796–3815](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L3796-L3815) [ProcessEngine.cpp 2367–2377](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2367-L2377) [ProcessEngine.h 64–72](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.h#L64-L72)

Старый расчёт calcvalve делит объём на всю длительность из текущих настроек. Мастер учитывает долю времени открытия. Старый путь для обоих вариантов клапана тела пишет одно поле. Обработчик возвращает только capacity, страницы запрашивают ещё speed и openedSec и вызывают toFixed у отсутствующего speed. К этому моменту запись уже могла пройти. Методы сброса ожидания ввода из заголовка в обработчике не вызываются.

Проверить, доступен ли старый маршрут из реально развёрнутого интерфейса. Если он нужен, зафиксировать условия конкретного замера, различить два типа клапана и согласовать поля ответа. Не выдавать ошибку отрисовки за отсутствие сохранения.

### A22 · P1 · Два независимых отказа KSS

**T15, T27.** [ProcessEngine.cpp 749–767](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L749-L767) [ProcessEngine.cpp 1315–1337](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1315-L1337) [ProcessEngine.cpp 1365–1383](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1365-L1383) [ProcessEngine.cpp 1479–1517](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1479-L1517) [ProcessEngine.cpp 1545–1568](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1545-L1568) [menu_rect_setup.h 51–54](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_rect_setup.h#L51-L54)

* Для нулевой пропускной способности в расчёте длительности подставляется единица, а накопитель берёт исходный ноль. В T15 за 120 с объём остался нулевым при активной команде открытия. Переход зависит от объёма.
* Без отдельного клапана голов при нормально открытом клапане тела подэтап Standard после Spit не запускает отбор. В T27 выход логически закрыт, цикл не запущен, за минуту прибавилось 0,833 мл расчётного объёма.

Проверять совместимость конфигурации и наличие действующей калибровки до старта и при изменениях в меню. Решение из №9 закрывает только второй случай. При отказе донести причину до обоих интерфейсов.

### A23 · P1 · Стандарт задаёт одну скорость, а учитывает другую

**T9, T31, T43, T45.** [ProcessEngine.cpp 1310–1312](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1310-L1312) [ProcessEngine.cpp 1666–1669](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1666-L1669) [ProcessEngine.cpp 1764–1770](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1764-L1770) [ProcessEngine.cpp 1880–1889](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1880-L1889) [ProcessEngine.cpp 2471–2501](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2471-L2501)

При коэффициенте мощности 1, базе 700, коррекции 100% и пропускной способности 100 мл/мин Стандарт дал команду 100/757 мс. По соотношению времён это около 700 мл/ч. На экране и в интеграторе использовано 500. За модельный час прибавилось 500 мл. В формуле отображения для обеих методик используется speedShpora с фиксированным началом 500. Исправление учёта процента коррекции Шпоры из прежних коммитов это отличие не устраняет.

Согласовать отдельное правило для Шпоры. Для Стандарта использовать один расчёт команды, отображаемой оценки и прогноза. Указывать, что объём расчётный. Фактический поток в этих тестах не измерялся.

### A24 · P1 · Ограничитель импульсов меняет достижимую скорость

**T16, код.** [ProcessEngine.cpp 1255–1293](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1255-L1293) [ProcessEngine.cpp 1431–1458](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1431-L1458) [ProcessEngine.cpp 1863–1885](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1863-L1885)

Доля ограничена сверху 0,9. При положительном минимальном открытии произведение этой доли на минимум всегда меньше минимума, поэтому ветка 1276 недостижима. Закрытие не короче 100 мс. При минимуме 100 мс верхняя доля 50%. В вычислительном тесте запрос 4800 при ёмкости 100 мл/мин дал 100/100 мс, что соответствует 3000 мл/ч в идеальной модели. Нулевой запрос при положительной ёмкости прижимается к доле 0,001, а при нулевой ёмкости выбирается запасной цикл.

Решение автора отложить изменение формулы учтено. До её пересмотра показывать достижимость команды и исключать трактовку нулевой скорости как надёжного отключения клапана.

### A25 · P1 · Время и объём голов расходятся с командой

**T19, T23, T43.** [ProcessEngine.cpp 1295–1345](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1295-L1345) [ProcessEngine.cpp 1396–1419](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1396-L1419) [ProcessEngine.cpp 1521–1528](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1521-L1528) [ProcessEngine.cpp 1571–1578](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1571-L1578) [ProcessEngine.cpp 1621–1632](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1621-L1632) [ProcessEngine.cpp 1927–1932](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1927-L1932) [ProcessEngine.cpp 2454–2459](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2454-L2459)

При цели 100 мл, базе 50 и коррекции 50% спустя два модельных часа получены 50 мл и остаток времени 0. Начальный прогноз не учитывает коэффициент, накопитель учитывает. Пока открыт GOLOVY_OK, предыдущий цикл продолжается по проектному решению, но накопитель не исполняется. При доотборе голов в ТЕЛО отдельный цикл голов тоже не увеличивает этот счётчик.

Показать отдельно цель основного этапа и расчётный суммарный объём. Согласовать с автором учёт ожидания и доотбора, не меняя молча моменты переключения клапанов.

### A26 · P1 · Снижения по устойчивому превышению и повторный вход в ТЕЛО

**T24, T28.** [ProcessEngine.cpp 1236–1243](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1236-L1243) [ProcessEngine.cpp 1667–1680](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1667-L1680) [ProcessEngine.cpp 1784–1837](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1784-L1837) [ProcessEngine.cpp 1894–1918](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1894-L1918)

Смена NASEBYA → TELO сохранила 777 мл. Это положительная проверка исправления П1 PDF. В отдельном опыте постоянное отклонение +0,10 при delta 0,06 и гистерезисе 0,24 дало три снижения на трёх шагах по 61 с. Логика реагирует на уровень после паузы. Вид шума и причины отклонений на плате из опыта не следуют. Зафиксировать ожидаемое правило для длительного превышения и сравнить с коротким выбросом, прежде чем менять алгоритм.

### A27 · P1 · LCD и веб не всегда отражают текущий диалог

**Код, T36, T42.** [BuhloWar.ino 514–537](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L514-L537) [BuhloWar.ino 657–680](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L657-L680) [menu_rect.h 43–51](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_rect.h#L43-L51) [menu_rect.h 89–95](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_rect.h#L89-L95) [menu_rect.h 226–236](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_rect.h#L226-L236) [ProcessEngine.cpp 35–58](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L35-L58) [ProcessEngine.cpp 130–145](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L130-L145) [ProcessEngine.cpp 1945–1953](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1945-L1953) [ValveCalMenu.h 633–640](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L633-L640)

Периодическая перерисовка RECT исключает SET_PW_AS, но не VALVE_CAL. Она очищает экран и выводит общие строки поверх мастера. Во время замера таймер мастера обновляет строку в двух местах за один оборот. На GOLOVY_OK обработчик BACK перехватывается, а handleUiBack не содержит действия для этого этапа. Молчаливое ожидание отличается от отказа команды. Поведение кнопки нужно согласовать, не приписывая ей STOP.

Дополнительно при выборе общих настроек [menu_main.h 125–143](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_main.h#L125-L143) перерисовывает главное меню, а в [BuhloWar.ino 528–537](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L528-L537) нет периодического обновления SettingsMenu. Проверить первый кадр до следующего нажатия. Принимать экран и кнопки как единый сценарий, включая удержание и выход с веба.

## 5. Отчёты, параллельная работа и запуск

### A28 · P1 · Новый прогон наследует время и объём предыдущего

**T5, T24.** [ProcessEngine.cpp 765–799](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L765-L799) [ProcessEngine.cpp 829–836](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L829-L836) [ProcessEngine.cpp 169–175](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L169-L175) [ProcessEngine.cpp 2075–2078](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2075-L2078) [ProcessEngine.cpp 2096–2121](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2096-L2121) [ProcessEngine.cpp 2151–2159](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L2151-L2159) [ReportGenerator.cpp 268–293](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ReportGenerator.cpp#L268-L293) [ReportGenerator.cpp 525–530](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ReportGenerator.cpp#L525-L530) [index_landscape_knob.html 2789–2795](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L2789-L2795)

При старте сбрасываются внутренние головы и часы старта. Первую строку WATER_TEST движок пишет до пересчёта processTimeSec. Внутренний объём тела сбрасывается только при первом входе из GOLOVY_OK. При последовательности RECT → завершение → DIST без перезапуска на входе CSV в T5 оказались 901 с и 2,345 л. Это значения структуры перед форматированием, в файл объём пишется с двумя знаками. В DIST своего входа в ТЕЛО нет, поэтому возможен чужой итог. Если время последней строки меньше первой, беззнаковая разность длительности даст большое число. В альбомной странице очистка накопленных значений привязана к именам NAGREV и NAGREV_DEFL, которых нет в списке текущих стадий.

**Приёмка.** Сбросить счётчики нового прогона и их опубликованные копии перед первым снимком. При возврате внутри того же процесса сохранить счётчик. Для RECT → DIST, RECT → RECT и короткой отмены проверить первую строку, монотонность времени и финальную сводку. Не подменять отсутствие измерения прошлым значением.

### A29 · P1 · Ротация удаляет файл по имени режима, а чтение отчёта скрывает неполноту

**Код.** [TelemetryLogger.cpp 49–73](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/TelemetryLogger.cpp#L49-L73) [TelemetryLogger.cpp 134–190](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/TelemetryLogger.cpp#L134-L190) [TelemetryLogger.cpp 198–218](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/TelemetryLogger.cpp#L198-L218) [ReportGenerator.cpp 235–245](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ReportGenerator.cpp#L235-L245) [ReportGenerator.cpp 262–308](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ReportGenerator.cpp#L262-L308) [ReportGenerator.cpp 325–367](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ReportGenerator.cpp#L325-L367) [ReportGenerator.cpp 602–653](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ReportGenerator.cpp#L602-L653)

Строка run_DIST_20261222_1200.csv сортируется раньше run_RECT_20261201_1200.csv. По достижении лимита 10 можно удалить новый DIST раньше старого RECT вместе с парным отчётом. При неудаче удаления счётчик всё равно уменьшается. У кандидата с суффиксом 10 уже нет повторной проверки существования перед открытием на запись.

В генераторе окончание файла и истечение ожидания SD имеют одинаковый результат false. После частичного чтения возможны сводка и график на разных наборах строк без отметки неполноты. Отдельно проверять результат записи строки, число прочитанных строк обоих проходов, ошибку и конец файла. Для ротации использовать проверяемый порядок сессий без префикса режима, в том числе при неизвестном времени.

### A30 · P1 · Профиль повторно захватывает собственный замок SD

**Код.** [BuhloWar.ino 76–79](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L76-L79) [AppNetwork.cpp 1534–1554](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1534-L1554) [AppNetwork.cpp 1784–1801](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1784-L1801) [AppNetwork.cpp 1905–1917](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1905-L1917) [SDLogger.h 25–45](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SDLogger.h#L25-L45) [SDLogger.h 99–108](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SDLogger.h#L99-L108)

Объект SDScopeLock живёт до конца обработчика. После закрытия файла обработчик профиля вызывает logger.log с ещё занятым обычным мьютексом. При доступной карте логгер пытается взять его повторно. Ожидается задержка до таймаута и пропуск строки. Таймаут ограничивает ожидание. При загрузке под замком остаётся ещё и обработка настроек.

Ограничить время владения операциями с файлом, затем отдельно журналировать результат и отправлять ответ. Проверить наличие обеих записей профиля и длительность на устройстве. Статус успешного сохранения должен зависеть от результата записи.

### A31 · P1 · Журнал теряет фрагменты до отправки и при ротации

**Код.** [SDLogger.h 55–106](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SDLogger.h#L55-L106) [SDLogger.h 194–218](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SDLogger.h#L194-L218) [SDLogger.h 288–340](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SDLogger.h#L288-L340) [SDLogger.h 375–393](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SDLogger.h#L375-L393) [AppNetwork.cpp 798–804](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L798-L804) [AppNetwork.cpp 884–890](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L884-L890) [CloudManager.h 316–337](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/CloudManager.h#L316-L337) [CloudManager.h 477–480](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/CloudManager.h#L477-L480)

Ротация и сброс счётчика опережают общий замок записи. При чтении нового лога берётся максимум 2048 байт, а позиция устанавливается в конец файла. Из 3000 байт полезного текста за один вызов пропустятся 952. При наличии метки UTF-8 нужно учитывать ещё три байта позиции. Даже с исправленной позицией буфер следующей телеметрии способен заменить предыдущий до успешной отправки. Локальный файл при этом может оставаться полным.

Проверить длинную строку с кириллицей, границу 2048, поворот файла и неуспешную доставку. Если для облака требуются все события, подтверждать позицию после доставки. Для статусного окна используется отдельное чтение до 4096 байт под замком. Его цену следует измерить, прежде чем менять частоту опроса.

### A32 · P1 · Снимок для веба объединяет данные разных моментов

**Код и T44.** [ProcessEngine.h 97–114](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.h#L97-L114) [ProcessEngine.cpp 198–227](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L198-L227) [ProcessEngine.cpp 852–864](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L852-L864) [AppNetwork.cpp 646–650](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L646-L650) [AppNetwork.cpp 686–690](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L686-L690) [AppNetwork.cpp 745–751](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L745-L751) [preferences.cpp 492–510](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L492-L510)

Смена переднего буфера под замком — хорошее решение. При таймауте копирование идёт без замка. Дополнительно к снимку веб читает живые датчики, тип процесса и состояния выходов. Из-за этого ответ может объединять два разных момента перехода. Опыт T44 выявил отдельную проблему резервного метода emergencyStop. Ранний возврат из update на строке 148 оставляет предыдущую публикацию, а флаг работы в ConfigManager сохраняется. Внешнего вызова этого метода в проверенном коде не найдено. Штатный VREAC идёт другим путём.

Проверять номер и время единого снимка. При занятости возвращать последнюю согласованную копию с возрастом. Резервный метод проверять отдельно от рабочего маршрута. Состояния OutputChannel.read — запомненные команды, физической обратной связи с нагрузкой они не дают ([OutputManager.h 74–83](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.h#L74-L83) [OutputManager.cpp 342–347](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.cpp#L342-L347)). Прямая запись powerOffBodyValve на [OutputManager.cpp 163–168](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.cpp#L163-L168) обходит эту переменную.

### A33 · P1 · Облачная очередь и подтверждение настроек

**Код.** [api.php 273–311](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/api.php#L273-L311) [CloudManager.h 230–277](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/CloudManager.h#L230-L277) [CloudManager.h 398–406](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/CloudManager.h#L398-L406) [CloudManager.h 468–497](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/CloudManager.h#L468-L497) [BuhloWar.ino 238–254](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L238-L254) [BuhloWar.ino 380–396](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L380-L396) [BuhloWar.ino 418–423](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L418-L423) [CloudManager.h 148–206](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/CloudManager.h#L148-L206) [api.php 366–387](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/api.php#L366-L387) [index_landscape_knob.html 3594–3604](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L3594-L3604) [index.html 2136–2166](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index.html#L2136-L2166)

Сервер очищает ожидающие команды при выдаче. Промежуточная очередь платы рассчитана на пять элементов, далее есть вторая очередь. Подтверждения выполнения и срока действия команд не видно. Серверный timestamp при передаче в обработчик теряется. Обе ветки подключения переводят только часть команд, UP и DOWN попадают в очередь, но не имеют ветки в handleCommand. Старое подтверждение диалога лишено связи с конкретным этапом. Проверять обрыв между выдачей и приёмом, дублирование и смену этапа.

Получатель настроек не зарегистрирован. checkSettings прекращает работу без callback. Даже при его подключении поиск начала объекта settings предполагает другой порядок полей, чем отдаёт PHP. Страница способна показать сохранение после ответа сервера, хотя плата ничего не применила. Сохранить решение об отсрочке синхронизации, но явно обозначить, где хранится изменение. Параметр cloudEnabled читается и пишется, а обе ветки инициализации проверяют заполненность реквизитов ([preferences.cpp 290–292](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L290-L292) [preferences.cpp 393–395](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L393-L395) [BuhloWar.ino 234–238](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L234-L238) [BuhloWar.ino 374–380](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L374-L380)).

### A34 · P1 · Плата, инициализация выходов и сторожевой таймер

**Код и проверка аппаратной ревизии.** [config.h 36–49](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/config.h#L36-L49) [docs/configideboard.md 3–17](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/docs/configideboard.md#L3-L17) [docs/configideboard.md 69–80](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/docs/configideboard.md#L69-L80) [BuhloWar.ino 94–100](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L94-L100) [BuhloWar.ino 200–219](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L200-L219) [BuhloWar.ino 282](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L282) [ProcessEngine.cpp 9–18](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L9-L18) [OutputManager.cpp 9–51](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.cpp#L9-L51) [BuhloWar.ino 321–343](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L321-L343) [BuhloWar.ino 353–356](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L353-L356)

В конфигурации клапан голов назначен GPIO37. Документ платы связывает прошлые перезапуски с OPI PSRAM и фиксирует стабильность после отключения. [Espressif для DevKitC-1 v1.1](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitc-1/user_guide_v1.1.html) относит GPIO35–37 к внутренним линиям на перечисленных вариантах с Octal-памятью. В той же документации GPIO38 связан с RGB LED, а в проекте он назначен клапану тела. Сверить маркировку модуля и ревизию фактического носителя со схемой. Успешная загрузка при отключённой PSRAM не доказывает пригодность этих линий на конкретной плате.

Инициализация OutputManager вызывается после SD и попыток подключения к сети. Уровни до этого момента определяет аппаратная схема. Состояние в этом интервале по C++ установить нельзя. Результат добавления задачи в watchdog не проверяется. Есть настройка 30 с и сброс в loop, но нет доказательства конкретного раннего таймаута на всех версиях ядра. Приёмка — холодный запуск и перезапуск с отключёнными нагрузками, фиксация уровней до begin, кодов возврата и времени этапов при отсутствии сети и карты.

### A35 · P2 · Часы, диагностика и развёртывание

**Код.** [BuhloWar.ino 141–164](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L141-L164) [AppNetwork.cpp 1235–1251](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1235-L1251) [ProcessEngine.cpp 939–950](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L939-L950) [docs/USER_GUIDE.html 256–258](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/docs/USER_GUIDE.html#L256-L258) [AppNetwork.cpp 109–128](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L109-L128) [docs/USER_GUIDE.html 290](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/docs/USER_GUIDE.html#L290) [docs/USER_GUIDE.html 308](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/docs/USER_GUIDE.html#L308) [BuhloWar.ino 541–548](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L541-L548)

В main при старте вычитается смещение из RTC, для положительного пояса формируется знак «+» вопреки комментарию. Реальный формат содержимого DS3231 нужно установить отдельно. Правку из внешней рабочей копии не учитывал как код main. Метки System Ready и включения watchdog разделены кодом инициализации меню, задержкой и журналированием. По одной разнице настенных часов нельзя установить длительность зависания. Добавить монотонные отметки времени. Текущая диагностика выводит только каждую сотую медленную итерацию.

Стартовая печать обозначает TSA как куб, TANK как дефлегматор. В руководстве и рабочих сравнениях куб — TANK. Уточнить подписи. Корень сайта открывает файл /www/index.html. Если основная версия альбомная, явно указать, какой исходный HTML развёрнут под этим именем. Иначе при проверках можно сравнивать разные интерфейсы.

## 6. Сверка с предыдущими аудитами

За основу сопоставления взяты [PDF от 19.12 на 289a3ab](BuhloWar_audit_2026-12-19.pdf), [текстовый разбор из 12 пунктов](полный%20аудит%20кода.txt) и [сводный план](WORK_PLAN.md). У PDF и текстового разбора разная нумерация. Оригинал FreeBuff отдельным файлом в доступных материалах не найден. Все его 20 позиций сопоставлены по пересказу в плане. Старые выводы о реальных перезапусках без исходного system5.log не считаю повторно воспроизведёнными.

### 6.1. Аудит от 19 декабря, PDF

| ID | Состояние в ff7c249 и независимая проверка |
|---|---|
| П1 · сброс объёма | **Исправлено для возврата** в ТЕЛО, T24. A28 — отдельная ошибка при начале нового процесса. |
| П2 · Стандарт | **Открыто**, A23. При базе 700 используется оценка 500. Коррекция скорости Шпоры не решает расхождение. |
| П3 · формула импульса | **Подтверждено**, A24. Ограничение 50% относится к минимуму 100 мс, для остальных минимумов граница иная. Изменение отложено. |
| П4 · доотбор | **Подтверждено**, A25, T43. Нужен выбор смысла счётчика. |
| П5 · SD | **Частично**. Главная страница, статика, файл отчёта и скачивание журнала обходят общий замок ([AppNetwork.cpp 109–128](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L109-L128) [AppNetwork.cpp 1707–1721](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1707-L1721) [AppNetwork.cpp 1740–1754](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1740-L1754)). Чтение последних строк статуса уже под замком. Факт порчи карты не установлен. Нельзя держать общий замок весь медленный сетевой ответ. |
| П6 · watchdog | **Требуется стенд**, A34–A35. Вызов регистрации в конце setup подтверждается. Причина старого инцидента и универсальный предел 5 с из текущего текста не следуют. |
| П7 · чтение без замка | **Открыто**, A16 и A32. Есть и прямые чтения вне общего снимка. |
| П8 · 4 КБ на статус | **Подтверждена реализация**, [SDLogger.h 204–216](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SDLogger.h#L204-L216) [AppNetwork.cpp 798–804](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L798-L804). Влияние на задержки требует замера. |
| П9 · прочие | Разобраны отдельно ниже. |

**П9, все восемь подпунктов PDF**

1. NEXT_STAGE в WATER_TEST и REPLACEMENT не заменяет ответ диалогу, возможен формальный OK без перехода ([ProcessEngine.cpp 543–608](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L543-L608) [ProcessEngine.cpp 762](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L762)). В актуальных списках доступности кнопки эти этапы исключены ([index.html 1358](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index.html#L1358) [index_landscape_knob.html 2868](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L2868)).
2. Сравнение indexOf с нулём есть. Для обычного JSON перед ключом стоит открывающая скобка. Более практическая проблема — привязка к точному формату текста ([AppNetwork.cpp 926–949](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L926-L949)).
3. Двойной update мастера остался, A27.
4. Ограничения на изменение профиля во время работы в обработчике нет, A16–A17.
5. Три вызова сохранения на запрос остались ([AppNetwork.cpp 1190–1196](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1190-L1196)). Это три программных вызова commit, число реальных операций флеш-памяти не измерялось.
6. Внешних вызовов beep и safeShutdown не найдено ([OutputManager.cpp 189–196](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.cpp#L189-L196) [OutputManager.cpp 326–340](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.cpp#L326-L340)). Удаление не требуется для исправления STOP.
7. Политику доступа из предыдущего отчёта следует рассматривать отдельно до развёртывания. Проверки доступа действующего устройства не проводились.
8. Исторический журнал относится к другой версии. В этом срезе медианный фильтр и диагностика неизменности есть, старого отбрасывания скачков в applySignalGuards нет ([SensorManager.cpp 30–94](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L30-L94)).

### 6.2. Текстовый разбор, 12 пунктов

| № | Сверка |
|---|---|
| 1 | Инцидент 16.12 исторический. Параметры PSRAM и программный таймер рассматривать раздельно, A34. |
| 2 | Возврат NASEBYA → TELO исправлен, T24. |
| 3 | Повтор снижения на постоянном превышении подтверждён T28. Причина в шуме не доказана. |
| 4 | [SensorManager.h 44](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.h#L44) задаёт 120 000 мс, неизменность сигнала сама по себе не доказывает зависание. Считать отдельно время последнего успешного чтения. |
| 5 | В main сохранилась прежняя работа с RTC, A35. В плане правка значится в сторонней копии. |
| 6 | Длительность паузы между логами по исходникам не устанавливается, нужна монотонная шкала. |
| 7 | Одновременная запись настроек остаётся возможной, A16. |
| 8 | PROCESS_UPDATE_INTERVAL = 100 объявлен ([config.h 70–73](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/config.h#L70-L73)), движок вызывается каждый оборот ([BuhloWar.ino 404](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L404)). Не замедлять весь цикл ради уменьшения затрат на экран. |
| 9 | **Вывод о порядке действий опровергнут** для ручного STOP и VREAC, T1 и T4. Оценка 1–2 с не является гарантией. |
| 10 | Пауза опроса подтверждена. При смене слота возможен выход за 30 с, T10. |
| 11 | Во время вопроса GOLOVY_OK цикл продолжается, T19. |
| 12 | Аппаратная 1-Wire требует измерений. По коду можно подтвердить порядок запросов, но нельзя установить качество проводки или питания. |

### 6.3. FreeBuff по WORK_PLAN.md

| № | Итог сверки | Влияние на решение |
|---|---|---|
| 1 | A06–A08, подтверждено и расширено | Оповещение не устраняет использование −127 и устаревших данных в переходах. |
| 2 | A24, подтверждено | Автор отложил пересмотр формулы. Нужен тест достижимости. |
| 3 | A13, подтверждено | Уточнить свободный диапазон и невозможность однозначно восстановить два значения. |
| 4 | A33, подтверждено | Облачные настройки отложены. Различать сохранение на сервере и применение на плате. |
| 5 | A01–A04, подтверждено и расширено | Одной проверки простоя недостаточно. Первыми исправить повторный STOP и VALVE_CAL. |
| 6 | A20, подтверждено | Нужны также обратный порядок запуска и корректный выход из мастера. Для облака набор команд уже, чем у локального HTTP. |
| 7 | A19, T25 и T34 | Вторая ветка BACK с ввода имеет ту же проблему, что и выход из предупреждения. |
| 8 | A19, T12 | Прямой замер использует прежний выбор. |
| 9 | A22, T27 | Несовместимая комбинация подтверждена. Добавить независимый случай нулевой ёмкости T15. |
| 10 | A12, T13 | Исправить одинаково проверку наличия опоры, отдельно проверять достоверность TSAR. |
| 11 | A30–A31 | Ротация стоит до замка. Дополнительно исправить повторный захват в профилях. |
| 12 | A31 | При исправлении смещения учесть BOM, границу символа и подтверждение доставки. |
| 13 | A16, A32 | Сериализация только commit не решает потерю изменений. |
| 14 | A17 | Нужна единая проверка также при чтении, в LCD и мастере. |
| 15 | A12 | Один адрес подтверждён. По заголовку Adafruit это 0x76. В плане указан 0x77. Сверить установленную библиотеку. |
| 16 | A14–A15, A18 | Решение оставить запасные параметры зафиксировано. Ошибка миграции затрагивает и заполненную память. |
| 17 | A35 | Не считать исправленным до появления в main и двух загрузок с контролем времени. |
| 18 | [BuhloWar.ino 223–224](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L223-L224) | В прежнем плане верно поставлена задача исключить чувствительные данные из диагностики. Значения не воспроизводятся. |
| 19 | [api.php 21–31](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/api.php#L21-L31) [api.php 86](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/api.php#L86) [api.php 189–198](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/api.php#L189-L198) [api.php 377–387](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/api.php#L377-L387) | В параметре grant_type на строке 86 стоит сегмент oauth2. Для этого потока указан oauth в [описании Google](https://developers.google.com/identity/protocols/oauth2/service-account). Отдельные чтение и запись одного файла не обеспечивают атомарного обновления. Пункты защиты оставить в плане. Доставка уведомлений не проверялась. |
| 20 | [AppNetwork.cpp 1447–1488](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1447-L1488) [AppNetwork.cpp 1757–1790](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1757-L1790) | Оставить в плане единые правила допустимого имени при сохранении и чтении профиля. Проверить совместимость ранее сохранённых имён. Операции на сервере не выполнялись. |

Приоритеты, которые я бы изменил относительно плана, — остановка до SD, повторный STOP, доступность остановки из мастера, достоверность датчиков и сохранение результата миграции. Ранее сделанную правку возврата объёма сохранять. Новый дефект A28 устранять на границе между прогонами.

## 7. Протокол независимых проверок

**Условия.** Для C++ использован g++ в режиме C++17. Исходные ProcessEngine.cpp, OutputManager.cpp, preferences.cpp, SensorManager.cpp и SensorAdapter.cpp собраны вместе с настоящими заголовками меню. Для доступа к внутренним состояниям в тестовой единице компиляции открыты private-поля. Подменены часы, GPIO, ЖК-дисплей, I²C, 1-Wire, EEPROM, семафоры, журнал, приёмник строк CSV и генератор отчётов. Генератор фиксировал логический нагрев при вызове и прибавлял 1100 мс модельного времени. Это заданная задержка. Тесты не измеряют быстродействие и не воспроизводят параллельность FreeRTOS. Время и размеры целых хоста отличаются от ESP32.

Каждый сценарий запускался новым процессом. Если не указано иное, использовались четыре отвечающих датчика, управляемый нагрев, нормально закрытый клапан тела, модельная мощность 1000, коррекция 100%, база Стандарта 700, лимит циклов 3, охлаждение 300 с. После START_RECT, update, DIALOG_YES, update проверялся активный выход разгона. Для локализации ряда ветвей этап и показания задавались напрямую. Принудительный вход не доказывает, что такое сочетание всех выходов штатно возникает на этом этапе. Результаты ниже описывают текущее поведение.

| Опыт | Вход и наблюдение |
|---|---|
| T0 / T1 | STOP без CSV отключает команду на update. С CSV на входе генератора нагрев ещё активен. |
| T2 / T3 | Два STOP до update оставили нагрев после ENDED. В VALVE_CAL один STOP оставил исходный этап. |
| T4 / T5 | Превышение TSA дольше модельной минуты при лимите 1 мин привело в отчёт с нагревом. Второй прогон получил 901 с и 2,345 л до округления. |
| T6 / T7 | Пустая и старая память, два чтения. Значения приведены в A14. |
| T8 / T33 | Три варианта порядка сохранения, результаты A13. |
| T9 / T31 / T43 / T45 | Стандарт 700 и показание 500, цикл 100/757. За час расчёт тела 500 мл, головы 0 при активных импульсах. Начальная Шпора 500. |
| T10 / T11 | Последовательная идентификация двух слотов оставила занят первый. При наложении двух тревог остался код TSA при снятом флаге TSA. |
| T12 / T13 / T14 | Запрос замера 2 выбрал 1. Возврат без BME ушёл в финиш. STOP через 150 с охлаждения вернул остаток к 300 с. |
| T15 / T16 | KSS с нулевой ёмкостью не продвинул счётчик. Запрос доли 0,8 при минимуме 100 мс дал 100/100. |
| T17 / T18 | Недоступная царга допустила возврат, при нулевой задержке опорой стало −127. |
| T19 / T20 | За минуту ожидания GOLOVY_OK импульсы сохранились без прироста. Адрес найденного датчика уже записан до ответа, после «Нет» остался в памяти. |
| T21 / T22 | После выхода из слива мастер ещё работал. Ранний ввод 100 мл во время слива изменил поле ёмкости на 800. |
| T23 / T24 | Прогноз голов закончился при половине цели. При нормальном возврате со стабилизации сохранены 777 мл. |
| T25 / T26 | Повтор замера через BACK с ввода дал экран 3 и шаг 4. STOP в простое инициировал финиш и открытие воды. |
| T27 / T28 | Несовместимый KSS прибавил 0,833 мл при закрытом выходе. Устойчивое превышение привело к трём снижениям. |
| T29 / T30 | TEST_BODY принят в GOLOVY. Исчезновение TSA без прежней тревоги не выставило код тревоги за модельные 15 мин. |
| T32 | Сохранение только DIST после fullPwr=false вернуло true при чтении. |
| T34 / T35 | Повтор после малого объёма с LCD дал 3/4, через веб 4/4. |
| T36 / T37 | BACK в GOLOVY_OK не меняет этап. При двойном STOP с активным циклом и открытой водой после 301 с получены ENDED, нагрев и цикл включены, вода выключена. |
| T38 / T39 | STOP при открытой воде в VALVE_CAL не сменил этап. Завершение калибровки при превышении TSA перезапустило отсчёт. |
| T40 / T41 | Потеря TSA после тревоги оставила 120 из 180 с. Восстановление исходно ошибочного чтения при идентификации дало «найден». |
| T42 / T44 | BACK из главного меню мастера перешёл к SET_PW_AS. Прямой вызов резервного emergencyStop оставил опубликованным TELO и флаг в настройках. |

**Матрица маршрутизации, ещё 24 запуска.** Прямой вход в каждый из 12 этапов от WATER_TEST до TELO по порядку [ProcessEngine.h 130–145](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.h#L130-L145). Начальные синтетические условия одинаковые — активная команда нагрева и открытая вода. По одной команде STOP для 11 этапов отключение произошло на ближайшем update, VALVE_CAL остался без перехода. По двум до одного update в 11 случаях получен FINISHING с сохранённой командой нагрева, у VALVE_CAL переход снова отсутствовал. Это проверка маршрутизации. Реальные исходные состояния различаются, особенно у WATER_TEST и BAKSTOP.

**Веб.** Node.js проверил синтаксис трёх встроенных блоков JavaScript и 253 обработчиков из HTML-атрибутов. Повторяющихся статических id в пределах одной страницы не найдено. SVG разобран как XML. Функции syncData и sendCommand взяты непосредственно из обоих файлов, сетевые ответы fetch и отрисовка заменены заглушками. Браузерный рендер не проверялся.

| Опыт | Портретная версия | Альбомная версия |
|---|---|---|
| J1 · пакеты только с safety, порядок 0 → 1 → 2 → 3 → 0 | Коды 0 → 1 → 2 → 3 → 0, текст «АВАРИЯ!» во всех пяти | Коды 0 → 0 → 0 → 0 → 0, текст «Норма» во всех пяти |
| J2 · отправить START_RECT и сразу STOP | Вызов отправки только для START_RECT | Вызов отправки только для START_RECT |

Стенд был временным и не входит в репозиторий. Для повторной проверки важны приведённые входы, последовательность вызовов и наблюдаемые эффекты.

## 8. Карта проверенных участков

В таблице сгруппированы соседние строки по назначению, чтобы при правках можно было найти и писателя, и потребителя данных. Номера относятся только к проверенному срезу. Длина отражает размер исходника. Покрытие исполнения по строкам не измерялось.

| Файл и диапазоны | Что проверялось | Связь |
|---|---|---|
| [BuhloWar.ino 1–699](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/BuhloWar.ino#L1-L699) | 1–139 ресурсы и сброс, 140–219 RTC и сеть, 220–348 облако и запуск, 349–424 очередь, 425–551 экраны и опрос, 552–699 кнопки | A01–A05, A27, A34–A35 |
| [ProcessEngine.cpp 1–2513](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.cpp#L1-L2513) | 1–231 цикл и публикация, 232–391 тревоги и стартовые проверки, 392–764 команды, 765–952 жизненный цикл, 953–1179 DIST, 1180–1294 возврат и импульсы, 1295–1635 головы, 1636–1974 тело и маршрутизация, 1975–2186 финиш и журнал, 2187–2513 экраны и расчёты | A01–A12, A19–A28 |
| [ProcessEngine.h 1–267](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessEngine.h#L1-L267) | 1–86 внешний интерфейс, 87–153 флаги, публикация и этапы, 154–267 накопители, таймеры, обработчики | A01, A23, A28, A32 |
| [ProcessCommon.h 1–308](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ProcessCommon.h#L1-L308) | 1–62 признаки датчиков, 63–164 статус, 165–308 команды, данные и очередь | A06, A10, A32 |
| [common.h 1–40](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/common.h#L1-L40) | Состояния приложения, тип процесса и общие примитивы синхронизации | A16, A27 |
| [config.h 1–110](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/config.h#L1-L110) | 1–65 пины и устройства, 66–110 интервалы, журнал и лимиты | A12, A29, A34 |
| [OutputManager.cpp 1–441](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.cpp#L1-L441) | 1–123 начальные состояния и нагрев, 124–230 исполнительные устройства, 231–349 циклы и остановка, 350–441 обслуживание и полярность | A01–A03, A09, A32 |
| [OutputManager.h 1–136](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/OutputManager.h#L1-L136) | Публичные команды, слой логического состояния, переменные и таймеры | A32 |
| [SensorManager.cpp 1–385](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.cpp#L1-L385) | 1–95 фильтр, 96–181 опрос, 182–315 поиск, 316–385 отмена, запись и доступ | A06–A08, A18 |
| [SensorManager.h 1–189](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorManager.h#L1-L189) | Таймауты, буфер медианы, состояние общего сканирования и слотов | A07–A08 |
| [SensorAdapter.cpp 1–323](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorAdapter.cpp#L1-L323) | 1–119 начало и повтор BME, 120–248 преобразование, 249–323 диагностика и производные величины | A06, A12 |
| [SensorAdapter.h 1–76](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SensorAdapter.h#L1-L76) | Интервалы, структура данных, интерфейс чтения | A06, A32 |
| [preferences.cpp 1–626](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.cpp#L1-L626) | 1–63 таблицы, 64–177 форматы, 178–326 чтение, 327–480 варианты записи, 481–570 копирование и состояние, 571–626 обратные преобразования | A13–A18 |
| [preferences.h 1–274](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/preferences.h#L1-L274) | 1–95 карта памяти, 96–218 структура и исходные значения, 219–274 методы | A13–A18 |
| [ValveCalMenu.h 1–771](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ValveCalMenu.h#L1-L771) | 1–227 автомат и расчёт, 228–419 экраны, 420–588 кнопки, 589–644 завершение, 645–771 веб | A02, A19–A21, A27 |
| [SetPwAsMenu.h 1–147](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SetPwAsMenu.h#L1-L147) | Экран мощности и объёма, ввод, пределы и сохранение | A16–A17 |
| [menu_main.h 1–192](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_main.h#L1-L192) | Выбор, прокрутка, доступность во время процесса | A07, A27 |
| [menu_dist.h 1–280](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_dist.h#L1-L280) | Экраны DIST, выбор, вода, смена тары, старт и остановка | A05, A27 |
| [menu_dist_setup.h 1–219](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_dist_setup.h#L1-L219) | Пределы, соответствие полей LCD, изменения и выход | A15, A17 |
| [menu_rect.h 1–241](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_rect.h#L1-L241) | Диалоги RECT, переадресация ввода и обновление экрана | A02, A05, A27 |
| [menu_rect_setup.h 1–267](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_rect_setup.h#L1-L267) | Дискретные и дробные значения, выбор типа клапана, пределы, запись | A17, A22 |
| [menu_sensors.h 1–157](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_sensors.h#L1-L157) | Статус привязки, старт, отмена, таймаут, перерисовка | A07–A08 |
| [menu_settings.h 1–195](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/menu_settings.h#L1-L195) | Системные параметры и полное сохранение | A13, A17 |
| [AppNetwork.cpp 1–1973](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.cpp#L1-L1973) | 1–285 веб и сеть, 286–636 восстановление, 637–898 статус и облако, 899–1202 команды и настройки, 1203–1400 время и конфигурация, 1401–1637 профили, 1638–1756 файлы, 1757–1973 применение профиля и расчёт | A04, A10–A11, A16–A17, A21, A30–A33 |
| [AppNetwork.h 1–128](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/AppNetwork.h#L1-L128) | Владение сервером, признаки готовности, сетевой режим, позиция журнала | A31–A33 |
| [CloudManager.h 1–505](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/CloudManager.h#L1-L505) | 1–147 отправка и команды, 148–279 обработка ответа, 280–378 планирование, 379–505 очереди и подписки | A31, A33 |
| [api.php 1–414](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/api.php#L1-L414) | Формат обмена, отправка уведомлений, 189–315 телеметрия и команды, 316–414 события, настройки и журнал | A10, A33, FreeBuff №19 |
| [SDLogger.h 1–397](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/SDLogger.h#L1-L397) | 1–149 захват, запись, 150–287 чтение, 288–342 передача порциями, 343–397 даты и ротация | A03, A30–A31 |
| [TelemetryLogger.cpp 1–219](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/TelemetryLogger.cpp#L1-L219) | 1–84 создание, 85–132 запись и закрытие, 133–219 имена и ротация | A28–A29 |
| [TelemetryLogger.h 1–90](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/TelemetryLogger.h#L1-L90) | Поля выборки, единицы, сохранение пути после завершения | A28 |
| [ReportGenerator.cpp 1–654](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ReportGenerator.cpp#L1-L654) | 1–230 разбор и единицы, 231–367 два прохода, 368–494 запись и графики, 495–654 HTML и итог | A03, A28–A29 |
| [ReportGenerator.h 1–97](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/ReportGenerator.h#L1-L97) | Сводка, диапазоны осей и состояние выходного файла | A29 |
| [index.html 1–2553](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index.html#L1-L2553) | 1–917 стили и формы, 918–1276 синхронизация, 1277–1737 индикация, 1738–2210 диалоги и сохранение, 2211–2553 расчёт, профили, мастер | A04, A10–A11, A21, A33 |
| [index_landscape_knob.html 1–4319](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L1-L4319) | 1–2254 стили и формы, 2255–2758 события и отчёты, 2759–3404 данные и графика, 3405–3928 управление и калибровка, 3929–4319 инженерные параметры и схема | A04, A10–A11, A17, A21, A28 |
| [help.html 1–342](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/help.html#L1-L342) | Краткая справка, кнопки и описание остановки | A05 |
| [favicon_v2.svg 1–68](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/favicon_v2.svg#L1-L68) | Синтаксическая целостность XML значка | Ошибок разбора нет |

**Комплектность веб-части.** [index.html 9–10](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index.html#L9-L10) [index_landscape_knob.html 8](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/index_landscape_knob.html#L8) [help.html 7–8](https://github.com/Vlad-alco/BuhloWar/blob/ff7c2491e1365a1bced0d5acd574fcd8468f8fdd/help.html#L7-L8) ссылаются на локальные ресурсы js/lucide.js и js/tailwindcss.js. В дереве этой версии таких файлов нет. Это не доказывает их отсутствие на имеющейся SD. При подготовке чистой карты по репозиторию проверить оформление и пиктограммы без интернета. В инструкции развёртывания указать источники и версии зависимостей.

## 9. Предлагаемый порядок приёмки

| Очередь | Что объединить в одну проверяемую правку | Критерий готовности |
|---|---|---|
| 1 | A01–A05, A20. Остановка, таймеры тестов и интерфейс | Для каждой стадии один, два и повторный отложенный STOP. На стенде снять фактические сигналы, включая контактор и циклы, при отказе SD. Повтор не меняет момент завершения. Справка совпадает с кнопками. |
| 2 | A06–A12. Достоверность измерений, поиск и тревоги | При недоступном канале нет захвата опоры и ложного подтверждения нормализации. Нет бесконечной паузы. Устройство, веб и облако согласованы при 0 → TSA → BOX → VREAC → 0. |
| 3 | A13–A18. Память и настройки | Копии старых конфигураций, пустая память, две загрузки и все способы сохранения. Каждое поле сохраняется независимо. Неизвестные старые значения явно отмечены. |
| 4 | A19–A27. Мастер и учёт | Три варианта клапана, повтор и отмена на каждом шаге, нулевые данные, Стандарт и Шпора с разными базами, лимиты и возврат. Отдельно согласована цель каждого счётчика. |
| 5 | A28–A33. Отчёт и доставка | Два прогона без перезапуска, смешанная папка, занятая карта, обрыв связи и запоздалый ответ. Обрыв чтения виден в результате. |
| 6 | A34–A35. Подтверждение на конкретной плате | До допуска к нагрузке сверены ревизия, разводка, параметры сборки и поведение с момента подачи питания. Два запуска с сетью и без, зафиксированы метки времени и коды возврата. |

Сохранить разделение сети и движка, центральный OutputManager и телеметрию. Основная проблема проявляется на границах между этими частями. Сначала определить, какой модуль подтверждает выполнение действия, и проверить наблюдаемый результат на каждом переходе. Вопросы, меняющие технологический процесс, оставить на отдельное решение автора.
