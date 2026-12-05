--TEST--
A storage buffer that is dropped after vio_rt_bind_buffer is still read by the next vio_trace_rays (the ray tracing pipeline holds it), rebinding the slot lets go of it
--DESCRIPTION--
vio_rt_bind_buffer records the backend buffer on the pipeline. Once a freed
VioBuffer really releases its GPU memory, a binding without a reference would
read released memory. The raygen shader copies the bound input into the output.
--EXTENSIONS--
vio
--FILE--
<?php
$HDR = "#version 460\n#extension GL_EXT_ray_tracing : require\n";
$RGEN = $HDR
    . "layout(binding = 0) uniform accelerationStructureEXT u_tlas;\n"
    . "layout(std430, binding = 1) buffer O { uint o[]; };\n"
    . "layout(std430, binding = 2) buffer I { uint i[]; };\n"
    . "layout(location = 0) rayPayloadEXT uint hit;\n"
    . "void main(){ hit = 0u; o[gl_LaunchIDEXT.x] = i[gl_LaunchIDEXT.x] * 3u; }";
$MISS = $HDR . "layout(location = 0) rayPayloadInEXT uint hit;\nvoid main(){ hit = 0u; }";
$CHIT = $HDR . "layout(location = 0) rayPayloadInEXT uint hit;\nvoid main(){ hit = 1u; }";
$HLSL = <<<HLSL
RaytracingAccelerationStructure u_tlas : register(t0);
RWStructuredBuffer<uint> o : register(u1);
RWStructuredBuffer<uint> i : register(u2);
struct Payload { uint hit; };
[shader("raygeneration")] void vio_raygen() { uint x = DispatchRaysIndex().x; o[x] = i[x] * 3; }
[shader("miss")] void vio_miss(inout Payload p) { p.hit = 0; }
[shader("closesthit")] void vio_closest_hit(inout Payload p, in BuiltInTriangleIntersectionAttributes a) { p.hit = 1; }
HLSL;

$opts = ["width" => 16, "height" => 16, "headless" => true, "vsync" => false, "shader_model" => 6];
$dxc = getenv('VIO_DXC_DIR') ?: '';
if ($dxc === '') foreach (glob('C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64/dxcompiler.dll') ?: [] as $cand) $dxc = dirname($cand);
if ($dxc !== '') $opts['dxc_dir'] = $dxc;

foreach (['d3d12', 'vulkan'] as $name) {
    $ctx = @vio_create($name, $opts);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx || !vio_supports_feature($ctx, VIO_FEATURE_RAYTRACING)) {
        if ($ctx) vio_destroy($ctx);
        echo "$name: skip (no ray tracing pipeline)\n";
        continue;
    }
    $fail = [];
    $mesh = vio_mesh($ctx, ['vertices' => [-1,-1,0.5, 1,-1,0.5, 1,1,0.5], 'indices' => [0,1,2], 'layout' => [VIO_FLOAT3]]);
    $as = vio_acceleration_structure($ctx, [['mesh' => $mesh]]);
    $p = vio_rt_pipeline($ctx, ['raygen' => $RGEN, 'miss' => $MISS, 'closest_hit' => $CHIT, 'hlsl' => $HLSL]);
    $out = vio_storage_buffer($ctx, ['size' => 16, 'stride' => 4]);
    $noise = [];
    foreach ([14, 5] as $value) {
        $in = vio_storage_buffer($ctx, ['data' => pack('V4', $value, 0, 0, 0), 'stride' => 4]);
        vio_rt_bind_buffer($ctx, $p, $out, 1);
        vio_rt_bind_buffer($ctx, $p, $in, 2);
        unset($in);
        for ($n = 0; $n < 4; $n++) { vio_begin($ctx); vio_end($ctx); }   // parked releases happen now
        for ($n = 0; $n < 8; $n++) $noise[] = vio_storage_buffer($ctx, ['data' => pack('V4', 999, 0, 0, 0), 'stride' => 4]);
        vio_bind_acceleration_structure($ctx, $as, 0);
        vio_trace_rays($ctx, $p, 4, 1, 1);
        $got = unpack('V', vio_storage_buffer_read($ctx, $out))[1];
        if ($got !== $value * 3) $fail[] = "the dropped input reads $got instead of " . ($value * 3);
    }
    unset($p, $out, $noise, $as, $mesh);
    vio_destroy($ctx);
    echo "$name: ", $fail ? "FAIL\n  " . implode("\n  ", $fail) : "OK", "\n";
}
echo "DONE\n";
?>
--EXPECTF--
d3d12: %r(?:\[d3d12\] [^\r\n]*\r?\n)*(?:OK|skip \(.*\))%r
vulkan: %r(OK|skip \(.*\))%r
DONE
