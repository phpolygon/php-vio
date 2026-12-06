--TEST--
System webview, a deferred answer that sets a cookie: publishing the cookie jar to the page must not wait for the engine (on WebView2 the answer to a document-start script only comes once the pending page is released, so waiting for it stalled every such answer for ten seconds)
--EXTENSIONS--
vio
--SKIPIF--
<?php
if (!extension_loaded('vio') || !vio_platform_info()['webview']) die('skip no system webview on this platform');
?>
--FILE--
<?php
$ctx = vio_create('auto', ['width' => 320, 'height' => 240, 'headless' => true]);
$page = <<<'HTML'
<!doctype html><html><head><script>
window.addEventListener('load', async () => {
  const a = await (await fetch('/a')).text();
  const b = await (await fetch('/b')).text();
  window.vio.postMessage({a, b, cookie: document.cookie});
});
</script></head><body></body></html>
HTML;
$waiting = [];
$wv = vio_webview($ctx, ['url' => 'app://localhost/', 'schemes' => ['app' => function (array $req) use ($page, &$waiting) {
    $path = parse_url($req['url'], PHP_URL_PATH);
    if ($path === '/') {
        $waiting['/'] = $req;       /* the page itself is answered late, with a cookie */
        return null;
    }
    return ['headers' => ['Content-Type' => 'text/plain', 'Set-Cookie' => ['k' . $path[1] . '=v' . $path[1] . '; Path=/']], 'body' => 'ok' . $path[1]];
}]]);
$result = null;
vio_webview_on_message($wv, function (string $json) use (&$result) { $result = $json; });

$slowest = 0.0;
$end = microtime(true) + 40;
while ($result === null && microtime(true) < $end) {
    vio_wait_events($ctx, 0.05);
    if (isset($waiting['/'])) {
        $req = $waiting['/'];
        unset($waiting['/']);
        $t = microtime(true);
        vio_webview_respond($wv, $req['id'], ['headers' => ['Content-Type' => 'text/html', 'Set-Cookie' => ['k0=v0; Path=/']], 'body' => $page]);
        $slowest = max($slowest, microtime(true) - $t);
    }
}
$data = json_decode((string)$result, true);
echo json_encode($data['a'] ?? null), ' ', json_encode($data['b'] ?? null), "\n";
$jar = array_filter(explode('; ', $data['cookie'] ?? ''));
sort($jar);
echo implode(' ', $jar), "\n";
echo 'respond fast: ', json_encode($slowest < 3.0), "\n";
vio_webview_destroy($wv);
vio_destroy($ctx);
?>
--EXPECT--
"oka" "okb"
k0=v0 ka=va kb=vb
respond fast: true
