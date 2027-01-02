<?php
/**
 * BuhloWar IoT Backend API
 * Receives telemetry from ESP32 and serves commands and push notifications
 */

header('Access-Control-Allow-Origin: *');
header('Access-Control-Allow-Methods: GET, POST, OPTIONS');
header('Access-Control-Allow-Headers: Content-Type, Authorization');
header('Content-Type: application/json');

// А33. Закрытый каталог задаётся хостингом. Пути из HTTP-запроса не принимаем.
function bw33PrivateDir() {
    $path = getenv('BUHLOWAR_PRIVATE_DIR');
    $dir = $path ? realpath($path) : false;
    $root = !empty($_SERVER['DOCUMENT_ROOT']) ? realpath($_SERVER['DOCUMENT_ROOT']) : false;
    if (!$dir || !$root || !is_dir($dir)) return false;
    foreach ([$root, __DIR__] as $public) {
        if (stripos($dir.DIRECTORY_SEPARATOR, rtrim($public,DIRECTORY_SEPARATOR).DIRECTORY_SEPARATOR) === 0)
            return false;
    }
    return $dir;
}

function bw33PrivateKey() {
    $dir = bw33PrivateDir();
    if (!$dir) return '';
    $path = $dir.'/operator.key';
    if (!is_file($path) || is_link($path)) return '';
    $key = @file_get_contents($path);
    return $key === false ? '' : trim($key);
}

// А33. Пути берём из того же закрытого каталога, что и ключ.
// Без каталога ключ пуст, checkApiKey отклонит запрос до чтения файлов.
$privateDir = bw33PrivateDir();
// Config
$config = [
    'db_file' => $privateDir . '/buhlo_data.json',
    'commands_file' => $privateDir . '/buhlo_commands.json',
    'devices_file' => dirname(__FILE__) . '/buhlo_devices.json',
    'api_key' => bw33PrivateKey(),
    'service_account_file' => dirname(__FILE__) . '/buhlowar-a93cd-firebase-adminsdk-fbsvc-f8247fff19.json'
];

function readJson($file) {
    if (!file_exists($file)) return [];
    $content = file_get_contents($file);
    return json_decode($content, true) ?: [];
}

function writeJson($file, $data) {
    // Этап 5 (C4): LOCK_EX — эксклюзивная блокировка файла. Одновременная
    // запись двух запросов (телеметрия + сохранение настроек) могла
    // перемешать содержимое и повредить JSON-файл данных.
    file_put_contents($file, json_encode($data, JSON_PRETTY_PRINT), LOCK_EX);
}

// === Этап 5 (C4): ПРОВЕРКА API-КЛЮЧА ===
// Как было: ключ объявлялся в $config, но НИКОГДА не проверялся — любой,
// кто знал адрес api.php, мог отправить поддельную телеметрию, стереть
// команды или зарегистрировать свои push-устройства.
// ESP32 отправляет заголовок "Authorization: Bearer <ключ>" во ВСЕХ своих
// запросах (см. CloudManager), поэтому защищаем все изменяющие состояние
// и командные эндпоинты. Открытыми остаются только чтение статуса/логов
// для дашборда.
function checkApiKey($config) {
    if (($config['api_key'] ?? '') === '') {
        http_response_code(503);
        echo json_encode(['error'=>'Operator key unavailable']);
        exit;
    }
    $auth = $_SERVER['HTTP_AUTHORIZATION'] ?? '';
    // Некоторые хостинги не отдают Authorization в $_SERVER — пробуем apache_request_headers
    if ($auth === '' && function_exists('apache_request_headers')) {
        $headers = array_change_key_case(apache_request_headers() ?: [], CASE_LOWER);
        $auth = $headers['authorization'] ?? '';
    }
    if (preg_match('/^Bearer\\s+(.+)$/i', trim($auth), $m)
        && hash_equals($config['api_key'], trim($m[1]))) {
        return; // Ключ верный
    }
    http_response_code(401);
    echo json_encode(['error' => 'Unauthorized']);
    exit;
}

// Get OAuth2 access token from Service Account
function getAccessToken($serviceAccountFile) {
    $credentials = json_decode(file_get_contents($serviceAccountFile), true);
    
    $jwtHeader = base64_encode(json_encode(['alg' => 'RS256', 'typ' => 'JWT']));
    
    $now = time();
    $jwtClaims = base64_encode(json_encode([
        'iss' => $credentials['client_email'],
        'scope' => 'https://www.googleapis.com/auth/firebase.messaging',
        'aud' => $credentials['token_uri'],
        'iat' => $now,
        'exp' => $now + 3600
    ]));
    
    $privateKey = $credentials['private_key'];
    
    // Sign with RSA SHA256
    $signature = '';
    $data = "$jwtHeader.$jwtClaims";
    openssl_sign($data, $signature, $privateKey, OPENSSL_ALGO_SHA256);
    $jwt = "$data." . base64_encode($signature);
    
    // Exchange JWT for access token
    $ch = curl_init($credentials['token_uri']);
    curl_setopt($ch, CURLOPT_POST, true);
    curl_setopt($ch, CURLOPT_RETURNTRANSFER, true);
    curl_setopt($ch, CURLOPT_POSTFIELDS, http_build_query([
        'grant_type' => 'urn:ietf:params:oauth2:grant-type:jwt-bearer',
        'assertion' => $jwt
    ]));
    curl_setopt($ch, CURLOPT_SSL_VERIFYPEER, true);
    
    $response = curl_exec($ch);
    if ($response === false) {
        // Этап 5: без лога ошибки проверить SSL было невозможно
        error_log('OAuth token: curl error: ' . curl_error($ch));
    }
    curl_close($ch);  // Этап 5: ресурс не освобождался (утечка при частых запросах)
    $result = json_decode($response, true);
    
    return $result['access_token'] ?? null;
}

// Send FCM notification using HTTP v1 API
function sendFCMNotification($accessToken, $token, $title, $body, $type = 'info') {
    $fcmUrl = 'https://fcm.googleapis.com/v1/projects/buhlowar-a93cd/messages:send';
    
    $message = [
        'message' => [
            'token' => $token,
            'notification' => [
                'title' => $title,
                'body' => $body
            ],
            'android' => [
                'priority' => $type === 'emergency' ? 'high' : 'normal',
                'notification' => [
                    'channel_id' => 'buhlowar_alerts',
                    'priority' => $type === 'emergency' ? 'max' : 'high',
                    'default_sound' => true,
                    'notification_priority' => $type === 'emergency' ? 'PRIORITY_MAX' : 'PRIORITY_HIGH'
                ]
            ],
            'data' => [
                'type' => $type,
                'title' => $title,
                'body' => $body,
                'timestamp' => (string)time()
            ]
        ]
    ];
    
    $headers = [
        'Authorization: Bearer ' . $accessToken,
        'Content-Type: application/json'
    ];
    
    $ch = curl_init($fcmUrl);
    curl_setopt($ch, CURLOPT_POST, true);
    curl_setopt($ch, CURLOPT_HTTPHEADER, $headers);
    curl_setopt($ch, CURLOPT_RETURNTRANSFER, true);
    curl_setopt($ch, CURLOPT_POSTFIELDS, json_encode($message));
    curl_setopt($ch, CURLOPT_SSL_VERIFYPEER, true);  // Этап 5: проверка сертификата (MITM мог перехватить ключ FCM)
    
    $response = curl_exec($ch);
    $httpCode = curl_getinfo($ch, CURLINFO_HTTP_CODE);
    if ($response === false) {
        error_log('FCM send: curl error: ' . curl_error($ch));
    }
    curl_close($ch);
    
    return $httpCode === 200;
}

// Broadcast to all registered devices
function broadcastNotification($title, $body, $type = 'info') {
    global $config;
    
    if (!file_exists($config['service_account_file'])) {
        error_log("FCM: Service account file not found");
        return 0;
    }
    
    $accessToken = getAccessToken($config['service_account_file']);
    if (!$accessToken) {
        error_log("FCM: Failed to get access token");
        return 0;
    }
    
    $devices = readJson($config['devices_file']);
    $tokens = $devices['tokens'] ?? [];
    
    $sent = 0;
    foreach ($tokens as $token) {
        if (sendFCMNotification($accessToken, $token, $title, $body, $type)) {
            $sent++;
        }
    }
    
    return $sent;
}

if ($_SERVER['REQUEST_METHOD'] === 'OPTIONS') {
    http_response_code(200);
    exit;
}

$method = $_SERVER['REQUEST_METHOD'];

// А31. Журнал и подтверждённая позиция меняются одним переименованием.
// Файлы состояния закрыты от прямого вывода PHP, исходный журнал сохраняем отдельно.
function bw31Read($path) {
    $guard = "<?php exit; ?>\n";
    $raw = @file_get_contents($path);
    if ($raw === false || substr($raw, 0, strlen($guard)) !== $guard) return null;
    return json_decode(substr($raw, strlen($guard)), true);
}

function bw31Store($path, $value) {
    $json = json_encode($value, JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES);
    if ($json === false) return false;
    $raw = "<?php exit; ?>\n" . $json;
    $tmp = $path . '.new.php';
    if (@file_put_contents($tmp, $raw, LOCK_EX) !== strlen($raw) ||
        @file_get_contents($tmp) !== $raw || !@rename($tmp, $path)) {
        @unlink($tmp);
        return false;
    }
    return true;
}

// В неполной строке могут остаться байты многобайтового символа.
// До перевода строки храним их без преобразования, в окно журнала не выводим.
function bw31Line(&$state, $bytes, $finish) {
    $raw = base64_decode($state['tail'], true) . $bytes;
    $end = strrpos($raw, "\n");
    if ($finish && $raw !== '' && substr($raw, -1) !== "\n") {
        $raw .= "\n";
        $end = strlen($raw)-1;
    }
    $lines = $end === false ? '' : substr($raw, 0, $end+1);
    $tail = substr($raw, strlen($lines));
    if (strlen($tail) > 102400) {
        $lines .= "[SD] Пропуск: строка больше окна журнала\n";
        $tail = '';
        $state['skip'] = true;
    }
    $state['tail'] = base64_encode($tail);
    if (!preg_match('//u', $lines)) {
        $good = '';
        foreach (explode("\n", rtrim($lines, "\n")) as $line)
            $good .= (preg_match('//u', $line) ? $line : '[SD] Пропуск: испорчена строка') . "\n";
        $lines = $good;
    }
    $state['text'] .= $lines;
    if (strlen($state['text']) > 102400) {
        // Отбрасываем старые строки целиком, даже если граница попала на кириллицу.
        $cut = strpos($state['text'], "\n", strlen($state['text'])-81920-1);
        $state['text'] = substr($state['text'], $cut+1);
        if ($state['text'] === '') {
            $last = strrpos(rtrim($lines, "\n"), "\n");
            $whole = $last === false ? $lines : substr($lines, $last+1);
            $state['text'] = strlen($whole)<=102400 ? $whole : "[SD] Пропуск: строка больше окна журнала\n";
        }
    }
}

function bw31Receive($dir, $block, $legacy = '') {
    $file = $dir . '/bw31_state.php';
    $old = $dir . '/buhlo_cloud.log';
    $lock = @fopen($dir . '/bw31.lock', 'c');
    if (!$lock) return null;
    try {
        if (!flock($lock, LOCK_EX | LOCK_NB)) return null;
        // До первого обращения новой платы поддерживаем прежний формат.
        if ($block === null) {
            if ($legacy !== '' && !file_exists($file)) {
                $text = @file_get_contents($old);
                if ($text === false && file_exists($old)) return null;
                $s = ['text'=>(string)$text, 'tail'=>''];
                bw31Line($s, str_replace('\\n', "\n", $legacy), true);
                if (@file_put_contents($old.'.tmp', $s['text'], LOCK_EX) === strlen($s['text']))
                    @rename($old.'.tmp', $old);
            }
            return null;
        }
        if (!is_array($block)) return null;
        if (!file_exists($file)) {
            // Лишь явный запрос позиции начинает переход. Старый файл не очищаем.
            if ($block !== ['hello'=>1]) return null;
            $archive = $dir . '/bw31_before.php';
            if (file_exists($old)) {
                $bytes = @file_get_contents($old);
                if ($bytes === false) return null;
                $backup = ['bytes'=>base64_encode($bytes)];
                if (!file_exists($archive) && !bw31Store($archive, $backup)) return null;
                if (bw31Read($archive) !== $backup) return null;
            }
            $s = ['cursor'=>'0:0','text'=>'','tail'=>'','skip'=>false];
            if (!bw31Store($file, $s)) return null;
        } else {
            $s = bw31Read($file);
            if (!isset($s['cursor'], $s['text'], $s['tail'], $s['skip'])) return null;
        }
        // Об отказе SD сообщаем один раз, не продвигая позицию чтения.
        if (isset($block['unavailable']) || isset($block['available'])) {
            $offline=isset($block['unavailable']);
            if (($s['offline'] ?? false)!==$offline) {
                $s['offline']=$offline;
                if (!bw31Store($file,$s)) return null;
            }
            return $s['cursor'];
        }
        // Повтор после потери ответа и восстановление после перезагрузки.
        if (($block['from'] ?? null) !== $s['cursor']) return $s['cursor'];
        $id = $block['to'] ?? '';
        if (!is_string($id) || !preg_match('/^([1-9][0-9]{0,9}):([0-9]{1,10})$/D', $id, $m)) return null;
        [$prev,$pos] = array_map('intval', explode(':', $s['cursor']));
        $gen = (int)$m[1];
        $end = (int)$m[2];
        if ($gen < $prev || ($gen === $prev && $end <= $pos)) return null;
        $data = $block['data'] ?? null;
        if (!is_string($data) || strlen($data)>2732) return null;
        $bytes = base64_decode($data,true);
        if ($bytes === false || strlen($bytes)>2048 || strlen($bytes)!==$end-($gen===$prev?$pos:0)) return null;
        if ($gen !== $prev) {
            bw31Line($s,'',true);
            $s['skip']=false;
            if ($prev && $gen>$prev+1) bw31Line($s,"[SD] Пропуск: архив недоступен\n",true);
            if (substr($bytes,0,3)==="\xEF\xBB\xBF") $bytes=substr($bytes,3);
        }
        if ($s['skip']) {
            $break=strpos($bytes,"\n");
            if ($break!==false) $s['skip']=false;
            $bytes=$break===false?'':substr($bytes,$break+1);
        }
        bw31Line($s,$bytes,false);
        $s['offline']=false;
        $s['cursor']=$id;
        return bw31Store($file,$s) ? $id : null;
    } finally {
        fclose($lock);
    }
}

// ========== TELEMETRY ==========
if (isset($_GET['telemetry']) && $method === 'POST') {
    checkApiKey($config);  // Этап 5: защита от поддельной телеметрии
    $input = file_get_contents('php://input');
    $data = json_decode($input, true);
    
    if ($data) {
        $telemetry = readJson($config['db_file']);
        $block=$data['log31'] ?? null;
        $legacy=$data['new_logs'] ?? '';
        unset($data['log31'],$data['new_logs']);
        $telemetry['last_update'] = time();
        // А33.4. Сеанс определяет плата при включении обмена. Это не ключ доступа.
        $data['cloudSession'] = bw33Session($_GET['session'] ?? null);
        $telemetry['data'] = normalizeSafety($data);
        writeJson($config['db_file'], $telemetry);
        
        // Подтверждение журнала отдельно от статуса самой телеметрии.
        $answer=['success'=>true,'timestamp'=>time()];
        if ($block !== null || $legacy !== '') {
            $ack=bw31Receive($privateDir, $block, $legacy);
            if ($ack!==null) {
                $answer['log31']=$ack;
                if (isset($block['available'])) $answer['available31']=true;
            }
        }
        echo json_encode($answer);
    } else {
        http_response_code(400);
        echo json_encode(['error' => 'Invalid JSON']);
    }
    exit;
}

// ========== SEND PUSH ==========
if (isset($_GET['push']) && $method === 'POST') {
    checkApiKey($config);  // Этап 5: пуш-рассылка не должна быть общедоступной
    $input = file_get_contents('php://input');
    $data = json_decode($input, true);
    
    $title = $data['title'] ?? 'BuhloWar';
    $body = $data['body'] ?? '';
    $type = $data['type'] ?? 'info';
    
    $sent = broadcastNotification($title, $body, $type);
    
    echo json_encode(['success' => true, 'sent' => $sent]);
    exit;
}

// ========== REGISTER FCM TOKEN ==========
if (isset($_GET['register_device']) && $method === 'POST') {
    checkApiKey($config);  // Этап 5: нельзя позволять кому угодно добавлять устройства
    $input = file_get_contents('php://input');
    $data = json_decode($input, true);
    
    $token = $data['fcm_token'] ?? '';
    if (empty($token)) {
        http_response_code(400);
        echo json_encode(['error' => 'Token required']);
        exit;
    }
    
    $devices = readJson($config['devices_file']);
    if (!isset($devices['tokens'])) {
        $devices['tokens'] = [];
    }
    
    if (!in_array($token, $devices['tokens'])) {
        $devices['tokens'][] = $token;
        writeJson($config['devices_file'], $devices);
    }
    
    echo json_encode(['success' => true, 'registered' => true]);
    exit;
}

// ========== GET COMMANDS ==========
// А04/А33. Состояние очереди нового протокола. Время в миллисекундах задаёт сервер.
// Ответ доступен десять минут от первого итога. Чтение и повтор его не продлевают.
function bw33Prune(&$q, $now) {
    foreach ($q['done'] ?? [] as $id=>$row) {
        if ($now >= $row['at'] + 600000) unset($q['done'][$id]);
    }
}

// Переносим только существующее ожидание. Поздний ответ не создаёт команду заново.
function bw33Finish(&$q, $session, $id, $result, $now) {
    $row = $q['pending'][$id] ?? $q['done'][$id] ?? null;
    if (!$row || $row['session'] !== $session) return false;
    if (isset($q['done'][$id])) return $row['result'] === $result;
    unset($q['pending'][$id]);
    $q['done'][$id] = ['session'=>$session, 'at'=>$now, 'result'=>$result];
    return true;
}

// Неизвестный номер и чужой сеанс не подтверждают ни успех, ни отказ.
function bw33Result($q, $session, $id, $now) {
    $row = $q['done'][$id] ?? null;
    if ($row && $row['session'] === $session && $now >= $row['at'] && $now < $row['at'] + 600000)
        return ['state'=>'done', 'result'=>$row['result']];
    if (($q['pending'][$id]['session'] ?? null) === $session)
        return ['state'=>'pending'];
    return ['state'=>'unknown'];
}

// Один писатель от чтения до замены файла. При сбое сохраняем прежний файл.
// Каталог закрытый, на одном диске. Повреждение не выдаём за пустую очередь.
function bw33Transaction($file, $change) {
    $lock = @fopen($file.'.lock', 'c');
    if (!$lock) throw new RuntimeException('queue unavailable');
    $tmp = $file.'.new';
    try {
        if (!flock($lock, LOCK_EX)) throw new RuntimeException('queue busy');
        clearstatcache(true, $file);
        $q = ['pending'=>[], 'done'=>[]];
        if (file_exists($file)) {
            $raw = @file_get_contents($file);
            $q = $raw === false ? null : json_decode($raw, true);
            if (!is_array($q['pending'] ?? null) || !is_array($q['done'] ?? null))
                throw new RuntimeException('queue damaged');
        }
        $before = $q;
        $now = (int)floor(microtime(true)*1000);
        bw33Prune($q, $now);
        $reply = $change($q, $now);
        if ($q !== $before) {
            $data = json_encode($q);
            if ($data === false || @file_put_contents($tmp, $data) !== strlen($data) ||
                !@rename($tmp, $file)) {
                @unlink($tmp);
                throw new RuntimeException('queue write failed');
            }
        }
        return $reply;
    } finally {
        fclose($lock);
    }
}

// А33.1. Вызывается внутри bw33Transaction после проверки доступа и снимка.
// На один сеанс допускается только один неразрешённый пуск, в том числе после выдачи.
function bw33WaitingStart($q, $session) {
    foreach ($q['pending'] as $id=>$row) {
        if ($row['session'] === $session &&
            in_array($row['command'], ['START_RECT','START_DIST'], true))
            return ['id'=>$id, 'command'=>$row['command']];
    }
    return null;
}

function bw33StartRequest(&$q, $session, $id, $cmd, $context, $until, $now) {
    if (!is_string($id) || !preg_match('/^[0-9a-f]{24}$/D', $id) ||
        !in_array($cmd, ['START_RECT','START_DIST'], true)) return 'invalid';
    if (isset($q['done'][$id])) return 'closed';
    $start = bw33WaitingStart($q, $session);
    if ($start) return $start['id'] === $id && $start['command'] === $cmd &&
        $q['pending'][$id]['context'] === $context ? 'pending' : 'busy';
    if (isset($q['pending'][$id])) return 'conflict';
    if ($until <= $now || $until > $now + 15000) return 'expired';
    $q['pending'][$id] = ['session'=>$session, 'command'=>$cmd, 'context'=>$context,
        'until'=>$until, 'issued'=>false];
    return 'pending';
}

// Выдачу отмечаем до отправки ответа. При его потере нельзя гарантировать отмену.
function bw33OfferStart(&$q, $session, $now) {
    $start = bw33WaitingStart($q, $session);
    if (!$start) return null;
    $id = $start['id'];
    $row = $q['pending'][$id];
    if (isset($row['stopId'])) return null;
    if ($now >= $row['until']) {
        if (!$row['issued']) bw33Finish($q, $session, $id, 'expired', $now);
        return null;
    }
    $q['pending'][$id]['issued'] = true;
    return $start + ['context'=>$row['context'], 'remaining'=>$row['until']-$now];
}

// СТОП привязан к показанному номеру. Не переносим его на следующий запуск.
function bw33StopStart(&$q, $session, $target, $stop, $now) {
    if (!is_string($stop) || !preg_match('/^[0-9a-f]{24}$/D', $stop) ||
        !is_string($target) || $target === $stop) return 'invalid';
    if (isset($q['done'][$stop])) return 'closed';
    $start = bw33WaitingStart($q, $session);
    if (!$start || $start['id'] !== $target) return 'check-result';
    $row = $q['pending'][$target];
    if (isset($row['stopId'])) return $row['stopId'] === $stop ? 'pending' : 'already-stopping';
    if (isset($q['pending'][$stop])) return 'conflict';
    $q['pending'][$stop] = ['session'=>$session, 'command'=>'STOP',
        'startId'=>$target];
    if (!$row['issued']) {
        bw33Finish($q, $session, $target, 'cancelled', $now);
        bw33Finish($q, $session, $stop, 'start-cancelled', $now);
        return 'start-cancelled';
    }
    $q['pending'][$target]['stopId'] = $stop;
    return 'pending';
}

function bw33Session($value) {
    return is_string($value) && preg_match('/^[0-9a-f]{16}$/D', $value) ? $value : '';
}

// А33.1. Допускаем только операции процесса. Ответ датчика содержит включение и вопрос.
function bw33Allowed($cmd) {
    return is_string($cmd) && (in_array($cmd, [
        'START_DIST','START_RECT','STOP','NEXT_STAGE','DIALOG_YES','DIALOG_NO','YES','NO'
    ], true) || preg_match('/^SENSOR_(CONTINUE|FINISH):[0-9a-f]{16}:[1-9][0-9]{0,9}$/D', $cmd));
}

// Старая очередь и новые сеансы не смешиваются. Без свежего снимка отказ.
function bw33Matches($telemetry, $session) {
    return $session !== '' && $session === ($telemetry['data']['cloudSession'] ?? '');
}

// А33. Чтение ожидания и отмена только для браузера с ключом.
// До настройки закрытого каталога новый протокол не включается.
if (isset($_GET['stopStart33']) || isset($_GET['shared33'])) {
    checkApiKey($config);
    header('Cache-Control: no-store');
    $dir = $privateDir;
    if (!$dir) {
        http_response_code(503);
        echo json_encode(['error'=>'Private storage unavailable']);
        exit;
    }
    $cancel = isset($_GET['stopStart33']);
    $req = $cancel ? json_decode(file_get_contents('php://input'),true) : [];
    if (($cancel && ($method !== 'POST' || ($req['cmd'] ?? '') !== 'STOP')) ||
        (!$cancel && $method !== 'GET')) {
        http_response_code(400);
        echo json_encode(['error'=>'Bad request']);
        exit;
    }
    try {
        $reply = bw33Transaction($dir.'/queue33.json', function(&$q,$now) use ($config,$cancel,$req) {
            $t = readJson($config['db_file']);
            $s = bw33Session($t['data']['cloudSession'] ?? null);
            if ($cancel) {
                if (!$s || ($req['session'] ?? null) !== $s) return ['state'=>'session-changed'];
                $id = $req['id'] ?? null;
                $target = $req['startId'] ?? null;
                $state = bw33StopStart($q,$s,$target,$id,$now);
                return ['id'=>$id,'startId'=>$target,'state'=>$state];
            }
            $last = $t['last_update'] ?? 0;
            return ['connected'=>$last && time()-$last<300,'last_update'=>$last,
                'age'=>$last ? time()-$last : null, 'data'=>normalizeSafety($t['data'] ?? null),
                'pendingStart79'=>$s ? bw33WaitingStart($q,$s) : null];
        });
        echo json_encode($reply);
    } catch (RuntimeException $e) {
        http_response_code(503);
        echo json_encode(['error'=>'Queue unavailable']);
    }
    exit;
}

if (isset($_GET['commands33'])) {
    checkApiKey($config);
    $session = bw33Session($_GET['commands33']);
    if (!bw33Matches(readJson($config['db_file']), $session)) {
        http_response_code(409);
        echo json_encode(['error'=>'Session changed']);
        exit;
    }
    $commands = readJson($config['commands_file']);
    $items = [];
    foreach (($commands['pending'] ?? []) as $item) {
        if (($item['session'] ?? '') === $session && bw33Allowed($item['command'] ?? null))
            $items[] = $item;
    }
    $commands['pending'] = [];
    writeJson($config['commands_file'], $commands);
    echo json_encode(['session'=>$session, 'commands'=>$items, 'timestamp'=>time()]);
    exit;
}

if (isset($_GET['commands'])) {
    checkApiKey($config);  // Этап 5: команды читает только ESP32 (он всегда с ключом)
    $commands = readJson($config['commands_file']);
    // Старое ПО не должно забрать или удалить команды нового сеанса.
    if (!empty(readJson($config['db_file'])['data']['cloudSession'])) {
        http_response_code(409);
        echo json_encode(['error'=>'Session required']);
        exit;
    }
    $pending = array_values(array_filter($commands['pending'] ?? [], static fn($c)=>empty($c['session']) && bw33Allowed($c['command'] ?? null)));
    $commands['pending'] = [];
    writeJson($config['commands_file'], $commands);
    echo json_encode(['commands' => $pending, 'timestamp' => time()]);
    exit;
}

// ========== GET STATUS ==========
if (isset($_GET['status'])) {
    // Старый адрес не должен обходить защиту общего статуса.
    checkApiKey($config);
    header('Cache-Control: no-store');
    $telemetry = readJson($config['db_file']);
    $connected = isset($telemetry['last_update']) && 
                 (time() - $telemetry['last_update']) < 300;
    
    echo json_encode([
        'connected' => $connected,
        'last_update' => $telemetry['last_update'] ?? 0,
        'age' => $connected ? time() - $telemetry['last_update'] : null,
        'data' => normalizeSafety($telemetry['data'] ?? null)
    ]);
    exit;
}

// ========== POST COMMAND ==========
if (isset($_GET['cmd']) && $method === 'POST') {
    checkApiKey($config);  // Этап 5: очередь команд управляет клапанами — защита обязательна
    $session = bw33Session($_GET['session'] ?? null);
    $state = readJson($config['db_file']);
    if ((isset($_GET['session']) || !empty($state['data']['cloudSession'])) && !bw33Matches($state, $session)) {
        http_response_code(409);
        echo json_encode(['error'=>'Session changed']);
        exit;
    }
    $cmd = $_GET['cmd'];
    // Отказ до записи, в том числе при прямом обращении старого клиента.
    if (!bw33Allowed($cmd)) {
        http_response_code(400);
        echo json_encode(['error'=>'Unsupported cloud command']);
        exit;
    }
    $params = isset($_GET['params']) ? json_decode($_GET['params'], true) : [];
    
    $commands = readJson($config['commands_file']);
    $commands['pending'][] = [
        'command' => $cmd,
        'session' => $session,
        'params' => $params,
        'timestamp' => time()
    ];
    writeJson($config['commands_file'], $commands);
    echo json_encode(['success' => true, 'queued' => count($commands['pending'])]);
    exit;
}

// А10. Старые контроллеры передавали только safety с обратным порядком TSA и BOX.
// Неизвестный явный код не подменяем прежним значением или нормой.
function normalizeSafety($data) {
    if (!is_array($data)) return $data;
    $code = null;
    if (array_key_exists('safety_code', $data)) {
        $raw = $data['safety_code'];
        if (is_int($raw) && $raw >= 0 && $raw <= 3) $code = $raw;
    } else {
        $old = $data['safety'] ?? null;
        if (is_int($old)) $code = [0, 2, 1, 3][$old] ?? null;
    }
    $data['safety_code'] = $code;
    $data['safety'] = $code;
    $data['safety_text'] = $code === null ? 'Статус неизвестен'
        : ['НОРМА', 'ВНИМАНИЕ: BOX', 'АВАРИЯ: TSA', 'АВАРИЯ: VREAC'][$code];
    if ($code === null || $code === 0 || !is_string($data['safety_detail'] ?? null)) {
        $data['safety_detail'] = '';
    }
    return $data;
}

// ========== GET SETTINGS ==========
if (isset($_GET['settings']) && $method === 'GET') {
    checkApiKey($config);  // Этап 5: настройки читает ESP32 (с ключом)
    $settings = readJson($config['db_file']);
    echo json_encode([
        'settings_last_update' => $settings['settings_last_update'] ?? 0,
        'settings' => $settings['settings'] ?? []
    ]);
    exit;
}

// ========== SAVE SETTINGS ==========
if (isset($_GET['settings']) && $method === 'POST') {
    checkApiKey($config);
    // А33. Старые клиенты не могут записать настройки вместо контроллера.
    http_response_code(403);
    echo json_encode(['error' => 'Изменение настроек доступно при локальном подключении'], JSON_UNESCAPED_UNICODE);
    exit;
}

// ========== GET LOGS ==========
if (isset($_GET['logs']) && $method === 'GET') {
    checkApiKey($config);
    header('Cache-Control: no-store');
    $logFile = $privateDir . '/buhlo_cloud.log';
    if (file_exists($privateDir.'/bw31_state.php')) {
        $state=bw31Read($privateDir.'/bw31_state.php');
        header('Content-Type: text/plain; charset=utf-8');
        if (!isset($state['text'])) { http_response_code(503); echo 'Журнал недоступен'; }
        else echo $state['text'] . (!empty($state['offline']) ? "[SD] Карта недоступна, журнал может быть неполным\n" : "");
    } elseif (file_exists($logFile)) {
        $logs = file_get_contents($logFile);
        header('Content-Type: text/plain; charset=utf-8');
        echo $logs;
    } else {
        echo "Логи отсутствуют";
    }
    exit;
}

// И запрос без параметров возвращает статус, поэтому проверяем и его.
checkApiKey($config);
header('Cache-Control: no-store');
// Default: status
$telemetry = readJson($config['db_file']);
echo json_encode([
    'connected' => isset($telemetry['last_update']),
    'last_update' => $telemetry['last_update'] ?? 0,
    'data' => normalizeSafety($telemetry['data'] ?? null)
]);
