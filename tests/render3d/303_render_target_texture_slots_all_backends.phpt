--TEST--
vio_render_target_texture called thousands of times does not use up the 2D texture slots: a texture created afterwards still draws (Metal registered a new slot per call and never freed it, so after 8191 calls new textures and font atlases were drawn as solid blocks)
--EXTENSIONS--
vio
--FILE--
<?php
function run_backend(string $name): string
{
    $ctx = @vio_create($name, ['width' => 32, 'height' => 32, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) return 'skip';
    $rt = vio_render_target($ctx, ['width' => 8, 'height' => 8]);
    for ($i = 0; $i < 10000; $i++) {
        $view = vio_render_target_texture($rt);
        if (!$view instanceof VioTexture) return "FAIL no view at call $i";
        unset($view);
    }
    // 2x2, left column opaque red, right column fully transparent.
    $pixels = str_repeat("\xff\x00\x00\xff\x00\x00\x00\x00", 2);
    $tex = vio_texture($ctx, ['data' => $pixels, 'width' => 2, 'height' => 2, 'filter' => VIO_FILTER_NEAREST]);
    if (!$tex instanceof VioTexture) return 'FAIL texture after the calls';
    $target = vio_render_target($ctx, ['width' => 32, 'height' => 32]);
    vio_begin($ctx);
    vio_bind_render_target($ctx, $target);
    vio_clear($ctx, 0, 0, 1, 1);
    vio_sprite($ctx, $tex, ['x' => 0, 'y' => 0, 'width' => 32, 'height' => 32]);
    vio_draw_2d($ctx);
    vio_unbind_render_target($ctx);
    vio_end($ctx);
    $p = (string) vio_read_render_target($target);
    $at = static function (int $x) use ($p): array {
        $o = (16 * 32 + $x) * 4;
        return strlen($p) > $o + 2 ? [ord($p[$o]), ord($p[$o + 1]), ord($p[$o + 2])] : [-1, -1, -1];
    };
    $left = $at(8);
    $right = $at(24);
    vio_destroy($ctx);
    if (!($left[0] > 200 && $left[2] < 50)) return 'FAIL left ' . json_encode($left);
    if (!($right[2] > 200 && $right[0] < 50)) return 'FAIL right ' . json_encode($right);
    return 'ok';
}
foreach (['opengl', 'd3d11', 'd3d12', 'vulkan', 'metal'] as $b) echo "$b: ", run_backend($b), "\n";
echo "DONE\n";
?>
--EXPECTF--
opengl: %r(ok|skip)%r
d3d11: %r(ok|skip)%r
d3d12: %r(ok|skip)%r
vulkan: %r(ok|skip)%r
metal: %r(ok|skip)%r
DONE
