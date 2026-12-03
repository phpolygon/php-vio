# AGILITY-1621-PLAN – D3D12 Agility SDK 1.621.0 und Shader Model 6.10

Stand 2026-12-02. Ausgang: v2.45.4, CI auf Agility 1.619.6 / WARP 1.0.21 / DXC 1.9. Der in
`AGILITY-1620-PLAN.md` Phase 0 vorgesehene CI-Wechsel auf 1.620.1 ist nie erfolgt.
Pakete: `Microsoft.Direct3D.D3D12` 1.621.0 (`D3D12_SDK_VERSION` 621), `Microsoft.Direct3D.WARP` 1.0.23,
`Microsoft.Direct3D.DXC` 1.10.2611.19.

## Grundsätze

- Alles Neue ist optional: fehlt die Runtime oder der Treiber, läuft vio wie bisher. Jede Fähigkeit wird zur
  Laufzeit erfragt, nie aus der SDK-Version geschlossen.
- Kein Feature ohne Nutzen für vio.
- Tests laufen auf WARP (CI) und RTX 2080 (`VIO_D3D_HEADLESS_HARDWARE=1`, `-d vio.debug=1`). Was nur eines von
  beiden kann, wird im Ergebnis so benannt.

## Phase 0 – Header, Referenzlauf, CI

- `vendor/agility/` auf die Header aus 1.621.0 (MIT).
- Referenz: volle Suite mit **unveränderter Logik** auf Runtime 1.621.0 + DXC 1.10 (WARP 1.0.23, RTX 2080, Debug-Layer).
  Abweichungen sind Befunde, bevor etwas umgebaut wird.
- CI (`build.yml`): 1.621.0, WARP 1.0.23, DXC aus dem NuGet-Paket (enthält `dxil.dll`), Mindestprüfung Agility 621.

### Referenzlauf (2026-12-02, unveränderte Logik, Header 1.621.0, Windows 11, RTX 2080 Treiber 621.47)

- WARP 1.0.23: 288 PASS / 19 SKIP / 0 FAIL.
- RTX 2080 mit den `VIO_REQUIRE_*`: 287 PASS / 19 SKIP / 1 FAIL (`263_window_details`, Cursorform – Fenstertest).
- `-d vio.debug=1`: als Suite nicht als PASS/FAIL auswertbar (die Banner des Debug-Layers brechen die erwartete
  Ausgabe). D3D12-Meldungen: nur Warnungen id=989 (`CheckFeatureSupport` veraltet) in 227/228 (während
  `upscaler_create`) und 290; keine D3D12-Fehler. Die D3D11-Meldungen stammen aus dem System-Debug-Layer.

### Hardware-Befund (direkte Abfrage über die 1.621-Runtime)

| | RTX 2080, 621.47 | UHD 630 | WARP 1.0.23 |
|---|---|---|---|
| Höchstes Shader Model | 6.9 | 6.5 | 6.10 |
| LinAlg-Tier | 0 | 0 | 1.0 |
| groupshared CS (Bytes) | 39936 | 32768 | 65536 |
| UAV auf Tiefe/Stencil | ja | nein | ja |
| Fence Barriers (Direct) | 0 | 0 | 1 |

Shader Model 6.10 ist hier nur auf WARP testbar. Microsoft nennt für NVIDIA einen Entwicklertreiber.

## Phase 1 – Shader Model 6.10

- Kodierung: `major * 10 + minor` für 6.0..6.9 (60..69) bleibt; 6.10 ist **610**. `70` hieße 7.0 und wird nicht
  benutzt. Die Zahlen bleiben monoton, alle `>= 6x`-Prüfungen gelten weiter. Kodieren und Dekodieren nur über
  zwei Helfer, nirgends `/ 10`, `% 10`, `- 60`.
- `'shader_model' => 610` bzw. `VIO_D3D12_SHADER_MODEL=610` legt 6.10 fest; `6` nimmt das Höchste.
- Probes beginnen bei `0x6a`; Profile `*_6_10`; der Probe-Cache der optionalen Stages bekommt eine Zeile.
- SPIRV-Cross bekommt höchstens 69 als Ziel (kein 6.10-Codepfad im verlinkten Stand).
- Berichte: `vio_backend_info()['shading_language_version' | 'shading_language_max']`,
  `vio_swapchain_info()['shader_model_version']`.
- Tests 119, 170 und die CI-Prüfung ziehen nach.

### Ergebnis Phasen 1 + 2 (2026-12-02)

- WARP 1.0.23 (SM 6.10, `VIO_REQUIRE_SM610`): 288 PASS / 19 SKIP / 1 FAIL (`263`). Test 306 bestanden.
- RTX 2080 (SM 6.9, `--set-timeout 400`): 287 PASS / 20 SKIP / 1 FAIL (`263`). 306 übersprungen (kein 6.10).
- `263_window_details` (Win32 `topmost` liest false) ist unbeständig und berührt nichts Geändertes: bestanden im
  WARP-Referenzlauf, gescheitert im RTX-Referenzlauf vor dem Umbau und in den späteren Läufen.
- WARP 1.0.23 mit allen D3D12-`VIO_REQUIRE_*` der CI und `VIO_REQUIRE_SM610`: **289 PASS / 19 SKIP / 0 FAIL**.
- System-Runtime (ohne Agility) mit dem neuen Build: 119, 170, 184 bestanden, 306 übersprungen; WARP und RTX melden 6.8.
- Debug-Layer: WARP (erster Lauf) und RTX mit denselben Meldungen wie vor dem Umbau (id=989 in 227/228/290).
- `286_d3d12_srv_descriptors` braucht auf der RTX unter Fremdlast ~80 s (auch mit installiertem vio 2.45.2);
  mit dem Standardlimit von 60 s bricht `run-tests.php` beim Wiederholungsversuch ab.

## Phase 2 – neue Fähigkeiten erkennen

- `vio_backend_info()['caps']`: UAVs auf Tiefen-/Stencil-Texturen (`D3D12_FEATURE_DATA_UAV_OF_DEPTH_STENCIL`) und
  variabler groupshared-Speicher (`D3D12_FEATURE_DATA_VARIABLE_GROUPSHARED_LIMITS`). Test 306 prüft sie auf SM 6.10.
- Nutzung (Hi-Z per Compute, `'storage'` für Depth-only-Targets) erst nach Messung, als eigene Phase.

## Phase 3 – Tiefen-UAVs nutzen (2026-12-03)

### Hi-Z per Compute: gemessen, nicht gebaut

`vio_generate_mipmaps` auf einem `depth_only`-Target (ein Grafik-Pass je Stufe), RTX 2080, `vio_gpu_timestamp`,
Median aus 179 Frames: **0,041 ms bei 1920×1080, 0,103 ms bei 3840×2160**. Ein Compute-Ersatz bräuchte eine neue API
zum Binden einzelner Mip-Stufen und könnte höchstens diesen Betrag sparen. Der Grafik-Pfad bleibt.

### `'depth_only' => true, 'storage' => true`

Was vorher fehlte: ein Compute-Kernel konnte Tiefe lesen (als Textur), aber keine schreiben, gegen die spätere
Draws testen. Neu `VIO_FEATURE_DEPTH_STORAGE` (74):

- UAVs gibt es für D32, nicht für D24S8. Das Target ist deshalb `R32_TYPELESS` (DSV `D32_FLOAT`, SRV/UAV
  `R32_FLOAT`), **ohne Stencil**; eine Stencil-Pipeline zeichnet ohne Stencil-Test und warnt.
- Einfach gesampeltes 2D-Target, keine Mips, kein Cube, keine Layer.
- D3D12 mit `UAVOfDepthStencilSupported` (Agility 1.621). Vulkan nicht: D32 hat auf der RTX 2080 kein
  `STORAGE_IMAGE`. OpenGL, D3D11, Metal: 0.
- Pipelines bekommen eine PSO-Variante je Tiefenformat; Bundles tragen es in ihrer Signatur.
- Test 307 (WARP 1.0.23 in der CI mit `VIO_REQUIRE_DEPTH_STORAGE=d3d12`, RTX 2080 lokal).

### Veraltete Feature-Abfrage (id=989)

`d3d12_check_feature` nutzt `CheckFeatureSupport1` jetzt auf jedem Gerät mit `ID3D12Device16`, nicht nur bei
aktivem Agility-Kontext. Test 290 unter dem Debug-Layer: 26 → 4 Warnungen; gemeldete Flags, Caps und Adapter sind
auf WARP und RTX mit und ohne Agility unverändert. Geräte ohne `ID3D12Device16` (im Trace vor allem vor dem Kontext,
vermutlich die Wegwerf-Geräte des Adapter-Scans) gehen weiter über den alten Aufruf; die Herkunft der restlichen 4
Warnungen ist nicht abschließend geklärt. Zu beobachten: der CI-Job auf dem System-WARP, wo vio nun
`CheckFeatureSupport1` mit `D3D12_SDK_VERSION` 621 gegen die OS-Runtime ruft (lokal identische Fähigkeiten).

### Suite nach Phase 3 (2026-12-03)

- WARP 1.0.23, alle D3D12-Features Pflicht (inkl. `VIO_REQUIRE_DEPTH_STORAGE`): **290 PASS / 19 SKIP / 0 FAIL**.
- RTX 2080 mit den `VIO_REQUIRE_*`: **289 PASS / 20 SKIP / 0 FAIL** (`263` und `286` bestanden).
- Debug-Layer (WARP und RTX): neu in der FAIL-Liste ist nur 307 (Startzeilen des Layers; einzeln ohne Meldung).
  Meldungen: nur noch id=989, 1020 aus `upscaler_create` (Tests 227/228, FidelityFX-Laufzeit) und 4 in 290.

## SPIRV-Cross: Stand zum Retail-DXC (2026-12-03, nichts committet)

Geprüft: DXC 1.10.2611.19 (Release `v1.10.2611`), `dx/linalg.h` aus demselben Tag (liegt weder im NuGet-Paket noch
im Release-Zip), Agility SDK 1.621.0, WARP 1.0.23 (LinAlg-Tier 1.0). RTX 2080 mit Treiber 621.47: LinAlg-Tier 0.

- Der Draft #2703 lässt sich ohne Konflikt auf `KhronosGroup/main` (`c8eacd0f`, 115 Commits weiter) mergen
  (`git merge-tree`; auf dem neuen `main` nicht gebaut).
- Seine Referenzausgaben übersetzen mit dem Preview-DXC 7/7, mit dem Retail-DXC **1/7**.
- Grund: Das Alignment von `Load` / `Store` auf Puffern ist vom letzten Argument zum Template-Argument geworden
  (`Load<4>(ssbo, offset, stride, layout)`).
- Vorschlag: `E:\ClaudeTemp\spirv-cross-2703\retail-linalg.patch` (Worktree `…\port`, detached auf `c0351d6c`):
  Emitter an zwei Stellen, 6 Referenzdateien. Der gebaute Compiler trifft die 3 neu erzeugten `no-opt`-Referenzen,
  alle 7 übersetzen mit dem Retail-DXC, die 6 Rechenprüfungen bestehen auf WARP ohne Nacharbeit.
- `gl_SubgroupID` / `gl_NumSubgroups`: `…\subgroup-id.patch` (Worktree `…\subgroup`, detached auf
  `KhronosGroup/main`): `GetGroupWaveIndex()` / `GetGroupWaveCount()`, unter 610 ein Fehler; neuer Test mit
  Referenz. Retail-DXC übersetzt, auf WARP konsistent (Wave-Größe 8, IDs 0–7). **So läuft der Test in der
  CTest-Suite nicht:** `test_shaders.py` auf `KhronosGroup/main` kennt `.sm610.` nicht (erst #2703 bringt es mit) und
  übersetzte mit 5.0, wo der Emitter jetzt wirft. Der Patch muss auf #2703 aufsetzen oder die Harness-Änderung
  selbst mitbringen.

Offene Entscheidungen (Inhaber): Port in #2703 übernehmen (und den Branch dabei auf das neue `main` heben?);
`gl_SubgroupID` auf #2703 stapeln oder mit eigener Harness-Änderung als
unabhängigen PR; die Testsuite validiert `sm610` nur mit `dx/linalg.h` neben DXC, das
Retail nicht ausliefert. Vor jedem Push: die 13 CTest-Suiten mit den im CI gepinnten Werkzeugen (auch
`reference/opt`) – noch nicht gelaufen. In php-vio folgt erst etwas, wenn SPIRV-Cross das ausliefert:
`d3d12_hlsl_target()` klemmt heute auf 69.

## Nicht in diesem Plan

- **Kooperative Matrizen auf D3D12 (LinAlg)** und **`gl_SubgroupID` / `gl_NumSubgroups`** (`GetGroupWaveIndex/Count`):
  brauchen SPIRV-Cross; der Branch `hlsl-cooperative-matrix` entstand gegen die Preview-Signaturen. Läuft nach dem
  Khronos-Workflow mit Review durch den Inhaber.
- `DebugBreak` (nur AMD), `ClusterID` / Clustered Geometry (D3D12-Retail 2027), geräteweite PSDB,
  `TriangleObjectPositions` (erst mit portablem Gegenstück), Preview 1.722.

## Test-Kontrakt

- 0 FAIL auf WARP 1.0.23 und RTX 2080 mit Agility 1.621.0 und auf der System-Runtime; Debug-Layer sauber.
- Audit-Gates 070, 099, 212, 246, 247 unverändert grün.
- Neue Tests 306, 307 (301–303 sind auf `main`, 304/305 auf offenen Branches belegt).
