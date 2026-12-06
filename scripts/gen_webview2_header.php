<?php
/*
 * Generates src/platform/win32/vio_webview2.h from the WebView2 SDK header
 * (Microsoft.Web.WebView2 NuGet package, build/native/include/WebView2.h).
 * The generated file holds only the C vtables, enums and IIDs the webview
 * module uses, so php-vio needs no SDK at build time (DESKTOP-APP-PLAN
 * principle 5). Vtable order is copied verbatim - never edit by hand.
 *
 * Usage: php scripts/gen_webview2_header.php path/to/WebView2.h > src/platform/win32/vio_webview2.h
 */

$src = $argv[1] ?? '';
if (!is_file($src)) {
    fwrite(STDERR, "usage: php gen_webview2_header.php path/to/WebView2.h\n");
    exit(1);
}
$text = str_replace("\r\n", "\n", file_get_contents($src));

$interfaces = [
    'ICoreWebView2Environment', 'ICoreWebView2Controller', 'ICoreWebView2Controller2', 'ICoreWebView2',
    'ICoreWebView2Settings', 'ICoreWebView2WebResourceRequestedEventArgs', 'ICoreWebView2WebResourceRequest',
    'ICoreWebView2WebResourceResponse', 'ICoreWebView2HttpRequestHeaders', 'ICoreWebView2HttpHeadersCollectionIterator',
    'ICoreWebView2Deferral', 'ICoreWebView2NavigationStartingEventArgs', 'ICoreWebView2NewWindowRequestedEventArgs',
    'ICoreWebView2WebMessageReceivedEventArgs', 'ICoreWebView2ContentLoadingEventArgs',
    'ICoreWebView2EnvironmentOptions', 'ICoreWebView2EnvironmentOptions4', 'ICoreWebView2CustomSchemeRegistration',
    'ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler',
    'ICoreWebView2CreateCoreWebView2ControllerCompletedHandler',
    'ICoreWebView2WebResourceRequestedEventHandler', 'ICoreWebView2WebMessageReceivedEventHandler',
    'ICoreWebView2NavigationStartingEventHandler', 'ICoreWebView2ContentLoadingEventHandler',
    'ICoreWebView2DocumentTitleChangedEventHandler', 'ICoreWebView2NewWindowRequestedEventHandler',
    'ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler', 'ICoreWebView2ExecuteScriptCompletedHandler',
];
$enums = ['COREWEBVIEW2_WEB_RESOURCE_CONTEXT', 'COREWEBVIEW2_COLOR', 'COREWEBVIEW2_MOVE_FOCUS_REASON'];

$out = [];
$emitted = [];

foreach ($interfaces as $name) {
    if (!preg_match('/MIDL_INTERFACE\("([0-9a-fA-F-]{36})"\)\s*' . $name . '\b/', $text, $m)) {
        fwrite(STDERR, "no IID for $name\n");
        exit(2);
    }
    $iid = $m[1];
    $vt = $name . 'Vtbl';
    $start = strpos($text, "typedef struct $vt\n");
    if ($start === false) {
        fwrite(STDERR, "no vtable for $name\n");
        exit(2);
    }
    $end = strpos($text, "} $vt;", $start);
    $block = substr($text, $start, $end + strlen("} $vt;") - $start);
    $block = preg_replace('/^\s*DECLSPEC_XFGVIRT\([^)]*\)\n/m', '', $block);
    $block = preg_replace('/^\s*BEGIN_INTERFACE\n/m', '', $block);
    $block = preg_replace('/^\s*END_INTERFACE\n/m', '', $block);
    $block = preg_replace('/\/\*.*?\*\//s', '', $block);          // annotations and comments
    $block = preg_replace('/_COM_Outptr_(opt_)?(result_maybenull_)?/', '', $block);
    $block = preg_replace('/_Outptr_(opt_)?/', '', $block);
    $block = preg_replace('/_In_(opt_)?|_Out_(opt_)?/', '', $block);
    $block = preg_replace('/[ \t]+\n/', "\n", $block);
    $block = preg_replace('/\n{2,}/', "\n", $block);
    $block = preg_replace('/^    /m', '', $block);
    $emitted[$name] = true;
    $out[] = "/* $name {" . strtolower($iid) . "} */\n"        . $block . "\n"
        . "interface $name { CONST_VTBL struct $vt *lpVtbl; };\n";
    $guid = sprintf('{0x%s, 0x%s, 0x%s, {0x%s, 0x%s, 0x%s, 0x%s, 0x%s, 0x%s, 0x%s, 0x%s}}',
        substr($iid, 0, 8), substr($iid, 9, 4), substr($iid, 14, 4), substr($iid, 19, 2), substr($iid, 21, 2),
        substr($iid, 24, 2), substr($iid, 26, 2), substr($iid, 28, 2), substr($iid, 30, 2), substr($iid, 32, 2), substr($iid, 34, 2));
    $out[] = "static const GUID VIO_WV2_IID_$name = $guid;\n";
}

$enumBlocks = [];
foreach ($enums as $name) {
    if (!preg_match('/typedef[^{;]*?\b(?:enum|struct) ' . $name . '\s*\{.*?\}\s*' . $name . ';/s', $text, $m)) {
        fwrite(STDERR, "no type $name\n");
        exit(2);
    }
    $b = preg_replace('/\/\*.*?\*\//s', '', $m[0]);
    $b = preg_replace('/\n{2,}/', "\n", $b);
    $enumBlocks[] = $b . "\n";
}

// Enums and structs the vtables take by value: pull in everything they name, until nothing is missing.
$all = implode("\n", $out);
$have = array_flip($enums);
for ($again = true; $again;) {
    $again = false;
    preg_match_all('/\bCOREWEBVIEW2_[A-Z0-9_]+\b/', $all . implode("\n", $enumBlocks), $tm);
    foreach (array_unique($tm[0]) as $n) {
        if (isset($have[$n])) continue;
        if (!preg_match('/typedef[^{;]*?\b(?:enum|struct) ' . $n . '\s*\{.*?\}\s*' . $n . ';/s', $text, $m)) continue;
        $b = preg_replace('/\/\*.*?\*\//s', '', $m[0]);
        $enumBlocks[] = preg_replace('/\n{2,}/', "\n", $b) . "\n";
        $have[$n] = true;
        $again = true;
    }
}

// Interfaces named inside the blocks that are not emitted: forward declarations only.
preg_match_all('/\b(ICoreWebView2\w*|IUnknown)\b/', $all, $mm);
$forward = [];
foreach (array_unique($mm[1]) as $n) {
    if ($n === 'IUnknown' || str_ends_with($n, 'Vtbl')) continue;
    $forward[] = "typedef interface $n $n;";
}
sort($forward);

echo "/*\n * GENERATED by scripts/gen_webview2_header.php from the Microsoft.Web.WebView2 SDK header.\n";
echo " * Only the C vtables the webview module uses; no SDK is needed to build php-vio.\n";
echo " * Copyright (C) Microsoft Corporation. BSD-3-Clause (see the SDK's LICENSE).\n */\n";
echo "#ifndef VIO_WEBVIEW2_H\n#define VIO_WEBVIEW2_H\n\n#include <windows.h>\n#include <objidl.h>\n\n";
echo "typedef struct EventRegistrationToken { __int64 value; } EventRegistrationToken;\n\n";
echo implode("\n", $enumBlocks), "\n";
echo implode("\n", $forward), "\n\n";
echo $all, "\n#endif\n";
