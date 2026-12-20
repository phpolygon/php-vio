--TEST--
Win32 dialogs: vio_file_dialog 'button_label' labels the accept button (open, save, folder; '&' stays literal, an empty label keeps the system's) and vio_message_box uses the themed comctl32 v6 controls although php.exe's manifest does not ask for them
--EXTENSIONS--
vio
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Windows') die('skip Win32 only');
if (!vio_platform_info()['file_dialog']) die('skip no file dialog on this platform');
?>
--FILE--
<?php
$child = <<<'PHP'
<?php
$ctx = @vio_create('auto', ['width' => 64, 'height' => 48, 'headless' => true]) ?: vio_create('null', ['width' => 64, 'height' => 48]);
foreach (['open' => 'Import', 'save' => 'R&D export', 'folder' => 'Übernehmen', 'default' => ''] as $case => $label) {
    fwrite(STDERR, "[case $case]\n");
    putenv('VIO_TEST_DIALOG=600:cancel');
    vio_file_dialog($ctx, ['mode' => $case === 'default' ? 'open' : $case, 'button_label' => $label, 'default_path' => __DIR__]);
}
fwrite(STDERR, "[case box]\n");
putenv('VIO_TEST_DIALOG=300:1');
echo vio_message_box($ctx, 'Title', 'Message', ['buttons' => ['Save', 'Cancel'], 'kind' => 'question']), "\n";
vio_destroy($ctx);
PHP;
$dir = sys_get_temp_dir() . DIRECTORY_SEPARATOR . 'vio330-' . getmypid();
@mkdir($dir);
$file = "$dir/child.php";
file_put_contents($file, $child);
$env = getenv();
$env['VIO_PLATFORM'] = 'win32';
$env['VIO_TEST_DIALOG_TRACE'] = '1';
$cmd = [PHP_BINARY, '-n', '-d', 'extension_dir=' . ini_get('extension_dir'), '-d', 'extension=vio', $file];
$p = proc_open($cmd, [1 => ['file', "$dir/out.txt", 'w'], 2 => ['file', "$dir/err.txt", 'w']], $pipes, null, $env);
$end = microtime(true) + 40;
while (proc_get_status($p)['running'] && microtime(true) < $end) usleep(50000);
if (proc_get_status($p)['running']) proc_terminate($p, 9);
proc_close($p);
$out = trim((string)file_get_contents("$dir/out.txt"));
$err = (string)file_get_contents("$dir/err.txt");
@unlink($file); @unlink("$dir/out.txt"); @unlink("$dir/err.txt"); @rmdir($dir);

$labels = [];
$case = '';
foreach (preg_split('/\R/', $err) as $line) {
    if (preg_match('/^\[case (\w+)\]$/', $line, $m)) $case = $m[1];
    elseif (preg_match('/file dialog ok button "(.*)"$/', $line, $m)) $labels[$case] = $m[1];
}
$ok = ($labels['open'] ?? null) === 'Import'
    && ($labels['save'] ?? null) === 'R&&D export'
    && ($labels['folder'] ?? null) === 'Übernehmen'
    && !in_array($labels['default'] ?? null, [null, '', 'Import', 'Übernehmen'], true)
    && str_contains($err, 'message box themed') && !str_contains($err, 'message box classic')
    && $out === '1';
echo $ok ? "OK\n" : "FAIL $out " . json_encode($labels, JSON_UNESCAPED_UNICODE) . "\n$err\n";
?>
--EXPECT--
OK