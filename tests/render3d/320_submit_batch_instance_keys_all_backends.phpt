--TEST--
vio_submit_batch honours 'instance_count' / 'instances' / 'first_instance' (packed string, float array, storage buffer) like vio_draw_instanced; bad values throw; vio_bundle refuses instanced records
--EXTENSIONS--
vio
--FILE--
<?php
/* Before VIO_FEATURE_PACKED_SUBMIT a batch record with these keys drew ONE plain instance. Each
 * record form is drawn once through the batch and once through the single calls; the readbacks
 * must match byte for byte and show several instances. */
$W = 48; $H = 32;
$VS_INST = "#version 450\nlayout(location=0) in vec2 aPos;\nlayout(location=3) in mat4 aModel;\nuniform vec2 u_shift;\n"
         . "void main(){ gl_Position = aModel * vec4(aPos, 0.0, 1.0) + vec4(u_shift, 0.0, 0.0); }";
$VS_BUF  = "#version 450\nlayout(location=0) in vec2 aPos;\nlayout(std430, binding=0) readonly buffer Instances { mat4 models[]; };\nuniform vec2 u_shift;\n"
         . "void main(){ gl_Position = models[gl_InstanceIndex] * vec4(aPos, 0.0, 1.0) + vec4(u_shift, 0.0, 0.0); }";
$FS = "#version 450\nlayout(location=0) out vec4 o;\nuniform vec4 u_tint;\nvoid main(){ o = u_tint; }";

function mat(float $s, float $tx, float $ty): array {
    return [$s, 0.0, 0.0, 0.0,  0.0, $s, 0.0, 0.0,  0.0, 0.0, 1.0, 0.0,  $tx, $ty, 0.0, 1.0];
}
function lit(string $px): int { $n = 0; $bg = substr($px, 0, 4); for ($i = 0; $i < strlen($px); $i += 4) if (substr($px, $i, 4) !== $bg) $n++; return $n; }
function throws(callable $f, string $needle): string {
    try { $f(); return "no exception"; } catch (ValueError $e) { return str_contains($e->getMessage(), $needle) ? "" : "wrong message: " . $e->getMessage(); }
}

function run_backend(string $name): string {
    global $W, $H, $VS_INST, $VS_BUF, $FS;
    $ctx = @vio_create($name, ['width' => $W, 'height' => $H, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) return "skip (unavailable)";
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE) || !vio_supports_feature($ctx, VIO_FEATURE_INSTANCED_DRAW)) {
        vio_destroy($ctx);
        return "skip (no instanced 3D pipeline)";
    }
    $quad = vio_mesh($ctx, ['vertices' => [-1,-1, 1,-1, 1,1, -1,1], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT2]]);
    $base = ['depth_test' => false, 'cull_mode' => VIO_CULL_NONE];
    $pInst = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS_INST, 'fragment' => $FS])] + $base);
    $out = [];

    $m = [];
    for ($k = 0; $k < 5; $k++) array_push($m, ...mat(0.1, -0.7 + 0.35 * $k, 0.5));
    $str = pack('g*', ...$m);
    $uni = fn(float $dy, array $c) => ['u_tint' => $c, 'u_shift' => [0.0, $dy]];

    $forms = [
        'string'         => fn() => ['instances' => $str, 'instance_count' => 5, 'first_instance' => 0],
        'first_instance' => fn() => ['instances' => $str, 'instance_count' => 2, 'first_instance' => 3],
        'float array'    => fn() => ['instances' => $m, 'instance_count' => 3, 'first_instance' => 1],
    ];
    $dy = -0.7;
    foreach ($forms as $label => $mk) {
        $inst = $mk();
        $dy += 0.3;
        $u = $uni($dy, [0.9, 0.3, 0.1, 1.0]);
        $draw = function (bool $batch) use ($ctx, $quad, $pInst, $inst, $u): string {
            vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
            vio_begin($ctx);
            if ($batch) {
                vio_submit_batch($ctx, [['mesh' => $quad, 'pipeline' => $pInst, 'uniforms' => $u] + $inst]);
            } else {
                vio_bind_pipeline($ctx, $pInst);
                vio_set_uniforms($ctx, $u);
                $data = is_string($inst['instances']) ? substr($inst['instances'], $inst['first_instance'] * 64, $inst['instance_count'] * 64)
                                                       : array_slice($inst['instances'], $inst['first_instance'] * 16, $inst['instance_count'] * 16);
                vio_draw_instanced($ctx, $quad, $data, $inst['instance_count']);
            }
            vio_end($ctx);
            return vio_read_pixels($ctx);
        };
        $a = $draw(false);
        $b = $draw(true);
        if ($a !== $b) $out[] = "$label: batch differs from vio_draw_instanced";
        if (lit($b) < $inst['instance_count'] * 10) $out[] = "$label: only " . lit($b) . " lit pixels for {$inst['instance_count']} instances";
    }

    /* A record without the keys still draws one plain instance (aModel unbound is not drawn here: use a plain quad). */
    if (vio_supports_feature($ctx, VIO_FEATURE_VERTEX_STORAGE)) {
        $pBuf = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS_BUF, 'fragment' => $FS])] + $base);
        $buf = vio_storage_buffer($ctx, ['data' => $str, 'stride' => 4]);
        $u = $uni(-0.3, [0.2, 0.9, 0.3, 1.0]);
        $draw = function (bool $batch) use ($ctx, $quad, $pBuf, $buf, $u): string {
            vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
            vio_begin($ctx);
            if ($batch) {
                vio_bind_storage_buffer($ctx, $buf, 0, VIO_COMPUTE_READ);
                vio_submit_batch($ctx, [['mesh' => $quad, 'pipeline' => $pBuf, 'uniforms' => $u, 'instance_count' => 4]]);
            } else {
                vio_bind_pipeline($ctx, $pBuf);
                vio_set_uniforms($ctx, $u);
                vio_bind_storage_buffer($ctx, $buf, 0, VIO_COMPUTE_READ);
                vio_draw_instanced_from_buffer($ctx, $quad, 4);
            }
            vio_end($ctx);
            return vio_read_pixels($ctx);
        };
        $a = $draw(false);
        $b = $draw(true);
        if ($a !== $b) $out[] = "storage buffer: batch differs from vio_draw_instanced_from_buffer";
        if (lit($b) < 4 * 10) $out[] = "storage buffer: only " . lit($b) . " lit pixels";
    }

    /* Bad values. */
    vio_begin($ctx);
    vio_bind_pipeline($ctx, $pInst);
    if ($e = throws(fn() => vio_submit_batch($ctx, [['mesh' => $quad, 'instances' => $str, 'instance_count' => 1, 'first_instance' => -1]]), 'first_instance')) $out[] = "negative first_instance: $e";
    if ($e = throws(fn() => vio_submit_batch($ctx, [['mesh' => $quad, 'instance_count' => 1, 'first_instance' => 2]]), 'first_instance')) $out[] = "first_instance without instances: $e";
    vio_end($ctx);

    /* A bundle cannot record instanced draws: refuse instead of silently drawing one instance. */
    if ($e = throws(fn() => vio_bundle($ctx, [['mesh' => $quad, 'instance_count' => 2, 'instances' => $str]]), 'instanced records are not supported')) $out[] = "bundle: $e";

    vio_destroy($ctx);
    return $out ? "FAIL\n  " . implode("\n  ", $out) : "OK";
}

foreach (['opengl', 'd3d11', 'd3d12', 'vulkan', 'metal'] as $b) echo "$b: ", run_backend($b), "\n";
echo "DONE\n";
?>
--EXPECTF--
opengl: %r(OK|skip \(.*\))%r
d3d11: %r(OK|skip \(.*\))%r
d3d12: %r(OK|skip \(.*\))%r
vulkan: %r(OK|skip \(.*\))%r
metal: %r(OK|skip \(.*\))%r
DONE
