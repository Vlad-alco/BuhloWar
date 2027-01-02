<?php
// С56-80. Только из командной строки при остановленном обмене.
// Исходные файлы оставляем для проверки и отдельного закрытия старых адресов.
if (PHP_SAPI !== 'cli') { http_response_code(404); exit; }
function fail80($reason) {
    fwrite(STDERR, $reason."\n");
    exit(1);
}
$site = realpath($argv[1] ?? '');
$src = realpath($argv[2] ?? '');
$env = getenv('BUHLOWAR_PRIVATE_DIR');
$dst = $env ? realpath($env) : false;
if ($argc !== 3 || !$argv[1] || !$argv[2] || !$site || !$src || !$dst ||
    !is_dir($site) || !is_dir($src) || !is_dir($dst) || !is_file($src.'/api.php'))
    fail80('Usage: php migrate80.php DOCUMENT_ROOT API_DIRECTORY');
$prefix = rtrim($site,DIRECTORY_SEPARATOR).DIRECTORY_SEPARATOR;
if (stripos($src.DIRECTORY_SEPARATOR,$prefix) !== 0 ||
    stripos($dst.DIRECTORY_SEPARATOR,$prefix) === 0)
    fail80('Check site and private directories');
// Сначала проверяем весь список. Не перезаписываем даже отличающийся архив.
$files = [];
foreach (['buhlo_data.json','buhlo_commands.json','buhlo_cloud.log','bw31_state.php','bw31_before.php'] as $name) {
    $from = $src.'/'.$name;
    $to = $dst.'/'.$name;
    if (is_link($from) || is_link($to)) fail80('Link: '.$name);
    if (!file_exists($from)) continue;
    if (!is_file($from) || !is_readable($from)) fail80('Unreadable: '.$name);
    $hash = hash_file('sha256',$from);
    if (!$hash || (file_exists($to) && (!is_file($to) || hash_file('sha256',$to) !== $hash)))
        fail80('Conflict: '.$name);
    // Старые команды нельзя автоматически выдавать после перерыва.
    if ($name === 'buhlo_commands.json') {
        $queue = json_decode(file_get_contents($from),true);
        if (!is_array($queue) || ($queue !== [] && ($queue['pending'] ?? null) !== []))
            fail80('Check pending commands before migration');
    }
    $files[$name] = $hash;
}
if (!$files) fail80('No source files');
umask(0077);
foreach ($files as $name=>$hash) {
    $from = $src.'/'.$name;
    $to = $dst.'/'.$name;
    if (!file_exists($to)) {
        $out = @fopen($to,'xb');
        if (!$out) fail80('Cannot create: '.$name);
        $in = @fopen($from,'rb');
        if (!$in || stream_copy_to_stream($in,$out) === false || !fclose($out))
            fail80('Copy failed: '.$name);
        fclose($in);
    }
    if (hash_file('sha256',$to) !== $hash || hash_file('sha256',$from) !== $hash)
        fail80('Verification failed: '.$name);
    echo 'Verified: '.$name."\n";
}
