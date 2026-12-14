--TEST--
Audit gate: stb_image is used through src/vio_image.c only, with its symbols private to that file
--SKIPIF--
<?php if (!is_file(__DIR__ . '/../../php_vio.c')) die('skip needs the source tree'); ?>
--FILE--
<?php
/* A static runtime links php-glfw's stb_image (PHP allocator) under the same
 * names; any stbi_ call outside vio_image.c would be rebound to it there. */
$root = dirname(__DIR__, 2);
$files = [$root . '/php_vio.c'];
$it = new RecursiveIteratorIterator(new RecursiveDirectoryIterator($root . '/src', FilesystemIterator::SKIP_DOTS));
foreach ($it as $f) if (preg_match('/\.(c|cpp|h|m)$/', $f->getFilename())) $files[] = $f->getPathname();
$bad = [];
foreach ($files as $f) {
    if (basename($f) === 'vio_image.c') continue;
    $code = preg_replace(['~/\*.*?\*/~s', '~//[^\n]*~'], '', file_get_contents($f));
    if (preg_match_all('/\bstbi_(?!write)[a-z0-9_]+\s*\(|#include\s+"[^"]*stb_image\.h"/', $code, $m)) $bad[basename($f)] = array_unique($m[0]);
}
var_dump($bad);
$impl = file_get_contents($root . '/src/vio_image.c');
var_dump(str_contains($impl, '#define STB_IMAGE_STATIC'));
var_dump(preg_match('/#define\s+STBI_MALLOC/', $impl));
?>
--EXPECT--
array(0) {
}
bool(true)
int(0)
