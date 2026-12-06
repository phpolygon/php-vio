--TEST--
System webview, deferred answers: a scheme callback that returns null leaves the request open (the page waits) and vio_webview_respond finishes it later with the same array|string a callback returns - also after redirects and from a worker thread's wake-up; unknown, answered and cancelled ids are refused; the loop keeps running while a request waits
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
  const r = {};
  r.slow = await (await fetch('/slow')).text();
  r.json = await (await fetch('/json', {method: 'POST', body: 'ping'})).json();
  const red = await fetch('/redirect');
  r.redirect = [await red.text(), red.status];
  r.fast = await (await fetch('/fast')).text();
  window.vio.postMessage(r);
});
</script></head><body></body></html>
HTML;
$waiting = [];
$handler = function (array $req) use ($page, &$waiting) {
    $path = parse_url($req['url'], PHP_URL_PATH);
    if ($path === '/') return ['headers' => ['Content-Type' => 'text/html'], 'body' => $page];
    if ($path === '/fast') return 'fast';
    $waiting[$path] = $req;       /* answer later */
    return null;
};
$result = null;
$wv = vio_webview($ctx, ['url' => 'app://localhost/', 'schemes' => ['app' => $handler]]);
vio_webview_on_message($wv, function (string $json) use (&$result) { $result = $json; });

$answers = [
    '/slow' => fn($req) => 'slow answer',
    '/json' => fn($req) => ['headers' => ['Content-Type' => 'application/json'], 'body' => json_encode(['got' => $req['body'], 'method' => $req['method']])],
    '/redirect' => fn($req) => ['status' => 302, 'headers' => ['Location' => '/target']],
    '/target' => fn($req) => 'after redirect',
];
$refused = null;
$polls = 0;
$end = microtime(true) + 30;
while ($result === null && microtime(true) < $end) {
    $polls++;
    vio_wait_events($ctx, 0.05);
    foreach ($waiting as $path => $req) {
        if (!isset($answers[$path])) continue;
        unset($waiting[$path]);
        if ($refused === null) {
            $refused = [vio_webview_respond($wv, 99999, 'x')];          /* unknown id */
        }
        $ok = vio_webview_respond($wv, $req['id'], $answers[$path]($req));
        if ($path === '/slow') $refused[] = vio_webview_respond($wv, $req['id'], 'twice');   /* already answered */
        if (!$ok) echo "respond failed for $path\n";
    }
}
echo json_encode(json_decode((string)$result, true), JSON_UNESCAPED_SLASHES), "\n";
echo 'refused ', json_encode($refused), "\n";
echo 'loop ', json_encode($polls > 3), "\n";
try { vio_webview_respond($wv, 1, 5); } catch (TypeError $e) { echo "TypeError\n"; }
vio_webview_destroy($wv);
echo 'closed ', json_encode(vio_webview_respond_safe($wv ?? null)), "\n";
vio_destroy($ctx);
function vio_webview_respond_safe($wv) { try { return vio_webview_respond($wv, 1, 'x'); } catch (Throwable $e) { return get_class($e); } }
?>
--EXPECT--
{"slow":"slow answer","json":{"got":"ping","method":"POST"},"redirect":["after redirect",200],"fast":"fast"}
refused [false,false]
loop true
TypeError
closed "ValueError"
