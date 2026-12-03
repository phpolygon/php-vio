--TEST--
Shader Model 6.10 on D3D12 (AGILITY-1621-PLAN): reported and pinned as 610, draws and compute compile as *_6_10, a kernel with more than 32 KiB groupshared memory ([GroupSharedLimit]) and GetGroupWaveIndex runs; below 6.10 that kernel is refused
--EXTENSIONS--
vio
--SKIPIF--
<?php
$c = @vio_create('d3d12', ['width' => 8, 'height' => 8, 'headless' => true, 'vsync' => false, 'shader_model' => 6]);
$v = $c ? vio_swapchain_info($c)['shader_model_version'] : 0;
if ($c) vio_destroy($c);
if ($v < 610 && !getenv('VIO_REQUIRE_SM610')) die("skip no Shader Model 6.10 (Agility SDK 1.621, DXC 1.10 and a 6.10 device)");
?>
--FILE--
<?php
$base = ['width' => 16, 'height' => 16, 'headless' => true, 'vsync' => false];
$c = vio_create('d3d12', $base + ['shader_model' => 6]);
$info = vio_backend_info($c);
$ver = vio_swapchain_info($c)['shader_model_version'];
echo "version: ", $ver === 610 && $info['shading_language_version'] === 610 && $info['shading_language_max'] === 610 ? "610" : "FAIL $ver", "\n";
$cap = $info['caps']['variable_groupshared'] ?? null;
echo "variable_groupshared: ", $cap === true ? "yes" : "FAIL " . json_encode($cap), "\n";

echo "uav_of_depth: ", is_bool($info['caps']['uav_of_depth'] ?? null) ? "bool" : "FAIL", "\n";

/* graphics: SPIRV-Cross HLSL compiled under vs_6_10 / ps_6_10 */
$vs = "#version 330 core\nlayout(location=0) in vec3 aPos;\nvoid main(){ gl_Position = vec4(aPos, 1.0); }";
$fs = "#version 330 core\nlayout(location=0) out vec4 o;\nvoid main(){ o = vec4(0.0, 1.0, 0.0, 1.0); }";
$pipe = vio_pipeline($c, ['shader' => vio_shader($c, ['vertex' => $vs, 'fragment' => $fs]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
$quad = vio_mesh($c, ['vertices' => [-1,-1,0, 1,-1,0, 1,1,0, -1,1,0], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT3]]);
vio_begin($c); vio_clear($c, 0, 0, 0, 1); vio_bind_pipeline($c, $pipe); vio_draw($c, $quad); vio_end($c);
$px = vio_read_pixels($c);
$o = (8 * 16 + 8) * 4;
echo "draw: ", (ord($px[$o + 1]) > 250 && ord($px[$o]) < 5) ? "OK" : "FAIL", "\n";

/* 48000 bytes of groupshared memory; every thread reads another thread's slot */
$glsl = "#version 450\nlayout(local_size_x = 64) in;\n"
    . "layout(std430, binding = 0) readonly buffer A { uint a[]; };\n"
    . "layout(std430, binding = 1) writeonly buffer O { uint o[]; };\n"
    . "void main(){ uint i = gl_GlobalInvocationID.x; o[i] = a[i]; }\n";
$hlsl = <<<'HLSL'
ByteAddressBuffer a : register(t0);
RWByteAddressBuffer o : register(u1);
groupshared uint g[12000];
[GroupSharedLimit(49152)]
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint t = id.x;
    g[11999 - t * 187] = a.Load(t * 4) * 3 + 1;
    GroupMemoryBarrierWithGroupSync();
    uint wave_ok = GetGroupWaveIndex() < GetGroupWaveCount() ? 0 : 1000000;
    o.Store(t * 4, g[11999 - (63 - t) * 187] + wave_ok);
}
HLSL;
function run($c, string $glsl, string $hlsl): ?array {
    $cp = vio_compute_pipeline($c, ['source' => $glsl, 'hlsl' => $hlsl]);
    if (!$cp) return null;
    $a = vio_storage_buffer($c, ['data' => pack('V*', ...range(0, 63))]);
    $o = vio_storage_buffer($c, ['size' => 64 * 4]);
    vio_compute_bind_buffer($c, $cp, $a, 0, VIO_COMPUTE_READ);
    vio_compute_bind_buffer($c, $cp, $o, 1, VIO_COMPUTE_WRITE);
    vio_compute_dispatch($c, $cp, 1, 1, 1);
    return array_values(unpack('V*', vio_storage_buffer_read($c, $o)));
}
$want = array_map(fn($t) => (63 - $t) * 3 + 1, range(0, 63));
$got = run($c, $glsl, $hlsl);
echo "large groupshared: ", $got === $want ? "OK" : "FAIL " . json_encode($got ? array_slice($got, 0, 8) : $got), "\n";
vio_destroy($c);

$c = vio_create('d3d12', $base + ['shader_model' => 610]);
echo "pin 610: ", vio_swapchain_info($c)['shader_model_version'], "\n";
vio_destroy($c);
$c = vio_create('d3d12', $base + ['shader_model' => 69]);
echo "pin 69: ", vio_swapchain_info($c)['shader_model_version'], "\n";
echo "cap at 6.9: ", json_encode(vio_backend_info($c)['caps']['variable_groupshared']), "\n";
echo "refused at 6.9: ", @run($c, $glsl, $hlsl) === null ? "yes" : "FAIL", "\n";
vio_destroy($c);
echo "DONE\n";
?>
--EXPECT--
version: 610
variable_groupshared: yes
uav_of_depth: bool
draw: OK
large groupshared: OK
pin 610: 610
pin 69: 69
cap at 6.9: false
refused at 6.9: yes
DONE
