# php-vio — PHP Video Input Output Extension

## Was ist das?

Eine PHP C-Extension die GPU-Rendering (OpenGL 3.0–4.6, Vulkan, Metal, Direct3D 11/12),
Audio, Video-Recording, Streaming und Input in PHP verfügbar macht. Basis-Infrastruktur
für die PHPolygon Game Engine. Aktuell **v2.30.0**, 280 PHP-Funktionen, 21 Zend-Klassen,
6 Backends, 339 PHPT-Tests. Releases laufen über semantic-release
(`.github/workflows/release.yml`, Conventional Commits → `CHANGELOG.md`).

## Grenze zu PHPolygon – die Engine ist die Quelle der Wahrheit

Alle Informationen liegen in der Engine. Beim Start (und später per Worker-Threads, wenn die
PHP-Spiellogik etwas weitergibt) übergibt sie sie an php-vio, damit C sie verarbeiten kann.

- C verarbeitet nur, was die Engine übergibt: Daten und allgemeine Aufträge (Zeichnen, Compute,
  Kodieren, Textsatz). Kopien und abgeleitete Daten in C sind in Ordnung, solange C nie die Quelle ist.
- C erfindet keine Daten und keine Regeln: keine Schwellwerte, Rangfolgen, Qualitätsstufen oder
  Standardwerte mit Wirkung auf das Spiel, die die Engine nicht vorgegeben hat und nicht abfragen
  oder überschreiben kann. Gibt es einen Standard, ist er dokumentiert und per Option übersteuerbar.
- C entscheidet nie, WAS gezeichnet wird (Sichtbarkeit, LOD, Reihenfolge). Es führt aus, was die
  Engine festlegt, auch wenn die Ausführung auf der GPU läuft (z.B. GPU-Culling per Compute).
- Neue Fähigkeit: erst Rohdaten/Fähigkeiten nach oben melden (`vio_gpu_info()`, Feature-Flags),
  die Entscheidung trifft die Engine.
- Bekannte Abweichungen (abzubauen): Backend-Wahl bei `auto` samt Kalibrierlauf
  (`vio_benchmark_backends`), Temperatur→Druckstufe-Schwellen in `src/vio_thermal.c`.

## Build

### macOS (Homebrew)

Herd bringt PHP 8.2/8.4/8.5 als Binaries mit, aber **kein `phpize`/`php-config`** —
der Build braucht die passende Homebrew-Formel (`php` = 8.5, API 20250925 wie Herd
`php85`; `php@8.4` = API 20240924 wie Herd `php84`). SPIRV-Cross wird lokal aus
`.deps/SPIRV-Cross` per cmake nach `/opt/homebrew` installiert (Rezept in
`Makefile.macos`, untracked); die CI nimmt die Homebrew-Formel `spirv-cross`.

**SPIRV-Cross ≥ `vulkan-sdk-1.4.363.0`** (Homebrew `spirv-cross` 1.4.363.0, seit 2026-09-29)
enthält den MSL-Struct-Array-Stride-Fix (KhronosGroup/SPIRV-Cross#2678, `94d59e5`). Ältere
Stände legen Struct-Arrays im Default-Uniform-Block (`uniform SpotLight u_spot_lights[4]` —
std140-Stride 64, gepackte MSL-Größe 52) mit falschem Element-Stride an; **alle Uniforms
hinter dem Array werden auf Metal verschoben gelesen**. Regression: `tests/backends/094`.
Ein lokaler `.deps/SPIRV-Cross`-Checkout muss mindestens auf `vulkan-sdk-1.4.363.0` stehen.

```bash
brew install php glfw glslang ffmpeg harfbuzz vulkan-loader vulkan-headers molten-vk cmake

# PHP 8.5 (Homebrew `php` — gleiche API wie Herd php85)
make clean; phpize --clean; phpize && \
./configure --enable-vio --with-glfw --with-glslang --with-spirv-cross=/opt/homebrew --with-vulkan --with-ffmpeg --with-metal --with-harfbuzz && \
make -j$(sysctl -n hw.ncpu)

# PHP 8.4 (Homebrew php@8.4 — gleiche API wie Herd php84)
P=/opt/homebrew/opt/php@8.4/bin
make clean; $P/phpize --clean; $P/phpize && \
./configure --enable-vio --with-glfw --with-glslang --with-spirv-cross=/opt/homebrew --with-vulkan --with-ffmpeg --with-metal --with-harfbuzz \
  --with-php-config=$P/php-config && \
make -j$(sysctl -n hw.ncpu)
```

`--with-harfbuzz` nicht vergessen — ohne es ist `VIO_HAS_SHAPING == 0` und die
Shaping-Tests 081–084 skippen. `--with-ios` (impliziert Metal, schaltet GLFW/Vulkan/
FFmpeg ab) ist nur für Cross-Builds gegen das iOS-SDK gedacht.

### Linux

```bash
# Dependencies (Ubuntu/Debian)
sudo apt install php-dev libglfw3-dev glslang-dev libvulkan-dev \
  libavcodec-dev libavformat-dev libavutil-dev libswscale-dev \
  spirv-cross libspirv-cross-c-shared-dev libharfbuzz-dev libx11-dev libxrandr-dev \
  libwayland-dev wayland-protocols libxkbcommon-dev

# Build (kein --with-metal auf Linux)
phpize && \
./configure --enable-vio --with-glfw --with-glslang --with-spirv-cross --with-vulkan --with-ffmpeg --with-harfbuzz && \
make -j$(nproc)
sudo make install
```

### Windows

Benötigt PHP SDK + Visual Studio Build Tools. Dependencies (GLFW, Vulkan SDK, FFmpeg, glslang, SPIRV-Cross) als vorcompilierte Libs in `deps/` oder per `--with-*=C:\path`.

```cmd
:: PHP SDK einrichten (https://wiki.php.net/internals/windows/stepbystepbuild_sdk_2)
cd C:\php-sdk\phpdev\vs17\x64\php-src\ext\vio

:: Minimal-Build (nur OpenGL, kein Vulkan/FFmpeg)
configure --enable-vio --with-glfw=C:\deps\glfw

:: Voll-Build
configure --enable-vio --with-glfw=C:\deps\glfw ^
  --with-vulkan=C:\VulkanSDK\1.3.xxx ^
  --with-glslang=C:\deps\glslang ^
  --with-spirv-cross=C:\deps\spirv-cross ^
  --with-ffmpeg=C:\deps\ffmpeg ^
  --with-harfbuzz=C:\vcpkg\installed\x64-windows

nmake
```

FidelityFX FSR 3.1 (`--with-ffx`, auf Windows Standard an, keine Link-Abhängigkeit): kompiliert gegen `vendor/ffx-api`;
`amd_fidelityfx_dx12.dll` / `amd_fidelityfx_vk.dll` (aus `PrebuiltSignedDLL/` des FidelityFX-SDK v1.1.4) kommen zur
Laufzeit neben `php.exe` / `php_vio.dll` oder über `vio.ffx_path` / `VIO_FFX_PATH`. Tests 227/228 skippen ohne sie.

NVIDIA DLSS ist **nicht Teil von php-vio** (TEMPORAL-S4, Plugin): kein NVIDIA-Code, keine NVIDIA-Header, kein Build-Schalter.
php-vio hat nur die öffentliche, versionierte Plugin-Schnittstelle `include/vio_upscale_plugin.h` (`VIO_UPSCALE_PLUGIN_ABI = 1`,
Export `vio_upscale_plugin_get(abi, host) → provider`). Der DLSS-Provider ist `vio_dlss.dll` / `libvio_dlss.so` aus dem
**privaten** Repo `phpolygon/php-vio-dlss` (lokal `D:\PhpstormProjects\php-vio-dlss`, dort die zum Bauen nötigen SDK-Teile;
SDK selbst: `D:\PhpstormProjects\sdks\DLSS`, v310.9.1). Grund: NVIDIA-RTX-SDK-Lizenz §1c/§2a/§3e – SDK-Teile nur als
Objektcode innerhalb einer Anwendung weitergeben, nie unter einer Open-Source-Lizenz; php-vio bleibt öffentlich.
Plugin-Suche: `vio.dlss_plugin_path` / `VIO_DLSS_PLUGIN` (gesetzt: einziger Ort, Verzeichnis oder Datei), sonst neben
`php.exe`, neben `php_vio.dll`, PATH. Fehlt es oder passt die ABI nicht: `supported = false` mit Grund, keine Warnung.
Die NVIDIA-Laufzeit `nvngx_dlss.dll` sucht das Plugin selbst (`vio.dlss_path` / `VIO_DLSS_PATH`, sonst neben `php.exe`,
`php_vio.dll`, dem Plugin, PATH). **Pflichten eines Spiels:** Plugin + `nvngx_dlss.dll` nur mit dem Spiel ausliefern (nie
mit php-vio), DLSS bzw. „NVIDIA RTX“ in Splash/Credits nennen, das Spiel vor dem Release an NVIDIA melden, eine eigene
NGX-Projekt-ID (`vio.dlss_project_id`, zufällige GUID) setzen.

Test-Plugin: `nmake` baut `tests/upscale_plugin/vio_test_upscaler.c` (reines C gegen den öffentlichen Header, keine
Bibliothek gelinkt) als `x64\Release_TS\vio_test_upscaler.dll` neben `php_vio.dll`; Tests 235/236 finden es über
`extension_dir` (sonst Skip). Unter Linux/macOS von Hand: `cc -shared -fPIC -I include -I <vulkan>/include
tests/upscale_plugin/vio_test_upscaler.c -o modules/vio_test_upscaler.so`.

Hinweis: Metal-Backend ist macOS-only und wird auf Windows/Linux nicht kompiliert. Alle Backend-Sources sind in `#ifdef HAVE_*` Guards, daher kompiliert ein Build ohne bestimmte Dependencies problemlos — die Features sind dann einfach nicht verfügbar.

## Tests

```bash
NO_INTERACTION=1 TEST_PHP_EXECUTABLE=$(which php) php run-tests.php -d extension=$PWD/modules/vio.so tests/
```

**Hardware-Lauf auf Windows**: headless D3D11/D3D12 nehmen WARP, die Windows-CI (Windows Server, SM 6.2) meldet
Mesh-Shader, DXR, Sampler Feedback, VRS Tier 2 und Work Graphs deshalb als 0. `VIO_D3D_HEADLESS_HARDWARE=1` hält
headless Kontexte auf der GPU; mit den `VIO_REQUIRE_*`-Variablen der Feature-Tests werden Skips zu Fehlern
(RTX 2080: `VIO_REQUIRE_{SUBGROUP,SUBGROUP_QUAD}=opengl,d3d12,vulkan`, `VIO_REQUIRE_{BARYCENTRICS,ATOMIC64,SHADER_FLOAT16,BASE_VERTEX,COMPUTE_DERIVATIVES,
SHADING_RATE_PRIMITIVE,SHADING_RATE_IMAGE,BINDLESS,MESH_SHADER,RAY_QUERY,RAYTRACING}=d3d12,vulkan`, `VIO_REQUIRE_MULTIVIEW=opengl,d3d11,d3d12,vulkan`,
`SAMPLER_FEEDBACK`/`WORK_GRAPHS=d3d12`, `LONG_VECTOR`/`SHADER_EXECUTION_REORDER`/`OPACITY_MICROMAP=d3d12,vulkan` (mit Agility 1.619), `COOPERATIVE_MATRIX=vulkan`, `VIO_REQUIRE_SM6=1`). Zusätzlich lohnt ein Lauf
mit `-d vio.debug=1` (D3D12-Debug-Layer, Vulkan-Validation): mehrere Befunde zeigten sich nur dort. Die
Vulkan-Synchronisations-Validierung ist im Layer standardmäßig aus: `VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true` setzen.

339 PHPT-Tests, nach Themen in Unterordnern (`run-tests.php` rekursiert; nächste freie Nummer: 337):

| Ordner | Inhalt |
|---|---|
| `tests/render3d/318`–`322` | Gepackte Zeichenliste (`vio_submit_packed` + `vio_uniform_set`, `VIO_FEATURE_PACKED_SUBMIT` = 3D-Pipeline-Fähigkeit, zentral in `vio_ctx_supports_feature`). 318: Parität gegen Einzelaufrufe auf opengl/d3d11/d3d12/vulkan (Pipeline-Wechsel, Textur-Set je Datensatz, klebende Uniform-Deltas, verwaltete Uniforms einzeln, `invalidate_sticky`, vorher gebundene Textur). 319: instanziert aus dem Blob (inkl. `first_instance`) und aus einem Storage-Buffer (`VERTEX_STORAGE`). 320: `vio_submit_batch` beachtet `instance_count`/`instances`/`first_instance` (vorher wurde still EINE Instanz gezeichnet), `vio_bundle` lehnt Instanz-Schlüssel ab. 321: fehlerhafte Listen/Tabellen/Uniform-Sets → `ValueError` vor dem ersten Draw (nichts gezeichnet), außerhalb eines Frames Warnung + 0. 322: Lebensdauer (Objekte nach dem Aufruf freigebbar, auch mitten im Frame) und 1000-Draw-Stress gegen Einzelaufrufe. Metal ist hier nicht testbar (Tests skippen dort ohne Fehler; der Metal-Code wurde nur verschoben, nicht gebaut). |
| `tests/core/326` | Audit-Gate D3D12-Pipeline-State: `SetPipelineState` nur über `vio_d3d12_set_pso()`, jede andere Änderung an einer Liste (Reset, `ExecuteBundle`, `SetPipelineState1`, `SetProgram`, Upscaler) wird mit `vio_d3d12_forget_pso()` vergessen. `apply_mesh_layout` überspringt damit den doppelten Aufruf je Draw. |
| `tests/render3d/327` | Meshes mit `layout` zeichnen auf jedem Backend weiter richtig nach Layout-Wechsel, Mip-Erzeugung, async Compute, Bundle, Target-Wechsel und Readback mitten im Frame. |
| `tests/render3d/328` | Ein Compute-Dispatch lässt die gebundene Grafik-Pipeline und den Vertex-Storage-Buffer stehen, synchron und async: Draw, Dispatch, Draw ohne neues Binden, dasselbe mit `vio_draw_instanced_from_buffer` auf dem Slot, den der Kernel benutzt. OpenGL löste nach dem Dispatch das Programm und die Buffer-Plätze (der nächste Draw lief mit dem eingebauten Shader), D3D11 gab den Vertex-Storage-Buffer nach jedem Draw frei (nur der erste von mehreren Draws sah ihn). |
| `tests/render3d/323` | Persistente Instanzpuffer (`vio_instance_buffer` / `_update` / `_info` / `vio_draw_instanced_buffer`, `'instances' => VioInstanceBuffer` in `vio_submit_batch`): byte-gleich zu `vio_draw_instanced`, Teilbereiche, Updates, Kapazität, Argumentfehler (`ValueError`, auch ein Bereich außerhalb eines Strings), ein Puffer gehört seinem Kontext (fremder Kontext und Update nach `vio_destroy` warnen). |
| `tests/render3d/324` | Wiederverwendung der Konstanten-Slices auf D3D12: zwei Pipelines im Wechsel, ein gelegentlich und ein je Draw geänderter Block, mehrere Frames, Einzelaufrufe und Batch. |
| `tests/render3d/325` | Ein lebender Kontext je Backend (außer `null`): der zweite `vio_create` liefert `false` mit Warnung, der erste rendert weiter; nach `vio_destroy`, nach der letzten Referenz und nach einem gescheiterten `vio_create` ist das Backend wieder frei. |
| `tests/render3d/309` | sRGB-Texturen (`'srgb' => true`, `VIO_FEATURE_TEXTURE_SRGB`): `vio_texture` (data, file, gespeicherte und erzeugte Mips, Arrays, BC1/BC3/BC7), `vio_texture_ktx2` (sRGB-Container nur mit der Option, UNORM-Container bleibt linear) und `vio_texture_load_async` linearisieren im Sampler (128 → 55), Mips werden linear gefiltert (Schachbrett → 128 statt 55), auch nach `vio_texture_update` + `vio_generate_mipmaps` im und außerhalb eines Frames; Alpha bleibt linear; BC4/BC5, `storage` und sRGB-Cubemaps werden abgelehnt. Läuft zusätzlich auf Hardware-D3D12 (`d3d12_hw`). |
| `tests/render3d/308` | `vio_mesh` aus Roh-Strings (float32-`vertices`, uint16/uint32-`indices`, `index_type`): rendert wie die Array-Form (verschachteltes Layout, gemischt, unindiziert, Adjacency), falsche Längen, Breiten, Indizes außerhalb des Bereichs und unbrauchbare Layouts → Warnung + `false`. |
| `tests/render3d/312`, `313` | Ein freigegebenes `VioTexture`, `VioBuffer` oder `VioShader` gibt auf D3D11/D3D12 seinen GPU-Speicher zurück (D3D11 setzte keinen der Slots `destroy_texture_obj` / `destroy_buffer_obj` / `destroy_shader_obj`, D3D12 nur den Textur-Slot; ein D3D11-Kontext mit Shadern hielt dadurch sein Gerät am Leben). Compute-Pipelines halten die gebundenen Buffer und Storage-Images, bis der Slot neu gebunden wird (auf Vulkan/OpenGL zuvor schon falsche Werte nach `unset`), die Fragment-Storage-Slots vergessen freigegebene Buffer. 313: die RT-Pipeline hält ihren gebundenen Buffer. |
| `tests/render3d/311` | Dasselbe auf Vulkan (setzte weder `destroy_mesh` noch `release_mesh_buffers`; RTX 2080: 60 verworfene Meshes à 4 MB hinterließen +292 MB Private Bytes): jetzt flach, ob im Frame, nach `vio_end` oder ohne Draw verworfen. `vulkan_destroy_buffer` gab außerhalb eines Frames sofort frei, obwohl der abgeschickte Frame den Buffer noch liest (`VUID-vkDestroyBuffer-buffer-00922`, auch bei `vio_storage_buffer`); `vio_vk_retire` parkt ihn ohne Device-Drain beim jüngsten Frame-Submit bis zu dessen Timeline-Wert. Teil 2 läuft mit Validation-Layer, wo installiert: Bundle, Vertex-Stage-Storage-Buffer, Mesh über seinen Kontext hinaus, `vio_destroy` mit geparkten Buffern. |
| `tests/render3d/310` | Ein freigegebenes `VioMesh` gibt auf D3D11/D3D12 seine Vertex- und Index-Buffer zurück (`release_mesh_buffers`): 60 verworfene Meshes à 4 MB dürfen die Private Bytes des Prozesses (WARP) nicht wachsen lassen (vorher +240 MB), ein nach dem Draw im Frame verworfenes Mesh wird noch gezeichnet, ein Mesh darf seinen Kontext überleben. |
| `tests/render2d/304` | `vio_font` `'em_size'` (alle Backends): Versalhöhe eines H ohne Option = per-em-Höhe (`vio_text_bitmap`) × unitsPerEm/(ascender − descender), mit Option (Coverage und SDF) die volle per-em-Höhe, gleiche Grundlinie, gleiche gemessene Breiten/Zeilenzahlen, natürlicher Zeilenabstand um denselben Faktor größer, explizite `line_height` unverändert, `'em_size' => false` pixelgleich zum Default. |
| `tests/input/265` | Datei-Drop (DESKTOP-APP-PLAN Phase 2): `vio_on_drop` bekommt Pfade (UTF-8, Leerzeichen) und den Drop-Punkt im Cursor-Raum, `vio_inject_drop` nimmt denselben Pfad; echte Drops auf Win32 (`DROPFILES` per FFI als `WM_DROPFILES`) und X11 (XDND-Enter/Position/Drop aus einer zweiten Display-Verbindung, die `XdndSelection` besitzt und die `SelectionRequest` mit einer `text/uri-list` beantwortet – Prozent-Escapes, `localhost`, Kommentare –, danach `XdndFinished`). Cocoa und Wayland nur per Injection. |
| `tests/window/299` | Webview unter X11, sichtbares Fenster, je Linux-Engine (WPE, WebKitGTK) ein Kindprozess: die Seite steht an ihren Bounds im vio-Fenster, vios Frame drumherum (vom X-Server zurückgelesen), ein echter Klick (XTest) erreicht die Seite, Tasten landen im Eingabefeld, ein Klick ins vio-Fenster gibt die Tastatur zurück; Engine fehlt / kein FFI / kein libXtst: n/a, `VIO_REQUIRE_WEBVIEW` macht eine Engine Pflicht. |
| `tests/window/292` | System-Webview (WEBVIEW-PLAN W1), Vertrag: `vio_webview` liefert, was `vio_platform_info()['webview']` verspricht (`false` ohne Warnung, die null-Plattform nie), Optionen werden überall geprüft (Schemes: klein, Buchstabe zuerst, nie http/https/file; Bounds; URL ohne Steuerzeichen), eine zerstörte Webview und eine, deren Fenster zu ist, werden abgelehnt; sie hält ihren Kontext. |
| `tests/window/293` | Custom Scheme → PHP im selben Prozess: HTML, JS, CSS und PNG aus dem Callback, `fetch` mit JSON- und Binär-Body (alle Bytewerte), Status/Header einer 404 und einer Binärantwort, ein werfender Callback → 500 und die Exception aus `vio_wait_events`; Callbacks nur aus Poll/Wait. |
| `tests/window/294` | JS ↔ PHP: `window.vio.postMessage` (JSON, Reihenfolge, Unicode), `vio_webview_eval` mit Antwort der Seite, `vio_webview_navigate`, `vio_webview_on_event` (navigated, title, new_window ohne Öffnen). |
| `tests/window/295` | Gestreamte Antworten (iterable Body, ein Chunk je Poll, die Seite liest vor dem Ende), Server-Sent Events, ein werfender Generator beendet seinen Stream, 60 MB Antwort und 20 MB POST kommen ganz an. |
| `tests/window/296` | Cookies am Custom Scheme: vios Cookie-Speicher je Webview (WKWebView speichert dort keine), Set-Cookie → Cookie bei `fetch` und Navigation, `document.cookie` zeigt nicht-HttpOnly-Cookies (XSRF-TOKEN), eine Zuweisung aus JS erreicht PHP, abgelaufene sind weg, `localStorage` überlebt eine Navigation. |
| `tests/window/297` | Webview neben GPU-Inhalt im selben Fenster: Frames laufen weiter (`vio_read_pixels` exakt, liest nur die Swapchain), die Webview füllt den Client-Bereich und folgt `vio_set_window_size`, `'bounds'` / `vio_webview_bounds` platzieren sie (die Seite misst ihren Viewport), `transparent`. |
| `tests/window/298` | Weiterleitungen am Custom Scheme (Engines folgen dort keiner): `fetch` folgt 302/303 als GET und 307 mit Methode und Body, eine Schleife endet nach 20 mit Netzwerkfehler, ein `Location` auf ein anderes Scheme wird nicht verfolgt; ein weitergeleiteter Form-POST zeigt die Zielseite (`location.href`, GET), ein Cookie der Weiterleitung kommt am Ziel an. |
| `tests/input/331` | Win32-Plattform: AltGr kommt als künstliches Strg links plus Alt rechts. Wird der Druck oder eine Tastenwiederholung des künstlichen Strg gelesen, bevor das Alt rechts in der Warteschlange liegt, rutscht es durch den Filter, sein Loslassen wird aber weiter gefiltert: Strg blieb gedrückt und Spiele verwarfen jedes getippte Zeichen als Tastenkürzel. Jetzt löst das Loslassen von AltGr ein Strg links, das nicht wirklich gedrückt ist. Echte Fensternachrichten per `PostMessageW` im Kindprozess; ein echtes Strg links bleibt unverändert. |
| `tests/input/332` | Win32-Plattform: Verliert das Fenster den Tastaturfokus, werden alle gehaltenen Tasten und Maustasten losgelassen (mit Release-Callbacks). Ihre Loslassen-Ereignisse gehen an das andere Fenster, vorher blieben sie für immer gedrückt (Strg nach Strg+Umschalt+Esc, Cmd nach Cmd+Tab). |
| `tests/core/333` | Audit: jede eigene Plattformschicht (Win32, Cocoa, X11, Wayland) ruft bei Fokusverlust `vio_input_release_held()` auf; GLFW lässt selbst los. |
| `tests/render2d/335` | `vio_rounded_rect` als Outline (alle Backends, #167): der Ring ist `line_width` breit, mittig auf dem Pfad, auch bei Radius < `line_width`/2 (innen dann eckig), Radius 0 ist ein Rechteck mit eckigen Außen- und Innenecken. Vorher blieben die inneren Punkte auf den Eckmittelpunkten des Pfads: der Ring war nur `radius + line_width/2` breit, bei Radius 0 und Breite 1 fehlten zwei Kanten. |
| `tests/core/336` | Übersetzungs-Cache (#169): ein zweiter Kontext mit gefülltem `shader_cache` übersetzt nichts mehr (`vio_shader_cache_stats()['translations']` steht), Pixel, Uniforms per Name, Sampler-Units und `vio_shader_reflect()` wie kalt; geänderte Quelle ist ein neuer Eintrag; abgeschnittene und verfälschte `.vtc`-Dateien werden ignoriert; eine 500-KB-Quelle bleibt warm schnell (Schlüssel war einmal quadratisch). Alle Backends. |
| `tests/input/274` | Cocoa: `ApplePressAndHoldEnabled` ist für den Prozess ausdrücklich aus (über `NSUserDefaults objectForKey:`, ein fehlender Schlüssel hieße „an“). Seit die Tasten durch die Eingabemethode laufen (Phase 3), hätte Halten von A, E, S, … sonst den Akzent-Wähler über dem Spiel geöffnet und die Zeichenwiederholung gestoppt. |
| `tests/window/273` | Barrierefreiheit (DESKTOP-APP-PLAN Phase 5a, AccessKit): `vio_a11y_update` liefert, was `vio_platform_info()['accessibility']` verspricht; Vertrag überall (Rolle, Aktion, id, Bounds, doppelte ids, Typen), Verweise (Kinder, Wurzel, Fokus) gegen den Baum. macOS im eigenen Prozess über NSAccessibility (`accessibilityRole`/`Title`/`Value`, `accessibilityPerformPress`; ohne Bedienungshilfen-Freigabe), Windows über UI Automation (PowerShell `System.Windows.Automation`: Name, Control-Typ, ValuePattern, TogglePattern, Invoke), Linux in eigener D-Bus-Sitzung über AT-SPI (python3-gi `Atspi`): Namen, Rollen, Wert und `checked` der Knoten, ein Klick aus AT-SPI erreicht `vio_on_a11y_action`, ein späteres Update (neues Label) erreicht AT-SPI; `VIO_REQUIRE_A11Y=1` macht den Teil der Plattform Pflicht (CI Linux x86_64, Windows, macOS). |
| `tests/window/272` | Unterfenster (DESKTOP-APP-PLAN Phase 4, je Plattform in eigenem Prozess): `vio_window(['parent' => $ctx\|$window, 'modal' => true])`; ein modales Fenster sperrt Tasten, Maustasten, Text und Schließ-Anfragen des Elternfensters (Loslassen kommt durch), verschachtelt je Ebene, nach dem Schließen wieder frei; ein Elternfenster schließt zuerst seine Kinder; Vertrag (`modal` ohne `parent`, falscher Typ, fremder Kontext). Per FFI: Win32 Owner + deaktiviertes Elternfenster, X11 `WM_TRANSIENT_FOR` + `_NET_WM_STATE_MODAL`, Cocoa `parentWindow`. |
| `tests/window/271` | Mehrere Fenster (DESKTOP-APP-PLAN Phase 4, jedes Backend): `vio_window` öffnet ein zweites Fenster auf dem Gerät des Kontexts, `vio_begin($ctx, ['window' => $w])` rendert hinein (Clear, 2D, eine Textur des Kontexts), Frames wechseln mit dem Hauptfenster, jedes behält seinen Inhalt (`vio_read_pixels($w)`), Größen, Tasten und Schließen sind je Fenster, ein Fenster eines anderen Kontexts → `ValueError`, das Hauptfenster rendert nach `vio_destroy_window` weiter; ohne Fenstersystem (null-Plattform) meldet `VIO_FEATURE_MULTI_WINDOW` = false und `vio_window` liefert `false`. |
| `tests/input/270` | IME-Komposition (DESKTOP-APP-PLAN Phase 3, Win32/Cocoa/X11/Wayland, nicht GLFW): `vio_on_preedit` bekommt Text und Auswahl in Codepoints (`''` am Ende), `vio_inject_preedit` nimmt denselben Pfad (Bereichsfehler → `ValueError`), `vio_ime_rect` / `vio_ime_enable` liefern, was die Plattform hat; auf Cocoa über die `NSTextInputClient`-Methoden der View per FFI (`setMarkedText` → Preedit mit UTF-16 → Codepoint, `insertText` → Zeichen + `''`, `firstRectForCharacterRange` → Größe aus `vio_ime_rect`, nur arm64). |
| `tests/window/269` | Tray (DESKTOP-APP-PLAN Phase 2c-2): `vio_tray` / `vio_tray_remove` liefern, was `vio_platform_info()['tray']` meldet, Vertrag (Bild, Callback, Menü ohne id); Win32 über echte Nachrichten an das Fenster `vio_tray` (Linksklick → `on_click`, `WM_COMMAND` → `on_select`, Rechtsklick öffnet das Menü, per `VIO_TEST_DIALOG` abgebrochen) und `vio_notify` als Balloon; Linux als StatusNotifierItem gegen einen Fake-Watcher auf eigenem Bus (Registrierung, `GetAll` mit Id/Title/Menu/IconPixmap in ARGB32 big-endian, dbusmenu-`GetLayout` mit Trenner und Untermenü, `Event clicked` → `on_select`, `Activate` → `on_click`, während `vio_wait_events` wartet). |
| `tests/window/268` | Benachrichtigungen und Fortschritt (DESKTOP-APP-PLAN Phase 2c): `vio_notify` / `vio_set_progress` liefern, was `vio_platform_info()` meldet (ohne Session-Bus wie in der CI), Vertrag überall, auf Cocoa trägt die Dock-Kachel den Balken (FFI). Linux gegen Fake-Dienste auf eigenem Bus (`dbus-run-session` + python3-dbus, sonst n/a): `Notify` mit `replaces_id` über dieselbe `id`, das `LauncherEntry`-Signal mit `application://<vio.app_id>.desktop`, das FileChooser-Portal (Öffnen mit Filtern und `multiple`, Speichern mit `current_name`/`current_folder`, Abbrechen → `null`). |
| `tests/window/267` | Menüs (DESKTOP-APP-PLAN Phase 2b): `vio_menu_bar` (verschachtelt, Trenner, Kürzel, `enabled`/`checked`) ruft mit der gewählten id zurück, `vio_inject_menu` nimmt denselben Pfad, `vio_popup_menu` liefert eine id oder `null`; Vertrag überall (Untermenü ohne Kinder, Eintrag ohne id, doppelte ids, unbekanntes Kürzel). Echt auf Win32 (`GetMenu`/`GetMenuStringW` mit „Ctrl+O“ hinter dem Tab, `MF_GRAYED`/`MF_CHECKED`, Auswahl per `WM_COMMAND`) und Cocoa (`NSApp.mainMenu` hinter dem App-Menü, `keyEquivalent` + Maske, Auswahl per `performActionForItemAtIndex:`, Beenden fragt `vio_on_close`); Kontextmenü per `VIO_TEST_DIALOG` abgebrochen. |
| `tests/window/334` | Win32: Ein vio-Fenster, das per `SetParent` in ein vio-Fenster eines ANDEREN Prozesses gehängt wird (Editor-Host, der selbst php-vio nutzt), überlebt: Host-Prozess = Testprozess, Kindprozess legt ein Fenster an, hängt es in das des Hosts (WS_CHILD) und rendert 60 Frames mit je einer Fensternachricht. `w32_window_of()` hielt jedes Fenster der vio-Klasse für ein eigenes und las dessen `GWLP_USERDATA` (ein Zeiger nur im anderen Prozess gültig): Zugriffsverletzung 0xC0000005; jetzt zählen nur Fenster des eigenen Prozesses (`GetWindowThreadProcessId`). Braucht FFI und ein Desktop-Fenster, sonst Skip; `--CONFLICTS--` gegen andere Fenster-Parenting-Tests. |
| `tests/window/330` | Win32: `vio_file_dialog` mit `'button_label'` beschriftet die Bestätigungstaste (open/save/folder, `&` bleibt wörtlich, leer = Systemtext); `vio_message_box` nutzt die Themen-Steuerelemente von comctl32 v6: php.exes Manifest fordert sie nicht an, die DLL nennt die Abhängigkeit in ihrem eigenen Manifest (Ressource 2) und aktiviert es um die Box (statischer Build ohne diese Ressource: wie bisher). |
| `tests/window/266` | Native Dialoge: `vio_file_dialog` (open/save/folder, Filter, Startpfad) und `vio_message_box` (1–3 Buttons, Art); Argumentvertrag überall; auf Win32 und Cocoa öffnet sich der echte Dialog, `VIO_TEST_DIALOG=<ms>:<aktion>` schließt ihn (abbrechen → `null` bzw. der letzte Button, Speichern übernimmt den vorgegebenen Namen, ein Button liefert seinen Index). Linux/GLFW: `false` (Portal folgt mit D-Bus). |
| `tests/window/263` | Fenster-Details (DESKTOP-APP-PLAN Phase 1, je Plattform in eigenem Prozess): `vio_platform_info()` nennt je Fähigkeit, ob die Plattform sie hat, und jeder Aufruf liefert genau das (`false` ohne Warnung): zehn Cursor-Formen, Cursor aus RGBA, Fenster-Icon in zwei Größen, Größengrenzen (`vio_set_window_size` klemmt auf jeder Plattform), Seitenverhältnis, „immer oben“, Deckkraft; Argumentfehler → `ValueError`. Danach fragt der Test das Fenstersystem selbst per FFI: Win32 (`WM_SETCURSOR` → `GetCursor` = I-Beam, `WM_GETICON`, `WM_GETMINMAXINFO`, `WS_EX_TOPMOST`, Layered-Alpha 128), X11 (`WM_NORMAL_HINTS` Min/Max/Aspect, `_NET_WM_ICON`, `_NET_WM_WINDOW_OPACITY`), Cocoa (`contentMinSize`/`MaxSize`/`AspectRatio`, `level` 3, `alphaValue`). Wayland: Formen, Bild, Grenzen; kein Icon, Seitenverhältnis, Oben, Deckkraft. |
| `tests/window/264` | `vio_open_url` / `vio_reveal_file`: `file:`-URLs, URLs ohne Schema und Steuerzeichen → `ValueError`, fehlende Datei → `false`, null-Plattform kann beides nicht; unter macOS/Linux ersetzt `VIO_OPEN_COMMAND` den Opener (hier ein Skript, das seine Argumente loggt: URL unverändert, macOS `-R <pfad>`, Linux der Ordner), Windows prüft nur den Vertrag (sonst öffnete die CI einen Browser). |
| `tests/window/261` | `vio_wait_events($ctx, $timeout)` / `vio_wake()` (Plattform-Slots `wait_events(timeout)` + `wake`, DESKTOP-APP-PLAN Phase 0): Timeout 0 kehrt sofort zurück, 0,2 s hält sie (eins von drei Versuchen, ein fremdes OS-Ereignis darf früher wecken), ein `vio_wake` davor beendet die nächste Wartezeit sofort (auch ohne Timeout) und wird dabei verbraucht, `vio_poll_events` lässt ihn liegen, 0,5 s Warten kostet < 50 ms CPU; Win32 (`PostMessageW`) und X11 (`XSendEvent`) wecken mit einem echten Tastenereignis, das `vio_on_key` erreicht. Je Plattform in eigenem Prozess; ohne Display wartet jede Plattform nur auf `vio_wake` (`vio_platform_wait_wake_only`). |
| `tests/window/262` | Fenster-Ereignisse (`vio_on_close` mit Veto, `vio_on_focus`, `vio_on_minimize`, `vio_on_scale`, `vio_on_refresh`; `vio_inject_window_event` nimmt denselben Funnel in `vio_input.c`): Fokus/Minimieren/Skalierung feuern nur bei einer Änderung, `false` aus `vio_on_close` hält das Fenster offen, ohne Callback schließt es; echte Nachrichten auf Win32 (`WM_CLOSE`, `WM_KILLFOCUS`/`WM_SETFOCUS`, `WM_SIZE` minimiert/wiederhergestellt, `WM_PAINT`) und X11 (`WM_DELETE_WINDOW`, `FocusOut`/`FocusIn`, `Expose`; Minimieren kommt dort über `WM_STATE`, nicht per Nachricht sendbar). Wayland meldet kein Minimieren. |
| `tests/render3d/278` | Uniform-Blöcke nach ihrer Reflection bemessen, nicht nach vio (fix/uniform-limits): ein Fragment-Stage mit mehr als 256 Einträgen (Array aus 80 Structs) und mehr als 4096 Bytes und ein Vertex-Stage über 4096 Bytes bekommen ihre letzten Uniforms auf jedem Backend (`u_l[79].c`, `u_pad[299]`, `u_last`, `u_voff`); ein Block über der Konstantenpuffer-Größe des Backends (D3D 65536 Bytes) scheitert mit Warnung. Vorher reflektierte vio höchstens 256 Einträge und hielt 4096 Bytes je Stage: der Rest fiel still weg, und der Konstantenpuffer eines Draws endete beim letzten reflektierten Eintrag, sodass der Shader für den Rest seines Blocks alten Ringspeicher las (flackerte auf D3D12 von Draw zu Draw). OpenGL fand ein Struct-Array-Element nur, wenn Element 0 desselben Feldes aktiv war. |
| `tests/render3d/277` | Textur-Units nach den Grenzen des Backends (SAMPLER-LIMITS-PLAN): `vio_backend_info()['samplers']` meldet sie (GL `GL_MAX_TEXTURE_IMAGE_UNITS`, D3D11/Metal 16, D3D12 16 mit FXC und bis zur Sampler-Heap-Scheibe eines Frames mit `'shader_model' => 6`, WARP 128, Vulkan die Deskriptor-Grenzen des Geräts), ein Fragment-Shader mit so vielen Samplern wie erlaubt (bis 40, jeder fünfte vergleichend) liest in jeder Spalte seine Textur, ein Sampler über der Grenze scheitert mit klarer Warnung statt Sampler zu verlieren. |
| `tests/render3d/250` | Viele `vio_update_buffer` pro Frame: Storage-Buffer werden beschrieben und per Compute-Kernel kopiert, die Kopie muss einem CPU-Modell gleichen, das dieselben Schreibvorgänge in Aufrufreihenfolge anwendet – vier überlappende/partielle Updates je Buffer für 24 Buffer in einem Frame, 4 Frames hintereinander ohne Warten, Update + Sync-Dispatch im Frame, Updates außerhalb eines Frames, 8 × 4 Updates à 256 KiB in einem Frame (mehr als der D3D12-Upload-Ring anfangs fasst), 300 Ein-Float-Updates + 50 Überschreibungen desselben Floats. D3D12 legte je Aufruf einen Committed-UPLOAD-Buffer an und übergab eine Liste (~0,5 ms je Aufruf auf einer RTX 2080); jetzt Ring + ein Batch pro Frame, Reihenfolge und Sichtbarkeit wie vorher. Läuft zusätzlich auf Hardware-D3D12 (`d3d12_hw`). |
| `tests/input/240` | `vio_key_name` (Plattform-Slot `key_name`, glfwGetKeyName-Semantik): jede Buchstabentaste tippt im aktuellen Layout genau ein kleines Zeichen (layoutunabhängig geprüft – CI hat US, Entwickler QWERTZ, dort ist `VIO_KEY_Z` = `"y"`), nicht druckbare Tasten (Shift, Enter, Pfeile, außerhalb des Bereichs) sind `null`; je Plattform (win32, cocoa, x11, glfw, null) in eigenem Prozess per `VIO_PLATFORM`, nur `null` kennt kein Layout. Win32: `MapVirtualKeyExW`, X11: `XkbKeycodeToKeysym` der aktiven Gruppe (Latin-1 + Unicode-Keysyms), Cocoa: `UCKeyTranslate` über zur Laufzeit geladenes HIToolbox. |
| `tests/input/239` | Zwischenablage `vio_clipboard_get/set` (Plattform-Slots `clipboard_get/set`, kein Kontext nötig): UTF-8-Round-Trip (mehrzeilig, Umlaute, Emoji, CJK), leerer Text, mit Kontext; je Plattform ein Schreiber- und ein Leserprozess – Win32/Cocoa/X11/GLFW teilen die System-Zwischenablage, `null` (auch Wayland/iOS: Slots `NULL`) hält eine prozesslokale. X11 bedient fremde `SelectionRequest`s aus `x11_dispatch` (TARGETS/UTF8_STRING/STRING, kein INCR), deshalb pollt der Schreiber, bis der Leser fertig ist. |
| `tests/render3d/238` | Viele `vio_generate_mipmaps` pro Frame: 96 Texturen mit Mip-Kette (8×8, linke Hälfte (r, 255, 0), rechte (r, 0, 255), r je Textur und Szenario verschieden) bekommen vor jedem Szenario neuen Level-0-Inhalt; Level 3 (1×1) muss genau der Mittelwert (r, 128, 128) der eigenen Textur sein. 96 Aufrufe in einem Frame, 4 Frames × 24 ohne Warten, 96 außerhalb eines Frames, noch einmal 96 in einem Frame. D3D12 schrieb die Deskriptoren jedes Aufrufs in den nächsten von 64 Blöcken des `mipgen_heap`-Rings ohne Fence (ab dem 65. Aufruf im Frame überschrieb ein Aufruf die Views eines noch nicht ausgeführten: 32 von 96 Texturen blieben alt, auf WARP und RTX; WARP verlor ab 48 Aufrufen/Frame mit 256²-Texturen das Device). Läuft zusätzlich auf Hardware-D3D12 (`headless_hardware`, Label `d3d12_hw`). |
| `tests/render3d/237` | Viele Compute-Dispatches pro Frame: jeder Dispatch bindet ein eigenes Eingabe-/Ausgabe-Paar und einen eigenen Params-Wert; 64 async in einem Frame, 64 abwechselnd async/sync in einem Frame, 4 Frames × 24 async ohne Warten dazwischen, 64 sync außerhalb eines Frames – per Readback muss jeder Dispatch genau seine Puffer beschrieben haben. D3D12 schrieb die Deskriptoren jedes Dispatches in den nächsten von nur 16 Blöcken eines Rings ohne Fence (ab dem 17. Dispatch im Frame bzw. sobald der andere Frame im Flug seine Blöcke noch hielt, las/schrieb ein Dispatch fremde Puffer; WARP verlor bei 36 Dispatches/Frame das Device). Läuft zusätzlich auf Hardware-D3D12 (`headless_hardware`, Label `d3d12_hw`), falls ein GPU-Adapter da ist. |
| `tests/render3d/255` | Upscaler-Pfade sind UTF-8 (braucht das Test-Plugin, sonst Skip): Plugin unter einem Ordner mit Umlaut und Zeichen außerhalb der ANSI-Codepage lädt über `vio.dlss_plugin_path` (Datei, Verzeichnis), `VIO_DLSS_PLUGIN` und neben der PHP-Exe, FSR über `vio.ffx_path`; `plugin`/`library` kommen als gültiges UTF-8 zurück, `library` auch beim Nein des Providers, ein Fehlgrund nennt den Pfad unverstümmelt. |
| `tests/render3d/254` | `vio_upscaler_prepare` (braucht das Test-Plugin, sonst Skip): Rückkehr sofort, Frames laufen, `state` idle → preparing → ready, während `preparing` antworten `info`/`supported`/`render_size` „noch nicht“ ohne Warten, `create` warnt, kein Aufruf erreicht den Provider (`test_overlap`), `prepare_run` läuft auf einem anderen Thread (`test_worker`); gescheiterte/abgelehnte Vorbereitung nennt den Grund; `$probe = false` lässt `idle` in Ruhe; Plugin ohne die Slots (`VIO_TEST_UPSCALER_OLD`): `prepare` false, `idle`, Flag aus, Rest wie immer; `vio_destroy` wartet, Prozessende und Fatal Error im `preparing` sind sauber, zwei Backends gleichzeitig. |
| `tests/render3d/236` | Upscaler-Plugin Ende zu Ende (TEMPORAL-S4, braucht das Test-Plugin `vio_test_upscaler.dll` neben `php_vio`, sonst Skip): als `VIO_UPSCALER_DLSS` geladen meldet es Version/Bibliothek/Treiber/`'plugin'`-Pfad, wählt die Render-Größe (Ultra Performance verweigert: `false` ohne Warnung), bekommt beim Create eine aufnehmende Kommandoliste (auch im offenen Frame), loggt über den Host (Warnung), zählt seinen Hostspeicher (`host_bytes` zurück auf den Ausgangswert), bekommt die nativen Bilder und bringt sie für eine Kopie in COPY_SOURCE/COPY_DEST bzw. TRANSFER_SRC/DST und zurück – die Kopie landet in der Ausgabe (dynamische Render-Größe 16×12), Plugin-Fehler bei Dispatch/Preset kommen als Warnung, die Vulkan-Erweiterung des Plugins (`VK_KHR_push_descriptor`) wird eingeschaltet; D3D12 WARP + GPU und Vulkan mit `'debug' => true`, jede Debug-Layer-/Validation-Zeile bricht den Test (`VIO_TEST_UPSCALER_NO_RESTORE=1` lässt die Zustände bewusst falsch – beide Layer schlagen an). |
| `tests/render3d/235` | Plugin-ABI (TEMPORAL-S4, braucht das Test-Plugin, sonst Skip): eine Bibliothek ohne `vio_upscale_plugin_get`, ein Plugin, das ABI 1 ablehnt, eines für ABI 2, eines mit zu kleiner Provider-Tabelle und eines für einen anderen Provider werden abgelehnt – `supported = false` mit Grund, keine Warnung, `'plugin'` leer – und nicht behalten: das passende lädt danach im selben Prozess (Steuerung über `VIO_TEST_UPSCALER_*`). |
| `tests/render3d/234` | Upscaler-Plugin fehlt (TEMPORAL-S4): mit `VIO_DLSS_PLUGIN` bzw. `vio.dlss_plugin_path` (gewinnt) auf einem Ort ohne `vio_dlss.dll` meldet jedes Backend DLSS `supported = false` ohne Warnung, der Grund nennt Datei und Einstellung, `vio_upscaler_info()['plugin']` ist `''` (FSR 3.1 nie ein Plugin), `render_size` `false`, `create` warnt. |
| `tests/render3d/232` | Vulkan-Validation bei nicht gebundenen Samplern (`'debug' => true`, jede Meldung bricht den Test): ein Textur-Slot hält noch einen Anhang des Ziels, in das der nächste Pass zeichnet (Post sampelt Anhang 1, nächster Frame/gleicher Frame zeichnet wieder hinein, Shader deklariert Sampler, bindet nichts) → Dummy statt Feedback-Loop (`VUID-vkCmdDrawIndexed-imageLayout-00344`); ungebundener Schatten-Sampler → Tiefen-Dummy mit Depth-Attachment-Usage (`VUID-VkImageMemoryBarrier2-oldLayout-01210`); dasselbe um einen nativen Upscaler-Dispatch (falls vorhanden). Auslöser: Engine-`VioNativeUpscalerTest` – deren TAA-Pass band den Slot zufällig neu, der native Pfad nicht. |
| `tests/render3d/229` | DLSS ohne Laufzeit (TEMPORAL-S4): mit `vio.dlss_path` auf einem Verzeichnis ohne `nvngx_dlss.dll` meldet jedes Backend `supported = false` mit Grund (D3D12/Vulkan: das fehlende Plugin `vio_dlss.dll` bzw. – mit Plugin – die fehlende `nvngx_dlss.dll`) **ohne Warnung**, `vio_upscaler_render_size()` ist `false`, `vio_upscaler_info()` hat `driver`, `create` warnt, Argumentvertrag von `render_size`. Gilt auch mit installiertem DLSS-Plugin auf einer RTX. Die DLSS-Tests mit Laufzeit (Konvergenz, Lebenszyklus, Preset – früher 230, 231, 233) laufen im Repo `php-vio-dlss` gegen php-vio + Plugin. |
| `tests/render3d/228` | Upscaler-Lebenszyklus (`vio_upscaler_*`, TEMPORAL-S3, braucht die FidelityFX-Laufzeit, sonst Skip): 100 Runden create / 3 Frames dispatch (wechselnde Anzeigegrößen, Qualitätsstufen, dynamische Auflösung, HDR, Reset, Schärfe, Pre-Exposure) / destroy außerhalb und innerhalb des Frames, der ihn benutzt hat – danach kein lebender Upscaler und kein Provider-Hostspeicher (`live`, `host_bytes`), ein zerstörter wird beim Dispatch abgelehnt; `vio_destroy` räumt einen lebenden ab. Sauber unter D3D12-Debug-Layer, Vulkan-Validation (+ Sync) und FSRs eigenem Debug-Checking (`'debug' => true`). |
| `tests/render3d/227` | FSR 3.1 konvergiert (`VIO_UPSCALER_FSR3`, TEMPORAL-S3, braucht die Laufzeit, sonst Skip): bekanntes Muster in 32×32 mit FSRs Jitter-Folge (`vio_upscale_jitter`, 32 Phasen) und ruhender Kamera auf 64×64 – RMSE gegen die Referenz in Anzeigeauflösung 0,0841 nach 1 Frame, 0,0637 nach einem Jitter-Zyklus, 0,0384 nach vier (bilinear 0,0741), auf D3D12 (Hardware, `headless_hardware`) und Vulkan bitgleich; das während des Dispatch gebundene Target nimmt danach einen Draw; außerhalb eines Frames / Ausgabe ohne `storage` abgelehnt. |
| `tests/render3d/226` | Native Upscaler ohne Laufzeit (TEMPORAL-S3): mit `vio.ffx_path` auf einem Verzeichnis ohne `amd_fidelityfx_*.dll` meldet jedes Backend (null, GL, D3D11, D3D12, Vulkan, Metal) `supported = false` mit Grund und **ohne Warnung**, `vio_upscaler_info()` hat seine Schlüssel (D3D12/Vulkan nennen die fehlende DLL bzw. „built without“), `vio_upscaler_create` lehnt mit Warnung ab, Argumentvertrag (Provider, Qualitätsstufe, Anzeigegröße → `ValueError`). |
| `tests/render3d/225` | Render-Targets als Storage-Images (`'storage' => true`, `VIO_FEATURE_RENDER_TARGET_STORAGE`, TEMPORAL-S0): RGBA16F + RGBA8 gezeichnet, ein Kernel liest/schreibt beide über `vio_render_target_texture()` + `vio_compute_bind_image` im Frame (async, ein späterer Draw sampelt das Ergebnis) und ein zweiter danach (sync); das Target bleibt Render-Target (zweiter Draw ohne Clear) und raw lesbar. D3D12 (`ALLOW_UNORDERED_ACCESS`, UAV im eigenen Format, Übergang aus `RENDER_TARGET`/`PIXEL_SHADER_RESOURCE`) und Vulkan (`STORAGE`, ruht in `GENERAL`, RGBA8 als R8G8B8A8); GL/D3D11/Metal lehnen die Option ab. |
| `tests/render3d/224` | Raw-Readback (`vio_read_render_target($rt, -1, $i, ['raw' => true])`, TEMPORAL-S0): sieben Attachments (RGBA16F, RG16F, R16F, R32F, RGBA8, R11G11B10F, RGB10A2) mit exakt darstellbaren Werten inner- und außerhalb [0, 1], obere Hälfte anders: Bytes bitgenau, oben zuerst wie beim RGBA8-Readback, RGBA8 überall in R, G, B, A. |
| `tests/render3d/223` | Tiefe eines Farb-Targets sampeln (`vio_render_target_texture($rt, VIO_RT_DEPTH)`, `VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE`, TEMPORAL-S0): gleich der Tiefe eines depth_only-Targets aus denselben Draws in derselben Bind-Kette (Farb-Target → MRT → Schatten), im Frame und danach; Re-Bind ohne Clear testet weiter gegen sie; das Schatten-Target bleibt unberührt; MSAA-Targets lehnen ab. |
| `tests/render3d/222` | MRT mit mehr als vier Attachments (`VIO_MAX_COLOR_ATTACHMENTS` = 8, TEMPORAL-S0): 4 × RGBA16F + RG16F + R8 in einem Draw, Readback je Attachment, das sechste gesampelt; acht RGBA8-Attachments, ein neuntes wird abgelehnt. |
| `tests/render3d/276` | Render-Target mitten im Frame anlegen, während ein anderes gebunden ist: das gebundene bleibt gebunden, der nächste `vio_clear` landet darin (depth-only 1×1 und Farbe 8×8). OpenGL band nach dem Anlegen des neuen FBO den Default-Framebuffer, der Clear ging auf den Bildschirm; `opengl_create_render_target` stellt jetzt FBO-Bindung, Tiefenmaske und Clear-Farbe des Aufrufers wieder her. Alle Backends. |
| `tests/render3d/275` | `vio_draw_instanced` in mehreren Kontexten nacheinander (256, dann 1, dann 512 Instanzen, jeder Kontext zerstört): jeder zeichnet. D3D11 hielt den Instanzpuffer in einer Funktions-static, die das Gerät überlebte – der zweite Kontext zeichnete nichts, ein zweites WARP-Gerät ging verloren (`DXGI_ERROR_DEVICE_REMOVED`). Der Puffer liegt jetzt in `vio_d3d11.draw_instance_buf` und wird in `d3d11_shutdown` freigegeben. Alle Backends. |
| `tests/render3d/260` | Sampler-Units wie auf OpenGL, auf jedem Backend: ein Sampler ohne `vio_set_uniform` liest Unit 0 bzw. sein `layout(binding)`, mehrere Sampler teilen sich eine Unit, eine Textur auf einer Unit, die kein Sampler liest, landet nirgends, ein auf eine andere Unit gesetzter Sampler verlässt die alte; beide Reihenfolgen von Bind und Uniform, je Fall ein frischer Kontext. Vorher lösten D3D11/D3D12/Vulkan Units statt Sampler auf: eine nie benannte Unit ging an den Sampler mit diesem *Index* (Textur auf Unit 0 → erster deklarierter Sampler), ein ungesetzter Sampler las, was sein Slot noch hielt (Code Rescue: FXAA ohne Bloom las die Szene als Bloom). |
| `tests/render3d/259` | `vio_bind_cubemap` auf beliebiger Unit, auf jedem Backend: ein `samplerCube` neben einem `sampler2D` liest auf Unit 0, 1, 7, 10 und 15 seinen eigenen Cube (aus Face-Daten und aus einem Cube-Target), Bind vor und nach `vio_set_uniform`, je Fall ein frischer Kontext (ein noch gebundener Cube aus einem früheren Fall verdeckte den Fehler). Vulkan gab die rohe GL-Unit an seinen Bind-Slot, der wie bei `vio_bind_texture` den Sampler-Index erwartet: auf jeder anderen Unit las der Cube 0 (Code Rescue: Environment-IBL auf Vulkan schwarz, Unit 10). |
| `tests/render3d/258` | `vio_clear` im Frame löscht nur das gebundene Ziel und wird nie zum Swapchain-Clear: eine vor `vio_begin` gemerkte Farbe löscht den Bildschirm, obwohl vorher Targets gebunden und weiß/grau gelöscht wurden, auch mit `'present' => true` und einem vor `vio_begin` gebundenen Target; Backends, die jeden Frame löschen (GL, Vulkan, Metal), behalten die gemerkte Farbe über Frames, D3D11/D3D12 löschen nur im Frame nach einem Clear außerhalb. Vorher merkten Vulkan, OpenGL und Metal auch den Clear eines Targets, der nächste Frame löschte den Bildschirm damit (Code Rescue: Schatten-Pass weiß → Bildschirm oben weiß). |
| `tests/render3d/257` | Zehn normale und sechs Vergleichs-Sampler in einem Fragment-Shader, jede Spalte liest ihre eigene Textur bzw. ihr Vergleichsergebnis, auf jedem Backend: jede Unit darf vergleichen (SAMPLER-LIMITS-PLAN; vorher D3D12/Vulkan fest 12 normale + 4 Vergleich, bis 2.39 8 + 8). |
| `tests/render3d/256` | `vio_begin($ctx, ['present' => bool])` (`VIO_FEATURE_EXPLICIT_PRESENT`) auf jedem Backend: `true` präsentiert einen Frame, dessen Target vor `vio_begin` gebunden wurde (wirkt wie ein Bind direkt danach), `false` präsentiert nichts – `vio_read_pixels` liefert weiter den letzten Frame, das Target rendert trotzdem –, zehn solche Frames hintereinander (mehr als Swapchain-Bilder), danach wieder präsentiert; ohne Option gilt die alte Regel, nur Vulkans „vor `vio_begin` gebunden = nicht präsentiert“ meldet einmal `E_DEPRECATED`. Nebenbefund: OpenGL verlor einen Bind vor `vio_begin` an den Headless-FBO. |
| `tests/render3d/253` | Objekte, die im laufenden Frame ihre letzte PHP-Referenz verlieren: Render-Target (einfach, zweimal im Frame, HDR, MSAA, MRT), Textur, Textur, die ihr Target überlebt, Cubemap, Mesh, Pipeline, je 4 Frames ohne Warten; danach noch ein Draw, Readback muss stimmen. Dazu `vio_destroy_render_target` auf ein gebundenes Target. Auf D3D12 ging vorher das Gerät verloren (RTX: `DEVICE_HUNG`, WARP: Access Violation), D3D11 las einen freigegebenen Wrapper, Vulkan zeichnete weiter in den alten Pass. |
| `tests/render3d/252` | `vio_opacity_micromap_bake`: Alpha-Textur → Mikro-Dreieck-Zustände. CPU-Teil ohne GPU (Größen, gleichförmiges Alpha, deterministische Bytes, Argumentfehler); dann ein asymmetrisches 64×64-Muster durch einen Quad, Subdivision 6: 2-State ohne Any-Hit gibt das Muster bis auf einen schmalen Kantenbereich wieder, 4-State mit ignorierendem Any-Hit trifft nur innerhalb der Maske und jeden tiefen Innenstrahl, mit annehmendem Any-Hit bleibt die leere Fläche leer und kein gedeckter Strahl geht verloren. Fängt jede falsche Reihenfolge, Barycentric-Vertauschung oder v-Spiegelung ab (D3D12, Vulkan). `VIO_REQUIRE_OPACITY_MICROMAP`. |
| `tests/render3d/220` | Opacity Micromaps (`VIO_FEATURE_OPACITY_MICROMAP`, SM69-PLAN Phase 4): der 164-Verdecker längs der Diagonale geteilt – 2-State-Map ohne Any-Hit (transparente Hälfte wird durchschossen), 4-State mit ignorierendem Any-Hit (Unbekannt-Zustände rufen ihn), `RAY_FLAG_FORCE_OMM_2_STATE`, dasselbe als Inline-Ray-Query im Compute-Kernel (D3D12 braucht `RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS`, ohne trifft die Query nichts), Argument-Vertrag (Länge, Format, Subdivision → `ValueError`; Map ohne Flag → Warning + `false`). `VIO_REQUIRE_OPACITY_MICROMAP`. |
| `tests/render3d/219` | Shader Execution Reordering (`VIO_FEATURE_SHADER_EXECUTION_REORDER`, Phase 3): Raygen über `hitObjectEXT` / `reorderThreadEXT` (D3D12: HLSL `dx::HitObject` + `dx::MaybeReorderThread` unter `lib_6_9`) schreibt dasselbe Bild wie der gewöhnliche Trace der 164-Szene; der Reorder-Hinweis ändert kein Ergebnis. `VIO_REQUIRE_SHADER_EXECUTION_REORDER`. |
| `tests/render3d/218` | 16-Bit-Sonderwerte (Phase 1, Vertragstest): `isnan`/`isinf` auf `float16_t` aus Bitmustern (NaN, ±Inf, 1.0, Denormale, 0, größtes Half) klassifizieren im Compute-Kernel auf jedem Backend mit `SHADER_FLOAT16` richtig; Eingaben über `unpackHalf2x16` (NVIDIA-GL kennt `uint16BitsToFloat16` nicht). |
| `tests/render3d/217` | Kette von Render-Targets ohne Unbind dazwischen: Target k sampelt Target k−1 (+0,1 Rot), mehrere Frames mit verschiedenen Startfarben. D3D12 ließ das abgehende Target im Zustand `RENDER_TARGET` (NuGet-WARP 1.0.21 las schwarz/veraltet, `vio_upscale`-Passes in 208 trafen es) – `d3d12_record_bind_render_target` überführt seine Farbe nach `PIXEL_SHADER_RESOURCE`. |
| `tests/render3d/216` | Long Vectors (`VIO_FEATURE_LONG_VECTOR`, Phase 2): GLSL-Kernel mit `GL_EXT_long_vector` (`vector<float, 12>`) lädt, rechnet elementweise, speichert – Ergebnis wie CPU auf Vulkan; D3D12 über `vio_compute_pipeline(['hlsl' => …])` mit `vector<float, 12>` (SPIRV-Cross schreibt für Vektoren > 4 ungültiges HLSL), der Override wird wirklich genommen. `VIO_REQUIRE_LONG_VECTOR`. |
| `tests/window/215` | Wayland-Plattform (A3, nur mit `vio_platform() === 'wayland'`): OpenGL (EGL, Core ≥ 3.3) und Vulkan headless exakt 48×32 auf einem xdg-Toplevel mit Clear-Readback, `wl_surface` als natives Handle, Outputs als Monitore mit sortierten Modi, `vio_set_window_size` außerhalb des Vollbilds. Eingaben kann ein Wayland-Client keinem anderen schicken – die Linux-CI fährt dafür die ganze Suite (Injection-Tests) auf einem headless weston. |
| `tests/window/214` | X11-Plattform (A3, nur mit `vio_platform() === 'x11'` und `DISPLAY`): OpenGL (GLX, Core ≥ 3.3) und Vulkan headless exakt 48×32 mit Clear-Readback, X-Fenster-ID, Monitore/Videomodi aus XRandR; echte X-Ereignisse aus einer zweiten Display-Verbindung (`XSendEvent` per FFI im Kindprozess): Taste mit Auto-Repeat, Text über die Eingabemethode, Maustasten, Räder als Buttons 4/6. Ohne FFI meldet der Eingabeteil einen Skip. |
| `tests/window/213` | Win32-Plattform (A2, nur mit `vio_platform() === 'win32'`): OpenGL (WGL-Leiter, Core ≥ 3.3), D3D11, D3D12 und Vulkan öffnen headless exakt 48×32 und lesen ihren Clear zurück; echte Fenster-Nachrichten per `PostMessageW` (FFI im Kindprozess): Tasten nach Scancode samt Extended-Bit (rechtes Strg) und Auto-Repeat, Text als UTF-16-Surrogatpaar (U+1F600), Maustasten inkl. X1, beide Räder (Neigung rechts = −x wie GLFW); Monitore (primärer zuerst) und aufsteigende Videomodi aus den Display-APIs. |
| `tests/core/212` | Audit-Gate der Plattformschicht (A1): kein `glfwXxx`/`GLFW_*` außerhalb `src/platform/glfw/` (Kommentare ausgenommen); `vio_platform()` nennt eine bekannte Plattform, ein headless Kontext meldet seine Größe, Monitore und Gamepads sind Arrays. |
| `tests/core/247` | Stub-Parität: `vio.stub.php` deklariert genau die registrierten Funktionen (`get_extension_funcs('vio')`, u. a. `vio_gpu_flush`); `VIO_KEY_KP_0`–`VIO_KEY_KP_EQUAL` (320–336) sind registriert; `VIO_UINT1`–`4`, `VIO_SHADER_HLSL` und `VIO_KEY_LAST` bleiben intern (Begründung in `include/vio_types.h`). `php_vio_arginfo.h` wird von Hand gepflegt – `gen_stub.php` lehnt den Stub ab (`callable(...)`-@param bei `vio_on_key`). |
| `tests/core/246` | Audit-Gate miniaudio-Namensraum: `src/vio_miniaudio_ns.h` benennt genau die externen Symbole des vendorten `miniaudio.h` (MA_API-Funktionen + `ma_atomic_global_lock`) in `vio_ma_*` um; keine Quelle bindet `miniaudio.h` an `src/vio_miniaudio.h` vorbei ein; die Implementierung wird aus `src/vio_miniaudio_impl.c` gebaut, nie aus `vendor/miniaudio/`. |
| `tests/core/329` | Audit-Gate Bilddekoder: kein `stbi_*`-Aufruf und kein `stb_image.h` außerhalb `src/vio_image.c` (dort `STB_IMAGE_STATIC`). In einer statischen Laufzeit liegt php-glfws `stb_image` (`STBI_MALLOC emalloc`) unter denselben Namen; `vio_texture_load_async` stürzte dort im Lade-Thread ab. |
| `tests/render3d/205` | Lücken der Geometry-Stage auf jedem Backend mit GS: `VIO_TRIANGLE_STRIP_ADJACENCY` (GL-Tabelle 10.1, Paare (Vertex, Nachbar) bis auf Rotation – Vulkan rotiert ungerade Dreiecke), `gl_PrimitiveID` aus dem GS im Fragment-Shader, Texturen in VS und GS, Interface-Blöcke VS → GS → FS, GS hinter Tessellation (Metal lehnt das ab). Auf D3D: `gl_PrimitiveID` läuft als flaches Varying auf Location 30, GS-Eingangsblöcke werden je Member aufgeteilt, Vertex-Texturen binden auf D3D11 auch an den VS und auf D3D12 über eigene VS-Tabellen (Root-Parameter 20/21). |
| `tests/render3d/211` | Rate Maps (A16): 192er-Ziel mit Qualität 1 / 0,25 / 1 je Achse – mit `VIO_FEATURE_RASTER_RATE_MAP` kleinere physische Größe, in der Ecke (Qualität 1) liegt jeder Pixel am Ort des Vollraten-Bilds (NDC-Gradient in Rot/Grün; Metal glättet die Zonengrenzen – 149 statt 144 physische Pixel – und resampelt auch Qualität-1-Zonen, harte Kanten verwischen dort leicht), die Streifen (Blau) sind in der Mitte gröber; ohne Feature identisches Bild; fehlerhafte Maps → `ValueError`. |
| `tests/render3d/210` | `vio_compute_pipeline(['msl' => …])` (A17): auf Metal läuft der MSL-Kernel (Ergebnis ×3+1 statt ×2), anderswo die GLSL; kaputtes MSL wird abgelehnt; mit `caps['tensors']` ein `tensor_inline`-Kernel. |
| `tests/media/248` | Live-Audio auf der Offline-Engine (`vio_audio_init(['device' => false])`, `vio_audio_render()` mischt deterministisch, kein Gerät): 1-kHz-Ton gemessen per RMS/Nulldurchgängen – 2D-Sound (`'spatial' => false`) ignoriert Listener und Position, `vio_audio_pan`/`vio_audio_pitch` wirken während des Abspielens (Pan geklemmt), Dämpfungsmodelle inverse/linear/exponential mit min/max-Distanz, Rolloff, min_gain, Kegel (`vio_audio_cone`/`vio_audio_direction`), links/rechts und Up-Vektor des Listeners (kopfüber vertauscht die Seiten, 6-Argument-Aufruf behält ihn), relative Positionierung, Doppler (Quelle nähert/entfernt sich, Listener-Geschwindigkeit, Schallgeschwindigkeit, Faktor 0); Play-Optionen werden vor jeder Änderung geprüft; alle Argumentfehler. |
| `tests/media/249` | Live-Audio auf einer Geräte-Engine (Null-Backend): Listener-Aufrufe vor dem Init warnen, `vio_audio_listener_state()` = false; Setter erreichen den laufenden Sound (`vio_audio_state`), Listener mit/ohne Up-Vektor, Geschwindigkeit, Schallgeschwindigkeit; `vio_audio_render` verlangt eine Offline-Engine; ungeladener `VioSound` ist ein No-Op. |
| `tests/media/244` | Backend-Wahl der Audio-Engine: `vio_audio_backends()` (`null` zuletzt), `vio_audio_init(['backends' => ['null']])` vor dem ersten Sound, `vio_audio_backend()`, Fehlerfälle (unbekannter Name, leer, falscher Typ, zweites Init mit Liste); ein 0,25-s-WAV läuft auf dem Null-Gerät in Echtzeit durch und endet von selbst. |
| `tests/media/241`–`243` | Ogg Opus / Ogg Vorbis (vendorte Xiph-Libs): 241 dekodiert von ffmpegs libopus/libvorbis erzeugte Dateien (`vio_audio_info`/`vio_audio_decode`: Format, Kanäle, Raten, Frames sample-genau, 440-Hz-Ton erkennbar; Pfad, Bytes, `data://`; Fehlerfälle), 242 `vio_audio_encode` Rundreise (Opus 48 kHz stereo und 24 kHz mono, Vorbis q5/ABR: Länge sample-genau dank Pre-Skip/End-Trim, SNR, deterministische Bytes, alle Optionen, Fehler), 243 `vio_audio_load`/`vio_audio_load_data` spielen Opus/Vorbis/`data://`-WAV, der Audio-Thread dekodiert bis zum Ende. 241/242 brauchen kein Audiogerät; 243 (wie 016/033/060) läuft per `--ENV-- VIO_AUDIO_BACKEND=null` auf miniaudios Null-Gerät – auf jedem CI-Runner, auch ohne Soundkarte – und prüft, dass WAV, Opus und Vorbis ~0,5 s gemischt werden und dann enden. 245 liest Opus/Vorbis per `vio_audio_info`/`vio_audio_decode`/`vio_audio_load` aus einem PHAR (skippt ohne phar-Extension, die Linux-CI lädt sie nicht). |
| `tests/media/209` | Recorder-Encoder (VIDEO-ENCODE-PLAN, A39): 24 Frames 256×144 mit `software` und `auto` auf jedem Backend, zurückgelesen mit `vio_video_info` / `vio_video_frame` – Frame-Zahl, Größe, wandernde und stehende Fläche an ihrem Ort in ihrer Farbe; `vio_recorder_info` nennt den Encoder; `VIO_REQUIRE_ZERO_COPY=d3d11` verlangt auf dem Hardware-Host D3D11 ohne CPU-Kopie. |
| `tests/render3d/208` | `vio_upscale` (UPSCALE-PLAN, A21) 32→64 gegen dieselbe Szene in 64: spatial (kantenadaptives Lanczos-2) halbiert den Fehler gegenüber bilinear und hat die doppelte Kantenenergie, Schärfen schärft, Flächen bleiben exakt; temporal mit 16 gejitterten Frames ≈ ein Drittel des spatial-Fehlers, `reset` verwirft die Historie, Kameraschwenk mit Bewegungsvektoren ohne Geisterbilder; Swapchain-Ziel = RT-Ziel, Argument-Vertrag; auf Metal (macOS 13+) zusätzlich MetalFX. |
| `tests/render3d/207` | Aufgezeichnete Draw-Folgen (`vio_bundle` / `vio_draw_bundle` / `vio_bundle_info`, BUNDLE-PLAN, A38): ein Bundle rendert byte-gleich wie dieselben Einzel-Draws (Pipeline-Wechsel, Texturen je Record), in Swapchain und RT, Uniforms nach dem Aufzeichnen wirken nicht, es hält seine Objekte, ein großes Bundle (1200 Records) fällt bei der ersten nativen Aufnahme auf das Abspielen zurück und ist danach nativ, Freigabe mitten im Frame; Vulkan, D3D11 und D3D12 zeichnen nativ auf. |
| `tests/backends/206` | Pass-Wechsel in einem Frame auf jedem Backend: 32 Schritte zwischen Swapchain (Spalten müssen über jede Rückkehr erhalten bleiben), 4x-MSAA-Target (Readback mitten im Frame), Cube-Faces, Array-Layern und depth_only-Target, mit async Compute und `vio_compute_wait` dazwischen. Vulkan meldet `dynamic_rendering`, `synchronization2`, `timeline_semaphore` in `vio_backend_info()['caps']` (VULKAN-MODERN-PLAN, A37); vorher lehnte Vulkan `vio_read_render_target` im Frame ab. |
| `tests/render3d/204` | Sampler-Feedback aus GLSL: `VIO_SAMPLER_FEEDBACK_GLSL` voranstellen, `vio_write_feedback(u_tex, uv)` aufrufen – 256er-Mip-Kette auf 32×32 meldet Mip 3 je Region (Kartenform wie der Hardware-Pfad), Clear leert, ein Viertel vergrößert gezeichnet meldet nur Region 0 mit Mip 2, ungebunden wird nichts geschrieben. Nebenbefunde: `vio_update_buffer` + `vio_storage_buffer_read` lieferte auf D3D11/D3D12 die alte Readback-Kopie; ein ungebundener Pixel-Root-UAV beim Schreiben entfernte auf Hardware das D3D12-Gerät. |
| `tests/render3d/203` | Fragment-Storage-Buffer: `atomicAdd`-Zähler und ein Wert je Pixel über `vio_bind_fragment_storage_buffer` (zwei Bindings gleichzeitig), Readback mitten im Frame und danach, zweiter Draw im selben Frame, Binding 4 → `ValueError`, `null` löst. |
| `tests/render3d/202` | `vio_trace_rays` innerhalb von `vio_begin`/`vio_end`: in die Frame-Liste bzw. den Frame-Command-Buffer aufgezeichnet (D3D12 wie async Compute, Vulkan Pass schließen → Trace → mit LOAD fortsetzen, Set aus den Per-Frame-Compute-Pools), ein folgender async Compute-Dispatch sieht die Trace-Schreibzugriffe, Readback mitten im Frame und danach, Zeichnungen vor und nach dem Trace bleiben im Bild, Pipeline-Freigabe direkt danach. |
| `tests/render3d/201` | `vio_rt_bind_texture`: Raygen und Closest-Hit sampeln Texturen (`sampler2D` an Binding 2/3; D3D12 `Texture2D t<N>` + statischer Sampler `s<N>`), Rebind ersetzt, Binding 16 → `ValueError`. |
| `tests/render3d/200` | RT-Pipeline-Gruppen: zwei Miss-Shader (`missIndex`), zwei Hit-Gruppen (Instanz-`hit_group`), ein Callable, Shader-Records je Gruppe (`shaderRecordEXT` / D3D12-Root-Konstanten `b0, space1`), Instanz-`mask` gegen die Cull-Maske; leere Miss-Liste → `ValueError`. |
| `tests/render3d/199` | `vio_acceleration_structure_update`: nur Transforms ändern sich → `'refit'` (TLAS in place, `ALLOW_UPDATE`), andere Instanzliste mit bekannten Meshes → `'rebuild'` (neuer TLAS über die vorhandenen BLAS), neues Mesh → `'full'`; 20 Refits hintereinander, im Frame → `false` (Struktur unverändert), leere Liste → `false`. |
| `tests/render3d/198` | Tessellations-Varyings auf jedem Backend: Interface-Blöcke VS → TCS → TES, Struct-, `mat2`- und Patch-Block-Varyings, Lesen fremder Kontrollpunkte nach `barrier()`, `gl_ClipDistance` durch beide Tess-Stages (linke Hälfte geclippt). Vorher lehnte D3D Blöcke/Structs ab, las nach `barrier()` Nullen und verlor die Clip-Distanz; GL schaltete Clip-Planes nie ein. |
| `tests/render3d/197` | Texturen in Mesh- und Task-Stages: ein Mesh-Shader liest `sampler2D` und `sampler2DArray`, ein Task-Shader entscheidet über eine Maskentextur, welche Mesh-Gruppen starten, der Fragment-Shader teilt sich dieselbe Textur. Task und Mesh benutzen ihre Sampler in anderer Reihenfolge – vorher landete der Task-Sampler auf dem Register des anderen (Register je Stage nach SPIR-V-Id gezählt). |
| `tests/render3d/196` | Multisampled Depth-only-Targets (`'depth_only' => true, 'samples' => 4`): Tiefe wird multisampled gerendert und zum Sampeln mit der `'depth_reduction'` des Targets aufgelöst (MAX/MIN über die Samples; GL/D3D11/D3D12/Vulkan per Vollbild-Pass, Metal per `depthResolveFilter`); MIN hält mehr Kantentexel nah als MAX, keine Zwischenwerte. |
| `tests/render3d/195` | Multisampled Cube- und Array-Targets: jede Face/Schicht behält eigene Samples und Tiefe (MS-Array), wird beim Verlassen aufgelöst, Rebind behält den Inhalt, andere Schichten bleiben unberührt, die Diagonale ist geglättet. |
| `tests/render3d/194` | Multisampled MRT-Targets: jedes Attachment wird aufgelöst (Kante geglättet). Vorher zeichnete D3D11 mit MSAA-MRT gar nichts (nur Attachment 0 war multisampled) und GL renderte MRT stillschweigend single-sampled. |
| `tests/render3d/193` | Tiefen-Targets mit Mip-Kette (`'depth_only' => true, 'mipmaps' => true`, `'depth_reduction' => VIO_DEPTH_REDUCE_MAX`/`_MIN`, `VIO_FEATURE_DEPTH_MIPMAPS`): `vio_generate_mipmaps` baut jede Stufe als Max/Min der 2×2-Texel darunter (Hi-Z); Stufe 1 und 4 per `texelFetch` gegen die eigenen Level-0-Werte, eine Kette im Frame, eine danach; Targets ohne Kette lehnen ab. |
| `tests/render2d/192` | Vertikaltext (`'vertical' => true`, HarfBuzz TTB): Spalten von oben nach unten ab (x = rechter Rand, y = oben), `'\n'` beginnt die nächste Spalte links, vertikale Formen der Interpunktion; `vio_text_measure` tauscht die Achsen (Breite = Spalten × Zeilenhöhe). Braucht einen CJK-Systemfont. |
| `tests/render3d/191` | ASTC (`VIO_FORMAT_ASTC_4x4/5x5/6x6/8x8`, `VIO_FEATURE_TEXTURE_COMPRESSION_ASTC`): ein handkodierter Void-Extent-Block dekodiert in jeder Blockgröße und aus KTX2, wo das Flag gesetzt ist (Apple-GPUs, Vulkan/GL mit ASTC-LDR); sonst lehnt `vio_texture` mit Warnung ab. |
| `tests/render3d/190` | KTX2 mit sechs Faces → `VioCubemap`, mit Tiefe → 3D-`VioTexture` (RGBA8 / R8, `mip_offset`), BC-Cubes werden abgelehnt; `vio_cubemap(['faces' => [RGBA-Strings], 'width', 'height'])`. |
| `tests/render2d/189` | Glyph-Atlas füllt sich bei Bedarf: `vio_font` rasterisiert nichts, `vio_text` nur die neuen Glyphen (Teilrechteck-Upload über `update_font_atlas`), `vio_text_measure` gar nichts (`vio_font_info`); über mehrere Frames angekommener Text gleicht pixelgenau einem frischen Font. |
| `tests/render3d/188` | `vio_read_pixels` liefert auf jedem Backend den neuesten Frame: nach jedem Frame, nach mehreren ungelesenen Frames in flight, nach einem Offscreen-Frame und mitten im Frame (D3D11 lieferte dort den vorigen Frame). Vulkan wartet nur noch auf den Fence des kopierenden Frames statt `vkDeviceWaitIdle`. |
| `tests/core/187` | Kalibrierlauf (`vio_benchmark_backends`, `vio_create('auto', ['benchmark' => true])`): dieselbe Szene (64 Draws in ein RT, Post-Pass, async Compute; headless auf der GPU) auf den drei besten Kandidaten, Ergebnis nach ms sortiert, Cache `vio-benchmark.json` je (Backend, Adapter, Treiber, vio-Version) – ein Treffer überspringt den Lauf; ein im Cache schnellster Kandidat gewinnt `auto` (`selected_by` = `benchmark`, `benchmark_ms` je Kandidat). |
| `tests/core/186` | Scoring für `auto` (`prefer`, `require`, `vio_rank_backends`): Herstellerprofil (NVIDIA d3d12 > vulkan > d3d11, AMD vulkan > d3d12, ältere Intel-iGPUs d3d11, Apple metal, Linux vulkan > opengl, `compat` d3d11/opengl vorn), Software-Rasterizer zuletzt, `require` filtert; simuliert über `VIO_TEST_ADAPTERS` (JSON mit Plattform), unerfüllbares `require` → `false` mit Warnung; `vio_backend_info` meldet `selected_by` und die Kandidaten. |
| `tests/core/185` | `vio_adapters()` ohne Kontext: je Backend die Adapter (Name, PCI-Vendor/-Device, Treiber, Gerätetyp, VRAM, Hardware-Features als `VIO_FEATURE_*`), diskrete zuerst, WARP/Software zuletzt; der Adapter eines geöffneten Kontexts ist dabei; GL kennt nur den Adapter des lebenden Kontexts; unbekanntes Backend → `ValueError`. |
| `tests/core/184` | `vio_backend_info` auf jedem Backend (vorher nur Metal): API, Gerät, Shading-Sprache mit Stufe in Benutzung und Maximum (HLSL-Shader-Model, SPIR-V der Instanz/des Device, GLSL), Familien, Caps, PCI-Vendor + Name, Treiber, Gerätetyp, VRAM. |
| `tests/render3d/183` | Multiview mit Geometry- und Tessellations-Stages (`VIO_FEATURE_MULTIVIEW_GEOMETRY` / `_TESSELLATION`): `gl_ViewIndex` im GS bzw. in der TES färbt je View, jede View landet in ihrem Layer; ohne Flag lehnt `vio_shader` die Kombination ab. Vulkan nativ (`multiviewGeometryShader`/`multiviewTessellationShader`), D3D12 reicht die View vom Vertex-Shader durch (SPIRV-Cross nimmt `SV_ViewID` nur in VS/PS). |
| `tests/render3d/182` | Multiview per Instancing auf D3D11 und auf GL ohne `GL_OVR_multiview2` (`VIO_GL_EMULATE_MULTIVIEW=1` erzwingt es): Views × Instanzen je Draw, `gl_ViewIndex` in beiden Stages, Instanzdaten je Nutzer-Instanz, indirekte Datensätze, `vio_feature_info` meldet die Emulation, SPIR-V-Eingabe wird abgelehnt. |
| `tests/render3d/181` | Draw-Parameter auf D3D12 unter SM 6.8: `gl_BaseVertex`/`gl_BaseInstance` über die `b13`-Root-Konstanten – je Datensatz eines indirekten Multi-Draws (4/3 und 8/5), 0 bei `vio_draw` – unter FXC 5.1, festgelegtem SM 6.0/6.5 und SM 6.8; Vulkan und GL als Referenz. |
| `tests/render3d/180` | Getrennte Textur- und Sampler-Objekte in Set 0 (`texture(sampler2D(u_tex, u_smp), uv)`) auf jedem Backend; die Textur nimmt die Unit aus `vio_set_uniform`, auch gegen die Deklarationsreihenfolge. Vorher zeichnete Vulkan nichts (Notice) und GL lehnte den Shader ab. |
| `tests/render3d/179` | Bindless in Compute-Kernels: ein Kernel liest `vio_textures[]` und `vio_cubes[]` über Slots aus einem Storage-Buffer, synchron und als async-Dispatch im Frame (D3D12, Vulkan, Metal). |
| `tests/render3d/178` | Bindless-Cubemaps und -Texture-Arrays: `vio_texture_index` nimmt `VioCubemap` (`vio_cubes[]`, Set 1 Binding 5) und Array-Texturen (`vio_texture_arrays[]`, Binding 6) im selben Slot-Raum wie 2D; Faces und Layer stimmen, ein freigegebener Cube-Slot kommt als 2D-Slot zurück, 3D-Texturen bleiben draußen. |
| `tests/render3d/177` | Bindless-Sampler-Varianten: Set 1 Binding 1–4 = linear/repeat, nearest/repeat, linear/clamp, nearest/clamp; eine 2×1-Textur (rot \| blau) bei u = 0,4 und 1,1 liefert je Variante Mischung, Rot oder Blau (D3D12, Vulkan, Metal). |
| `tests/render3d/176` | `vio_texture_release_index`: ein freigegebener Bindless-Slot bleibt 4 `vio_begin` lang reserviert (Tabelle hält die Textur), danach Null-Eintrag und Wiedervergabe; die freigegebene Textur kann sofort unter neuem Slot zurück, andere Slots bleiben unberührt; doppelte Freigabe / fremde Textur → `false`. |
| `tests/render3d/175` | `vio_uniform_buffer` + `vio_bind_buffer` für Grafik-Shader: Vertex-Block an Binding 0, Fragment-Block an Binding 1, Update zwischen zwei Draws eines Frames (links rot, rechts grün), ein Puffer an einem ungenutzten Binding ändert nichts. Vorher schwarz auf GL und D3D11, D3D12 lehnte die Pipeline ab (Vulkan lief im Ausgangslauf nicht mehr). |
| `tests/render3d/174` | Das Vertex-Input-Layout folgt dem Mesh-Layout: Attribute gegen die Location-Reihenfolge (`[[loc 1, 3], [loc 0, 2]]`), ein vom Shader ungelesenes Attribut (Location 7) zwischen zwei gelesenen und das flache Layout liefern jeweils die richtige Farbe; vorher falsch auf D3D11, D3D12 und Vulkan. |
| `tests/render3d/173` | Eine gebundene Pipeline bleibt über `vio_end`/`vio_begin` gebunden (auf D3D12 bindet `begin_frame` sie auf der zurückgesetzten Liste neu), und `vio_draw` vor jedem `vio_bind_pipeline` scheitert nicht (D3D11/D3D12/Vulkan zeichnen nichts, GL nimmt den eingebauten Shader). Vorher zeichnete D3D12 ohne PSO und entfernte das Device. |
| `tests/core/172` | Benannte GPU-Zeitmarken: `vio_gpu_timestamp($ctx, 'name')` schließt einen Abschnitt (ab der vorigen Marke bzw. `vio_begin`), `vio_gpu_timings($ctx)` liefert `name => ms` des zuletzt fertigen Frames in Markenreihenfolge; ein schwerer Abschnitt wiegt mehr als ein leichter, doppelte Namen addieren sich, die Summe passt in `vio_gpu_frame_time`, höchstens 32 Marken, ohne Frame / ohne Feature `false`, Frames ohne Marken → `[]`. |
| `tests/core/171` | `vio_feature_info($ctx, VIO_FEATURE_*)` → `['supported', 'emulated', 'method']` für jede Konstante auf jedem Backend: `supported` = `vio_supports_feature`, `emulated` nur bei unterstützten Features und genau dann mit `method`; Metal emuliert Geometry-Stage, GS-Instancing und Multiview, GL/D3D/Vulkan führen GS/Tess/Multiview/Ray-Query nativ aus; unbekannte Konstante → alles `false`/`null`. |
| `tests/render3d/307` | `'depth_only' => true, 'storage' => true` (`VIO_FEATURE_DEPTH_STORAGE`, AGILITY-1621-PLAN Phase 3): ein Compute-Kernel liest die gezeichnete Tiefe und schreibt Tiefe, gegen die spätere Draws testen (im Frame async und außerhalb), danach Sampling und Readback; ein D24S8-Target dazwischen behält seine PSO-Variante; Stencil-Pipeline warnt; Backends ohne Feature lehnen die Option ab. `VIO_REQUIRE_DEPTH_STORAGE`. |
| `tests/core/306` | Shader Model 6.10 auf D3D12 (AGILITY-1621-PLAN): gemeldet und festlegbar als `610` (nie `70`), Grafik und Compute als `*_6_10`, ein HLSL-Kernel mit 48000 Bytes groupshared (`[GroupSharedLimit]`) und `GetGroupWaveIndex` läuft, unter 6.9 wird er abgelehnt; `VIO_REQUIRE_SM610` (Windows-CI auf NuGet-WARP). |
| `tests/core/170` | Shader Model auf D3D12 festlegen: `shader_model => 60..69` bzw. `610` liefert genau dieses DXC-Profil (über dem Maximum aus Device und DXC wird geklemmt, `5`/`51` bleiben FXC), versionsgebundene Flags (`SHADER_FLOAT16` ab 6.2, `COMPUTE_DERIVATIVES` ab 6.6) folgen, ein Draw unter 6.0 läuft; `VIO_D3D12_SHADER_MODEL` greift ohne Option, die Option gewinnt. |
| `tests/render3d/169` | `vio_submit_batch` rendert byte-gleich zu denselben Einzel-Draws (Pipeline-Wechsel, Datensatz ohne Pipeline/Texturen, Textur vor dem Batch gebunden, `u_tint` bleibt stehen, `u_offset` je Draw) auf jedem Backend (BATCH-SUBMIT-PLAN Phase 0). |
| `tests/render3d/165` | Sampler Feedback (`VIO_FEATURE_SAMPLER_FEEDBACK`, nur D3D12, SM 6.5 + Tier 0.9): Fragment-Stage als HLSL-Override (`'hlsl' => ['fragment' => …]`) mit `FeedbackTexture2D<SAMPLER_FEEDBACK_MIN_MIP> vio_feedback : register(u0, space2)` + `WriteSamplerFeedback`; eine 256²-Textur mit Mip-Kette auf ein 32²-Ziel gezeichnet meldet in jeder Region Mip ≈ 3, nach `vio_sampler_feedback_clear` keine; ohne Flag liefern bind/read/clear `false`. `VIO_REQUIRE_SAMPLER_FEEDBACK=d3d12` macht das Backend Pflicht. |
| `tests/render3d/160` | Shading-Rate-Bild (`VIO_FEATURE_SHADING_RATE_IMAGE`, `vio_set_shading_rate_image`, `vio_shading_rate_tile_size`): 2X2-Kacheln links, 1X1 rechts → links grob, rechts fein; Bild klebt über Frames, `null` löscht; falsche Byte-Zahl / Rate 99 → `false`; ohne Feature Kachelgröße 0 und `false`. D3D12 (Tier 2) und Vulkan (`attachmentFragmentShadingRate`, A18) — in der CI nicht ausführbar (WARP-Tier unbekannt, Diagnose druckt `shading_rate_image`). |
| `tests/render3d/161` | Bindless-Texturtabelle (`VIO_FEATURE_BINDLESS`, `vio_texture_index()`, BINDLESS-PLAN.md): 64 einfarbige Texturen, ein Draw mit 64 Quads, Slot als Vertex-Attribut → nicht-uniformer Index in `vio_textures[]` (Set 1) im Fragment-Shader; Slot stabil und eindeutig, die Tabelle hält die Texturen am Leben (PHP-Variablen vor dem Draw verworfen); ohne Flag `false`. Liest ein Render-Target (MoltenVK-Swapchain-Readback auf Retina ist nicht exakt). |
| `tests/render3d/163` | Inline-Raytracing (`VIO_FEATURE_RAY_QUERY`): `vio_acceleration_structure` (BLAS je Mesh, TLAS über Instanzen mit Transform) + `vio_bind_acceleration_structure`; `rayQueryEXT` im Fragment-Shader (Verdecker links / per Transform rechts / beide) und im Compute-Shader (4 Strahlen → 1 1 0 0); ohne Flag liefert `vio_acceleration_structure` `false`. Metal ab MSL 2.4 (M5: ausgeführt), D3D12 DXR 1.1 + SM 6.5, Vulkan `VK_KHR_ray_query` (lavapipe: ausgeführt; die Vulkan-Rundreise übersetzt `rayQueryEXT` mit GLSL 460). |
| `tests/render3d/164` | Raytracing-Pipeline (`VIO_FEATURE_RAYTRACING`): `vio_rt_pipeline` (Raygen / Miss / Closest-Hit, optional Any-Hit) gegen `vio_acceleration_structure`; `vio_trace_rays` (16×4, auch Tiefe 2) schreibt je Strahl den Payload über `vio_rt_bind_buffer` in einen Storage-Buffer: Treffer 100 + 10·`gl_HitTEXT` = 105 links, Miss 0 rechts, per Transform gespiegelt, Any-Hit mit `ignoreIntersectionEXT` + erzwungen nicht-opak → alles 0; ohne Flag `false`. Vulkan (GLSL `GL_EXT_ray_tracing`) auf lavapipe (Mesa 25.0, Debian trixie) ausgeführt, D3D12 (DXR 1.0, HLSL-Bibliothek `lib_6_3`) nur per DXC + mingw geprüft, Metal 0. `VIO_REQUIRE_RAYTRACING`. |
| `tests/render3d/163` | Inline-Raytracing (`VIO_FEATURE_RAY_QUERY`): `vio_acceleration_structure` (BLAS je Mesh, TLAS über Instanzen mit Transform) + `vio_bind_acceleration_structure`; `rayQueryEXT` im Fragment-Shader (Verdecker links / per Transform rechts / beide) und im Compute-Shader (4 Strahlen → 1 1 0 0); ohne Flag liefert `vio_acceleration_structure` `false`. Metal ab MSL 2.4 (M5: ausgeführt), D3D12 DXR 1.1 + SM 6.5, Vulkan `VK_KHR_ray_query`. |
| `tests/render3d/166` | Work Graphs (`VIO_FEATURE_WORK_GRAPHS`, `vio_work_graph` / `vio_work_graph_bind_buffer` / `vio_dispatch_graph`): zweiknotiger `lib_6_8`-Graph, der Einstiegsknoten verteilt je CPU-Record `count` Records an einen Thread-Knoten, der atomar in einen Storage-Buffer addiert (Summe + Startzahl, zweiter Dispatch auf demselben Backing Memory, Dispatch im Frame); Vertrag (ohne `hlsl`, `record_size` 0, unbekannter Einstieg, zu kurze Records); `vio_swapchain_info()['agility_sdk']` auf jedem Backend (null: 0). Nur D3D12 (Agility SDK ≥ 1.613 über `VIO_AGILITY_SDK`, WorkGraphsTier 1.0); HLSL nur per DXC geprüft. `VIO_REQUIRE_WORK_GRAPHS`. |
| `tests/render3d/162` | Mesh- und Task-Shader (`VIO_FEATURE_MESH_SHADER`, `vio_shader(['task' => …, 'mesh' => …, 'fragment' => …])`, `vio_draw_mesh_tasks`/`_indirect`): Task-Stage startet Mesh-Gruppen nur für gerade Gruppen-IDs (Payload), Mesh-Stage emittiert je Gruppe ein Quad mit Per-Primitiv-Farbe × Mesh-Uniform; nur Mesh; indirekt (3 × uint32); Orientierung gleich einer Vertex-Pipeline; Vertrag (`vertex` + `mesh`, `task` ohne `mesh`, ohne Flag abgelehnt). Ausgeführt auf Metal (M-Serie, MSL ≥ 3.0); D3D12 (SM 6.5 + `MeshShaderTier`, nicht auf WARP) und Vulkan (`VK_EXT_mesh_shader`, nicht MoltenVK) nur Text-/Compile-geprüft. `VIO_REQUIRE_MESH_SHADER`. |
| `tests/backends/168` | D3D12 mit `vio.debug=1`: eine direkt nach `vio_end` freigegebene Pipeline wird erst nach dem Fence ihres Frames freigegeben; vorher beendete der Debug-Layer den Prozess (PSO gelöscht, während die GPU ihn noch nutzt). Ohne installierten Debug-Layer läuft der Test einfach mit. (149–167 sind vom Feature-Stack #50–#65 belegt.) |
| `tests/render3d/167` | Kooperative Matrizen (`VIO_FEATURE_COOPERATIVE_MATRIX`, `vio_cooperative_matrix_shapes`, `GL_KHR_cooperative_matrix`): ein Compute-Kernel rechnet D = A·B + C als 2×2-Kacheln mit `coopMatMulAdd` (K = 2 Kacheln) in einer gelisteten Form (float16/float32 oder float32), ganzzahlige Werte → bitgenau gleich der CPU; Liste ohne Flag (oder Flag ohne Liste) ist ein Fehler, Metal unter MSL 3.1 meldet nichts. Ausgeführt auf Metal (M-Serie, 8×8×8 half/half, half/float, float/float über SPIRV-Cross → `simdgroup_matrix`); Vulkan (`VK_KHR_cooperative_matrix`, nicht MoltenVK) nur kompiliert; D3D12 0. `VIO_REQUIRE_COOPERATIVE_MATRIX`. |
| `tests/render3d/159` | Shading-Rate pro Primitiv (`VIO_FEATURE_SHADING_RATE_PRIMITIVE`): Vertex-Stage schreibt `gl_PrimitiveShadingRateEXT` (2×2 = 5, auf Vulkan und D3D12 gleich kodiert) und überschreibt `vio_set_shading_rate`; Pipelines ohne den Write behalten die gesetzte Rate. **Nirgends ausführbar** (lavapipe ohne VRS, WARP nur SM 6.2, MoltenVK/Metal ohne VRS) — D3D12-HLSL nur per DXC geprüft. |
| `tests/render3d/158` | Multiview (`VIO_FEATURE_MULTIVIEW`, `vio_shader(['view_count' => N])`): ein Draw rendert jede View in Layer `gl_ViewIndex` eines mit `VIO_RT_ALL_LAYERS` gebundenen Layered-RTs — Fragment- und Vertex-Arbeit je View, Instancing (Instanz-Attribute stepen je Instanz, nicht je (Instanz, View)), 4 Views, indirekter Draw, Optionsvertrag (2..4, ohne Flag abgelehnt). CI-Pflicht auf allen vier Backends: OpenGL (llvmpipe, `GL_OVR_multiview2`), Vulkan (lavapipe), D3D12 (WARP, SM 6.2), Metal (macOS-Runner). |
| `tests/render3d/155` | 16-Bit-Floats (`VIO_FEATURE_SHADER_FLOAT16`): Half-Addition auf exakten Eingaben (`half(2048) + 1` rundet auf 2048, Summe 2048.75; mit 32 Bit 2049.75) — beweist echte halbe Genauigkeit (HLSL `min16float` wäre nur ein Hinweis). Ungenaue float→half-Konvertierungen sind kein Beweis: Treiber falten sie weg (lavapipe, NVIDIA behält `half(2049)` = 2049). |
| `tests/render3d/156` | Draw-Parameter (`VIO_FEATURE_BASE_VERTEX`): indirekter Draw mit baseVertex 4 / firstInstance 3 liefert `gl_BaseVertex`/`gl_BaseInstance` = (4, 3), `vio_draw` (0, 0); Vertices 0..3 sind degeneriert, ein ignorierter Base Vertex zeichnet nichts. |
| `tests/render3d/157` | Compute-Derivate (`VIO_FEATURE_COMPUTE_DERIVATIVES`): `derivative_group_quadsNV`, `dFdx`/`dFdy` von 3x + 5y ergeben überall (3, 5); Metal muss 0 melden. |
| `tests/render3d/154` | 64-Bit-Atomics (`VIO_FEATURE_ATOMIC64`): 64 Threads rennen mit (Tiefe << 32 \| ID)-Schlüsseln auf vier `uint64_t`-Slots (`atomicMax`, `atomicMin`, `atomicAdd` über 2³⁹, `atomicCompSwap` mit genau einem Gewinner) — jede 32-Bit-Kürzung fällt auf; Metal muss 0 melden. CI-Pflicht auf lavapipe. |
| `tests/render3d/152` | Quad-Operationen im Fragment-Shader (`VIO_FEATURE_SUBGROUP_QUAD`): `subgroupQuadSwapHorizontal/Vertical/Diagonal` und `subgroupQuadBroadcast` liefern für jedes Pixel die 2×2-Nachbarn (gerade ausgerichtete Quads, unabhängig von der Zeilenrichtung); Metal folgt `quad_group` (MSL 2.1). CI-Pflicht auf lavapipe und (über `VIO_REQUIRE_SM6`) auf WARP. |
| `tests/render3d/153` | Baryzentrische Koordinaten (`VIO_FEATURE_BARYCENTRICS`): `gl_BaryCoordEXT` gleich der interpolierten Einheitsvektoren der Vertices (Vertex-Reihenfolge, zwei Dreiecke ohne geteilte Vertices); Metal folgt `barycentrics` (MSL 2.2), D3D12 braucht SM 6.1 + `BarycentricsSupported`. CI-Pflicht auf WARP (`VIO_REQUIRE_BARYCENTRICS=d3d12`); lavapipe hat die Extension nicht, Vulkan ist nur lokal (MoltenVK) belegt. |
| `tests/backends/150` | Metal-Versionsleiter: `vio_backend_info()` (MSL-Version in Benutzung und Maximum, GPU-Familien, Caps), jede Stufe bis zum OS-Maximum per `msl_version` erzwingbar, versionsgebundene Caps folgen der Stufe, Clamping (unter 2.0 → 2.0, über Maximum → Maximum, zwischen Stufen → darunter), `VIO_METAL_MSL_VERSION` greift ohne Option, Option gewinnt; `null` liefert `false`. |
| `tests/render3d/151` | Dieselbe Szene auf jeder MSL-Stufe 2.0 … OS-Maximum: 3D-Draw mit Uniform + Textur in ein RT (Readback), Compute, emulierter GS, Tessellation (ab 2.1, darunter abgelehnt), 2D-Batch. |
| `tests/render3d/149` | Subgroup-Operationen (`VIO_FEATURE_SUBGROUP`): Compute-Shader mit `subgroupAdd`/`subgroupBroadcastFirst`/`gl_SubgroupSize` (Ergebnisse unabhängig von der Wave-Größe konsistent) und Fragment-Shader mit `subgroupAllEqual`/`subgroupAdd`; D3D12 über SM 6 (DXC), Metal muss das Flag melden, wenn `vio_backend_info()` `simd_group` meldet (ab MSL 2.2), Vulkan/GL nach Device-Eigenschaften. Linux-CI: Pflicht auf lavapipe (`VIO_REQUIRE_SUBGROUP=vulkan`); der GL-Pfad läuft dort nicht (llvmpipe ohne `GL_KHR_shader_subgroup`, zink ohne DRI3 unter Xvfb) und ist CI-seitig unbelegt. |
| `tests/render3d/148` | Tessellation `point_mode` (Dreieck/Quad) erzeugt jeden Domain-Punkt genau einmal (Punktzahl nach GL-Regel, additives Blending deckt Duplikate auf), Isolines mit `fractional_odd_spacing`; auf Metal emuliert (siehe „Metal-3D-Pipeline"). |
| `tests/render3d/147` | Stencil in Array-Layer, Cube-Face und depth_only-Target (Schema von 113); vorher hatte Metal dort keine Stencil-Plane. |
| `tests/render3d/146` | `vio_set_uniform("name[i]", …)` setzt ein Element eines Arrays von Matrizen/Vektoren (`uniform mat4 u_m[3]`, `uniform vec4 u_col[2]`) auf jedem Backend. Vorher fanden D3D11/D3D12/Vulkan/Metal das Element nicht (Befund aus Code Rescue). |
| `tests/render3d/145` | `vio_generate_mipmaps` im Frame: Cube-RT rendern, Mips bauen und die kleinste Stufe im selben Frame sampeln (zwei Frames mit verschiedenem Inhalt, keine veraltete Stufe); weiche Zeitgrenze, auf D3D12-Hardware ohne GPU-Drain (vorher ~3–10 ms je Aufruf). |
| `tests/render3d/290` | Tessellations-Stufen aus Kontrollpunkt-Daten (Abstand je Kante über eine Hilfsfunktion, Modellmatrix per Uniform gewählt, Schreiben nur in Invocation 0) auf jedem Backend, D3D12 mit Shader Model 6 und auf **jedem Hardware-Adapter** von D3D11/D3D12. Vorher brach der Intel-UHD-630-D3D12-Treiber den Prozess beim Anlegen der PSO ab (DXIL-Globals im Hull-Shader, Befund aus PHPolygon). Auf Metal zeichnete eine TES, die `gl_in[].gl_Position` nicht liest, nichts: ihr Kontrollpunkt-Struct war um das `gl_Position` des TCS-Datensatzes kürzer (jetzt 16-Byte-Platzhalter über `spvc_compiler_msl_add_shader_input_2`, ebenso TCS gegenüber dem VS-Kernel). |
| `tests/render3d/144` | Tessellation hält die OpenGL-Konventionen auf jedem Backend: welche Kante `outer[1]` unterteilt (Quad, Dreieck), Winding unter `VIO_CULL_BACK`, Patch-Varying mit Uniforms in TCS und TES, `vertices = 3` mit 4-Punkt-Patches (`gl_PatchVerticesIn`, HS-Variante), Isolines (auf D3D nur auf Hardware, WARP verliert tessellierte Linien), D3D12 auch mit Shader Model 6. Farben tragen die Domain-Koordinaten, die Prüfung ist unabhängig von der Readback-Orientierung. |
| `tests/render3d/143` | Geometry-Stage mit `gl_in[0].gl_Position` und `gl_InvocationID` (`layout(invocations = 2)`) aus purem GLSL auf jedem Backend mit GS – auf D3D über den SPIR-V-Umbau vor SPIRV-Cross (`SV_Position`-Eingang, `SV_GSInstanceID` + `[instance(N)]`). |
| `tests/render3d/142` | Erneutes Binden eines Render-Targets behält Farbe **und Tiefe** (plain, HDR, MSAA, Array-Layer, Cube-Face; im nächsten und im selben Frame) – `vio_clear` ist der einzige Clear. Fehlte auf Vulkan (`loadOp CLEAR`). |
| `tests/render3d/141` | Vergleichs-Sampling auf jedem Backend: `sampler2DShadow`, `sampler2DArrayShadow`, `samplerCubeShadow` liefern das Vergleichsergebnis (ref ≤ gespeicherte Tiefe), dieselbe Tiefentextur liest per `sampler2D` weiter roh, ein 2D-Sprite auf Unit 0 danach sampelt normal. Schlägt ohne den GL-Vergleichs-Sampler fehl (GL lieferte die rohe Tiefe). |
| `tests/render3d/139` | GS-Instancing (`layout(invocations = 4)`, Quadranten; Cube in einem Draw mit `invocations = 6` + `gl_Layer`) und Adjacency (`VIO_TRIANGLES_ADJACENCY` über `vio_mesh(['adjacency' => true])` mit pro Dreieck duplizierten Vertices, `VIO_LINES_ADJACENCY`-Reihenfolge, Ablehnung ohne GS). |
| `tests/render3d/140` | HLSL-Stage-Override: Tessellations-Disc aus 110 mit Hull/Domain-HLSL auf D3D (GLSL auf GL/Vulkan), Instanced-GS per `[instance(4)]`, Warnung bei abweichendem cbuffer-Layout, Argument-Vertrag. |
| `tests/render3d/109–110` | Geometry-Stage (`vio_shader(['geometry' => …])`, Punkt → Quad, GS-Uniform, Unbind-Regression) und Tessellation (`tess_control` + `tess_eval`, `VIO_PATCHES`/`patch_vertices`, Quad-Patch → Disc, Kantenzahl folgt dem TCS-Uniform). Iterieren über `opengl/d3d11/d3d12/vulkan/metal`; Backend mit Flag 0 → `skip`. |
| `tests/render3d/138` | Mehrere Viewports (GEOMETRY-STAGES-PLAN 1d): `vio_viewports()` mit linker/rechter Hälfte, `gl_ViewportIndex` aus dem GS (ein Dreieck je Viewport) und aus dem Vertex-Shader (`gl_InstanceIndex`), ohne Index nur Viewport 0, `vio_viewport` stellt einen Viewport wieder her, Argument-Vertrag. |
| `tests/render3d/137` | Layered Rendering (GEOMETRY-STAGES-PLAN 1b/1c): `vio_bind_render_target($ctx, $rt, VIO_RT_ALL_LAYERS)`, `vio_clear` löscht alle Layer, ein Draw durch einen GS mit `gl_Layer` füllt jeden Layer bzw. einen Depth-Cube (Punktlicht-Schatten in einem Pass), `gl_Layer = gl_InstanceIndex` im Vertex-Shader (`VIO_FEATURE_VERTEX_LAYER`). |
| `tests/render3d/136` | Layered Render-Targets (GEOMETRY-STAGES-PLAN 1a): `'layers' => N`-Array (Farbe, Clear + Quad je Layer, Readback je Layer, `sampler2DArray`), Depth-Array (`.r` je Layer), Depth-Cube (`vio_render_target_cubemap`, `samplerCube .r` je Face), Options-Vertrag (kein `layers` + `cube`/`samples`, Layer-Bereich, keine Mips). |
| `tests/render3d/135` | GS-/Tess-Pipelines auf jedem später dazugekommenen Pfad: `vio_submit_batch`, `vio_draw_instanced`, uint16-Indices, `vio_draw_indirect`, `vio_draw_instanced_from_buffer`; in HDR-, MRT-, MSAA- und Stencil-Targets (D3D12-PSO- und Vulkan-Render-Pass-Varianten); Shader-Cache: gleiches VS+FS mit und ohne GS sind verschiedene Programme (kalter und warmer Cache, beide Reihenfolgen). |
| `tests/render3d/090–093` | Cube-RT/Mipmaps, Pipeline-State, RT-Readback, Texture-Update + Pipeline-Free (Replacement-Plan Phase 1) |
| `tests/input/134` | Replay besitzt den Input (Win32): echte `WM_KEYDOWN`/`WM_MOUSEMOVE`/`WM_MOUSEWHEEL` per `PostMessageW` (FFI im Kindprozess) an das versteckte GLFW-Fenster kommen live an, werden während eines Replays verworfen (nur das Replay-Event erreicht `vio_on_key`) und nach `vio_input_replay_stop` wieder zugestellt. |
| `tests/input/133` | Input-Record/Replay: Tick = `vio_poll_events`-Aufruf seit Start, Tick-0-Events sofort, Replay feuert die Callbacks, Gamepads werden je Poll abgetastet und als virtuelle Pads wiedergegeben, JSON-Round-Trip (Floats werden Ints), unsortierte Skripte (gleicher Tick behält Reihenfolge), `ValueError` mit Entry-Index ohne halbstartetes Replay, `vio_destroy`/Free geben Replay-Pads frei. |
| `tests/input/132` | Virtuelle Gamepads: Slot 0–15 überlagert den physischen Joystick für alle `vio_gamepad_*`-Leser, Default-Zustand (Trigger −1), Achsen geclamped, Reconnect setzt zurück, Fehler für ungültige Slots/Buttons/Achsen und nicht verbundene Pads. |
| `tests/input/131` | Input-Injection nimmt den OS-Eventpfad: `vio_inject_key` feuert `vio_on_key` (mit Action + Mods, auch `VIO_REPEAT`), `vio_inject_scroll` akkumuliert bis `vio_begin`, `vio_inject_char` (Codepoint oder UTF-8) füllt `vio_chars_typed` + `vio_on_char`; Steuerzeichen/kaputtes UTF-8 → `ValueError` ohne Teil-Emission; genau eine `just_pressed`-Flanke, wenn zwischen den Frames injiziert. |
| `tests/render3d/112` | Blend und Write-Mask je Attachment auf einer MRT-Pipeline: Attachment 0 alpha-blendet, Attachment 1 (Maske 0) bleibt unberührt, Attachment 2 schreibt nur den Rotkanal – der Vertrag für einen Transparent-Pass in ein G-Buffer-Target. |
| `tests/render3d/123` | 3D-Konventionen auf allen Backends (Vulkan wie D3D): Tiefentest, Back-Face-Culling, Uniforms je Stage, Textur-V, Instancing (gepackt), RT-Readback-Zeile 0 und gesampelte Orientierung, Depth-only-Target. |
| `tests/render3d/124` | MRT mit gemischten Formaten (RGBA16F / R11G11B10F / RGB10A2 / R8): Readback je Attachment und Sampling von Attachment 1; `'mipmaps' => true`-Texturen filtern bei LOD 2 auf den Mittelwert. |
| `tests/render3d/122` | Variable Rate Shading (D3D12, Vulkan): mit 2X2 teilen benachbarte Pixel eines Blocks denselben Fragment-Wert, mit 1X1 nicht; ohne VRS-Tier liefert `vio_set_shading_rate` `false`. |
| `tests/render3d/121` | Texture-Arrays / BC / KTX2: zweischichtiges RGBA8-Array mit expliziter Mip-Kette (`sampler2DArray`, `textureLod`), ein handkodierter BC1-Block, KTX2-Container (BC1 und RGBA8 mit `mip_offset`), defekte Eingabe → `false`. |
| `tests/render3d/120` | Indirect Draw: zwei Argument-Records (instanceCount 1 / 0) aus einem Storage-Buffer zeichnen genau einen Quad; unindiziertes Mesh mit 4-uint32-Records; ein Compute-Pass, der instanceCount schreibt, steuert den Draw ohne Readback. |
| `tests/core/119` | `shader_model => 6` auf D3D12 (dxcompiler/dxil aus `dxc_dir`, dem Windows-SDK oder dem Suchpfad): `vio_swapchain_info` meldet 6 und `shader_model_version` 60..69 / 610, Grafik- und Compute-Shader laufen als DXIL; ohne DXC ehrlicher Fallback auf 5 (51) – außer mit `VIO_REQUIRE_SM6=1` (Windows-CI), dann FAIL (auch 144, 149). |
| `tests/core/251` | HDR-Komposit auf D3D12: 50 % Weiß über Schwarz mischt in der SDR-Ebene und kommt als PQ(0,5^2,2 · 200 nits) ≈ 109 zurück (ohne Komposit ≈ 74 – Mischung auf PQ-Werten), deckendes Weiß ≈ 148, Mid-Frame-Readback sieht die Ebene, Frame auf Offscreen-Target, 3D über die Ebene, SDR ohne Wirkung. |
| `tests/core/118` | HDR10-Ausgabe erzwungen (`hdr_output => 2`): D3D11/D3D12/Vulkan/Metal melden Format RGB10A2 + `hdr_output`, ein weisses 2D-Rechteck kommt PQ-kodiert hell zurueck (Readback expandiert 10 Bit), 3D-Draws laufen ueber die PSO-Format-Variante. |
| `tests/core/117` | `frame_latency => 1`: D3D11/D3D12/Metal melden `waitable` + Latenz 1 in `vio_swapchain_info`, Frames laufen; Backends ohne Feature melden 0 und ignorieren die Option. |
| `tests/core/116` | Shader-Cache: zweiter Kontext im selben Verzeichnis kompiliert denselben Shader aus dem Cache (`stores` > 0 beim ersten, `hits` > 0 beim zweiten Lauf); Vulkan schreibt seine Pipeline-Cache-Datei beim Destroy. |
| `tests/core/115` | `vio_gpu_frame_time`: nach drei gerenderten Frames liefert jedes Backend mit dem Feature eine plausible GPU-Zeit (0 ≤ ms < 5000), ohne Feature −1. GL und D3D11 warten dafür in `vio_begin` auf den drei Frames alten Slot (wie der Fence auf D3D12/Vulkan); vorher verwarfen sie unfertige Frames, ohne Present-Drosselung blieb der Wert stehen. |
| `tests/render3d/114` | 16-Bit-Indices: kleines Mesh bekommt 2 Bytes je Index und zeichnet auf jedem Backend korrekt; ein Index ≥ 65536 oder `index_type => VIO_INDEX_UINT32` erzwingt 4 Bytes. |
| `tests/render3d/113` | Stencil: ein Markierungs-Pass (Farbe maskiert, REPLACE ref 1) auf der linken Hälfte, dann EQUAL-/NOTEQUAL-Passes – links grün, rechts rot, keine Farbe aus dem Markierungs-Pass. |
| `tests/render3d/111` | Draw-time-Bind-Tabelle haelt Referenzen: eine als Temporary gebundene RT-Textur (`vio_bind_texture(\, vio_render_target_texture(\), 6)`) ueberlebt bis zum Draw, auch wenn danach weitere Texturobjekte entstehen (D3D11/D3D12/Metal; Regression aus 2.9: recycelter Objektspeicher legte die AO-Karte auf das Schatten-Register). |
| `tests/render3d/096–098` | Storage-Images + 2D-Dispatch (API-Roadmap R2/R7), Multiple Render Targets (R1), Async-Compute im Frame (R7) |
| `tests/backends/300` | Lose Uniforms in Vertex- **und** Fragment-Stage desselben Shaders linken und bekommen ihre Werte auf jedem Backend, egal welche SPIR-V-Ids die Stages bekommen (Padding-Anweisungen verschieben die Ids beider Stages, bis sie sich treffen). OpenGL nannte den abgeflachten Block jeder Stage nach seiner SPIR-V-Id (`uniform … _16;`): bei gleicher Id in beiden Stages ein Uniform mit zwei Struct-Typen, „struct fields mismatch“ beim Linken. `vio_spirv_to_glsl` benennt namenlose Blöcke jetzt je Stage (`vio_vs_u0`, `vio_fs_u0`). |
| `tests/backends/108` | OpenGL: `vio_set_uniform()` erreicht UBO-Block-Member, Default-Block-Uniforms und Array-Elemente von SPIR-V-Pfad-Shadern (SPIRV-Cross flacht sie zu `uniform Matrices _19;` ab → GL-Name `_19.uProjection`). |
| `tests/backends/291` | Metal auf Mac1-only-GPUs (`VIO_METAL_GPU_FAMILY=mac1`, die Klasse des Apple Paravirtual device der Intel-CI-Runner): ohne Swizzle, attachment-lose Passes, `2DMultisampleArray`, Binary-Archive und Blit-Mips rendern die Ersatzwege Text (Atlas bei Bedarf), Mip-Ketten, Cube-/Array-MSAA und den Tessellations-Capture-Pass wie der Device-Pfad; die Caps melden die Ersatzwege, `SHADER_FLOAT16` folgt der `half_arithmetic`-Probe. |
| `tests/backends/289` | OpenGL-Caches je Programm (Schatten-Sampler-Orte, Uniform-Orte) überleben ihren Kontext nicht: ein Programm, dessen VioShader über `vio_destroy` hinaus gehalten wird, hinterließ seine Einträge, und der nächste Kontext vergibt dieselbe Programm-ID neu. Kontext 2 (Ort 5 = `sampler2D`) bekam den Vergleichs-Sampler (CLAMP_TO_BORDER, weiß statt Rot bei REPEAT), Kontext 3 (Ort 5 = `mat4`) starb in `glGetUniformiv` (16 Werte in ein GLint, Access Violation in `opengl_draw_mesh`). Einträge tragen jetzt `gl_context_generation`, `opengl_shutdown` leert auch den Schatten-Cache, „forget“ nur für Programme des lebenden Kontexts. |
| `tests/backends/107` | OpenGL-Kontext-Generation: Objekte eines zerstörten Kontexts, die erst freigegeben werden, wenn ein NEUER Kontext current ist, dürfen dessen (wiederverwendete) GL-Namen nicht löschen. |
| `tests/core/099–100`, `render3d/101–105`, `backends/106` | GAP-Plan (`D3D-VULKAN-GAP-PLAN.md`): Audit-Gate für Backend-Zweige in `php_vio.c`, Auto-Backend-Wahl, Sampler-Filter/Wrap, Cube-RT/Mipmaps/Readback auf allen Backends, Mid-Frame-Upload-Ordnung, Anisotropie, RT-MSAA-Resolve, Vulkan-Present-Mode. Die `*_all_backends`-Tests iterieren über `opengl/d3d11/d3d12/metal/vulkan` und drucken pro Backend `OK` oder `skip (…)`. |
| `tests/core/` | Laden, Konstanten, Null-Backend, Context-Lifecycle, Plugins, Audit-Gate 070, Capability-Matrix 074, Perf/Memory-Gates |
| `tests/backends/` | Backend-Registrierung + GPU-Kontexte (OpenGL/Vulkan/Metal/D3D11/D3D12), Cross-Backend-Parity 067, Metal-3D 089, Uniform-Layout Struct-Arrays 094, Texture-Bind-Reihenfolge 095, D3D-Spezifika |
| `tests/render3d/` | Mesh/Shader/Pipeline/Texturen/Buffer/RT/Cubemap/Compute/Vertex-Storage, headless GL |
| `tests/render2d/` | Shapes, Sprites, Fonts, Text-Shaping/-Wrapping, 2D-State-Stacks |
| `tests/input/` | Keyboard/Mouse/Gamepad/Touch/IME, Injection |
| `tests/window/` | Fenstergröße, Display-Metrics, Fullscreen/Borderless, Video-Modes |
| `tests/media/` | Audio, Recorder, Streaming |

Die historischen Nummern (001–089) bleiben erhalten; gleiche Nummern liegen nur in
verschiedenen Ordnern (036/071/073/076). `tests/skipif_gl.inc` ist der geteilte
SKIPIF-Guard für headless GL ≥ 3.3 (`require __DIR__ . '/../skipif_gl.inc'`). Skips sind
plattform-/backend-bedingt (kein headless GL ≥ 3.3 auf macOS-Runnern, Vulkan auf macOS
wegen SIP/DYLD_LIBRARY_PATH, WARP nicht verfügbar, o.ä.) — ein Skip ist kein Fehler, ein
FAIL schon. D3D-spezifische Tests (046/047/049/051/071_d3d12) laufen nur auf Windows.

Das `php` im PATH ist Herd (`~/Library/Application Support/Herd/bin/php`) und zeigt
u.U. auf eine andere Version als die, gegen die gebaut wurde — `TEST_PHP_EXECUTABLE`
explizit auf das passende Binary (`php85`, Homebrew `php`) setzen.

## Architektur

### Backend-Dispatch (Vtable-Pattern)

Alle GPU-Operationen gehen durch `vio_backend` Vtable in `include/vio_backend.h`. Backends registrieren sich in MINIT. Auto-Auswahl ist plattformspezifisch:
- macOS: Metal > OpenGL
- Windows: D3D12 > D3D11 > Vulkan > OpenGL
- Linux: Vulkan > OpenGL

Mit `vio_create('auto', ['prefer' => 'performance' | 'quality' | 'compat', 'require' => [VIO_FEATURE_*…]])`
rankt `auto` stattdessen je Backend den bevorzugten Adapter (`vio_rank_backends`, `src/vio_backend_registry.c`):
Herstellerprofil des besten Hardware-Adapters (NVIDIA d3d12 > vulkan > d3d11, AMD vulkan > d3d12, Intel ohne
Mesh-Shader d3d11 zuerst, Apple metal, Linux vulkan > opengl), diskret vor integriert, WARP/llvmpipe/lavapipe nur
als letzter Ausweg, Feature-Punkte nach `prefer`; `require` filtert über die Adapter-Features (`vio_adapters`,
Vtable-Slot `enumerate_adapters`) und nach dem Öffnen noch einmal über die echten Flags. `'benchmark' => true`
misst die drei besten Kandidaten mit einer Kalibrierszene (Cache `vio-benchmark.json` je Adapter + Treiber,
`vio_benchmark_backends`). `vio_backend_info()['selected_by']` = `explicit` / `priority` / `score` / `benchmark`.
`VIO_TEST_ADAPTERS` (JSON) simuliert die Adapter für Tests.

Je Backend lebt **höchstens ein Kontext** (`vio_backend_claim`; nur `null` setzt die Vtable-Angabe `concurrent_contexts`): ihr Gerätezustand ist je Prozess global, ein zweiter Kontext initialisierte
über den ersten hinweg (D3D12 hing, D3D11/D3D12 stürzten beim Zerstören eines der beiden ab, Vulkan lieferte keine Pixel
mehr, zwei OpenGL-Kontexte zeichneten in denselben GL-Kontext). Der zweite `vio_create` liefert `false` mit Warnung,
auch bei `'auto'`; weitere Fenster über `vio_window()`. `$ctx = vio_create(…)` über einen lebenden `$ctx` braucht vorher
`vio_destroy($ctx)`.

`null` wird nie auto-gewählt. iOS (`--with-ios`) ist kein GPU-Backend, sondern
ersetzt die GLFW-Fenster/Input-Hälfte (`src/backends/ios/`) und rendert über Metal.

```
vio_create("opengl"|"vulkan"|"metal"|"d3d11"|"d3d12"|"null"|"auto", [...])
  → vio_find_backend(name) → backend->create_surface()
```

### Backend-Feature-Matrix (Stand v2.8.0 + Metal-3D)

Quelle: die `*_supports_feature()`-Implementierungen. `vio_supports_feature($ctx, VIO_FEATURE_*)`
liefert das zur Laufzeit; `tests/core/074_backend_capability_matrix.phpt` pinnt den Kontrakt.

| Feature | OpenGL | D3D11 | D3D12 | Vulkan | Metal |
|---|---|---|---|---|---|
| 3D-Pipeline (`vio_mesh`/`vio_shader`/`vio_pipeline`/`vio_draw`) | ✅ | ✅ | ✅ | ✅ (SPIR-V → Vulkan-GLSL → SPIR-V, GAP-PHASE5 Block 10) | ✅ |
| Native 2D-Batch | ✅ | ✅ | ✅ | ✅ | ✅ |
| Render Target (Basis) | ✅ | ✅ | ✅ | ✅ | ✅ |
| Render Target HDR / Depth-only / MSAA | ✅/✅/✅ (Multisample-Renderbuffer + Blit) | ✅/✅/✅ (Resolve beim Unbind/Readback) | ✅/✅/✅ (PSO-Sample-Varianten, GAP-PHASE5 1) | ✅/✅/✅ (Resolve-Attachments im Pass, GAP-PHASE5 10b) | ✅/✅/✅ |
| Cubemap | ✅ | ✅ | ✅† (seit 2.9: Upload war vorher nicht implementiert) | ✅ (6-Layer-Image, Block 10b) | ✅ |
| Compute (`vio_compute_*`) | ✅ (GL ≥ 4.3 → auf macOS nie) | ✅ | ✅ | ✅ | ✅ |
| Vertex-Storage (`vio_draw_instanced_from_buffer`) | ✅ (wenn Compute) | ✅ | ✅ | ✅ | ✅ |
| Fragment-Storage (`vio_bind_fragment_storage_buffer`, Binding 0..3, Schreiben + Atomics; `VIO_FEATURE_FRAGMENT_STORAGE`) | ✅ (GL ≥ 4.3) | ✅ (OM-UAVs u4..u7) | ✅ (Pixel-Root-UAVs u4..u7) | ✅ (`fragmentStoresAndAtomics`) | ✅ (`setFragmentBuffer`, CI) |
| Sampler-Feedback aus GLSL (`VIO_SAMPLER_FEEDBACK_GLSL` + `vio_write_feedback`, `VIO_FEATURE_SAMPLER_FEEDBACK_GLSL`) | ✅ | ✅ | ✅ (+ Hardware-Karte, zusammengeführt) | ✅ | ✅ (CI) |
| Texture 3D | ✅ | ✅ | ✅ | ✅ | ✅ |
| read_pixels | ✅ | ✅ | ✅ | ✅ | ✅ |
| Texture Swizzle | ✅ (3.3+) | ❌ (CPU-Expand) | ❌ (CPU-Expand) | ✅ | ✅ |
| Layered RTs (`'layers' => N`-Arrays, Depth-Cube; `VIO_FEATURE_RENDER_TARGET_LAYERED`) | ✅ (`GL_TEXTURE_2D_ARRAY` / Depth-Cubemap, `glFramebufferTextureLayer`) | ✅ (RTV/DSV je Slice) | ✅ (RTV/DSV je Slice) | ✅ (View je Layer, `2D_ARRAY`/`CUBE`-Views) | ✅ (`MTLTextureType2DArray` Farbe + Tiefe, Depth32Float-Cube; Slice je Bind) |
| Layered Rendering (`VIO_RT_ALL_LAYERS`, `gl_Layer`; `VIO_FEATURE_LAYERED_RENDER` / `_VERTEX_LAYER`) | ✅ (`glFramebufferTexture`; VS-Layer mit `GL_ARB_shader_viewport_layer_array`) | ✅ (RTV/DSV über alle Slices; GS per Probe, VS-Layer per `D3D11_OPTIONS3`) | ✅ (dto.; VS-Layer immer) | ✅ (Framebuffer `layers = N`; VS-Layer mit `VK_EXT_shader_viewport_index_layer`) | ✅ (`renderTargetArrayLength`, `[[render_target_array_index]]` aus VS oder emuliertem GS; Mac2/Apple5) |
| Mehrere Viewports (`vio_viewports`, `gl_ViewportIndex`; `VIO_FEATURE_MULTI_VIEWPORT`) | ✅ (GL 4.1 / `ARB_viewport_array`, `glViewportIndexedf`) | ✅ (`RSSetViewports(n)`, 3D ohne Scissor) | ✅ (Viewport + Scissor je Eintrag) | ✅ (`multiViewport`; 3D-Pipelines tragen immer `max_viewports` Viewports, `vk3d_prepare` setzt alle) | ✅ (`setViewports:count:` + Scissor je Eintrag, `[[viewport_array_index]]` im VS; Mac2/Apple5) |
| GS-Instancing (`layout(invocations = N)`, `VIO_FEATURE_GEOMETRY_INSTANCING`) | ✅ (GL ≥ 4.0 / `ARB_gpu_shader5`) | ✅‡ (GLSL über SPIR-V-Umbau: `SV_GSInstanceID` + `[instance(N)]`) | ✅‡ | ✅ | ✅ (emuliert: Thread je Primitiv × Invocation) |
| Adjacency-Topologien (`VIO_*_ADJACENCY`, `vio_mesh(['adjacency' => true])`) | ✅ | ✅ | ✅ | ✅ | ✅ (emuliert) |
| HLSL-Stage-Override (`'hlsl' => [stage => src]`, `VIO_FEATURE_HLSL_STAGE_OVERRIDE`) | — | ✅ | ✅ (auch DXIL / SM 6) | — | — |
| MSL-Override für Compute (`vio_compute_pipeline(['msl' => src])`, MSL-4-Tensoren per `tensor_inline`, A17) | — (GLSL) | — (GLSL) | — (GLSL) | — (GLSL) | ✅ (Bindings + `local_size` aus der GLSL-Reflection) |
| Cubemap-RT + `vio_generate_mipmaps` | ✅ | ✅ (`GenerateMips`) | ✅ (Compute-Downsample, CPU-Fallback) | ✅ (View je Face/Level, `vkCmdBlitImage`-Kette) | ✅ |
| Tiefen-Mips / Hi-Z (`'depth_only' => true, 'mipmaps' => true`, `'depth_reduction'`, `VIO_FEATURE_DEPTH_MIPMAPS`) | ✅ (Vollbild-Dreieck schreibt `gl_FragDepth`, Basis-Level auf die Quelle gepinnt) | ✅ (DSV je Stufe + Ein-Mip-SRV, Zustand wird wiederhergestellt) | ✅ (Grafik-PSO, beide Ebenen je Stufe `PIXEL_SHADER_RESOURCE`/`DEPTH_WRITE`, im Frame auf der Frame-Liste) | ✅ (Depth-only-Pass je Stufe, Ressourcen je Target gecacht) | ✅ (`Depth32Float`-Kette, Pass je Stufe, `[[depth(any)]]`) |
| `vio_read_render_target` | ✅ | ✅ | ✅† | ✅ (nach `vio_end`, Face und Attachment) | ✅ |
| `vio_texture_update` | ✅ | ✅ | ✅ | ✅ (Staging-Buffer + Transient-Command-Buffer, Level 0) | ✅ |
| `depth_write` / `color_mask` / Blend-Modi | ✅ | ✅ | ✅ | ✅ | ✅ |
| MRT (`'attachments' => [VIO_FORMAT_*…]`, bis `VIO_MAX_COLOR_ATTACHMENTS` = 8) | ✅ | ✅† | ✅† | ✅ (Block 10b; mehr als 4 nur bis `maxColorAttachments`) | ✅ (Code, ungetestet) |
| Tiefe eines Farb-Targets (`vio_render_target_texture($rt, VIO_RT_DEPTH)`, `VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE`; einfach-gesampelte 2D-Targets) | ✅ (Tiefe ist immer Textur) | ✅ (R24G8 + SRV) | ✅ (R24G8_TYPELESS + SRV, ruht zwischen Binds in `PIXEL_SHADER_RESOURCE`) | ✅ (`SAMPLED`, ruht in `DEPTH_STENCIL_READ_ONLY`) | ✅ (ShaderRead, ungetestet) |
| Raw-Readback (`vio_read_render_target(…, ['raw' => true])`) | ✅ (`glReadPixels` im Format des Attachments) | ✅ | ✅ | ✅ | ✅ (Code, ungetestet) |
| Render-Target als Storage-Image (`'storage' => true`, `VIO_FEATURE_RENDER_TARGET_STORAGE`) | ❌ | ❌ | ✅ (`ALLOW_UNORDERED_ACCESS`) | ✅ (`STORAGE`, `GENERAL`) | ❌ |
| Tiefe als Storage-Image (`'depth_only' => true, 'storage' => true`, D32 ohne Stencil, `VIO_FEATURE_DEPTH_STORAGE`) | ❌ | ❌ | ✅ (UAVs of depth, Agility 1.621, geräteabhängig) | ❌ (D32 ohne `STORAGE_IMAGE` auf NVIDIA) | ❌ |
| Blend/Write-Mask je Attachment (`attachment_blend`, `attachment_color_mask`) | ✅ (GL ≥ 4.0, indexed) | ✅ (IndependentBlend) | ✅ (IndependentBlend) | ✅ (`independentBlend`) | ✅ (per colorAttachment) |
| uint16-Indices (automatisch, `vio_mesh_index_bytes`) | ✅ | ✅ (R16_UINT) | ✅ (R16_UINT) | ✅ (`VK_INDEX_TYPE_UINT16`) | ✅ (MTLIndexTypeUInt16) |
| Shader-/Pipeline-Cache auf Platte (`vio_create(['shader_cache' => dir])`, `vio_shader_cache_stats`) | ✅ (GL ≥ 4.1 Program-Binary) | ✅ (DXBC je Stage) | ✅ (DXBC je Stage) | ✅ (`VkPipelineCache`) | ✅ (`MTLBinaryArchive` je Gerät + OS, Treffer über `FailOnBinaryArchiveMiss`, A22) |
| Übersetzungs-Cache im selben Verzeichnis (`<key>.vtc`, #169): GLSL → SPIR-V, SPIR-V → HLSL und Reflection werden beim warmen Start gelesen statt gerechnet | ✅ (GLSL, Reflection) | ✅ | ✅ | ✅ (GLSL, Reflection) | ✅ (GLSL, Reflection) |
| Indirect Draw (`vio_draw_indirect`, `vio_storage_buffer(['indirect' => true])`, `VIO_FEATURE_INDIRECT_DRAW`) | ✅ (GL ≥ 4.0 `glDraw*Indirect`) | ✅ (`Draw*InstancedIndirect`) | ✅ (`ExecuteIndirect`) | ✅ (`vkCmdDraw(Indexed)Indirect`, Multi-Draw wenn verfügbar) | ✅ (`indirectBuffer:`) |
| Texture-Arrays + BC + KTX2 (`vio_texture(['layers', 'format' => VIO_FORMAT_BC*, 'mip_levels'])`, `vio_texture_ktx2`, `VIO_FEATURE_TEXTURE_ARRAY` / `_TEXTURE_COMPRESSION_BC`) | ✅ (`GL_TEXTURE_2D_ARRAY`, S3TC/RGTC/BPTC) | ✅ | ✅ | ✅ (2D-Array-Views, `textureCompressionBC`, Block 10c) | ✅ (`MTLTextureType2DArray`, BC-Formate) |
| sRGB-Texturen (`vio_texture(['srgb' => true])`, `vio_texture_ktx2` / `vio_texture_load_async` mit `'srgb'`, `VIO_FEATURE_TEXTURE_SRGB`) | ✅ (`GL_SRGB8_ALPHA8`, S3TC sRGB braucht `GL_EXT_texture_sRGB`) | ✅ (`*_UNORM_SRGB`, `GenerateMips`) | ✅ (`*_UNORM_SRGB`, Mips per CPU-Box-Filter in linear) | ✅ (`*_SRGB`, Blit-Kette) | ⚠️ (`*_sRGB`, ohne Mac geschrieben, ungetestet) |
| KTX2-Cubemaps / -3D (`vio_texture_ktx2` → `VioCubemap` bzw. 3D-`VioTexture`, unkomprimiert) | ✅ | ✅ | ✅ | ✅ | ✅ |
| ASTC (`VIO_FORMAT_ASTC_4x4/5x5/6x6/8x8`, `VIO_FEATURE_TEXTURE_COMPRESSION_ASTC`) | ✅ mit `GL_KHR_texture_compression_astc_ldr` | ❌ | ❌ | ✅ mit `textureCompressionASTC_LDR` | ✅ (Apple2+, nicht auf Intel-/AMD-Macs) |
| Rate Maps (`vio_render_target(['rate_map' => ['x' => […], 'y' => […]]])`, `vio_render_target_size`, `VIO_FEATURE_RASTER_RATE_MAP`, A16) | — (volle Rate) | — (volle Rate) | — (volle Rate) | — (volle Rate) | ✅ (`MTLRasterizationRateMap`, physisch kleinere Attachments, Resolve beim Verlassen des Ziels) |
| Variable Rate Shading (`vio_set_shading_rate`, `VIO_SHADING_RATE_*`, `VIO_FEATURE_SHADING_RATE`) | ❌ | ❌ | ✅ (`RSSetShadingRate`, Tier 1+; 4X4 nur mit Additional Rates) | ✅ (`VK_KHR_fragment_shading_rate`, Pipeline-Rate als Dynamic State, Block 10c) | ❌ |
| VRS pro Primitiv (`gl_PrimitiveShadingRateEXT`, `VIO_FEATURE_SHADING_RATE_PRIMITIVE`) | ❌ (SPIRV-Cross: nur Vulkan-GLSL) | ❌ | ✅ (Tier 2 + SM 6.4 `SV_ShadingRate`, Combiner OVERRIDE für Pipelines, deren VS die Rate schreibt) | ✅ (`primitiveFragmentShadingRate`, Combiner REPLACE je Pipeline) | ❌ |
| VRS-Bild (`vio_set_shading_rate_image`, `VIO_FEATURE_SHADING_RATE_IMAGE`) | ❌ | ❌ | ✅ (Tier 2: R8_UINT-Textur in `SHADING_RATE_SOURCE`, `RSSetShadingRateImage`, Combiner MAX; nach jedem Listen-Reset neu gesetzt) | ✅ (A18: R8_UINT-Bild als `VkRenderingFragmentShadingRateAttachmentInfoKHR` an jedem Pass der Anwendung, Kachel = `minFragmentShadingRateAttachmentTexelSize`, Combiner MAX; braucht `attachmentFragmentShadingRate` + nicht-triviale Combiner) | ❌ (Rasterization Rate Maps sind ein anderes Modell) |
| Bindless-Texturtabelle (`vio_texture_index`, `texture2D vio_textures[]` + `sampler vio_sampler` in Set 1, `VIO_FEATURE_BINDLESS`) | ❌ (GL-GLSL hat keine getrennten Texturen; `ARB_bindless_texture` nicht gewired) | ❌ | ✅ (Resource Binding Tier 2+: Root-Parameter [15] unbegrenzter SRV-Bereich `t0, space1`, statischer Sampler `s1, space1`, 1024 reservierte Deskriptoren oben im shader-sichtbaren SRV-Heap; FXC 5.1 und DXC) | ✅ (`VK_EXT_descriptor_indexing`: globales Set 1, 1024 Sampled Images `PARTIALLY_BOUND` + `UPDATE_AFTER_BIND`, unveränderlicher Sampler) | ✅ (SPIRV-Cross-Argument-Buffer nur für Set 1, `device`-Adressraum, `gpuResourceID`s auf `[[buffer(21)]]`, `useResources` je Draw, `constexpr`-Sampler; Cap `bindless`: Metal3 + Tier 2 + MSL 3.0) |
| Sampler Feedback (`vio_sampler_feedback_bind/read/clear`, HLSL-Fragment-Override, `VIO_FEATURE_SAMPLER_FEEDBACK`) | ❌ | ❌ | ✅ (SM 6.5 + `OPTIONS7.SamplerFeedbackTier ≥ 0.9` + `ID3D12Device8` + Bindless-Layout: MinMip-Map je Textur über `CreateCommittedResource2`, UAV-Table `u0, space2` als Root-Parameter [16] (PIXEL), Decode per `ResolveSubresourceRegion(DECODE_SAMPLER_FEEDBACK)` nach R8_UINT) | ❌ (Sparse Residency liefert Residenz, kein Zugriffs-Feedback) | ❌ (Sparse Textures: dto.) |
| Ray Query (`vio_acceleration_structure`, `rayQueryEXT`, `VIO_FEATURE_RAY_QUERY`) | ❌ | ❌ | ✅ (DXR Tier 1.1 + SM 6.5 `RayQuery<>`; TLAS als Root-SRV `t0, space9` — Grafik-Root-Parameter [14], Compute-Parameter [3]; Bau synchron über `ID3D12GraphicsCommandList4`) | ✅ (`VK_KHR_acceleration_structure` + `VK_KHR_ray_query` + Abhängigkeiten als Extensions auf der 1.1-Instanz; Binding 33 im 3D-Set, Compute an der GLSL-Binding; Bau im Transient-Command-Buffer) | ✅ (`MTLPrimitive`/`MTLInstanceAccelerationStructureDescriptor`, `set*AccelerationStructure` + `useResource` der BLAS; MSL 2.4) |
| Raytracing-Pipeline (`vio_rt_pipeline`, `vio_rt_bind_buffer`, `vio_trace_rays`, `VIO_FEATURE_RAYTRACING`) | ❌ | ❌ | ✅ (DXR 1.0 State Object, SM ≥ 6.3 + Tier 1.0; `'hlsl'`-Bibliothek per DXC `lib_6_x` mit den Exports `vio_raygen`, `vio_miss`, `vio_closest_hit`, `vio_any_hit`; globale Root-Signatur: TLAS Root-SRV `t0`, Buffer Root-UAV `u0..u15`; Shader-Tabelle im Upload-Heap, `DispatchRays` auf eigener Liste + Readback-Kopie) | ✅ (`VK_KHR_ray_tracing_pipeline` auf dem Ray-Query-Satz; GLSL-Stages nativ als SPIR-V 1.4, Set 0 aus den Bindings der Stages (Acceleration Structures + Storage-Buffer), SBT in einem host-sichtbaren Buffer, `vkCmdTraceRaysKHR` im Transient-Command-Buffer) | ❌ (keine Raygen-/Hit-Stages; SPIRV-Cross übersetzt `traceRayEXT` nicht nach MSL) |
| Shader Model 6 / DXC (`vio_create(['shader_model' => 6, 'dxc_dir' => …])`, `vio_swapchain_info()['shader_model' / 'shader_model_version']`) | — | — (FXC 5.0) | ✅ (DXIL via `dxcompiler.dll` + `dxil.dll`, Profil = höchstes 6.x, das Device **und** DXC/dxil.dll können, `shader_model => 62` bzw. `VIO_D3D12_SHADER_MODEL=62` legt ein niedrigeres fest (Test 170); SPIRV-Cross übersetzt auf dasselbe Profil; Fallback FXC 5.1) | — | — |
| Subgroups (`GL_KHR_shader_subgroup_*` in Compute + Fragment, `VIO_FEATURE_SUBGROUP`) | ✅ (`GL_KHR_shader_subgroup` laut Treiber: Compute + Fragment, basic/vote/ballot/arithmetic/shuffle; SPIRV-Cross lehnt shuffle, min/max und Quad-Ops ohne Vulkan-Semantik ab, solche Shader gehen als GLSL-Text des Aufrufers an den Treiber) | ❌ | ✅ (nur mit SM 6 + `OPTIONS1.WaveOps`: Wave-Intrinsics) | ✅ (`VkPhysicalDeviceSubgroupProperties`: Compute + Fragment, basic/vote/ballot/arithmetic/shuffle) | ✅ (`simd_group`: MSL 2.2, Mac2/Apple7) |
| Quad-Ops im Fragment-Shader (`GL_KHR_shader_subgroup_quad`, `VIO_FEATURE_SUBGROUP_QUAD`) | ✅ (Quad-Bit von `GL_KHR_shader_subgroup` im Fragment-Stage; Text-Fallback wie oben) | ❌ | ✅ (SM 6 + `WaveOps`, `QuadReadAcross*`) | ✅ (`VK_SUBGROUP_FEATURE_QUAD_BIT`) | ✅ (`quad_group`: MSL 2.1, Mac2/Apple4) |
| Barycentrics (`gl_BaryCoordEXT`, `VIO_FEATURE_BARYCENTRICS`) | ✅ (`GL_EXT_fragment_shader_barycentric`) | ❌ | ✅ (SM 6.1 + `OPTIONS3.BarycentricsSupported`, `SV_Barycentrics`) | ✅ (`VK_KHR_fragment_shader_barycentric`, Feature im pNext-Chain) | ✅ (`barycentrics`: MSL 2.2) |
| 64-Bit-Atomics auf Storage-Buffern (`GL_EXT_shader_atomic_int64`, `VIO_FEATURE_ATOMIC64`) | ❌ (SPIRV-Cross schreibt `GL_EXT_shader_atomic_int64`, das kein GL-Treiber kennt; NVIDIAs `GL_NV_shader_atomic_int64` hat für `uint64_t` kein `atomicAdd`/`atomicExchange`/`atomicCompSwap`, gemessen RTX 2080) | ❌ | ✅ (SM 6.6 + `Int64ShaderOps`; vio benennt SPIRV-Cross' `.InterlockedX(` mit 64-Bit-Operand in `.InterlockedX64(` um — sonst kürzt DXC still auf 32 Bit) | ✅ (`shaderInt64` + `VK_KHR_shader_atomic_int64`) | ❌ (Metal nur min/max, SPIRV-Cross lehnt 64-Bit-Atomics für MSL ab) |
| 16-Bit-Floats (`float16_t`, `VIO_FEATURE_SHADER_FLOAT16`) | ✅ (`GL_AMD_gpu_shader_half_float` / `GL_NV_gpu_shader5`) | ❌ | ✅ (SM 6.2 + `Native16BitShaderOpsSupported`: SPIRV-Cross-Option 16-Bit-Typen → `half`, DXC `-enable-16bit-types`; vorher `min16float`) | ✅ (`VK_KHR_shader_float16_int8` `shaderFloat16`) | ✅ (`half`) |
| Draw-Parameter (`gl_BaseVertex`/`gl_BaseInstance`, `VIO_FEATURE_BASE_VERTEX`) | ✅ (4.6 / `ARB_shader_draw_parameters` + Base Instance 4.2) | ❌ | ✅ (SM 6.8 `SV_StartVertexLocation`/`SV_StartInstanceLocation`; darunter – auch FXC 5.1 – zwei Root-Konstanten an `b13` (`cbuffer SPIRV_Cross_VertexInfo`): direkte Draws 0, indirekte Draws kopieren je Datensatz Basiswerte + Argumente in einen Frame-Ring, Command-Signatur mit `CONSTANT`-Argument; Test 181) | ✅ (`shaderDrawParameters` + `drawIndirectFirstInstance`, letzteres war vorher nie aktiviert) | ✅ (`[[base_vertex]]`/`[[base_instance]]`, Mac2/Apple3; nicht in emulierten GS/Tess-Pipelines) |
| Compute-Derivate (`derivative_group_quadsNV`, `VIO_FEATURE_COMPUTE_DERIVATIVES`) | ✅ (`GL_NV_compute_shader_derivatives`; SPIRV-Cross verliert den Ausführungsmodus, `vio_spirv_to_glsl_compute` setzt Extension + Layout wieder ein) | ❌ | ✅ (SM 6.6) | ✅ (`VK_NV`/`VK_KHR_compute_shader_derivatives`) | ❌ (Kernel ohne Derivate) |
| Multiview (`vio_shader(['view_count' => 2..4])`, `gl_ViewIndex`, `VIO_FEATURE_MULTIVIEW`) | ✅ (`GL_OVR_multiview2`: SPIRV-Cross `num_views`, Attachments je Draw per `glFramebufferTextureMultiviewOVR`, View-Zahl je Programm; ohne OVR per Instancing mit `GL_ARB_shader_viewport_layer_array`, s. D3D11) | ✅ emuliert (Instancing: `vio_shader` baut das GLSL um – Views × Instanzen, `gl_ViewIndex = gl_InstanceIndex % N`, `gl_Layer` aus der Vertex-Stage, View als flaches Varying an Location 31 –, Step-Rate N für Instanzdaten, indirekte Datensätze werden zurückgelesen; braucht `D3D11_OPTIONS3`-Vertex-Layer; Tests 158 / 182) | ✅ (SM 6.1 + `ViewInstancingTier`: PSO über Pipeline-State-Stream mit `VIEW_INSTANCING`, `SetViewInstanceMask` vor jedem Draw) | ✅ (Render-Pass mit `viewMask` je RT lazily, `vk3d_prepare` schaltet zwischen Multiview- und Layered-Pass um) | ✅ (SPIRV-Cross-Instancing-Emulation: Instanzen × N, Instanz-Attribute `stepRate` N, `spvViewMask` auf Buffer 23, indirekte Draws über die CPU; Mac2/Apple5) |
| Mesh-/Task-Shader (`vio_shader(['mesh', 'task'])`, `vio_draw_mesh_tasks(_indirect)`, `VIO_FEATURE_MESH_SHADER`) | ❌ (`GL_NV_mesh_shader` nicht über SPIRV-Cross) | ❌ | ✅ (SM 6.5 + `OPTIONS7.MeshShaderTier`: AS/MS-PSO über den Pipeline-State-Stream, Root-Signatur-Variante mit MESH-/AMPLIFICATION-Sichtbarkeit, `DispatchMesh`, `ExecuteIndirect` `DISPATCH_MESH`) | ✅ (`VK_EXT_mesh_shader` + `VK_KHR_spirv_1_4`, Pipeline ohne Vertex-Input, `vkCmdDrawMeshTasks(Indirect)EXT`) | ✅ (`MTLMeshRenderPipelineDescriptor`, `drawMeshThreadgroups`; Metal 3 + Apple7/Mac2, MSL ≥ 3.0) |
| Kooperative Matrizen (`GL_KHR_cooperative_matrix` im Compute-Kernel, `vio_cooperative_matrix_shapes`, `VIO_FEATURE_COOPERATIVE_MATRIX`) | ❌ | ❌ | ❌ (SPIRV-Cross übersetzt `coopmat` nicht nach HLSL; das D3D-Gegenstück ist die SM-6.10-Linearalgebra, `SPIRV-CROSS-HLSL-COOPMAT-PLAN.md`) | ✅ (`VK_KHR_cooperative_matrix` + `VK_KHR_vulkan_memory_model`, float16 mit `shaderFloat16` + `storageBuffer16BitAccess`; Formen aus `vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR`, nur Subgroup-Scope mit float16/float32) | ✅ (SPIRV-Cross → `simdgroup_matrix` 8×8, MSL ≥ 3.1, Apple7+; Cap `cooperative_matrix`) |
| Long Vectors (`vector<T, N>` 5 ≤ N ≤ 1024, GLSL `GL_EXT_long_vector`, `VIO_FEATURE_LONG_VECTOR`) | ❌ | ❌ | ✅ (SM 6.9; nur über den HLSL-Compute-Override `vio_compute_pipeline(['hlsl' => …])` – SPIRV-Cross schreibt `float8` und 8-Buchstaben-Swizzles) | ✅ (`VK_EXT_shader_long_vector`, Kernel unverändert) | ❌ (max. 4 Komponenten) |
| Shader Execution Reordering (`hitObjectEXT`/`reorderThreadEXT`, `VIO_FEATURE_SHADER_EXECUTION_REORDER`) | ❌ | ❌ | ✅ (DXR 1.2: `RaytracingTier ≥ 1_2` + SM 6.9; RT-Bibliotheken `lib_6_9`, HLSL-Stages mit `dx::HitObject` / `dx::MaybeReorderThread` – SPIRV-Cross übersetzt SER nicht) | ✅ (`VK_EXT_ray_tracing_invocation_reorder`, GLSL `GL_EXT_shader_invocation_reorder`) | ❌ |
| Opacity Micromaps (`vio_acceleration_structure` `'opacity_micromap' => ['subdivision', 'format' => 2\|4, 'states']`, Zustände aus `vio_opacity_micromap_bake`, `VIO_FEATURE_OPACITY_MICROMAP`) | ❌ | ❌ | ✅ (DXR 1.2: OMM-Array je Mesh, `OMM_TRIANGLES`-Geometrie, Instanzen ohne `FORCE_OPAQUE`, `RAYTRACING_PIPELINE_CONFIG1` mit `ALLOW_OPACITY_MICROMAPS`; jedes `RayQuery<>` bekommt `RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS` (`d3d12_hlsl_post`)) | ✅ (`VK_EXT_opacity_micromap`: `vkCmdBuildMicromapsEXT`, Sync2-Barriere vor dem BLAS-Bau, Micromap im pNext der Dreiecke, Pipeline-Flag `…_OPACITY_MICROMAP_BIT_EXT`) | ❌ |
| HLSL-Override für Compute (`vio_compute_pipeline(['hlsl' => src])`, Gegenstück zu `'msl'`) | — (GLSL) | ✅ | ✅ (DXC-Profil des Kontexts, z. B. `cs_6_9`) | — (GLSL) | — (GLSL) |
| Work Graphs (`vio_work_graph`, `vio_dispatch_graph`, nur HLSL `lib_6_8`, `VIO_FEATURE_WORK_GRAPHS`) | ❌ | ❌ | ✅ (SM 6.8 + `OPTIONS21.WorkGraphsTier` ≥ 1.0, meist nur mit Agility SDK: State Object `EXECUTABLE` mit DXIL-Library + globaler Root-Signatur aus 8 Root-UAVs + `WORK_GRAPH`-Subobjekt, Backing Memory aus `GetWorkGraphMemoryRequirements`, `SetProgram` + `DispatchGraph` mit CPU-Records) | ❌ (`VK_AMDX_shader_enqueue` nicht angebunden) | ❌ |
| HDR10-Ausgabe (`vio_create(['hdr_output' => 1])`, RGB10A2 + ST 2084, 2D-Batch PQ-kodiert, `VIO_FEATURE_HDR_OUTPUT`) | — | ✅ | ✅ (PSO-Format-Varianten) | ✅ (10-Bit-Surface-Format + `VK_EXT_swapchain_colorspace` HDR10 ST 2084, Block 10d) | ✅ (`CAMetalLayer` RGB10A2 im BT.2100-PQ-Farbraum, `hdr_output => 1` nur auf EDR-Displays) |
| HDR-Komposit (`vio_create(['hdr_composite' => true])` mit aktivem HDR10: Bildschirm-Draws mischen in einer SDR-Ebene, `vio_end` PQ-kodiert einmal; `vio_swapchain_info()['hdr_composite']`) | — | ❌ (Option ignoriert, 2D kodiert selbst) | ✅ (Ebene im Swapchain-Format, Vollbild-Pass vor Present; Mid-Frame-Readback liest die Ebene) | ❌ | ❌ |
| Aufgezeichnete Draw-Folgen (`vio_bundle`, `vio_draw_bundle`, `vio_bundle_info()['method']`; BUNDLE-PLAN, A38) | ✅ Abspielen (C-Schleife über den Draw-Kern) | ✅ (Deferred Context → `ID3D11CommandList`, `ExecuteCommandList` mit Zustands-Restore) | ✅ (Bundle-Command-List: Root-CBVs in einem bundle-eigenen Upload-Puffer, SRV-Tabellen in einem eigenen Bereich des Heaps, Sampler-Tabellen aus einer Reserve oben im Sampler-Heap) | ✅ (Secondary Command Buffer, eigener Upload-Ring und Descriptor-Pools, Pass-Instanz mit `SECONDARY_COMMAND_BUFFERS`) | ✅ Abspielen |
| Upscaling (`vio_upscale`, `vio_upscale_jitter`, `vio_upscale_info`; UPSCALE-PLAN, A21) | ✅ portabel | ✅ portabel | ✅ portabel | ✅ portabel | ✅ MetalFX spatial (macOS 13+, in ein RT; sonst portabel) |
| Native Upscaler (`vio_upscaler_*`, FSR 3.1 über die FidelityFX-Laufzeit, DLSS über das Plugin `vio_dlss.dll`, `VIO_FEATURE_UPSCALER_NATIVE`; TEMPORAL-S3/S4) | — | — | ✅ (FSR/DLSS: Hardware-GPU, WARP lehnen die Provider ab) | ✅ (Instanz-/Geräte-Hook vor `vkCreateInstance`/`vkCreateDevice`) | — |
| Video-Encoding (`vio_recorder(['encoder' => …])`, `vio_recorder_info`; VIDEO-ENCODE-PLAN, A39) | ✅ HW-Encoder, Readback | ✅ HW-Encoder **ohne CPU-Kopie** (D3D11VA-Pool um vios Gerät, BGRA-Kopierpass) | ✅ HW-Encoder, Readback | ✅ HW-Encoder, Readback | ✅ VideoToolbox, Readback |
| Waitable Swapchain (`vio_create(['frame_latency' => n])`, `vio_swapchain_info`, `VIO_FEATURE_FRAME_LATENCY`) | — | ✅ (`FRAME_LATENCY_WAITABLE_OBJECT`) | ✅ | — (Präsentmodus) | ✅ (Dispatch-Semaphore über die Frames in Flight, 1..3) |
| GPU-Zeit je Frame (`vio_gpu_frame_time`, `VIO_FEATURE_GPU_TIMESTAMP`) und je benanntem Abschnitt (`vio_gpu_timestamp` / `vio_gpu_timings`, bis 32 Marken) | ✅ (GL ≥ 3.3 `GL_TIMESTAMP`) | ✅ (TIMESTAMP + DISJOINT) | ✅ (Query-Heap + Readback) | ✅ (`vkCmdWriteTimestamp`) | ✅ (`GPUStartTime/GPUEndTime`; eine Marke schließt den Command-Buffer des Abschnitts und setzt auf einem neuen mit Load fort) |
| Stencil (`'stencil' => [...]`, `VIO_FEATURE_STENCIL`) | ✅ (DEPTH24_STENCIL8) | ✅ (D24S8) | ✅ (D24S8, `OMSetStencilRef`) | ✅ (D32S8 / D24S8) | ✅ (`Depth32Float_Stencil8` auf Swapchain und allen RTs, auch depth_only/Cube/Array; Test 147) |
| Geometry-Stage (`vio_shader(['geometry' => …])`, `VIO_FEATURE_GEOMETRY`) | ✅ (GL ≥ 3.2) | ✅‡ | ✅‡ | ✅ (`geometryShader`) | ✅ (Compute-Emulation, `METAL-GEOMETRY-PLAN.md`) |
| Tessellation (`tess_control` + `tess_eval`, `VIO_PATCHES`, `VIO_FEATURE_TESSELLATION`) | ✅ (GL ≥ 4.0) | ✅‡ (GLSL über vios Hull/Domain-Generator `vio_tess_hlsl.c`, oder HLSL-Override) | ✅‡ (dto., auch DXIL / SM 6) | ✅ (`tessellationShader`, Domain-Ursprung unten links) | ✅ (VS/TCS als Compute-Kernel + `drawPatches`; Isolines/`point_mode` emuliert, Test 148) |
| Storage-Images (`'storage' => true` + `vio_compute_bind_image`) | ✅ (wenn Compute) | ✅† | ✅† | ✅ (`STORAGE_IMAGE` aus der Reflection, Bild in `GENERAL`) | ✅ |
| Compute-`local_size` aus Reflection (2D/3D-Dispatch) | ✅ | ✅ | ✅ | ✅ | ✅ |
| Async-Dispatch im Frame (`['async' => true]`, `vio_compute_wait`) | ✅ (Queue in-order) | ✅ (in-order) | ✅† (Frame-List) | ✅ (Frame-Command-Buffer, Pass wird geschlossen und mit LOAD fortgesetzt) | ✅ (Frame-Cmd-Buffer) |

‡ D3D: das Flag ist nur 1, wenn das gelinkte SPIRV-Cross HLSL für die Stage emittiert **und FXC
es annimmt** (`vio_hlsl_stage_supported()` + `d3d1x_stage_supported()`, Probe einmal pro Prozess;
`VIO_DEBUG_STAGE_PROBE=1` druckt den Grund). Stand SPIRV-Cross 2026-10: **Geometry ja**. Die beiden
GS-Builtins, die das HLSL-Backend ablehnt („Unsupported builtin in HLSL"), schreibt
`vio_gs_hlsl_rewrite()` vorher im SPIR-V um: `gl_in[i].gl_Position` wird ein eigener Eingang mit
Semantik `SV_Position`, `gl_InvocationID` eine private Variable aus `SV_GSInstanceID` mit
`[instance(N)]` (Test 143) – damit laufen GLSL-GS mit `gl_in` und GS-Instancing auf D3D ohne Override.
**Hull/Domain**: SPIRV-Cross hat (noch) kein HLSL-Tessellations-Backend (KhronosGroup/SPIRV-Cross#2693/#2694
fügen es hinzu). Bis dahin baut vio Hull- und Domain-Shader selbst (`vio_tess_hlsl.c`, siehe
„Geometry- und Tessellation-Stages"); die Probe übersetzt dafür ein TCS/TES-Paar, das Flag ist damit mit
jedem SPIRV-Cross 1. Der HLSL-Stage-Override (`'hlsl' => [...]`, Test 140) bleibt und hat Vorrang. Die SPIRV-Cross-Libs in `C:\php-sdk\vio-build-deps` (SDK
1.4.341) können Geometry, die Windows-CI nutzt dasselbe SDK (seit v2.30; mit 1.3.296 waren `GEOMETRY` = 0 und GS-Tests auf D3D übersprungen, auch in den Release-DLLs).

† D3D11/D3D12: ursprünglich ohne Windows-Build blind editiert; v2.30.0 ist lokal auf Windows
gebaut und mit der vollen Suite geprüft (0 FAIL; jeder `*_all_backends`-Test meldet auf
opengl/d3d11/d3d12/vulkan `OK`; headless-D3D läuft dabei wie in der CI auf WARP). Die frueher dort beobachtete "veraltete
Textur nach GPU-Schreibzugriff" auf D3D12 war KEIN Barrier-Problem, sondern die Pending-Bind-
Tabelle ohne Referenz (Test 111): `vio_render_target_texture()` liefert ein Temporary, dessen
Speicher die naechste VioTexture wiederverwendete. Seit dem Fix laufen die D3D12-Pixel-Checks
in 096/097 wieder mit.

MSAA-Render-Targets (`'samples' => N`) resolven auf jedem Backend, auch MRT (jedes Attachment), Cube- und
Array-Targets (Multisample-Array, eine Schicht je Face; Resolve beim Verlassen der Face, Mip-Stufen > 0 rendern
single-sampled) und Depth-only-Targets (Resolve mit `'depth_reduction'` MAX/MIN in die gesampelte Tiefe;
OPEN-ITEMS-PLAN A24, Tests 194–196). Single-sampled bleiben Depth-Targets mit Mip-Kette und Depth-only-Cubes/-Arrays.

Vulkan-3D (GAP-PHASE5 Block 10, `src/backends/vulkan/vio_vulkan_3d*.c`): Shader gehen GLSL →
SPIR-V → Vulkan-GLSL (SPIRV-Cross, Bindings umgelegt: Set 0, 0/1 = Default-Uniform-Block VS/FS
als `UNIFORM_BUFFER_DYNAMIC` im Frame-Upload-Ring, 2–17 = Sampler im D3D12-Register-Schema,
18–25 = Storage-Buffer) → SPIR-V; der Vertex-Stage wird `y = -y; z = (z + w) / 2` angehängt,
Varyings bekommen Locations über den Namen. Damit gilt die D3D-Konvention: NDC +Y = RT-Zeile 0,
Tiefe 0..1, `frontFace` CCW (Test `123`). Pipelines sind Varianten je Attachment-Signatur (Formate,
Samples, Tiefe, View-Maske) und Vertex-Stride; Freigaben mitten im Frame parken bis zum Timeline-Wert
des Slots. Headless-Kontexte kopieren jedes präsentierte Bild in einen Host-Buffer (`vio_read_pixels`
auch mitten im Frame).
**Vulkan-Kern (VULKAN-MODERN-PLAN, A37)**: Vulkan 1.3 oder 1.2 mit `VK_KHR_dynamic_rendering` +
`VK_KHR_synchronization2` (Timeline-Semaphoren sind 1.2-Kern) ist Pflicht; ein Gerät ohne wird nicht
gewählt. Jede Übergabe läuft über `vio_vk_submit` (`vkQueueSubmit2`) und signalisiert den nächsten Wert
einer Timeline-Semaphore, Warten heißt `vio_vk_wait_value` – binäre Semaphoren nur noch für
Acquire/Present. Barrieren sind `vkCmdPipelineBarrier2`; Layout-Übergänge (`vio_vk_image_barrier*`)
leiten Stages/Accesses aus den Layouts ab. Passes sind Dynamic Rendering: `vio_vk_pass` beschreibt die
Attachments (View, Bild, Bereich, Ruhe-Layout, Resolve-Ziel), `vio_vk_pass_begin`/`_end` erledigen die
Übergänge, die früher Initial-/Final-Layouts der Render-Passes taten; ein Resume ist derselbe Pass mit
LOAD. Es gibt keine Render-Pass- oder Framebuffer-Objekte mehr. `vio_read_render_target` geht auch im
Frame (Frame bis dahin übergeben, warten, Pass mit LOAD fortsetzen).
**Bundles (BUNDLE-PLAN, A38)**: `vio_draw_bundle` lässt die Records einmal durch den gemeinsamen
Draw-Kern laufen, während das Backend aufzeichnet (Vtable `begin_bundle`/`end_bundle`), und spielt danach
nur noch die Aufnahme ab. Aufgenommen wird je Attachment-Signatur (Vulkan: Formate/Samples/Tiefe/
View-Maske/Größe, D3D11: RTVs/DSV/Viewports/Scissor, D3D12: PSO-Variante); eine andere Signatur nimmt neu
auf. Während der Aufnahme sind Command-Buffer/-List, Uniform-Ring und Descriptor-Allokatoren
bundle-eigen. Nach einem nativen Bundle bleibt die vorher gebundene Pipeline gebunden, nach dem
Abspielen die des letzten Records – der Vertrag: vor dem nächsten Draw neu binden. Was eine Aufnahme nicht
tragen kann (Vulkan: Shading-Rate-Bild, andere View-Zahl; D3D12: Multiview, `SV_ShadingRate`, Sampler-
Feedback, Shading-Rate-Bild; übergelaufene Puffer), läuft über das Abspielen – ein Überlauf vergrößert
die nächste Aufnahme. 2000 Draws (RTX 2080, CPU je Frame): D3D12 3,9 → 0,75 ms, Vulkan 5,4 → 1,3 ms,
D3D11 1,7 → 1,6 ms (`examples/bench_open_items.php`).
Render-Targets (Block 10b, `vio_vulkan_rt.c`): bis 4 Attachments in jedem `VIO_FORMAT_*` (RGBA8 =
B8G8R8A8, damit der 2D-Batch passt), MSAA mit Resolve-Attachments im Pass, Cube-Targets mit einer
View je (Face, Level), Level > 0 ohne Tiefe. Cubemaps und Mip-Ketten (`'mipmaps' => true`,
`vio_generate_mipmaps`) laufen über `vkCmdBlitImage` (`vio_vulkan_cube.c`). `vio_clear` im Frame
löscht die Attachments des offenen Passes (`vkCmdClearAttachments`, wie D3D12). Ein Bind
behält den Inhalt (LOAD für Farbe und Tiefe, Bilder beim Anlegen initialisiert) wie auf
GL/D3D – vorher löschte jeder Bind mit der zuletzt gesetzten Clear-Farbe (Test 142). Freigaben mitten im
Frame parken auch hier bis zum Fence. Compute: das Descriptor-Set-Layout kommt aus der Reflection des Kernels
(Storage-Buffer, Storage-Images, Params-UBO), jeder Dispatch bekommt ein eigenes Set aus Per-Frame-Pools und
einen Params-Snapshot im Upload-Ring; `['async' => true]` im Frame zeichnet in den Frame-Command-Buffer auf
(Pass schließen, Barrieren, mit LOAD fortsetzen), `vio_compute_wait` mitten im Frame submittet den Frame bis dahin
und öffnet ihn wieder (`vio_vk_flush_frame`). Storage-Texturen liegen in `GENERAL`. `vio_texture_update` kopiert
über Staging-Buffer + Transient-Command-Buffer in Level 0. Texture-Arrays, BC-Daten und gespeicherte Mip-Ketten (KTX2) laufen über
`vio_vk_create_texture_ex`, eine Kopie je Level deckt alle Layer ab. Variable Rate Shading nutzt
`VK_KHR_fragment_shading_rate` als Dynamic State jeder 3D-Pipeline; die Einstiegspunkte kommen per
`vkGetInstanceProcAddr`/`vkGetDeviceProcAddr`, die Instanz läuft dafür mit API 1.1 (Block 10c).
HDR10-Swapchain (Block 10d): `hdr_output => 1` nimmt ein 10-Bit-Surface-Format im Farbraum HDR10 ST 2084,
`=> 2` erzwingt 10 Bit auch auf SDR-Desktops; Render-Pass und jede Swapchain-Neuanlage nutzen dieselbe
Formatwahl, der 2D-Batch PQ-kodiert über einen gemeinsamen Push-Constant-Block (mat4 + vec4), und
`vio_read_pixels` expandiert 10 Bit wie D3D.
Geometry-/Tessellation-Stages (Flags folgen den Device-Features `geometryShader` /
`tessellationShader`): Varyings werden über die ganze Kette VS → TCS → TES → GS → FS per Name
verbunden, der Clip-Space-Fixup wandert in die **letzte** Position schreibende Stage (GS: vor jedes
`EmitVertex()`, TES: Ende von `main`), Default-Uniform-Blöcke der Extra-Stages liegen auf Binding
30–32 (dynamisch, Frame-Ring wie 0/1), `VIO_PATCHES` + `VkPipelineTessellationStateCreateInfo`.
Der Shader-Cache-Schlüssel jeder Stage enthält die SPIR-V aller vorigen Stages und das
„letzte Stage"-Flag (gleiches VS mit und ohne GS kompiliert verschieden, Test 135).
Metal: Geometry-Shader gibt es in Metal nicht; vio emuliert sie über Compute-Kernel, die Tessellation
läuft ebenfalls compute-basiert (siehe „Metal-3D-Pipeline").

#### Geometry- und Tessellation-Stages (`vio_shader` `geometry` / `tess_control` + `tess_eval`)

- **API**: `vio_shader($ctx, ['vertex' => …, 'geometry' => $gs, 'fragment' => …])` bzw.
  `['tess_control' => $tcs, 'tess_eval' => $tes]` (immer als Paar). Pipeline mit Tessellation
  zeichnet **immer** `VIO_PATCHES` (`'patch_vertices' => N`, 1..32, Default 3), egal was
  `topology` sagt; `VIO_PATCHES` ohne Tessellation-Stages lehnt `vio_pipeline` ab.
  `vio_shader_reflect()` liefert die Stages unter denselben Keys.
- **HLSL-Override (D3D)**: `'hlsl' => ['tess_control' => $hs, 'tess_eval' => $ds, 'geometry' => $gs]` —
  das Backend kompiliert das HLSL statt der übersetzten GLSL-Stage; die GLSL-Stage bleibt Pflicht
  (GL/Vulkan, Uniform-Layout). Vertrag: Stage-Uniforms in `cbuffer … : register(b0)` mit denselben
  Namen und Offsets wie in GLSL (sonst Warning aus `vio_d3d_check_override_cbuffer`, per
  `D3DReflect`; unter SM 6 entfällt die Prüfung), Eingänge mit den SPIRV-Cross-Semantiken der
  Vorstufe (`SV_Position`, `TEXCOORD<location>`), Ausgabe im D3D-Clipspace (z ∈ [0, w]), kein Fixup.
- **Gate**: `vio_shader()` lehnt die Stage vor jedem Backend-Aufruf ab, wenn
  `VIO_FEATURE_GEOMETRY`/`TESSELLATION` 0 ist (Warning + `false`) — kein Backend-Zweig in
  `php_vio.c`, Audit-Gate 099 bleibt unverändert.
- **OpenGL**: alle Stages hängen im selben Programm (`vio_opengl_compile_program`; der
  Program-Binary-Cache hasht alle fünf Stages). Draw-Mode kommt aus der Pipeline-Topology
  (`gl_draw_mode()`, auch für `glDraw*Indirect`). Ein Uniform, das mehrere Stages deklarieren,
  wird von SPIRV-Cross pro Stage als eigenes Struct-Uniform emittiert; `opengl_set_uniform`
  schreibt alle Treffer (`gl_uniform_location_all`).
- **D3D11/D3D12**: SPIR-V → HLSL `gs/hs/ds_5_0|5_1` über denselben Compile-Pfad wie VS/PS
  (`d3d1x_compile_cached`: DXBC-Cache, unter Shader Model 6 DXIL — eine PSO darf DXBC und DXIL
  nicht mischen). Der GL→D3D-Depth-Fixup läuft nur in der **letzten** Position schreibenden Stage.
  Jede Extra-Stage hat ihren eigenen Constant-Block (`vio_shader_stage_cb`, Vtable-Slot
  `bind_stage_constants`: D3D11 `GS/HS/DSSetConstantBuffers b0`, D3D12 Root-CBV-Slice aus dem
  Frame-Ring). D3D12-Root-Signature: `[5..7]` CBV, `[8..10]` SRV-Table, `[11..13]` Sampler-Table
  mit GEOMETRY/HULL/DOMAIN-Visibility (`VIO_D3D12_RP_*`). Die PSO-Vorlage (`pso_desc`) trägt die
  Stages, MSAA-/Format-Varianten erben sie. `bind_pipeline` setzt fehlende Stages auf NULL (D3D11).
- **Hull/Domain aus GLSL (D3D, `vio_tess_hlsl.c`)**: `vio_tess_to_hlsl` bekommt **beide** Stages. Die SPIR-V
  wird zu einer Vertex-Stage umgebaut (Execution-Model, Tessellations-Modes und im TCS Barrieren weg;
  TCS-Ein-/Ausgänge und TES-Eingänge werden `Private`, die TES-Ausgänge bleiben echte VS-Ausgänge mit
  Depth-Fixup), SPIRV-Cross übersetzt den Körper (`vert_main`, gleiche Optionen/Register wie VS/PS über
  `vio_spirv_to_hlsl_hooked`), vio ersetzt `main`: Hull = Patch-Constant-Funktion (alle Ausgangs-
  Kontrollpunkte laden, Körper je Invocation) + Kontrollpunkt-Funktion; Domain = `[domain]`-Einstieg
  mit `OutputPatch`, Patch-Struct, `SV_DomainLocation`. Kontrollpunkt- und Patch-Struct (`TEXCOORD<loc>`,
  `PATCH<loc>`, Faktoren) entstehen aus der TCS und sind in HS und DS identisch. GL-Konvention: D3D hat
  dieselben Domain-Koordinaten und Faktor-Kanten wie GL, nur die Winding ist umgekehrt → `outputtopology`
  wird gedreht, `gl_TessCoord` nie gespiegelt (auf WARP gemessen, Test 144). Das Shader-Objekt behält
  beide SPIR-V-Module: weicht `patch_vertices` von `layout(vertices = N)` ab, baut `vio_pipeline` eine
  HS-Variante (D3D11 eigenes `ID3D11HullShader`, D3D12 `hs_variant`-Blob der PSO). Varyings sind Feldlisten
  (OPEN-ITEMS-PLAN A29, Test 198): ein Interface-Block oder Struct-Varying ergibt ein Feld je Member (an seiner
  Location, sonst hinter dem vorigen), Matrizen belegen eine Location je Spalte (`floatCxR` wie SPIRV-Cross),
  Patch-Blöcke landen als `PATCH<loc>` im Patch-Struct. `gl_ClipDistance` läuft, wenn die Stages es benutzen,
  als gepackte Vektoren (`SV_ClipDistance<n>` vom VS, `VIO_CLIP<n>` zwischen HS und DS) durch `gl_out`/`gl_in`.
  Eine TCS mit `barrier()` rechnet in jeder Kontrollpunkt-Funktion alle Invocations einmal je Barrier-Phase und
  behält dann die eigene – Lesen fremder Kontrollpunkte sieht deren Schreibzugriffe. Unter Shader Model 6 (DXC)
  werden die veränderlichen Statics und alle Funktionen des Körpers Member eines `struct VIO_TessState`, das jeder
  Einstieg als null-initialisierte Lokale hält (`vio_s.vert_main()`): DXC lässt Statics eines Hull-Shaders (zwei
  Einstiegsfunktionen) als DXIL-Globals stehen, und der Intel-UHD-630-D3D12-Treiber bricht beim Übersetzen ab,
  sobald Faktoren aus Kontrollpunkt-Daten daraus gerechnet werden (Test 290). FXC (SM 5) behält die Statics – es
  senkt sie selbst ab und kann Member-Arrays nicht dynamisch indizieren. Grenzen (Fehler, Override
  als Ausweg): Arrays von Blöcken, verschachtelte Structs, ein Struct-Typ, der in der TES Ein- und Ausgang
  typisiert. `VIO_DUMP_TESS_SPV=<prefix>` schreibt das umgebaute SPIR-V.
- **Tiefe im GS (D3D)**: SPIRV-Cross setzt den GL→D3D-Depth-Fixup ans Ende des GS-Einstiegs, hinter
  jedes `Append` — wirkungslos. `vio_spirv_to_hlsl_ex` rechnet deshalb jede ausgegebene Kopie
  (`stage_output.gl_Position`) selbst um (Test 109: Punkt bei z = −0.5).
- **`gl_ViewportIndex` im Vertex-Shader**: SPIRV-Cross lässt die nötige `#extension` weg (bei
  `gl_Layer` nicht); `vio_glsl_require_viewport_layer_ext()` ergänzt sie im GL- und Vulkan-Pfad.
- **Portabler GS**: Positionen als `layout(location = N) out vec4` aus dem VS exportieren und im
  GS über `vPos[i]` lesen statt `gl_in[i].gl_Position` — auf GL/Vulkan geht beides, auf D3D nur
  das Varying (SPIRV-Cross-Limitierung, s. ‡). Test 109 zeigt das Muster.
- **Texturen in Extra-Stages**: Sampler, die nur eine Extra-Stage deklariert, hängen sich hinter
  die Fragment-Sampler an die GL-Unit-Map (`vio_shader_merge_stage_samplers`, Reihenfolge GS,
  TCS, TES, dann Mesh und Task; Vulkan spiegelt das in `fs_sampler_binding`). Die Register vergibt ein
  shaderweiter **Sampler-Plan nach Namen** (`vio_sampler_plan_build` in `vio_shader_reflect.c`, OPEN-ITEMS-PLAN
  A30): Fragment-Sampler behalten ihre Register (regulär 0.., Depth 8.., getrennte Texturen dahinter), jeder
  weitere Name bekommt das niedrigste freie Register seiner Art; `vio_spirv_to_hlsl` (SM 5.0: Plan-Index) und
  der Vulkan-Stage-Umbau lesen ihn, solange `php_vio.c` ihn um `compile_shader`/`create_pipeline` aktiviert.
  Vorher zählte jede Stage selbst – in SPIR-V-Id-Reihenfolge, also der Reihenfolge der *ersten Benutzung* –,
  und eine Stage, die ihre Sampler anders benutzte, las die Textur eines anderen Samplers (Test 197).
- **Alle Draw-Pfade** (`vio_draw`, `vio_draw_instanced`, `vio_submit_batch`, `vio_draw_indirect`,
  `vio_draw_instanced_from_buffer`) pushen die Extra-Stage-Constants über
  `vio_push_extra_stage_constants` (Test 135).
- **Metal** (kein Hull/Domain): VS → Compute-Kernel (`vertex_for_tessellation`, Stage-Input-
  Deskriptor je Mesh-Stride, Thread je Vertex × Instanz), TCS → Kernel (`multi_patch_workgroup`,
  Threadgroup je Patch, schreibt Kontrollpunkte, Patch-Konstanten und Half-Faktoren), TES →
  `[[patch]]`-Vertex-Funktion (`raw_buffer_tese_input`, liest die Kontrollpunkte aus den
  Puffern). Jeder Draw: beide Kernel in eigenem, sofort committetem Command-Buffer in Ring-Slices,
  dann `drawPatches` auf dem offenen Render-Encoder (Texturen/Viewport bleiben). Indizierte Draws
  werden auf der CPU de-indiziert. Die TCS bekommt die Domain der TES gesetzt (Faktor-Struct), die
  TES die Kontrollpunktzahl der TCS. Metals Tessellator hat GLs Domain-Koordinaten, Faktor-Kanten und
  Winding-Bezeichnung (Test 144, macOS-CI): keine MSL-Ursprungs-Option, keine Winding-Umkehr.
  `vio_draw_indirect` liest die Argument-Records auf der CPU (Shared-Buffer, async Dispatches des
  Frames laufen vorher), `vio_draw_instanced_from_buffer` bindet die SSBO an den Vertex-Kernel.
  **Isolines und `point_mode`** (Metals Tessellator hat beides nicht): nach dem Control-Kernel
  liest vio die Level zurück (diese Draws warten auf ihre Kernel), rundet sie nach GL-Spacing und
  treibt den Tessellator mit exakten Integer-Faktoren (Isolines als Quad-Domain, SPIR-V-
  Execution-Mode `Isolines` → `Quads`). Die TES läuft als Capture-Funktion in einem Pass ohne
  Rasterisierung (`metal_tess_emul_msl`): jeder benötigte Domain-Punkt landet in einem festen Slot,
  `gl_TessCoord` wird auf die Fractional-Regel umgerechnet (die zwei kurzen Segmente liegen an den
  Enden), zusätzliche Punkte der Integer-Tessellation verfallen. Der Draw liest die Slots über
  `vio_pass` (dieselbe Library, dasselbe Output-Struct) als Linien bzw. Punkte. Grenze: innere Ringe
  eines `point_mode`-Dreiecks folgen bei Fractional-Spacing der Integer-Lage. Ein async Compute-Dispatch
  desselben Frames läuft **nach** den Tessellation-Kerneln. Varyings zwischen den Stages müssen
  in Location-Reihenfolge übereinstimmen (die Puffer-Structs werden je Stage gebaut). Der
  Transpiler liegt als reines C in `src/backends/metal/vio_metal_msl.h` und lässt sich ohne Mac
  gegen SPIRV-Cross prüfen.

#### Metal-3D-Pipeline (`src/backends/metal/vio_metal.m`)

- **Shader**: GLSL → SPIR-V (glslang) → MSL (SPIRV-Cross, `metal_gfx_spirv_to_msl`).
  glslangs `AUTO_MAP_BINDINGS` lässt alle Ressourcen bei `(set 0, binding 0)`, deshalb
  werden UBOs/SSBOs/Push-Constants/Sampler **umnummeriert** auf eindeutige Bindings
  `0..N-1` und per `spvc_compiler_msl_add_resource_binding_2` auf `[[buffer(k)]]` /
  `[[texture(k)]]` / `[[sampler(k)]]` gepinnt. Die Tabellen (`vio_metal_stage_res`)
  liest der Draw-Pfad zur Laufzeit. Vertex-Daten liegen fest auf Buffer-Index **30**
  (Mesh) und **29** (Instanz-mat4, Locations 3–6). `VIO_DUMP_MSL=1` dumpt das MSL.
- **PSO-Cache**: `MTLRenderPipelineState` ist monolithisch → pro `vio_pipeline` bis zu
  8 Varianten, Schlüssel = (Ziel-Farbformat, Mesh-Stride, Sample-Count). Swapchain BGRA8,
  HDR-RT RGBA16F, Depth-only-RT mit einer Fragment-Variante ohne Farb-Outputs
  (SPIRV-Cross `frag_output_mask = 0`) — `discard`/Alpha-Test in Shadow-Passes bleibt
  erhalten. Der 2D-Batch hat denselben Varianten-Cache (Format × Samples).
- **MSAA-RTs** (`'samples' => 2|4|8`, auf unterstützte Werte geclamped): 2DMultisample-
  Paar für Farbe+Depth, `StoreAndMultisampleResolve` in die Single-Sample-Textur, die
  Wrapper/2D-Registry/Readback sehen. Depth-only-RTs resolven per `depthResolveFilter` (Max/Min) in eine
  sampelbare Tiefe, Cube-/Array-Targets über ein 2DMultisampleArray mit `resolveSlice`.
  `vio_create_render_target` reicht `samples` ebenfalls durch.
- **`vio_clear` ist eager** wie auf D3D11: im Frame wird der Pass mit Clear-Actions neu
  geöffnet (Swapchain oder gebundenes RT); vor `vio_begin` wird die Farbe gelatcht.
- **Texturen werden erst beim Draw gebunden** (gilt für alle Typed-Register-Backends:
  Metal, D3D11, D3D12): `vio_bind_texture`/`vio_bind_cubemap` merken sich pro GL-Unit
  nur das Objekt (`ctx->pending_tex_*`, pro Frame geleert); `vio_flush_pending_textures()`
  löst die Unit beim Draw über die Sampler-Map des *dann* gebundenen Shaders in den
  `[[texture(n)]]`- bzw. `t#`-Index auf. Damit sind — wie auf OpenGL — „bind vor
  `vio_set_uniform('u_tex', unit)`" und „bind unter anderer Pipeline" korrekt (Test 095). Units, die der Shader nicht
  sampelt, bleiben auf Metal ungebunden: Buffer und Texturen teilen sich den umnummerierten Index-Raum, die rohe
  Unit-Nummer traf sonst einen echten `[[texture(n)]]` (095 „stray-units"; `vio_upscale` las so die vorige History). Ein GL-Unit darf dabei nur **einen** Sampler
  tragen; PHPolygon nutzt 0 Albedo, 1 SSAO, 2 SDF-AO, 3–5 Probe-3D, 6/8/9 CSM,
  7 Legacy-Shadow, 10 Environment-Cube.
- **Render-Target-Orientierung**: ein RT, das mit GL-UVs gesampelt wird, ist auf Metal
  V-gespiegelt (Zeile 0 = NDC-oben, wie D3D; Test 089). Engines flippen Clip-Y für
  Shadow-Map-Lookups/Cube-Face-Captures auf Metal genau wie auf D3D
  (PHPolygon `BackendConventions::flipRenderTargetClipY()`).
- Shadow-Map-Wrapper (`vio_render_target_texture` eines Depth-only-RT) sampeln mit
  Border = Opaque White + Compare-Sampler, wie der D3D11-Wrapper.
- **Swapchain-MSAA**: `vio_create(['samples' => 4])` rendert in ein 2DMultisample-Paar
  und resolvt ins Drawable bzw. die vsync-off-Offscreen-Textur (gleicher Mechanismus
  wie MSAA-RTs; Resize legt das Paar neu an).
- **`debug => true`**: setzt vor der Device-Erzeugung `METAL_DEVICE_WRAPPER_TYPE=1`
  (API-Validation-Layer, sofern noch nicht gesetzt) + `METAL_ERROR_MODE=3`, und jeder
  Command-Buffer bekommt `EncoderExecutionStatus` + Completion-Handler, der GPU-Faults
  nach stderr loggt (Metal-Thread → kein Zend-Aufruf dort).
- **Intel-Macs**: CPU-beschriebene Texturen sind `Shared` nur bei `hasUnifiedMemory`,
  sonst `Managed` (`metal_cpu_texture_storage()`); Buffers bleiben überall `Shared`.
- `vio_gpu_info()` fragt den Vtable-Slot `gpu_info` des Backends mit offenem Device (D3D11/D3D12: DXGI-Adapter,
  headless „Microsoft Basic Render Driver“ = WARP; Vulkan: Physical Device; OpenGL: `GL_RENDERER`) und liefert auf Metal `MTLDevice.name` + `recommendedMaxWorkingSetSize`
  als `vram_bytes` (Unified Memory hat kein dediziertes VRAM).
- `vio_recorder_capture` / `vio_stream_push` lesen den Frame über den gemeinsamen
  Helper `vio_capture_rgba()` in `php_vio.c` — damit funktioniert Recording/Streaming
  auf **allen** Backends (vorher nur OpenGL; D3D11/D3D12/Vulkan-Frames werden auf die
  Context-Größe zugeschnitten).
- **Kein Buffer-Renaming**: Uniform-Buffer halten nur einen CPU-Shadow; jeder Draw
  kopiert ihn (und Instanz-Matrizen) in eine 256-Byte-alignte Slice eines
  **Per-Frame-Rings** (3 Frames, wächst dynamisch, Fence = Command-Buffer des Frames) —
  das D3D12-Schema. `vio_bind_pipeline` staged dafür die Shader-Cbuffers
  (`vio_metal_set_shader_cbuffers`).
- **Readback mittendrin**: `vio_read_pixels` innerhalb eines Frames committet den
  Command-Buffer, wartet, liest das aktuelle Farbziel und öffnet einen neuen Encoder
  mit `Load` (D3D-Kontrakt). Depth wird deshalb immer mit `Store` verlassen.
- **Depth-Compare-Sampler**: `sampler2DShadow` (SPIR-V `depth=1`) bekommt lazily einen
  `MTLSamplerState` mit `compareFunction = LessEqual`.
- Winding CCW = Front (wie GL/D3D-`FrontCounterClockwise`), Render-Target-Origin oben links. Clip-Z wie auf
  D3D/Vulkan: seit 2.40 rechnet die letzte Stage vor dem Rasterizer GLSL-z [-w, w] auf Metals [0, w] um
  (SPIRV-Cross `FIXUP_DEPTH_CONVENTION` für Vertex-Stage, Durchreich-Funktion der GS-Emulation und TES,
  `vio_mesh_fix_positions` für Mesh-Stages); der Tiefenpuffer hält damit auf jedem Backend (ndc_z + 1) / 2.
  Vorher speicherte Metal z unverändert und clippte z < 0 (Tests 109/123/137 hatten Metal-Sonderfälle).
- **Stencil**: Swapchain- und jede RT-Tiefe (auch depth_only/Cube/Array, wie D3Ds D24S8) sind
  `Depth32Float_Stencil8` (Stencil-Plane im Pass, Clear auf 0); Sampling liest die Depth-Plane, der
  Depth-Readback blittet mit `MTLBlitOptionDepthFromDepthStencil`. Jede Pipeline hat einen Depth-State mit und einen ohne
  Stencil (für Ziele ohne Plane); PSO- und 2D-Varianten tragen das Stencil-Format.
- **Layered Targets**: `'layers' => N` = 2DArray für Farbe und Tiefe, depth_only-Cube = Depth32Float-Cube,
  Farb-Cubes haben eine Cube-Tiefe. `VIO_RT_ALL_LAYERS` setzt `renderTargetArrayLength`; `gl_Layer` /
  `gl_ViewportIndex` kommen aus der Vertex-Stage (`[[render_target_array_index]]` / `[[viewport_array_index]]`,
  PSOs setzen dafür `inputPrimitiveTopology`), `vio_viewports` → `setViewports:count:` + Scissor je Eintrag.
  Flags `LAYERED_RENDER`/`VERTEX_LAYER`/`MULTI_VIEWPORT` nur auf Mac2/Apple5.
- **Geometry-Stage (emuliert, `METAL-GEOMETRY-PLAN.md`)**: `vio_shader(['geometry' => …])` baut aus VS
  und GS je einen Compute-Kernel (`vio_metal_kernel.h`, reines C): SPIR-V-Umbau (GLCompute, Interface-
  Variablen `Private`, `EmitVertex`/`EndPrimitive` → Aufrufe von `vio_emit`/`vio_end_primitive`),
  SPIRV-Cross → GLSL mit von vio vergebenen Namen (`vio_i<loc>`, `vio_o<loc>`, `vio_gl_in`, …), die
  Puffer-Logik als GLSL-Text drumherum, glslang → MSL über die normale Umnummerierung. Je Draw:
  CPU-Primitiv-Assembly (Strips/Fans in GL-Reihenfolge, Adjacency-Listen), VS-Kernel (Thread je
  Stream-Vertex × Instanz, Attribute aus dem Mesh-Puffer wie der Vertex-Deskriptor, 3–6 aus dem
  Instanz-Puffer) → Records aus vec4-Slots (0 `gl_Position`, 1 Layer/Viewport/PointSize, dann die
  Outputs nach Location), GS-Kernel (Thread je Primitiv × Invocation × Instanz, fester Bereich von
  `max_vertices` Records, Strips als Indexliste, unbenutzte Indizes zeigen auf den geclippten Record 0
  – die Primitiv-Reihenfolge bleibt wie in GL), dann `drawIndexedPrimitives` über eine generierte
  Durchreich-Vertex-Funktion (liest den Record per `gl_VertexIndex`, schreibt `gl_Layer` /
  `gl_ViewportIndex` / `gl_PointSize`). Uniforms: VS-Default-Block an den VS-Kernel, GS-Block aus
  `bind_stage_constants`; die Plumbing-Bindings 20–25 findet der Draw über die Ressourcen-Tabelle
  (`mk_res_index`, `mk_user_cbuffer`). `VIO_DUMP_GS_GLSL=1` druckt die drei generierten GLSL-Quellen.
- **HDR10 / Frame-Latenz**: `hdr_output => 2` (bzw. `1` auf einem EDR-Display, `NSScreen.
  maximumPotentialExtendedDynamicRangeColorComponentValue > 1`) schaltet den `CAMetalLayer` auf
  `RGB10A2Unorm` im Farbraum `kCGColorSpaceITUR_2100_PQ`; das Swapchain-Format (`vio_mtl.swap_format`)
  bestimmt Offscreen-/MSAA-Texturen, 2D- und PSO-Varianten. Der 2D-Batch PQ-kodiert nur, was auf der
  Swapchain landet (RTs bleiben display-referred), der Readback expandiert 10 Bit wie D3D/Vulkan.
  `frame_latency => n` (1..3) begrenzt die Frames in Flight mit einer Dispatch-Semaphore, die der
  Command-Buffer jedes Frames beim Abschluss signalisiert; `vio_swapchain_info()` meldet beides.
- Tests: `tests/backends/089_metal_3d_pipeline.phpt` (Pixel-Kontrakt), `088` läuft jetzt auch auf Metal.

### Zend-Objekte (21 Klassen)

| Klasse | Header | Zweck |
|--------|--------|-------|
| VioContext | src/vio_context.h | GPU-Context, Window, Input-State, 2D-State, RT-Stack |
| VioWebview | src/vio_webview.h | System-Webview als Kind eines Fensters (`vio_webview`): Plattform-Webview, Schemes und Callbacks, Cookie-Speicher, offene Streams; hält Kontext bzw. Fenster |
| VioWindow | src/vio_context.h | Weiteres Fenster eines Kontexts (`vio_window`): Kontext-Datensatz `view` (Fenster, Input, Größen), Backend-Swapchain, hält den Kontext |
| VioMesh | src/vio_mesh.h | VAO/VBO/EBO bzw. backend_vb/ib für 3D-Geometrie |
| VioShader | src/vio_shader.h | Kompiliertes Shader-Programm + SPIR-V |
| VioPipeline | src/vio_pipeline.h | Render-Pipeline (Shader + State) |
| VioTexture | src/vio_texture.h | GPU-Textur (2D und 3D/Volume) |
| VioBuffer | src/vio_buffer.h | Uniform/Storage Buffer |
| VioRenderTarget | src/vio_render_target.h | Offscreen-Target (Color/HDR/Depth-only/MSAA) |
| VioCubemap | src/vio_cubemap.h | 6-Face-Cubemap |
| VioComputePipeline | src/vio_compute_pipeline.h | Compute-Shader + gebundene Storage-Buffer/Params |
| VioAccelerationStructure | src/vio_acceleration_structure.h | Ray Query: BLAS je Mesh + TLAS über die Instanzen (`vio_acceleration_structure`); hält seine Meshes, `vio_acceleration_structure_update` refittet / baut neu (A14) |
| VioRtPipeline | src/vio_rt_pipeline.h | Raytracing-Pipeline: Raygen/Miss/Hit-Gruppe + Shader-Tabelle, gebundene Storage-Buffer (`vio_rt_pipeline`) |
| VioWorkGraph | src/vio_work_graph.h | Work Graph (D3D12, SM 6.8): State Object + Backing Memory, gebundene Storage-Buffer (`vio_work_graph`) |
| VioUpscaler | src/upscale/vio_upscaler.h | Natives Upscaler-Kontext (FSR 3.1): Provider-Kontext + Beschreibung, Live-Liste (vor dem Geräte-Shutdown abgeräumt) |
| VioFont | src/vio_font.h | TTF-Font (stb_truetype Atlas, glyph-index-keyed mit HarfBuzz) |
| VioFontFace | src/vio_font.h | Font-Datei ohne Kontext und Atlas für `vio_text_bitmap` (`vio_font_face`) |
| VioBundle | src/vio_bundle.h | Aufgezeichnete Draw-Folge (`vio_bundle` / `vio_draw_bundle`): hält die Objekte seiner Records, native Aufnahme je Attachment-Signatur |
| VioInstanceBuffer | src/vio_instance_buffer.h | Gepackte mat4-Instanzen, die auf der GPU bleiben (D3D11/D3D12; sonst CPU-Kopie); hält seinen Kontext |
| VioSound | src/vio_audio.h | Audio-Quelle (miniaudio) |
| VioRecorder | src/vio_recorder.h | Video-Encoder (FFmpeg) |
| VioStream | src/vio_stream.h | Network-Stream (FFmpeg RTMP/SRT) |

Alle folgen dem gleichen Muster: `zend_object std` als letztes Feld, `Z_VIO_*_P()` Macro, `from_obj()` inline-Helper.

### Verzeichnisstruktur

```
php_vio.c                   # Alle PHP-Funktionen (~9000 Zeilen, monolithisch)
php_vio.h                   # Module-Globals (default_backend, debug, vsync)
php_vio_arginfo.h           # Arginfo + Funktionstabelle (generiert aus vio.stub.php)
vio.stub.php                # PHP-Stubs für IDE-Support (283 Funktionen)
config.m4 / config.w32      # Autotools- bzw. Windows-Build-Konfiguration
configure.ac                # PHP-freier Autotools-Einstieg (CI-Permutationen)
CMakeLists.txt              # IDE-Support (CLion/PhpStorm), kein Release-Build
Makefile.fragments          # Extra-Regeln: VMA (C++17), Metal (ObjC+ARC)
Makefile.macos              # (untracked) SPIRV-Cross-from-source + Voll-Rebuild

include/
  vio_backend.h             # Backend-Vtable (~60 Funktionspointer, alle optional außer Lifecycle)
  vio_types.h               # Enums, Structs, Deskriptoren, VIO_FEATURE_*
  vio_constants.h           # Keyboard/Mouse/Gamepad Konstanten (GLFW-kompatibel)
  vio_plugin.h              # Plugin-System (Output/Input/Filter)
  vio_upscale_plugin.h      # Upscaler-Plugin-ABI (C, versioniert: VIO_UPSCALE_PLUGIN_ABI, Host-Tabelle, Provider-Tabelle)

src/
  vio_context.c             # VioContext Objekt
  vio_backend_registry.c    # Backend-Registry + Auto-Auswahl
  vio_backend_null.c        # No-Op Backend für Tests
  vio_resource.c            # Resource-Lifecycle
  vio_platform_registry.c   # Plattform-Registry (VIO_PLATFORM env, sonst win32 > cocoa > x11 > glfw > null)
  vio_window.h              # Inline-Wrapper über vio_plat() (Fenster, Größen, GL-Kontext)
  platform/glfw/            # GLFW-Plattform (GL-Ladder 4.6→3.0, Fullscreen, Monitore, Input-Callbacks)
  platform/null/            # Null-Plattform (keine Fenster, nur headless/offscreen)
  vio_input.c               # Input-State + Callbacks (Keys, Mouse, Touch, Chars/IME)
  vio_webview.c             # System-Webview: VioWebview, Ereignis-Queue der Engines, Auslieferung aus Poll/Wait, Cookie-Speicher, Redirects
  vio_mesh.c / vio_shader.c / vio_pipeline.c / vio_texture.c / vio_buffer.c
  vio_render_target.c       # Render-Target-Objekt + Stack
  vio_cubemap.c             # Cubemap-Objekt
  vio_compute_pipeline.c    # Compute-Pipeline-Objekt
  vio_2d.c                  # 2D-Batch-Renderer (z-sortiert, dynamisch wachsend), dispatcht an
  vio_2d_d3d11.c / vio_2d_d3d12.c / vio_2d_vulkan.c   # ...die Backend-2D-Pfade
  vio_font.c                # Font-Atlas (stb_truetype, 4096x4096, Multi-Range Unicode)
  vio_text_shape.c          # Text-Shaping (HarfBuzz + SheenBidi) + Wrapping. Gated: HAVE_HARFBUZZ
  vio_shader_compiler.c     # GLSL→SPIR-V (glslang)
  vio_shader_reflect.c      # SPIR-V Reflection (SPIRV-Cross)
  vio_audio.c               # Audio-Engine (miniaudio, 3D-Positional)
  vio_audio_codec.c         # Ogg Opus/Vorbis: Decoder als ma_data_source (opusfile/vorbisfile), Encoder (libopus+libogg, vorbisenc), Format-Sniffing
  vio_miniaudio.h           # EINZIGER Weg zu miniaudio (Umbenennung ma_* -> vio_ma_*, Versionsprüfung)
  vio_miniaudio_ns.h        # generiert: scripts/gen-miniaudio-namespace.php
  vio_miniaudio_impl.c      # miniaudio-Implementierung (bewusst nicht unter vendor/)
  vio_recorder.c            # Video-Recording (FFmpeg H.264)
  vio_stream.c              # Network-Streaming (FFmpeg RTMP/SRT)
  vio_thermal.c             # Thermal-State (macOS/iOS ProcessInfo)
  vio_opacity_micromap.c    # Micromap-Baker: Alpha-Textur → Zustände je Mikro-Dreieck (reines C, keine GPU)
  upscale/vio_upscale.c     # Native Upscaler: Provider-Schicht, Laufzeit-DLL-Suche, VioUpscaler (TEMPORAL-S3)
  upscale/vio_upscale_ffx*.cpp # FidelityFX-FSR-3.1-Provider (--with-ffx; D3D12- und Vulkan-Teil getrennt)
                            # DLSS: kein Quelltext hier – Plugin vio_dlss.dll (privates Repo php-vio-dlss) über include/vio_upscale_plugin.h
  vio_plugin_registry.c     # Plugin-Registry
  shaders/
    default_shaders.h       # Built-in 3D Shader
    shaders_2d.h            # Built-in 2D Shader

  backends/
    opengl/vio_opengl.c     # OpenGL 3.0–4.6 Core (GLAD), vollständigster Pfad
    opengl/vio_2d_opengl.c  # GL-2D-Batch
    vulkan/vio_vulkan.c     # Vulkan (VMA, Swapchain, Sync, Texturen, Buffer) — 2D + Compute
    vulkan/vio_vulkan_3d*.c # Vulkan-3D: Shader-Rundreise, Pipeline-Varianten, Frame-Ring, Draws (Block 10)
    vulkan/vio_vulkan_rt.c  # Vulkan-Render-Targets: MRT, MSAA-Resolve, Cube-Faces, Readback, Mid-Frame-Clear (Block 10b)
    vulkan/vio_vulkan_cube.c # Vulkan-Cubemaps und Mip-Ketten per Blit (Block 10b)
    vulkan/vio_vulkan_upscale.c # Vulkan-Seite der nativen Upscaler (Pass-Wechsel, Layouts, Barrieren)
    vulkan/vio_vma_wrapper.cpp  # VMA C++17 Wrapper
    metal/vio_metal.m       # Metal (ObjC, CAMetalLayer) — 2D, 3D, RT, Compute, Tessellation, emulierte GS
    metal/vio_metal_msl.h   # SPIR-V → MSL (Umnummerierung, Tess-Stages, Isolines/point_mode-Capture), reines C
    metal/vio_metal_kernel.h  # VS/GS als Compute-Kernel (SPIR-V-Umbau → GLSL), reines C
    metal/vio_metal.c       # C-Shim, #include't vio_metal.m (Autotools kennt kein .m)
    d3d11/vio_d3d11.c       # Direct3D 11 (Windows), vollständig
    d3d12/vio_d3d12.c       # Direct3D 12 (Windows), vollständig, frame_count konfigurierbar
    vio_d3d_common.h        # geteilte D3D-Helfer (HLSL-Register-Mapping etc.)
    ios/vio_ios.m           # iOS/iPadOS Window+Input-Layer (UIKit), ersetzt GLFW bei --with-ios

vendor/
  glad/                     # OpenGL Loader
  stb/                      # stb_image, stb_truetype, stb_image_write, stb_rect_pack
  vma/                      # Vulkan Memory Allocator
  miniaudio/                # Audio-Engine
  opus/ ogg/ opusfile/ vorbis/  # Xiph-Codecs (BSD-3), nur die kompilierte Teilmenge: jede .c dort wird gebaut
  sheenbidi/                # SheenBidi (Unicode BiDi, Apache-2.0), UNITY-Build
  ffx-api/                  # FidelityFX-API-Header (MIT, SDK v1.1.4) – nur Header, die DLLs liefert das Spiel
```

### Dependencies (Homebrew)

| Lib | Zweck | config.m4 Flag |
|-----|-------|----------------|
| GLFW 3.4 | Windowing, Input, Gamepad (optional: die Win32-, X11-, Wayland- und Cocoa-Plattform ersetzen es) | --with-glfw |
| Xlib + XRandR | X11-Plattform (Linux; libGL zur Laufzeit) | --with-x11 |
| wayland-client/-cursor, xkbcommon, wayland-scanner/-protocols | Wayland-Plattform (Linux; libEGL zur Laufzeit) | --with-wayland |
| glslang | GLSL→SPIR-V Kompilierung | --with-glslang |
| SPIRV-Cross | Shader-Reflection + Transpilation | --with-spirv-cross |
| Vulkan Loader | Vulkan API | --with-vulkan |
| FFmpeg | Video-Recording + Streaming | --with-ffmpeg |
| Metal/QuartzCore | macOS GPU (Framework) | --with-metal |
| HarfBuzz | Text-Shaping (Arabisch, Thai, Ligaturen) | --with-harfbuzz |
| accesskit-c 0.23.1 (Release-Paket, statisch) | Screenreader (`vio_a11y_update`); nicht unter den Build-Baum legen, `make clean` löscht `*.a` | --with-accesskit=DIR |
| Direct3D 11 / 12 (Windows SDK) | Windows GPU | --with-d3d11 / --with-d3d12 (config.w32, default on) |
| UIKit/Metal (iOS SDK) | iOS-Fenster+Input | --with-ios (impliziert Metal, deaktiviert GLFW/Vulkan/FFmpeg) |

Vendored (kein Homebrew): GLAD, stb_image/truetype/write/rect_pack, VMA,
miniaudio, **SheenBidi** (BiDi, Apache-2.0, `vendor/sheenbidi/`, UNITY-Build via
`-DSB_CONFIG_UNITY`), **Xiph-Codecs** (alle BSD-3-Clause): libopus 1.5.2 (Float-Build,
ohne SIMD/DNN), libogg 1.3.5, opusfile 0.12 (ohne HTTP), libvorbis 1.3.7 (+ vorbisenc,
vorbisfile). Sie stehen in config.m4 bewusst NICHT in der `PHP_NEW_EXTENSION`-Liste, sondern
kommen per Verzeichnis-Glob über `PHP_ADD_SOURCES_X` (static-php-cli streicht `vendor/…`-Einträge
aus jener Liste, wenn php-glfw mitgebaut wird); config.w32 globt dieselben Verzeichnisse.
Auf der statischen Unix-Runtime stammt die miniaudio-*Implementierung* aus php-glfw (0.11.21,
ohne stb_vorbis, andere Config-Struct-Layouts als unser 0.11.25-Header) – deshalb laufen
Opus/Vorbis als eigene `ma_data_source` + `ma_sound_init_from_data_source`, nicht als
Decoding-Backend des Resource-Managers.
Audio-Backend: ohne Angabe nimmt `ma_engine_init` miniaudios Default-Kontext (unverändert). Mit
`vio_audio_init(['backends' => …])` oder `VIO_AUDIO_BACKEND` legt vio einen eigenen `ma_context` mit dieser
Liste an und übergibt ihn als `pContext` (liegt in jedem 0.11-`ma_engine_config` am selben Offset; der
`ma_context` wird in der 0.11.25-Größe angelegt, größer als in 0.11.21). `null` ist ein Gerät ohne Hardware
mit eigener Echtzeit-Uhr: Laden, Dekodieren, Resampeln und Mischen laufen wie mit Soundkarte (CI, Server).

**miniaudio ist umbenannt (`vio_ma_*`).** Die statischen Runtimes (static-php-cli) linken
php-glfw ins selbe Binary, und php-glfw kompiliert ein eigenes, älteres miniaudio (0.11.21)
unter den normalen `ma_*`-Namen; static-php-cli warf vios Implementierung deshalb raus, und
vios Aufrufe (gegen den 0.11.25-Header kompiliert) landeten in der fremden Kopie – andere
Strukturgrößen (`ma_engine` 1288 statt 1360 Byte, `ma_sound` 952 statt 1024,
`ma_engine_config` 160 statt 264). Seither: miniaudio nur über `src/vio_miniaudio.h`
einbinden; nach jedem Update von `vendor/miniaudio/miniaudio.h`
`php scripts/gen-miniaudio-namespace.php` laufen lassen (sonst `#error` in
`vio_miniaudio.h` und Test 246 rot). Die Implementierung liegt in `src/`, weil
static-php-cli vios `vendor/*`-Quellen streicht, die php-glfw auch mitbringt. Fehlt sie im
Build, scheitert der Link an `vio_ma_*` statt still umzubinden; `vio_audio_engine_init()`
prüft zusätzlich `ma_version()` gegen den Header und verweigert Audio bei Abweichung.

## PHP API (280 Funktionen)

Vollständige Signaturen in `vio.stub.php`. Die Beispiele hier zeigen die Gruppen.

### Context & Frame
```php
$ctx = vio_create("auto", ["width" => 800, "height" => 600, "headless" => true]);
vio_begin($ctx); vio_clear($ctx, 0.1, 0.1, 0.1); /* render... */ vio_end($ctx);
vio_poll_events($ctx);
vio_close($ctx); vio_destroy($ctx);

// Desktop-App im Leerlauf: warten statt pollen, nur bei Änderung rendern
while (!vio_should_close($ctx)) { vio_wait_events($ctx, 0.5); if ($dirty) render(); }
vio_wake();                                          // aus einem anderen Thread: Wartezeit beenden
vio_on_close($ctx, fn() => !$unsaved);               // false = Fenster bleibt offen
vio_on_focus($ctx, fn(bool $f) => …); vio_on_minimize($ctx, fn(bool $m) => …);
vio_on_scale($ctx, fn(float $sx, float $sy) => …); vio_on_refresh($ctx, fn() => render());   // auch im Live-Resize
vio_inject_window_event($ctx, VIO_WINDOW_EVENT_CLOSE);  // Tests: derselbe Pfad wie das OS-Ereignis

// Mehrere Fenster (VIO_FEATURE_MULTI_WINDOW: jedes Backend; OpenGL rendert in ein FBO und blittet über einen geteilten Kontext): ein Gerät, Ressourcen gelten in jedem Fenster
$tool = vio_window($ctx, ['width' => 320, 'height' => 600, 'title' => 'Inspector']);   // false ohne Feature
vio_begin($ctx, ['window' => $tool]); /* … */ vio_end($ctx);
vio_key_pressed($tool, VIO_KEY_A); vio_should_close($tool); vio_read_pixels($tool);   // Fenster-/Input-Funktionen nehmen VioContext|VioWindow
vio_window($ctx, ['parent' => $ctx, 'modal' => true]);           // bleibt über dem Hauptfenster, sperrt dessen Eingaben bis zum Schließen
vio_destroy_window($tool);

// Screenreader (AccessKit, vio_platform_info()['accessibility']): Baum je Fenster, nur Änderungen schicken
vio_a11y_update($ctx, ['focus' => 'save', 'nodes' => [
    ['id' => 'root', 'role' => 'window', 'label' => 'Editor', 'children' => ['save']],
    ['id' => 'save', 'role' => 'button', 'label' => 'Speichern', 'bounds' => [10, 10, 80, 24], 'actions' => ['click']]]]);
vio_on_a11y_action($ctx, fn(string $id, string $action, $value) => …);   // aus vio_poll_events / vio_wait_events

// Fenster-Details (DESKTOP-APP-PLAN Phase 1): jeder Aufruf liefert, was vio_platform_info() verspricht
vio_platform_info();                                 // ['name', 'wait_events', 'cursor_shapes', 'custom_cursor', 'window_icon', …]
vio_set_cursor($ctx, VIO_CURSOR_SHAPE_IBEAM);        // ARROW, IBEAM, CROSSHAIR, HAND, RESIZE_EW/NS/NWSE/NESW/ALL, NOT_ALLOWED
vio_set_cursor_image($ctx, $rgba, 32, 32, 4, 4);     // eigener Cursor, Hotspot
vio_set_window_icon($ctx, [['data' => $rgba16, 'width' => 16, 'height' => 16], …]);   // macOS: Dock-Icon
vio_set_window_size_limits($ctx, 640, 480, -1, -1);  // logisch; vio_set_window_size klemmt überall
vio_set_window_aspect_ratio($ctx, 16, 9); vio_set_window_floating($ctx, true); vio_set_window_opacity($ctx, 0.9);
vio_open_url('https://…'); vio_reveal_file($path);   // ohne Kontext; file:-URLs abgelehnt
```
Cursor: Win32 `IDC_*` + `CreateIconIndirect`, Cocoa `NSCursor` über Cursor-Rects (Diagonalen über private Selektoren,
abgesichert – macOS 27 bejaht `_moveCursor` und wirft), X11 Theme-Namen über libXcursor (`dlopen`) mit Cursor-Font als
Rückfall, Wayland Theme-Namen + shm-Puffer, GLFW 3.4-Standardcursor. Opener: Win32 `ShellExecuteW` /
`SHOpenFolderAndSelectItems`, Cocoa `NSWorkspace`, Linux und GLFW-macOS `xdg-open` / `open` per `posix_spawnp` ohne Shell
(`src/platform/vio_shell.h`, `vio_platform_spawn_opener`); `VIO_OPEN_COMMAND` ersetzt das Programm auf macOS/Linux.

```php
vio_on_drop($ctx, fn(array $paths, float $x, float $y) => …);   // Win32 WM_DROPFILES, Cocoa, X11 XDND 5, Wayland wl_data_device, GLFW
$paths = vio_file_dialog($ctx, ['mode' => 'open', 'multiple' => true, 'filters' => [['name' => 'Bilder', 'extensions' => ['png']]]]);
// list<string> | null (abgebrochen) | false (keine Dialoge: Linux bis zum Portal)
$i = vio_message_box($ctx, 'Speichern?', 'Änderungen sichern?', ['buttons' => ['Speichern', 'Verwerfen', 'Abbrechen'], 'kind' => 'question']);
```
Dialoge: Win32 Common Item Dialog (`IFileOpenDialog`/`IFileSaveDialog`, GUIDs lokal, keine uuid.lib) und `MessageBoxW`
mit per CBT-Hook umbeschrifteten Buttons (TaskDialog bräuchte comctl32 v6 – php.exe hat kein Manifest dafür), Cocoa
`NSOpenPanel`/`NSSavePanel` (laufen außerhalb des Prozesses: der Test-Hook beendet den Modal-Loop statt `-ok:`) und
`NSAlert`. Escape bzw. Schließen wählt den letzten Button.

```php
vio_menu_bar($ctx, [['label' => 'Datei', 'children' => [
    ['id' => 'save', 'label' => 'Speichern', 'shortcut' => 'Primary+S'], ['separator' => true],
    ['label' => 'Zuletzt', 'children' => [['id' => 'r1', 'label' => 'a.txt', 'enabled' => false]]]]]],
    fn(string $id) => …);                            // Primary = Cmd auf macOS, sonst Ctrl; [] entfernt die Leiste
$id = vio_popup_menu($ctx, [['id' => 'cut', 'label' => 'Ausschneiden'], …], $x, $y);   // id | null | false
```
Menüs: der Baum wird in `php_vio.c` geprüft und zu `vio_menu_item` (Tag = Index in der id-Tabelle des Kontexts,
`input.menu_ids`); die Auswahl kommt über `vio_input_menu_event`. Win32 `HMENU` (Kürzeltext hinter `\t`) + Accelerator-Tabelle,
die `w32_poll_events` per `TranslateAcceleratorW` anwendet (Win-Taste nur angezeigt), `TrackPopupMenuEx`; Cocoa `NSMenu`
mit eigenem Target je Fenster, davor ein App-Menü (Über, Ausblenden, Beenden → `vio_on_close`). Linux/GLFW: `false`.

```php
vio_notify('Export fertig', 'video.mp4', ['id' => 'export']);   // gleiche id ersetzt; Linux: Dienst auf dem Session-Bus, macOS: App-Bundle
vio_set_progress($ctx, 0.4); vio_set_progress($ctx, null, 'indeterminate'); vio_set_progress($ctx, null);
```
Linux-Dienste (`src/platform/linux/vio_desktop_linux.c`, X11/Wayland/GLFW): libdbus-1 per `dlopen`, private Verbindung zum
Session-Bus; `org.freedesktop.Notifications.Notify` (id → `replaces_id`), `com.canonical.Unity.LauncherEntry.Update` für
`application://<vio.app_id>.desktop` (ini `vio.app_id` bzw. `VIO_APP_ID`), FileChooser-Portal mit `handle_token`, auf dessen
Request-Pfad vor dem Aufruf gelauscht wird. Der Vtable-Slot `available(feature)` macht `vio_platform_info()` und die Aufrufe von
der Sitzung abhängig. Win32 `ITaskbarList3`, Cocoa ein `NSProgressIndicator` auf der Dock-Kachel und `UNUserNotificationCenter`
(per `NSClassFromString`, das Framework wird nicht gelinkt; nur im App-Bundle).

```php
vio_tray(['icon' => [['data' => $rgba, 'width' => 32, 'height' => 32]], 'tooltip' => 'Editor',
          'menu' => [['id' => 'show', 'label' => 'Zeigen'], ['separator' => true], ['id' => 'quit', 'label' => 'Beenden']],
          'on_select' => fn(string $id) => …, 'on_click' => fn() => …]);   // ein Icon je Prozess, erneuter Aufruf ändert es
vio_tray_remove();                                                    // sonst am Ende des Requests
```
Tray: Callbacks und id-Tabelle liegen prozessweit in `php_vio.c` (`vio_tray_click_event` / `vio_tray_menu_event`, Freigabe in
RSHUTDOWN). Win32 `Shell_NotifyIconW` (`NOTIFYICON_VERSION_4`) an einem Nachrichtenfenster der Klasse `vio_tray`, Linksklick →
`on_click`, Rechtsklick → `TrackPopupMenuEx`; `vio_notify` ist ein Balloon am Tray-Icon (ohne Tray an einem vorübergehenden Icon,
das mit dem Balloon geht). Cocoa `NSStatusItem` (mit Menü öffnet der Klick das Menü). Linux StatusNotifierItem
(`org.kde.StatusNotifierItem-<pid>-1`, beim Watcher registriert) mit dbusmenu auf `/MenuBar`; die Aufrufe der Hosts beantwortet
`vio_linux_dispatch` aus der Event-Schleife, der Bus-Socket weckt `vio_wait_events` (X11, Wayland; unter GLFW erst mit dem nächsten
Ereignis). Ohne Watcher (GNOME ohne Erweiterung) `false`.

```php
vio_on_preedit($ctx, fn(string $text, int $start, int $end) => …);   // Codepoints; '' = fertig, Text kommt als vio_on_char
vio_ime_rect($ctx, $x, $y, $w, $h);   // wo der Text steht: Kandidatenfenster daneben
vio_ime_enable($ctx, false);          // Spielsteuerung: Tasten ohne IME
```
IME: Win32 IMM32 (`imm32.lib`; `WM_IME_SETCONTEXT` ohne eigenes Kompositionsfenster, `WM_IME_COMPOSITION` → `GCS_COMPSTR` +
`GCS_CURSORPOS`, `GCS_RESULTSTR` → Zeichen, `ImmSetCompositionWindow`/`ImmSetCandidateWindow` mit `CFS_EXCLUDE`,
`ImmAssociateContextEx`); Cocoa `NSTextInputClient` auf der View, Tasten über `interpretKeyEvents` (tote Tasten und IMEs komponieren
dort), abgeschaltet wieder direkt aus `NSEvent.characters`; X11 XIM mit `XIMPreeditCallbacks`, wenn die Eingabemethode sie anbietet
(Start/Draw/Caret/Done pflegen den Text, `XNSpotLocation` für `vio_ime_rect`, abgeschaltet ohne `XFilterEvent`), sonst wie bisher
ohne Komposition; Wayland `zwp_text_input_v3` (Glue per `wayland-scanner`, aktiviert beim Fokus, `done` gibt Commit als Zeichen und
Preedit mit Byte → Codepoint aus, `set_cursor_rectangle`). X11 und Wayland sind nur per Injection geprüft (CI hat keine Eingabemethode). `VIO_TEST_DIALOG=<ms>:cancel|accept|<index>` (nur Tests):
Win32 ein Thread-Timer, der dem `#32770`-Fenster das Kommando schickt, Cocoa ein Timer in den Common-Modes.
`wait_events(timeout)` je Plattform: Win32 `MsgWaitForMultipleObjectsEx` auf ein Weck-Event, Cocoa
`nextEventMatchingMask:untilDate:` + leeres `ApplicationDefined`-Event, X11/Wayland `poll()` auf Display-FD und eine
Weck-Pipe (Wayland kürzt auf die nächste Tastenwiederholung), GLFW `glfwWaitEventsTimeout` + `glfwPostEmptyEvent`. Der
Weck-Zustand ist prozessweit und klebt (`vio_platform_wake_*` in `vio_platform_registry.c`), bis eine Wartezeit ihn nimmt.
Während eines Input-Replays blockiert `vio_wait_events` nicht. `vio_on_refresh` feuert auf Win32 auch aus der modalen
Move/Size-Schleife (`WM_PAINT`) und auf Cocoa während `inLiveResize`, Wayland bei jedem `xdg_surface.configure`.

#### `vio_create()` Optionen

| Key | Default | Wirkung |
|-----|---------|---------|
| `width` / `height` | — | Fenster- bzw. Framebuffer-Größe |
| `title` | — | Fenstertitel |
| `vsync` | php.ini `vio.vsync` | `false` = kein Sync-Interval. Siehe „Kein Frame-Cap" unten. |
| `samples` | 0 | MSAA für den Swapchain-Framebuffer (OpenGL via GLFW-Hint, Metal via Resolve; D3D/Vulkan ignorieren es) |
| `debug` | 0 | Validation Layers / Debug Output (D3D Debug Layer, Vulkan Validation, Metal API-Validation + Command-Buffer-Fault-Log) |
| `headless` | 0 | Offscreen, kein sichtbares Fenster |
| `frame_count` | 2 (**nur D3D12**) | In-Flight-Frames, siehe unten |
| `headless_hardware` | false (**D3D11/D3D12**) | Headless-Kontext auf der GPU statt WARP (wie `VIO_D3D_HEADLESS_HARDWARE=1`, je Kontext) |
| `prefer` / `require` | — (**nur `auto`**) | Backend-Ranking statt fester Prioritätsliste, siehe „Backend-Dispatch“ |
| `benchmark` / `benchmark_cache` / `benchmark_frames` | false / Shader-Cache-Verzeichnis / 120 (**nur `auto`**) | Kalibrierlauf unter den drei besten Kandidaten, Ergebnis gecacht |
| `agility_sdk` / `agility_sdk_version` | — (**nur D3D12**) | Agility SDK statt System-Runtime, siehe unten |
| `msl_version` | 0 = Maximum (bzw. `VIO_METAL_MSL_VERSION`) | **nur Metal**: MSL-Stufe festnageln (`21` = MSL 2.1), siehe „Metal-Feature-Ladder" |

##### `agility_sdk` — D3D12 Agility SDK

Eine Anwendung aktiviert das Agility SDK, indem ihre `.exe` `D3D12SDKVersion`/`D3D12SDKPath`
exportiert — eine PHP-Extension kann das nicht. vio holt das Device deshalb aus einer Device-Factory
der SDK-Runtime: `D3D12GetInterface(CLSID_D3D12SDKConfiguration)` → `ID3D12SDKConfiguration1::
CreateDeviceFactory(version, pfad)` → `ID3D12DeviceFactory::CreateDevice` (der Debug-Layer kommt dann
aus derselben Factory). `'agility_sdk' => 'D3D12'` nennt das Verzeichnis mit `D3D12Core.dll`
(+ `d3d12SDKLayers.dll` für `debug`) relativ zum Verzeichnis von `php.exe` oder absolut;
`'agility_sdk_version'` ist die Version, die die DLL exportiert (ohne Angabe liest vio sie aus
`D3D12Core.dll`). Empfohlenes Deployment: NuGet-Paket `Microsoft.Direct3D.D3D12`, `build/native/bin/x64/*`
nach `<php-dir>\D3D12\`, `vio_create('d3d12', ['agility_sdk' => 'D3D12', 'shader_model' => 6])`.
`vio_swapchain_info()['agility_sdk']` meldet die aktive Version (0 = System-Runtime). Scheitert ein
Schritt (alte `d3d12.dll` ohne `ID3D12SDKConfiguration1`, falsche Version, kein Pfad), warnt vio und
nimmt die System-Runtime. Die Shader-Model-Probe beginnt weiter bei 6.9 (höchste Stufe, die das SDK
kennt); Work Graphs (SM 6.8) brauchen auf den meisten Windows-Builds dieses SDK.

**Umgebungs-Defaults (SM69-PLAN Phase 0)**: `VIO_D3D12_AGILITY_SDK` / `VIO_D3D12_AGILITY_SDK_VERSION` gelten für jeden
`vio_create` ohne `agility_sdk`-Option (damit läuft die ganze Suite auf der Agility-Runtime), `VIO_DXC_DIR` ersetzt
`dxc_dir`. `VIO_D3D_WARP=<pfad\d3d10warp.dll>` lädt vor dem ersten D3D11-/D3D12-Device diese WARP-DLL
(`LoadLibraryW`, einmal je Prozess) – so nimmt man das NuGet-Paket `Microsoft.Direct3D.WARP` statt des System-WARP.
NuGet-WARP 1.0.21 + Agility 1.619.6 + DXC 1.9.2609 liefern SM 6.9 auf Feature-Level 12.2 mit DXR 1.2 (SER, OMM) und
Long Vectors; die RTX 2080 (Treiber 617.42) meldet unter Agility 1.619 ebenfalls Tier 1.2 und SM 6.9.

##### `frame_count` — Pipeline-Tiefe (D3D12)

Wie viele Frames die CPU der GPU vorauslaufen darf. `begin_frame()` wartet auf
`frames[frame_index].fence_value`, bevor es den Allocator dieses Slots resetten
darf — die Zahl **ist** die Pipeline-Tiefe. Bei 2 blockiert die CPU auf dem
Submit→Present→Fence-Roundtrip des übernächsten Frames; bei billiger Szene ist
diese Latenz, nicht die GPU-Arbeit, der Frame-Zeit-Boden.

```php
$ctx = vio_create('d3d12', ['frame_count' => 3, ...]);   // 1490 -> 2402 fps @1920x1080
```

**Nicht blind auf 3 stellen.** Der Wert teilt auch die Per-Frame-Slices von
SRV-, Constant- und Instance-Heap sowie den 2D-Vertex-Buffer: 2 → 3 verkleinert
jede Slice von ½ auf ⅓ ihres Heaps. Eine Szene, die schon nah am Heap-Limit
liegt, läuft dann über — still, und nur auf manchen Rechnern. Deshalb bleibt der
Default bei 2; opt-in erst, wenn der eigene Headroom geprüft ist.

Werte außerhalb `[2, 3]` werden geclamped (0/fehlend/negativ → Default). Andere
Backends ignorieren die Option. Abgedeckt von `tests/backends/071_d3d12_frame_count.phpt`.

##### Kein Frame-Cap bei `vsync: false`

vio ist mit `vsync: false` **nicht** auf die Bildwiederholrate gedeckelt — auf
144 Hz gemessen: 3000–4500 fps, windowed wie borderless, D3D11 wie D3D12. Eine
FLIP_DISCARD-Swapchain wird von DWM nicht gedrosselt; `Present(0,0)` blockiert
nicht, DWM verwirft nur Frames, die es nicht anzeigt.

`DXGI_ALLOW_TEARING` (seit v2.4.2 gesetzt) ändert daran **nichts** — es ist ein
Korrektheits-Flag: ohne es greift **VRR (G-Sync/FreeSync) gar nicht**, und der
Frame erreicht den Scanout erst am nächsten vblank. Wer künftig einen
vermeintlichen Refresh-Cap meldet: erst messen, nicht zum Tearing-Flag greifen.

```php
// System-Webview (WEBVIEW-PLAN, vio_platform_info()['webview']): Kind-View des Fensters über der Swapchain
$wv = vio_webview($ctx, ['url' => 'app://localhost/', 'devtools' => true, 'bounds' => [0, 48, 900, 592],   // ohne bounds: ganzer Client-Bereich
    'schemes' => ['app' => fn(array $req) => ['status' => 200, 'headers' => ['Content-Type' => 'text/html'], 'body' => '…']]]);
// $req: id, method, url, headers (Cookie aus vios Jar), body; body der Antwort: string | list | iterable (ein Chunk je Poll)
vio_webview_on_message($wv, fn(string $json) => …);   // JS: window.vio.postMessage(wert)
vio_webview_on_event($wv, fn(string $type, array $data) => …);   // navigated, title, new_window (ohne Callback: http(s) im Browser)
vio_webview_eval($wv, 'window.dispatchEvent(new CustomEvent("native"))'); vio_webview_navigate($wv, $url);
vio_webview_bounds($wv, [$x, $y, $w, $h]); vio_webview_bounds($wv, null); vio_webview_destroy($wv);
```
Webview: Engines melden Anfragen, Nachrichten und Navigation über `vio_webview_*_event` (`include/vio_platform.h`), `src/vio_webview.c`
legt sie in eine Queue und stellt sie nach `vio_poll_events` / `vio_wait_events` zu. Eine Scheme-Anfrage bleibt offen, bis PHP antwortet
(`webview_reply_head/_data/_end`). Cookies hält vio je Webview (Set-Cookie der Antworten, Cookie-Header der Anfragen, `document.cookie`
per Startskript `webview_set_script`, Zuweisungen über `window.__vioPost("\x01cookie:…")`), weil Engines für eigene Schemes keine speichern.
Weiterleitungen (3xx + `Location` auf ein eigenes Scheme) folgt vio: eine Navigation bekommt eine Seite mit `location.replace(ziel)`,
ein `fetch` die Antwort des Ziels (GET nach 303 bzw. weitergeleitetem POST, `Response.url` bleibt die erste URL), höchstens 20.
Cocoa: WKWebView (WebKit per `dlopen`, Klassen per `NSClassFromString`, `src/platform/cocoa/vio_webview_cocoa.m`). Linux
(`src/platform/linux/vio_webview_linux.c`, X11 und Wayland): WPE WebKit, sonst WebKitGTK 4.1, beide per `dlopen`; `VIO_WEBVIEW_ENGINE=wpe|gtk`
wählt fest, Befunde in `WEBVIEW-PLAN.md`. Win32 (WebView2) folgt; bis dahin `webview` = false. Beispiele: `examples/webview_app.php`, `examples/webview_laravel.php <app>`.

### Input
```php
vio_key_pressed($ctx, VIO_KEY_W)        // bool; auch vio_key_just_pressed / vio_key_released
vio_mouse_position($ctx)                // [float, float]; vio_mouse_delta, vio_mouse_scroll
vio_mouse_button($ctx, VIO_MOUSE_LEFT)  // bool
vio_set_cursor_mode($ctx, VIO_CURSOR_DISABLED);
vio_on_key($ctx, function($key, $action, $mods) { ... });
vio_on_char($ctx, fn($cp) => ...); vio_chars_typed($ctx); vio_ime_backspaces($ctx);
vio_touch_count($ctx); vio_touch_get($ctx, 0); vio_touch_inject($ctx, $id, VIO_TOUCH_BEGAN, $x, $y);
vio_keyboard_show($ctx); vio_keyboard_hide($ctx);       // iOS-Softkeyboard, sonst no-op
vio_inject_key($ctx, VIO_KEY_W, VIO_PRESS, VIO_MOD_SHIFT);  // Tests/Bots: gleicher Pfad wie GLFW, feuert vio_on_key
vio_inject_mouse_move($ctx, $x, $y); vio_inject_mouse_button($ctx, VIO_MOUSE_LEFT, VIO_PRESS);  // roher Cursor-Raum (headless 1:1)
vio_inject_scroll($ctx, 0.0, 1.0); vio_inject_char($ctx, "Hallo");  // Text feuert vio_on_char; Enter/Backspace als Key
vio_virtual_gamepad_connect(0, "Bot Pad");                   // prozessglobal, überlagert physischen Joystick 0
vio_inject_gamepad_button(0, VIO_GAMEPAD_A, VIO_PRESS); vio_inject_gamepad_axis(0, VIO_GAMEPAD_AXIS_LEFT_X, 0.7);
vio_input_record_start($ctx); /* ... spielen ... */ $events = vio_input_record_stop($ctx);  // Array, JSON-fähig
vio_input_replay($ctx, $events);   // Tick N = N-ter vio_poll_events; OS-Input wird solange ignoriert
vio_input_replaying($ctx); vio_input_replay_stop($ctx);
vio_gamepads(); vio_gamepad_buttons($id); vio_gamepad_axes($id); vio_gamepad_triggers($id);
```

### Window / Display
```php
vio_window_size($ctx); vio_framebuffer_size($ctx); vio_content_scale($ctx); vio_pixel_ratio($ctx);
vio_set_window_size($ctx, 1280, 720); vio_set_title($ctx, "…"); vio_on_resize($ctx, fn($w, $h) => ...);
vio_set_fullscreen($ctx, $monitor = -1, $w = 0, $h = 0, $refresh = 0);
vio_set_borderless($ctx); vio_set_windowed($ctx); vio_toggle_fullscreen($ctx);
vio_get_auto_iconify($ctx);             // seit v2.7.4 false: Fullscreen minimiert nicht bei Fokusverlust
vio_monitors($ctx); vio_monitor_info($ctx); vio_video_modes($ctx, $monitor = -1);
vio_native_window_handle($ctx);         // NSWindow*/HWND als int — für Standalone-Renderer (php-metal-gpu)
vio_backend_name($ctx); vio_backends(); vio_backend_count();
vio_backend_info($ctx);                 // API, Gerät, Shading-Sprache + Stufen, Familien, Caps, Vendor, Treiber, Gerätetyp, VRAM, selected_by
vio_adapters();                         // ['d3d12' => [['name', 'vendor_id', 'driver', 'device_type', 'features', …]], …] ohne Kontext
vio_rank_backends(['prefer' => 'quality']); vio_benchmark_backends(['frames' => 120]);  // Ranking / Kalibrierlauf für `auto`
vio_gpu_info(); vio_gl_info($ctx); vio_thermal_state(); vio_supports_feature($ctx, VIO_FEATURE_COMPUTE);
vio_feature_info($ctx, VIO_FEATURE_GEOMETRY);  // ['supported' => true, 'emulated' => true, 'method' => 'compute kernels …'] auf Metal
```

### 3D Rendering
```php
$mesh = vio_mesh($ctx, ["vertices" => [...], "layout" => [VIO_FLOAT3]]);   // optional: "indices", "index_type", "adjacency"
$shader = vio_shader($ctx, ["vertex" => $glsl_vs, "fragment" => $glsl_fs]);
$pipeline = vio_pipeline($ctx, ["shader" => $shader]);   // topology, cull, depth_test, depth_func,
                                                          // blend, depth_bias, hdr_output
vio_bind_pipeline($ctx, $pipeline);
vio_set_uniform($ctx, "u_model", $mat4);   // int|float|array; vio_set_uniforms($ctx, [...])
vio_viewport($ctx, 0, 0, $w, $h);
vio_draw($ctx, $mesh);
vio_draw_instanced($ctx, $mesh, $matrices /* array|packed string */, $count);
vio_submit_batch($ctx, $draws);            // mehrere Draws in einem Call (auch instanziert: instance_count/instances/first_instance)
// Gepackte Liste (VIO_FEATURE_PACKED_SUBMIT): ein String + Tabellen, ein Call. Format little endian:
//   Kopf 16 B  pack('VvvVV'): magic 0x314B5056 'VPK1', version 1, flags 0, count, blob_len (Bytes, Vielfaches von 4)
//   Datensatz 56 B  pack('CCvvvvvVVVVVgggx12'): op (0 Mesh, 1 instanziert aus Blob, 2 instanziert aus Storage-Buffer),
//     flags (1 gbuffer_write, 2 use_instancing, 4 has_prev, 8 has_params, 16 invalidate_sticky), mesh, pipeline,
//     uniform_set, texture_set (0xFFFF = keiner / unverändert), instance_buffer, xform_off (25 Floats: mat4+mat3),
//     prev_off (16), first_instance, instance_count, data_off, draw_params[3], 12 Nullbytes. Offsets zählen Floats im Blob.
//   Gesamtlänge muss 16 + count*56 + blob_len sein; alles wird vor dem ersten Draw geprüft (ValueError).
$set = vio_uniform_set($ctx, ['u_tint' => [1,0,0,1]]);   // unveränderlich, einmal geparst, Offsets je Shader lazy
vio_submit_packed($ctx, $list, ['meshes' => [...], 'pipelines' => [...], 'uniform_sets' => [$set],
                  'texture_sets' => [[0 => $tex]], 'instance_buffers' => [$buf], 'names' => [...]]);  // gibt count zurück
vio_draw_3d($ctx);                          // flush_draw_state nach dem 3D-Pass

// Render Targets (Objekt-API + Stack)
$rt = vio_render_target($ctx, ["width" => 512, "height" => 512, "hdr" => true, "depth_only" => false, "samples" => 4]);
vio_bind_render_target($ctx, $rt); /* ... */ vio_unbind_render_target($ctx);
vio_push_render_target($ctx, $rt); /* ... */ vio_pop_render_target($ctx);
$tex = vio_render_target_texture($rt);     // als Textur weiterverwenden
// Alternativ: vio_create_render_target($ctx, $w, $h, $opts) / vio_set_render_target($ctx, $rt|null) / vio_destroy_render_target($rt)

// Cubemaps
$cm = vio_cubemap($ctx, ["faces" => [$px, $nx, $py, $ny, $pz, $nz], "mipmaps" => true]);   // Pfade oder RGBA-Strings
vio_bind_cubemap($ctx, $cm, 0);

// Cubemap-Render-Target (Environment-Probe): 6 Faces rendern, Mips bauen, per textureLod sampeln
$env = vio_render_target($ctx, ["cube" => true, "size" => 256, "mipmaps" => true]);
for ($f = 0; $f < 6; $f++) { vio_bind_render_target($ctx, $env, $f); /* Sky-Pass */ }
vio_unbind_render_target($ctx);
vio_generate_mipmaps($ctx, $env);                 // auch für VioTexture / VioCubemap
$envCube = vio_render_target_cubemap($env);       // samplerCube, textureLod(dir, roughness * mipMax)

// Readback eines RTs (auch mid-frame): Farbe, HDR (auf 8 Bit), Depth-only (Grau-Rampe), Cube-Face
$rgba = vio_read_render_target($rt);  $face = vio_read_render_target($env, 3);
$half = vio_read_render_target($rt, -1, 0, ['raw' => true]);   // Texel im eigenen Format, bitgenau (RGBA16F: 8 Byte)

// Multiple Render Targets (G-Buffer): bis VIO_MAX_COLOR_ATTACHMENTS (8) Farb-Attachments, Fragment layout(location = i) out
$gb = vio_render_target($ctx, ["width" => $w, "height" => $h,
        "attachments" => [VIO_FORMAT_RGBA8, VIO_FORMAT_RGBA16F, VIO_FORMAT_RG16F]]);
$gbPipe = vio_pipeline($ctx, ["shader" => $s, "attachments" => [VIO_FORMAT_RGBA8, VIO_FORMAT_RGBA16F, VIO_FORMAT_RG16F]]); // Formate nur für D3D12-PSO nötig
vio_bind_render_target($ctx, $gb); /* ... */ vio_unbind_render_target($ctx);
$normals = vio_render_target_texture($gb, 1);          // Attachment-Index
$rg      = vio_read_render_target($gb, -1, 2);          // (rt, face, attachment) → RGBA8 (oder ['raw' => true])
$depth   = vio_render_target_texture($gb, VIO_RT_DEPTH);  // Szenentiefe des Farb-Targets (VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE)
// 'storage' => true: Attachments auch als Compute-Storage-Image (D3D12, Vulkan; VIO_FEATURE_RENDER_TARGET_STORAGE)
$hist = vio_render_target($ctx, ['width' => $w, 'height' => $h, 'attachments' => [VIO_FORMAT_RGBA16F], 'storage' => true]);
vio_compute_bind_image($ctx, $taa, vio_render_target_texture($hist, 0), 0, VIO_COMPUTE_WRITE);   // image2D rgba16f
// Formate: VIO_FORMAT_RGBA8, RGBA16F, RGBA32F, R11G11B10F, RG16F, R16F, R32F, R8

// Pipeline-State
vio_pipeline($ctx, ["shader" => $s, "depth_test" => true, "depth_write" => false,   // Sky / Transparenz
                    "blend" => VIO_BLEND_PREMULTIPLIED, "color_mask" => VIO_COLOR_RGB]);
// blend: NONE, ALPHA, ADDITIVE, PREMULTIPLIED, MULTIPLY, SCREEN, MIN, MAX; color_mask: VIO_COLOR_R|G|B|A

// Geometry- / Tessellation-Stages (Gate: VIO_FEATURE_GEOMETRY / VIO_FEATURE_TESSELLATION)
$gsShader = vio_shader($ctx, ["vertex" => $vs, "geometry" => $gs, "fragment" => $fs]);   // z.B. Punkt → Billboard-Quad
$gsPipe   = vio_pipeline($ctx, ["shader" => $gsShader, "topology" => VIO_POINTS]);
$tessShader = vio_shader($ctx, ["vertex" => $vs, "tess_control" => $tcs, "tess_eval" => $tes, "fragment" => $fs]);
$tessPipe   = vio_pipeline($ctx, ["shader" => $tessShader, "patch_vertices" => 4]);        // zeichnet immer VIO_PATCHES
vio_set_uniform($ctx, "u_level", 16.0);     // Uniforms der Extra-Stages wie gewohnt

// Layered Rendering + mehrere Viewports (Single-Pass-Cube / CSM, GEOMETRY-STAGES-PLAN Phase 1)
$shadowCube = vio_render_target($ctx, ["cube" => true, "size" => 512, "depth_only" => true]);
$cascades   = vio_render_target($ctx, ["width" => 2048, "height" => 2048, "layers" => 4, "depth_only" => true]);
vio_bind_render_target($ctx, $shadowCube, VIO_RT_ALL_LAYERS);   // GS / VS schreibt gl_Layer
vio_viewports($ctx, [[0, 0, 1024, 1024], [1024, 0, 1024, 1024]]);  // gl_ViewportIndex wählt
$depthArray = vio_render_target_texture($cascades);            // sampler2DArray
```

### Upscaling
```php
// spatial: kantenadaptives Lanczos-2 + kontrastadaptives Schärfen, portabel (Fragment-Passes über die Draw-API)
vio_upscale($ctx, $lowRt, $outRt, ['sharpness' => 0.25]);          // $outRt = null: Swapchain
// temporal: Projektion je Frame um vio_upscale_jitter($frame) Quellpixel versetzen, Bewegung in UV (y oben)
$j = vio_upscale_jitter($frame);                                     // Halton(2,3), -0.5..0.5
vio_upscale($ctx, $lowRt, $outRt, ['mode' => VIO_UPSCALE_TEMPORAL, 'jitter' => $j, 'motion' => $motionRt, 'reset' => $cut]);
vio_upscale_info($ctx);   // ['spatial' => 'portable'|'metalfx', 'temporal' => 'portable']
```
Alle Passes adressieren über `gl_FragCoord` (Speicherzeile r ← Zeile r, unabhängig von der RT-Orientierung);
Jitter und Bewegung kommen in NDC-Richtung, `vio_backend.rt_origin_top` dreht sie in den Speicherraum. Temporal hält
je Kontext eine RGBA16F-Historie (Alpha = akkumuliertes Gewicht), Catmull-Rom-Rückprojektion, YCoCg-Clamp auf die
3×3-Quellnachbarschaft. Unter Subpixel-Bewegung wird die Historie jeden Frame neu abgetastet und weicher – dort
liegt temporal etwa bei spatial, sein Gewinn ist das ruhige / langsame Bild.

### Native Upscaler (FSR 3.1; TEMPORAL-S3)
```php
// FSR 3.1 über das FidelityFX-API, D3D12 + Vulkan; die DLL liefert das Spiel (siehe unten)
vio_upscaler_supported($ctx);                         // false ohne Laufzeit/auf WARP/anderen Backends - nie eine Warnung
vio_upscaler_info($ctx);                              // ['provider' => 'fsr3', 'supported', 'reason', 'version' => '3.1.4', 'library', 'device', 'live', 'host_bytes']
$up = vio_upscaler_create($ctx, ['display_width' => 1920, 'display_height' => 1080, 'quality' => VIO_UPSCALE_QUALITY]);
$i = vio_upscaler_info($ctx, $up);                    // + render_width/height, jitter_phases, gpu_memory
$j = vio_upscale_jitter($frame, $i['jitter_phases']); // Projektion um 2*j/renderSize versetzen (Pixel, y unten)
vio_upscaler_dispatch($ctx, $up, ['color' => $gbuf, 'depth' => [$gbuf, VIO_RT_DEPTH], 'motion' => [$gbuf, 4],
    'output' => $out /* 'storage' => true, Anzeigegröße */, 'jitter' => $j, 'reset' => $cut, 'sharpness' => 0.2,
    'frame_time_ms' => $dt, 'near' => 0.1, 'far' => 1000, 'fov_y' => 1.05]);
```
Schichten: `php_vio.c` (Argumente, Render-Targets → `vio_upscale_image`) → Backend-Slots `upscaler_*` am Vtable-Ende
(D3D12: Ressourcen in `PIXEL_SHADER_RESOURCE`, danach `d3d12_restore_graphics_state_after_compute()`, ein beteiligtes
gebundenes Target geht zurück nach `RENDER_TARGET`/`DEPTH_WRITE`; Vulkan: Pass zu/LOAD-Resume, gesampelte Tiefe
`DEPTH_STENCIL_READ_ONLY` ↔ `SHADER_READ_ONLY`, Memory-Barrieren) → Provider `src/upscale/` (`vio_upscale_provider`:
gleiche Eingaben für FSR/DLSS/XeSS – Bewegung = vorige − aktuelle Position in Renderpixeln × `mv_scale`, Jitter in
Renderpixeln, x rechts/y unten). FSR: `vio_upscale_ffx*.cpp` gegen die vendorten MIT-Header `vendor/ffx-api`
(SDK v1.1.4); `amd_fidelityfx_dx12.dll` / `amd_fidelityfx_vk.dll` werden zur Laufzeit geladen, nie gelinkt. Suche:
`vio.ffx_path` (ini) / `VIO_FFX_PATH` (env) – gesetzt ist das der einzige Ort (Verzeichnis oder Datei) –, sonst neben
der PHP-Exe, neben `php_vio.dll`, PATH. Vulkan: vor `vkCreateDevice` fragt das Backend `vio_upscale_vk_device_needs()`
und schaltet bei vorhandener Laufzeit ein, was FFX aus dem *Angebot* des Geräts wählt (subgroup size control, int16,
16-Bit-Storage, separate Depth/Stencil-Layouts, `VK_KHR_get_memory_requirements2`/`dedicated_allocation`,
`VK_AMD_buffer_marker`); `vio_upscaler_info()['device']` listet es.

**Plugin-ABI** (`include/vio_upscale_plugin.h`, TEMPORAL-S4): ein Provider kann außerhalb von php-vio liegen. Die Bibliothek
exportiert `vio_upscale_plugin_get(uint32_t abi, const vio_upscale_host_api *host)` und gibt ihre `vio_upscale_provider`-Tabelle
zurück (`abi`, `size`, `id`, `name`, `version`, `flags`, `supported`/`create`/`dispatch`/`query`/`destroy`, optional
`vk_device_needs`/`render_size`/`device_release`/`vk_extensions`). Der Host gibt `log` (Fehler/Warnung → PHP-Warnung, Info/Debug
→ stderr bei `VIO_UPSCALE_PLUGIN_LOG`), `alloc`/`free` (gezählt in `host_bytes`), `ini`, `find_file`, `load_library`, `symbol`,
`host_version`, `plugin_path`. Gerät/Bilder kommen nativ als `void *` (`ID3D12Device*`/`ID3D12Resource*`/Kommandoliste;
`VkInstance`/`VkPhysicalDevice`/`VkDevice`/`vkGet*ProcAddr`/`VkImage`/`VkImageView`/`VkCommandBuffer`) mit Format, Größe und
Ruhezustand (`VIO_UPSCALE_STATE_SHADER_READ`/`GENERAL`); der Provider stellt jeden Zustand/Layout, den er ändert, wieder her,
der Host räumt Pipeline-/Heap-/Root-Zustand und Pass-Grenzen selbst. `software_adapter` (WARP) entscheidet der Provider – FSR
lehnt ab, das Test-Plugin nicht. Abgelehnt (Grund in `reason`, keine Warnung, Bibliothek wieder entladen und beim nächsten Aufruf
neu gesucht): kein Export, `NULL` (ABI nicht angeboten), andere `abi`, zu kleine `size`, falsche `id`, fehlende Pflicht-Slots.
Ein angenommenes Plugin bleibt für den Prozess. FSR 3.1 (in-tree) benutzt dieselben Typen und dieselbe Tabelle.

DLSS (TEMPORAL-S4, Plugin `vio_dlss.dll` aus dem privaten Repo `php-vio-dlss`): der Adapter spricht NGX direkt (kein
Streamline), gleiche Eingaben/Konventionen – NGX hat vios Jitter-Vorzeichen (gemessen, Test 230), Bewegung unverändert, `mv_scale` durchgereicht.
```php
vio_upscaler_info($ctx, VIO_UPSCALER_DLSS);   // ['version' => '310.9.1', 'driver' => '617.42', 'library' => …\nvngx_dlss.dll, 'reason' => …]
vio_upscaler_render_size($ctx, VIO_UPSCALER_DLSS, VIO_UPSCALE_QUALITY, 1920, 1080);   // ['width' => 1280, 'height' => 720] (NGX Optimal Settings)
$up = vio_upscaler_create($ctx, ['provider' => VIO_UPSCALER_DLSS, 'display_width' => 1920, 'display_height' => 1080,
                                 'quality' => VIO_UPSCALE_NATIVE_AA]);   // DLAA: Render = Anzeige
```
**Erste Nutzung ohne Stall** (`vio_upscaler_prepare`, `VIO_FEATURE_UPSCALER_PREPARE`, Test 254, DLSS-Test 005): der erste NGX-Kontakt je Gerät kostet auf der RTX 2080 3,4–4,2 s reine CPU im Treiber-NGX-Core (`_nvngx.dll`, `nvapi64_impl.dll`: geht alle Snippets durch, prüft Signaturen, startet `nvngx_update.exe` fünfmal, lädt die Kernels) – es gibt dafür keinen Schalter; `NVSDK_NGX_*_GetFeatureRequirements` kostet dasselbe (3,1 s), Vorladen von `nvngx_dlss.dll` bringt nichts, mehr Snippets im Pfad kosten mehr. Deshalb:
```php
vio_upscaler_prepare($ctx, VIO_UPSCALER_DLSS);        // sofort zurück: true = läuft / schon bereit, false = siehe state
vio_upscaler_info($ctx, VIO_UPSCALER_DLSS)['state'];  // idle | preparing | ready | failed, blockiert in preparing nie
vio_upscaler_info($ctx, VIO_UPSCALER_DLSS, false);    // $probe = false: startet nie etwas, idle bleibt idle
vio_upscaler_info($ctx, VIO_UPSCALER_DLSS)['timings']; // ms je Schritt: plugin_load, first_supported, prepare_begin, prepare_run, create, ngx_init, ngx_init_cpu, ...
```
Slots `timings`, `prepare_begin` (PHP-Thread: ini, Dateisuche; 1 / 0 / -1), `prepare_run` (Worker, keine Host-Funktion, keine Queue) hängen hinten an der Provider-Tabelle, ABI bleibt 1: der Host nimmt jede Tabelle ab `VIO_UPSCALE_PROVIDER_MIN_SIZE` und liest spätere Slots nur, wenn `size` sie abdeckt (`VIO_UPSCALE_PROVIDER_HAS`); ein altes Plugin arbeitet weiter (`prepare` false, `idle`, Flag aus), ein neues Plugin läuft auf einem alten Host. Ein Eintrag je Provider und Gerät in `vio_upscale.c`; `supported_on`/`render_size_on`/`create_on` antworten während `preparing` „noch nicht“, damit nichts parallel in NGX gerät. Der Worker wird beim Abfragen gejoint, sonst in `device_release`, in `vulkan_shutdown` schon vor `vkDeviceWaitIdle`, und in MSHUTDOWN (sein Code liegt in `php_vio.dll`). Zulässigkeit: Leitfaden 5.2.4 verlangt nur Serialisierung, keine Thread-Bindung; Init bekommt Gerät, keine Queue und keine Kommandoliste. Empirisch: NGX löst unter Vulkan keine einzige Queue-Funktion auf (Proxy auf `vkGet*ProcAddr`, 111 Namen), Validation meldet keinen Threading-Fehler. Sperren im Plugin: `g_ngx[api]` je API, `g_init` für Init/Shutdown über beide APIs (der Treiber-Core ist derselbe; der Leitfaden warnt vor demselben Feature-/Parameter-Objekt). Ein fertiges Gerät der anderen API wartet nie auf den Worker, `vk_extensions` kommt aus einem Cache vom Plugin-Laden, `prepare_begin` nimmt keine der beiden Sperren. **Was bleibt:** eine erste synchrone Nutzung und `device_release` warten auf eine laufende Init der anderen API; zwei Geräte derselben API teilen sich die Sperre.

`VIO_FEATURE_UPSCALER_NATIVE` initialisiert einen Provider mit Prepare-Slots nicht mehr (`vio_upscale_available_on`, auch im ersten `vio_backend_info`): `prepare_begin` genügt, DLSS prüft dafür Laufzeit, Adapter und Hersteller. Das Flag kann deshalb auf einer NVIDIA-GPU ohne DLSS wahr sein, bis der Worker `failed` meldet. Ein Plugin ohne die Slots wird wie bisher synchron initialisiert, wenn FSR fehlt.

Alle Pfade zwischen Host und Provider sind UTF-8, auch unter Windows (Wide-APIs in `vio_upscale.c`, Fallback ANSI für eine Eingabe, die kein UTF-8 ist). `library` kommt auch beim Nein, wenn die Laufzeit gefunden wurde. Pfadpuffer 1024 Byte; `find_file` meldet bei zu kleinem Puffer 0 + Grund statt eines abgeschnittenen Pfads, `query.library` (512) wird an einer Zeichengrenze gekürzt, `vio_upscale_trim_utf8` sichert das für jeden Provider in `vio_upscaler_info`.

`vio_backend_info` auf D3D12: 170–240 ms beim ersten Aufruf je Prozess, davon GS-Probe 94 ms und HS/DS-Probe 82 ms (echter Compile-Durchstich glslang → SPIRV-Cross → FXC, gecacht) – bewusst so, Vulkan 0,03 ms.

Provider-Schicht dafür (generisch): `render_size` (NGX Optimal Settings statt fester FSR-Tabelle; `vio_upscaler_create`
ohne Render-Größe nimmt sie, Vtable-Slot `upscaler_render_size`), `CREATE_COMMANDS` (Backend gibt beim Create eine eigene
Kommandoliste/Transient-Command-Buffer, ausgeführt + abgewartet, auch im offenen Frame), `device_release` (aus
`d3d12_shutdown`/`vulkan_shutdown`: NGX `Shutdown1`), `vk_extensions` (Instanz- und Geräte-Erweiterungen nach Namen, nur
bei vorhandener Laufzeit: `VK_NVX_binary_import`, `VK_NVX_image_view_handle`, `VK_KHR_push_descriptor`, Buffer Device
Address – EXT und KHR schließen sich aus, vio nimmt KHR). NGX-Init je Gerät beim ersten `supported` mit
`NVSDK_NGX_*_Init_with_ProjectID` (Engine CUSTOM, `vio.dlss_project_id` – leer: die GUID des Plugins, ein Spiel setzt
seine eigene –, `vio.dlss_engine_version`), Capability-Parameter → `SuperSampling.Available`, Treiber-
Mindestversion im Grund. D3D12: Eingaben `PIXEL_SHADER_RESOURCE` → `NON_PIXEL_SHADER_RESOURCE`, Ausgabe → `UNORDERED_ACCESS`
und zurück; Vulkan: Image-Views, Storage-Eingaben `GENERAL` → `SHADER_READ_ONLY` und zurück.

**Kosten = Modell** (gemessen Test 233 / Bench mit `vio_gpu_timestamp` um den Dispatch, RTX 2080): NGXs Standard
(SDK 310.6) sind Transformer-Presets – K für DLAA/Quality/Balanced, M für Performance, L für Ultra Performance –, auf
Turing 2–6× so teuer wie die (von NVIDIA abgekündigten) CNN-Presets E/F. NVIDIA-Tabelle RTX 2080 Ti 1440p: E/F 0,62 ms,
J/K 1,80 ms, M 3,41 ms, L 5,45 ms; gemessen RTX 2080 (p10, GPU parallel von einem Spiel belegt) 1440p Quality K 2,25 ms,
E 0,82 ms, 1080p K 1,41 ms, E 0,50 ms ≈ Tabelle × 1,25. Performance ist teurer als Quality, weil M teurer ist als K.
vio selbst kostet nichts Messbares (kein Feature/Parameter je Frame, kein Fence-Warten, keine Kopie, `rel`-DLL,
MVLowRes/IsHDR; Vulkan-Barrieren und Tiefen-Übergänge weggelassen: 0,903 vs. 0,908 ms). Vulkan liegt ~10 % über D3D12
(NGX-intern). `'preset' => 'e'|'f'|'j'|'k'|'l'|'m'` setzt den Render-Preset-Hinweis für alle Modi, `null` = NGX-Standard;
`vio_upscaler_info()['preset']` meldet ihn. `reactive` geht als `pInBiasCurrentColorMask` an NGX – laut Leitfaden
(Abschnitt 3.15) nutzen die aktuellen Modelle ihn nicht (nur F); kostet nichts Messbares.

### Opacity Micromaps
```php
// Alpha-getestete Geometrie im Raytracing: wo die Map Bescheid weiß, entfällt der Any-Hit-Shader
$map = vio_opacity_micromap_bake(['uvs' => $uvs, 'indices' => $indices, 'data' => $rgba, 'width' => 256, 'height' => 256,
                                  'subdivision' => 6, 'format' => 4, 'threshold' => 0.5]);   // kein Kontext nötig
$as = vio_acceleration_structure($ctx, [['mesh' => $leaf, 'opacity_micromap' => $map]]);
$map['stats'];   // ['transparent', 'opaque', 'unknown_transparent', 'unknown_opaque']
```
Format 4 markiert ein Mikro-Dreieck nur als bekannt, wenn jeder Texel, den eine bilineare Abfrage darin erreicht, auf einer Seite der
Schwelle liegt – das Bild bleibt exakt, der Rest läuft über den Any-Hit-Shader. Format 2 braucht keinen Any-Hit, die Kanten sind dann so
grob wie die Subdivision. Gelesen wird nur Mip 0. Die Mikro-Dreieck-Reihenfolge ist auf D3D12 und Vulkan gleich und rein hierarchisch:
(a, b, c) teilt sich in (a, ab, ca), (ca, bc, ab), (ab, b, bc), (bc, ca, c). `vio_opacity_micromap.c` ist aus der Messung auf der RTX 2080
hergeleitet (je Index ein opakes Mikro-Dreieck, Strahlen, Stufen 1–3); der Code in NVIDIAs OMM-SDK steht unter der NVIDIA RTX SDK License
und darf nicht übernommen werden. 80 Karten, 40 je Strahl, trivialer Any-Hit (RTX 2080): Subdivision 2/4/6/8 spart 0/67/90/96 % der
Any-Hit-Aufrufe, Backen 8/52/87/370 ms.

### Compute & Storage Buffers
```php
$cp  = vio_compute_pipeline($ctx, ["source" => $glsl_compute]);           // GLSL #version 450
$in  = vio_storage_buffer($ctx, ["size" => $n * 4, "data" => $packed, "stride" => 4]);
$out = vio_storage_buffer($ctx, ["size" => $n * 4]);
vio_compute_bind_buffer($ctx, $cp, $in,  0, VIO_COMPUTE_READ);
vio_compute_bind_buffer($ctx, $cp, $out, 1, VIO_COMPUTE_WRITE);
vio_compute_set_uniforms($ctx, $cp, pack("i4f4", ...));                     // Params-UBO (binding 2)
vio_compute_dispatch($ctx, $cp, $gx, $gy, $gz);                             // synchron
$bytes = vio_storage_buffer_read($ctx, $out);                               // GPU→CPU

// Storage-Images (image2D / image3D): Kernel schreibt in eine Textur, Render-Pass sampelt sie
$img = vio_texture($ctx, ["width" => $w, "height" => $h, "storage" => true]);  // 'data' optional (nullinitialisiert)
vio_compute_bind_image($ctx, $cp, $img, 0, VIO_COMPUTE_WRITE);   // layout(binding = 0, rgba8) uniform image2D
vio_compute_dispatch($ctx, $cp, ceil($w / 8), ceil($h / 8), 1);   // local_size kommt aus der Reflection (2D/3D-Kernel)
vio_bind_texture($ctx, $img, 0);                                  // danach normal sampeln

// Async im Frame: Dispatch landet im Frame-Command-Stream, spätere Draws desselben Frames sehen ihn
vio_begin($ctx);
vio_compute_dispatch($ctx, $cp, $gx, $gy, 1, ['async' => true]);  // kein CPU-Stall
vio_draw($ctx, $mesh);                                            // sampelt $img / liest den Buffer
vio_end($ctx);
vio_compute_wait($ctx);                                           // explizit fencen — vio_storage_buffer_read() tut es implizit

// "Path B": Vertex-Stage liest den Storage Buffer direkt (kein Readback), v2.8.0
if (vio_supports_feature($ctx, VIO_FEATURE_VERTEX_STORAGE)) {
    vio_bind_pipeline($ctx, $pipeline);
    vio_bind_storage_buffer($ctx, $matrices, 3, VIO_COMPUTE_READ);          // gl_InstanceIndex-indiziert
    vio_draw_instanced_from_buffer($ctx, $mesh, $count);
}
```
Backend-Mapping der GLSL-Bindings: OpenGL SSBO-Slots, Vulkan Descriptor-Sets, D3D
`t#/u#/b#`-Register aus der Reflection, Metal `[[buffer(N)]]` via expliziten
SPIRV-Cross-MSL-Bindings (binding N == buffer N). Gates: `VIO_FEATURE_COMPUTE`,
`VIO_FEATURE_VERTEX_STORAGE` — ohne sie fällt PHPolygon still auf CPU/Readback zurück.

### 2D Rendering
```php
vio_rect($ctx, 10, 10, 100, 50, ["color" => 0xFF0000FF]);
vio_circle($ctx, 200, 200, 30, ["color" => 0x00FF00FF, "outline" => true]);
vio_line($ctx, 0, 0, 100, 100, ["color" => 0xFFFFFFFF]);
vio_sprite($ctx, $texture, ["x" => 50, "y" => 50, "scale_x" => 2.0]);
vio_rounded_rect($ctx, 10, 10, 100, 50, 8.0, ["color" => 0xFF336699]);
$font = vio_font($ctx, "/path/to/font.ttf", 24.0);
vio_text($ctx, $font, "Hello", 10, 10, ["color" => 0xFFFFFFFF, "max_width" => 200]);
vio_text_measure($font, "Hello", $opts);   // ['width','height','lines']
vio_font_has_glyph($font, 0x0416);         // Fallback-Font-Auswahl
vio_push_transform($ctx, $a, $b, $c, $d, $e, $f); /* ... */ vio_pop_transform($ctx);
vio_push_scissor($ctx, $x, $y, $w, $h);           /* ... */ vio_pop_scissor($ctx);
vio_draw_2d($ctx);  // Flush
```

### Textures & Buffers
```php
$tex = vio_texture($ctx, ["file" => "image.png"]);
$tex = vio_texture($ctx, ["data" => $rgba, "width" => 64, "height" => 64]);
$vol = vio_texture_3d($ctx, ["data" => $rgba, "width" => 32, "height" => 32, "depth" => 32]); // sampler3D (SDF-Volumen)
vio_bind_texture($ctx, $tex, 0); vio_texture_size($tex);
vio_texture_update($ctx, $tex, $rgbaRegion, $x, $y, $w, $h);   // Sub-Region-Upload (Streaming/Video), ohne Region = ganze Textur

$buf = vio_uniform_buffer($ctx, ["size" => 64, "binding" => 0]);
vio_update_buffer($buf, pack("f4", 1.0, 0.0, 0.0, 1.0));
```

### Audio
```php
$sound = vio_audio_load("music.mp3");         // WAV, FLAC, MP3, Ogg Vorbis, Ogg Opus; Stream-Wrapper (phar://) ok
$sound = vio_audio_load_data($bytes);          // dasselbe aus dem Speicher
vio_audio_init(['backends' => ['null']]);       // vor dem ersten Sound; sonst Env VIO_AUDIO_BACKEND, sonst miniaudio-Default
vio_audio_backend(); vio_audio_backends();      // aktives Backend ('wasapi', 'coreaudio', 'pulseaudio', 'alsa', 'null', …) / einkompilierte
vio_audio_formats();  // ['decode' => [...,'vorbis','opus'], 'encode' => ['opus','vorbis'], 'versions' => [...]]
vio_audio_info($path);                          // format, channels, sample_rate (Opus: 48000), input_sample_rate, frames, duration
vio_audio_decode($path, ['format' => 's16']);  // + 'pcm' (interleaved), ['data' => true] = $path sind Bytes
$opus = vio_audio_encode($pcmS16, 24000, 1, 'opus', ['bitrate' => 32000, 'application' => 'voip']); // Opus-Raten 8/12/16/24/48 kHz
$ogg  = vio_audio_encode($pcmS16, 44100, 2, 'vorbis', ['quality' => 0.5]);  // deterministische Bytes
vio_audio_play($sound, ["volume" => 0.8, "loop" => true]);
vio_audio_pause($sound); vio_audio_resume($sound); vio_audio_stop($sound);
vio_audio_volume($sound, 0.5); vio_audio_playing($sound);
vio_audio_position($sound, $x, $y, $z); vio_audio_listener($x, $y, $z, $fx, $fy, $fz);  // 3D-Audio
vio_audio_listener($x, $y, $z, $fx, $fy, $fz, $ux, $uy, $uz);  // + Up-Vektor (alle drei oder keiner; ohne bleibt er)
vio_audio_pitch($sound, 1.5); vio_audio_pan($sound, -0.3);              // live, während der Sound läuft
vio_audio_spatial($sound, false);                // 2D: Listener dämpft/pannt nicht (Musik, UI); ($s, true, true) = relativ zum Listener
vio_audio_attenuation($sound, 'inverse', min_distance: 2, max_distance: 80, rolloff: 1.0, min_gain: 0, max_gain: 1); // none|inverse|linear|exponential, null = behalten
vio_audio_velocity($sound, $vx, $vy, $vz); vio_audio_doppler($sound, 1.0);  // Doppler (Einheiten/s)
vio_audio_listener_velocity($vx, $vy, $vz); vio_audio_speed_of_sound(343.3);
vio_audio_direction($sound, 0, 0, 1); vio_audio_cone($sound, $innerRad, $outerRad, $outerGain);
vio_audio_play($sound, ['spatial' => false, 'position' => [x, y, z], 'velocity' => […], 'attenuation' => 'linear', 'min_distance' => 1, …]);
vio_audio_state($sound); vio_audio_listener_state();  // aktuelle Parameter (Arrays)
vio_audio_init(['device' => false, 'sample_rate' => 48000, 'channels' => 2]); $f32 = vio_audio_render($frames); // Offline-Mix, deterministisch
```

### Video Recording & Streaming
```php
$rec = vio_recorder($ctx, ["path" => "out.mp4", "fps" => 30, "encoder" => "auto"]);  // auto | hardware | software | FFmpeg-Name
vio_recorder_capture($rec, $ctx);  // pro Frame (nach vio_end)
vio_recorder_info($rec);           // ['encoder' => 'h264_nvenc', 'hardware' => true, 'zero_copy' => true, …]
vio_recorder_stop($rec);
vio_video_info("out.mp4"); vio_video_frame("out.mp4", 12);   // zurücklesen: Größe/Frames/fps/codec, RGBA eines Frames

$stream = vio_stream($ctx, ["url" => "rtmp://server/live", "fps" => 30]);
vio_stream_push($stream, $ctx);
vio_stream_stop($stream);
```

`auto` probiert die Hardware-Encoder der Plattform (Windows NVENC → AMF → QSV → Media Foundation, Apple VideoToolbox,
Linux NVENC), dann libx264; Proben laufen mit stummem FFmpeg-Log (`VIO_DEBUG_ENCODE=1` zeigt, warum ein Encoder oder
der Null-Kopie-Pfad nicht aufging). Auf **D3D11** bekommt ein Encoder, der D3D11-Frames nimmt (NVENC, AMF), einen
D3D11VA-Frame-Pool um vios Gerät; je Capture zeichnet der Backend-Slot `encode_copy_frame` den Spiegel des letzten
Frames per Kopier-Pixelshader in die BGRA-Pool-Textur (D3D11VA kennt kein RGBA). 1920×1080 auf RTX 2080, Capture +
Kodieren je Frame: libx264 16,3 ms, NVENC mit Readback 10,7–16,4 ms, NVENC ohne CPU-Kopie 2,9 ms – der Readback ist der
teure Teil. D3D12/Vulkan/GL bleiben beim Readback (NVENC nimmt keine D3D12-Frames, `h264_d3d12va` will NV12).

### Headless / VRT

`vio_read_pixels()` ist auf **allen** Backends implementiert (Metal headless seit
v2.6.0 via Blit in Shared-Buffer, 1:1 ohne Retina-Faktor seit v2.7.2/2.7.3; Vulkan
via re-acquired Swapchain-Image mit TRANSFER_SRC).

> **D3D11-Readback ist seit v2.4.3 on-demand.** `end_frame()` spiegelt den
> Backbuffer weiterhin jedes Frame (FLIP_DISCARD verwirft ihn beim Present, und
> D3D11 kann — anders als D3D12 — den zuletzt präsentierten Buffer nicht mehr
> adressieren), aber **GPU-lokal** (VRAM→VRAM). Die PCIe-Kopie in CPU-lesbaren
> Speicher passiert erst in `vio_read_pixels()`.
>
> Vorher lief sie in *jedem* Frame — auch wenn nie jemand Pixel las. Auf einem
> 3840×1080-Backbuffer waren das 16,6 MB/Frame über PCIe; echte Spielpanels
> wurden dadurch um 23–57 % langsamer. Die Semantik ist unverändert:
> `vio_read_pixels()` liefert weiterhin den Pre-Present-Frame. Aufrufer müssen
> nichts umstellen.

```php
$ctx = vio_create("auto", ["width" => 64, "height" => 64, "headless" => true]);
$pixels = vio_read_pixels($ctx);           // RGBA string
vio_save_screenshot($ctx, "shot.png");
$diff = vio_compare_images("ref.png", "cur.png", ["threshold" => 0.01]);
// $diff = ["passed" => bool, "diff_ratio" => float, "diff_pixels" => int, "diff_data" => string, ...]
vio_save_diff_image($diff, "diff.png");
```

### Shader Reflection
```php
$info = vio_shader_reflect($shader);
// $info["vertex"]["inputs"]  → [{name, location, format}, ...]
// $info["vertex"]["ubos"]    → [{name, set, binding, size}, ...]
// $info["fragment"]["textures"] → [{name, set, binding}, ...]
```

### Plugins
```php
vio_plugins();               // string[] — registrierte Plugin-Namen
vio_plugin_info("name");     // array|false — Details
// Konstanten: VIO_PLUGIN_TYPE_OUTPUT (1), INPUT (2), FILTER (4)
```

### Async Loading
```php
$h = vio_texture_load_async("large.png");
// ... andere Arbeit ...
$result = vio_texture_load_poll($h);  // null=laden, false=fehler, array=fertig
// $result = ["width" => int, "height" => int, "data" => string]

$fh = vio_font_load_async($ctx, "font.ttf", 24.0);
$font = vio_font_load_poll($fh);      // null=laden, false=fehler, VioFont=fertig
```

## Unicode Font Support

The font system uses stbtt_PackFontRanges with 9 Unicode blocks:
- Latin (U+0020-U+00FF), Latin Extended (U+0100-U+01FF)
- Greek (U+0370-U+03FF), Cyrillic (U+0400-U+04FF)
- Vietnamese (U+1E00-U+1EFF)
- CJK Symbols + Hiragana/Katakana (U+3000-U+30FF)
- CJK Unified Ideographs (U+4E00-U+9FFF)
- Hangul Syllables (U+AC00-U+D7A3)
- Fullwidth Forms (U+FF00-U+FFEF)

Atlas size is 4096x4096. Glyphs are stored in a PHP HashTable (codepoint -> packedchar) for O(1) lookup. Fonts that don't contain glyphs for a range skip them automatically (no atlas space wasted). Space characters (zero visual size but non-zero xadvance) are correctly preserved.

## Text Shaping (HarfBuzz + SheenBidi)

When built `--with-harfbuzz` (constant `VIO_HAS_SHAPING == 1`), **all** text goes
through a full shaping pipeline instead of the legacy codepoint-per-glyph path —
this is what makes Arabic (RTL + joining), Thai (clustering), and ligatures
render correctly. Implementation: `src/vio_text_shape.c`.

- **Atlas**: switches from codepoint-keyed to **glyph-index-keyed**. The atlas
  texture is created once at `vio_font()` (its GPU handle is **stable for the
  font's life**) and **fills on demand** (OPEN-ITEMS-PLAN A33): `vio_text`
  rasterizes a glyph the first time it draws it into a CPU copy of the atlas and
  uploads the rectangle its new glyphs dirtied through the vtable slot
  `update_font_atlas`; `vio_text_measure` rasterizes nothing; `vio_font_info()`
  reports glyphs / rasterized / atlas size. Glyph-index keying is required because
  HarfBuzz emits glyphs (ligatures, positional forms) that no codepoint reaches.
- **Pipeline** per string: SheenBidi resolves BiDi levels and returns runs in
  *visual* order (`SBLine`) → each run is shaped by HarfBuzz with the
  bidi-resolved direction (script/language guessed from content) → shaped glyphs
  are emitted as `VIO_2D_TEXT` quads. Baseline convention matches the legacy path
  (`y` is the baseline), so Latin stays pixel-stable.
- **Glyph size**: HarfBuzz lays out with `size` px per em, but by default the
  glyphs are rasterized with `stbtt_ScaleForPixelHeight` (hhea ascender −
  descender = size), i.e. smaller than their advances for most fonts. Opt-in
  `vio_font(..., ['em_size' => true])` (`VIO_HAS_FONT_EM_SIZE`,
  `vio_font_info()['em_size']`) rasterizes per em: widths and first baseline
  unchanged, glyphs, natural line height and atlas cells grow. The default stays
  byte-identical. The legacy / async path is pixel-height throughout (glyphs and
  advances) and ignores the option.
- Without HarfBuzz the whole subsystem compiles to nothing and text uses the
  legacy path unchanged — `VIO_HAS_SHAPING == 0`.
- **Line wrapping**: `vio_text` honors `'\n'` (hard break) always, and
  `['max_width' => px]` enables greedy word wrap; `'line_height' => px` overrides
  the natural leading. `vio_text_measure($font, $text, $opts)` takes the same
  options and returns `['width','height','lines']` (widest line / total height /
  line count). Break opportunities use a compact **UAX #14-lite** classifier
  (`lb_class`/`lb_break_between` in vio_text_shape.c): whitespace for Latin,
  between ideographs for **CJK** (with basic kinsoku — no break after opening /
  before closing punctuation), and at **Thai** cluster boundaries (consonant/
  leading-vowel starts a cluster; combining vowels/tones stay attached). Thai is
  dictionary-free, so it breaks at clusters, not true word boundaries; a segment
  wider than `max_width` still overflows (no mid-cluster/mid-word split).
  **Vertical text** (`'vertical' => true` on `vio_text` / `vio_text_measure`,
  A34): each column is shaped top to bottom (HB_DIRECTION_TTB, vertical forms),
  glyphs upright, (x, y) = top-right corner, `'\n'` starts the next column to the
  left; soft wrapping stays horizontal only.

## PIE Installation

Release zips contain `vio.so` (Linux/macOS) or `php_vio.dll` (Windows) as the filename inside the archive, matching what PIE expects.

```bash
pie install phpolygon/php-vio
```

## OpenGL-Feature-Ladder

Welche `VIO_FEATURE_*`-Flags sicher `1` zurückgeben, hängt von der Core-Version
des erhaltenen GL-Kontexts ab (Fenster verhandelt `4.6 → 3.3`-Ladder). Die
Backend-Caps in `vio_gl.caps` werden einmal in `vio_opengl_setup_context()`
befüllt — entweder weil die Core-Version das Feature deckt oder weil die
ARB/KHR-Extension exportiert ist. `vio_gl_info($ctx)` legt die finale
Auswertung pro Lauf offen.

| Feature                       | Core ab  | Extension-Fallback                | Floor 3.3 |
|-------------------------------|----------|------------------------------------|-----------|
| `VIO_FEATURE_COMPUTE`         | 4.3      | `GL_ARB_compute_shader`            | 0         |
| `VIO_FEATURE_TESSELLATION`    | 4.0      | `GL_ARB_tessellation_shader`       | 0         |
| `VIO_FEATURE_GEOMETRY`        | 3.2      | —                                   | **1**     |
| `VIO_FEATURE_SEPARATE_SHADERS`| 4.1      | `GL_ARB_separate_shader_objects`   | 0         |
| `VIO_FEATURE_DEBUG_OUTPUT`    | 4.3      | `GL_KHR_debug`                     | 0         |
| `VIO_FEATURE_DSA`             | 4.5      | `GL_ARB_direct_state_access`       | 0         |
| `VIO_FEATURE_BUFFER_STORAGE`  | 4.4      | `GL_ARB_buffer_storage`            | 0         |
| `VIO_FEATURE_TEXTURE_STORAGE` | 4.2      | `GL_ARB_texture_storage`           | 0         |
| `VIO_FEATURE_TEXTURE_SWIZZLE` | 3.3      | `GL_ARB_texture_swizzle`           | **1**     |
| `VIO_FEATURE_3D_PIPELINE`     | 3.3      | —                                   | **1**     |
| `VIO_FEATURE_READ_PIXELS`     | 3.0      | —                                   | **1**     |
| `VIO_FEATURE_INSTANCED_DRAW`  | 3.1      | —                                   | **1**     |
| `VIO_FEATURE_RENDER_TARGET`   | 3.0      | —                                   | **1**     |
| `VIO_FEATURE_RENDER_TARGET_HDR` | 3.0    | `GL_ARB_texture_float`             | **1**     |
| `VIO_FEATURE_RENDER_TARGET_DEPTH` | 3.0  | —                                   | **1**     |
| `VIO_FEATURE_RENDER_TARGET_MSAA` | 3.0   | —                                   | **1**     |
| `VIO_FEATURE_CUBEMAP`         | 3.0      | —                                   | **1**     |
| `VIO_FEATURE_DEPTH_BIAS`      | 3.0      | —                                   | **1**     |
| `VIO_FEATURE_SCISSOR`         | 3.0      | —                                   | **1**     |
| `VIO_FEATURE_NATIVE_2D_BATCH` | —        | —                                   | **1** (immer, vio_2d_opengl.c) |
| `VIO_FEATURE_RAYTRACING`      | —        | nur via NV/EXT-Vendor-Ext           | 0         |
| `VIO_FEATURE_MULTIVIEW`       | —        | `GL_OVR_multiview2`                 | 0         |

**macOS-Hinweis:** Apple's Legacy-GL liefert maximal 4.1 Core. Compute /
Tessellation / DSA / Buffer-Storage / Texture-Storage > 4.2 sind dort
nie verfügbar; `gl_has_ext()` greift, falls Apple jemals den ARB-Pfad
nachgeliefert hat (aktuell nicht).

## Metal-Feature-Ladder

Gegenstück zur OpenGL-Leiter: `vio_metal_setup_context_native` probiert die Metal-Shading-Language-
Stufen **4.1 → 4.0 → 3.2 → 3.1 → 3.0 → 2.4 → 2.3 → 2.2 → 2.1 → 2.0** (ein Probe-Kernel je Stufe,
`MTLLanguageVersion` numerisch `(major << 16) | minor`, damit ältere SDKs bauen; das Maximum wird je
Prozess gecacht) und nimmt die erste, die das OS kompiliert. `vio_create(['msl_version' => 21])` bzw.
`VIO_METAL_MSL_VERSION=21` nageln eine niedrigere Stufe fest (nächste Stufe darunter, Boden 2.0) —
so läuft die ganze Suite auf einem neuen Mac auch gegen alte Stufen. **Alle** Shader des Kontexts
nutzen die Stufe: SPIRV-Cross-MSL der Grafik-Stages, Kernel der GS-Emulation, Tessellation (mindestens
2.1), Compute (vorher SPIRV-Cross-Default 1.2) und die handgeschriebenen 2D-Shader
(`metal_compile_options()`, `metal_msl_apply_target()`); auf iOS mit `SPVC_MSL_PLATFORM_IOS`.

`vio_mtl.caps` (`metal_detect_caps`) = Device-Unterstützung **und** Mindest-MSL. `vio_backend_info($ctx)`
(Vtable-Slot `describe`) legt Stufe, Maximum, Familien (`apple1`…`apple11`, `mac1/2`, `common1–3`,
`metal3/4`) und Caps offen:

| Cap | Mindest-MSL | Hardware / Abfrage | Nutzt heute |
|---|---|---|---|
| `tessellation` | 2.1 | jede (Kernel + `drawPatches`) | `VIO_FEATURE_TESSELLATION` |
| `layered_vertex` | — | Mac2 / Apple5 | `LAYERED_RENDER`, `VERTEX_LAYER`, `MULTI_VIEWPORT` |
| `quad_group` | 2.1 | Mac2 / Apple4 | `VIO_FEATURE_SUBGROUP_QUAD` |
| `simd_group` | 2.2 (`threads_per_simdgroup` im Fragment-Shader) | Mac2 / Apple7 | `VIO_FEATURE_SUBGROUP` |
| `barycentrics` | 2.2 | `supportsShaderBarycentricCoordinates` | `VIO_FEATURE_BARYCENTRICS` |
| `vertex_amplification` | 2.2 | `supportsVertexAmplificationCount:2` | — |
| `argument_buffers_tier2` | — | `argumentBuffersSupport` | — |
| `raytracing` / `function_pointers` | 2.3 | `supportsRaytracing` / `supportsFunctionPointers` | `VIO_FEATURE_RAY_QUERY` (mit `raytracing_from_render`) |
| `raytracing_from_render` | 2.4 | `supportsRaytracingFromRender` | `VIO_FEATURE_RAY_QUERY` |
| `mesh_shaders` | 3.0 | Metal3 + (Apple7 / Mac2) | — |
| `atomic64` | 3.1 | Apple9 | — (`VIO_FEATURE_ATOMIC64` bleibt 0: nur min/max, SPIRV-Cross blockt) |
| `tensors` | 4.0 | Metal4 | — |
| `bindless` | 3.0 | Metal3 + `argument_buffers_tier2` | `VIO_FEATURE_BINDLESS` |
| `rasterization_rate_map`, `bc_texture_compression`, `unified_memory` | — | Device-Abfragen | BC: `TEXTURE_COMPRESSION_BC` |
| `texture_swizzle` | — | Mac2 / Apple | `VIO_FEATURE_TEXTURE_SWIZZLE`; ohne: R8-Coverage (Font-Atlas, R8-Texturen) als RGBA8 (255,255,255,R) |
| `renderless_pass` | — | Mac2 / Apple | ohne: Tessellations-Capture-Pass mit 1×1-Dummy-Farbanhang |
| `msaa_array` | — | Apple7 (Mac2 kann es, die Radeon Pro 5500M verliert aber die Samples einer Scheibe beim Wiederöffnen) | ohne: Cube-/Array-MSAA mit je einem 2DMultisample-Paar pro Layer |
| `binary_archive` | — | Mac2 / Apple3 **und** Probe: Archiv schreiben, neu laden, `FailOnBinaryArchiveMiss` (UHD 630 verfehlt nach dem Neuladen alles) | `shader_cache` (MTLBinaryArchive); ohne: kein Pipeline-Archiv |
| `half_arithmetic` | — | Probe (2048 + 1 in `half` und `half2`) | `VIO_FEATURE_SHADER_FLOAT16` |

Auf dem M5 (macOS 27, Metal 4) ist das Maximum 4.1, alle Caps 1. Die lokale Suite ist auf 4.1, 3.0, 2.1
und 2.0 für Metal grün (Tests 150/151 fahren jede Stufe). Neue Metal-Features hängen ihr Flag an eine Cap,
nicht an `@available` im Feature-Code.

**Mac1-only-GPUs** (das „Apple Paravirtual device“ in macOS-VMs, etwa auf den Intel-macOS-Runnern
von GitHub): keine Mac2-/Apple-Familie, die Metal-Validierung bricht dort bei Swizzle,
attachment-losen Passes und `2DMultisampleArray` mit einer Assertion ab. Die Caps darüber wählen dann
einen Ersatzweg statt ein Feature abzuschalten. `VIO_METAL_GPU_FAMILY=mac1` (gelesen bei
`vio_create`) behandelt jedes Device als Mac1-only – so laufen die Ersatzwege auf jedem Mac
(Test 291 vergleicht sie mit dem Device-Pfad; die ganze Suite lässt sich so fahren).
`vio_create(['adapter' => …])` bzw. `VIO_METAL_ADAPTER=Intel|AMD` wählt auf Macs mit zwei GPUs das
Device (Test 282), sonst `MTLCreateSystemDefaultDevice`. Befunde auf echter Intel-Mac-Hardware (i9-MacBook-Pro,
UHD 630 / Radeon Pro 5500M): beide rechnen `half` mit 32 Bit (`SHADER_FLOAT16` = 0); der UHD-630-Blit
(`generateMipmapsForTexture`) lässt bei Texturen unter 8 Texel Breite die 1 Texel breiten Stufen leer – solche
Texturen bekommen ihre Mips beim Hochladen per CPU-Box-Filter; der UHD 630 verwirft ein MSAA-Resolve in eine
Cube-Textur (auch über eine 2DArray-Sicht) – MSAA-Cubes liegen deshalb in einem 6-Scheiben-2DArray, die Cube ist
eine Sicht darauf. Textur-IDs der 2D-Registry tragen die Kontext-Epoche: ein Objekt eines zerstörten Kontexts
gibt beim späten Freigeben nicht mehr die Textur des nächsten Kontexts frei (Text im zweiten Kontext war leer).

## Konventionen

- **Sprache**: Code und Kommentare auf Englisch. Kommunikation auf Deutsch.
- **Funktionsnamen**: `vio_` Prefix für alle PHP-Funktionen.
- **Konstanten**: `VIO_` Prefix, SCREAMING_CASE.
- **Zend-Objekte**: `vio_*_object` Struct, `Z_VIO_*_P()` Accessor-Macro.
- **Bedingte Kompilierung**: `#ifdef HAVE_GLFW`, `HAVE_VULKAN`, `HAVE_METAL`, `HAVE_D3D11`, `HAVE_D3D12`, `HAVE_IOS`, `HAVE_FFMPEG`, `HAVE_GLSLANG`, `HAVE_SPIRV_CROSS`, `HAVE_HARFBUZZ`
- **Tests**: PHPT-Format, `tests/<thema>/NNN_name.phpt` (Nummern fortlaufend über alle Ordner, nächste freie: 337 (335 Outline kleiner Radien, 329 Audit Bilddekoder, 326 Audit D3D12-Pipeline-State, 327 Pipeline nach Unterbrechungen, 325 ein Kontext je Backend, 317 Audio-Play-Optionen null, 318–322 gepackte Zeichenliste, 323 Instanzpuffer, 324 Konstanten-Slices, 316 D3D12: Konstanten bleiben im Anteil des Frames, 315 verzögerte Antwort mit Cookie, 314 verzögerte Webview-Antworten, 312 Freigabe-Slots, 313 RT-Bindung hält den Buffer, 109 Geometry-Stage, 110 Tessellation, 111 Bind-Tabelle, 112 Blend je Attachment, 113 Stencil, 114 uint16-Indices, 115 GPU-Zeit, 116 Shader-Cache, 117 Frame-Latenz, 118 HDR10, 119 Shader Model 6, 120 Indirect Draw, 121 Texture-Arrays/BC/KTX2, 122 Variable Rate Shading, 123 Vulkan-3D-Konventionen, 124 MRT-Formate + Textur-Mips, 125 Compute-Buffer: beschreibbare data-Buffer, Slot-Rebind, Update mit Offset, 126 Async-Compute: Params je Dispatch, 127 Text-Bitmap über VioFontFace, 128 Währungs-Glyphen im Font-Atlas, 129 Fenstergröße-Round-Trip, 130 gepackte Uniforms, 131 Input-Injection über den OS-Eventpfad, 132 virtuelle Gamepads, 133 Input-Record/Replay, 134 Replay verwirft OS-Input, 135 GS/Tess auf allen Draw-Pfaden + Cache, 136 Layered Render-Targets, 137 Layered Rendering, 138 mehrere Viewports, 139 GS-Instancing + Adjacency, 140 HLSL-Stage-Override, 141 Vergleichs-Sampler, 142 RT-Rebind behält Inhalt, 143 GS mit `gl_in`/`gl_InvocationID`, 144 Tessellations-Konventionen, 145 Mipmaps im Frame, 146 Uniform-Array-Elemente, 147 Stencil in Layered/depth_only-RTs, 148 point_mode + Fractional-Isolines, 149 Subgroup-Operationen, 150 Metal-Versionsleiter, 151 Rendering je MSL-Stufe, 152 Quad-Operationen, 153 Barycentrics, 154 64-Bit-Atomics, 155 Float16, 156 Draw-Parameter, 157 Compute-Derivate, 158 Multiview, 159 Shading-Rate pro Primitiv, 160 Shading-Rate-Bild, 161 Bindless, 162 Mesh-Shader, 163 Ray Query, 164 Raytracing-Pipeline, 165 Sampler Feedback, 166 Work Graphs, 167 kooperative Matrizen, 169 `vio_submit_batch`-Parität, 170 Shader Model festlegen, 171 nativ/emuliert je Feature, 172 benannte GPU-Zeitmarken, 173 Pipeline über die Frame-Grenze, 174 Input-Layout aus dem Mesh, 175 Uniform-Buffer für Grafik-Shader, 176 Bindless-Slot freigeben, 177 Bindless-Sampler-Varianten, 178 Bindless-Cubes/-Arrays, 179 Bindless in Compute, 180 getrennte Texturen/Sampler, 181 Draw-Parameter unter SM 6.8, 182 Multiview per Instancing, 183 Multiview mit GS/Tess, 184 `vio_backend_info` auf allen Backends, 185 `vio_adapters`, 186 Scoring für `auto`, 187 Kalibrierlauf, 188 Readback des neuesten Frames, 189 Glyph-Atlas bei Bedarf, 190 KTX2-Cubemaps/-3D, 191 ASTC, 192 Vertikaltext, 193 Tiefen-Mips, 194 MSAA-MRT, 195 MSAA-Cube/-Array, 196 MSAA-Depth-only, 197 Texturen in Mesh-/Task-Stages, 198 Tess-Varyings, 199 TLAS-Update, 200 RT-Gruppen + Records, 201 RT-Texturen, 202 Trace im Frame, 203 Fragment-Storage, 204 Sampler-Feedback aus GLSL, 205 Lücken der Geometry-Stage, 206 Pass-Wechsel / Vulkan-Kern, 212 Audit-Gate Plattformschicht, 213 Win32-Plattform, 214 X11-Plattform, 215 Wayland-Plattform, 216 Long Vectors, 217 RT-Wechsel ohne Unbind, 218 Float16-Sonderwerte, 219 SER, 220 Opacity Micromaps, 221 D3D12-Capture mitten im Frame, 222 MRT mit 8 Attachments, 223 Tiefe eines Farb-Targets, 224 Raw-Readback, 225 RT als Storage-Image, 226 Upscaler ohne Laufzeit, 227 FSR-3.1-Konvergenz, 228 Upscaler-Lebenszyklus, 229 DLSS ohne Laufzeit, 230/231/233 DLSS-Konvergenz/-Lebenszyklus/-Preset (jetzt im Repo php-vio-dlss), 232 Vulkan: kein Sampler auf einem Anhang des offenen Passes, 234 Upscaler-Plugin fehlt, 235 Plugin-ABI abgelehnt, 236 Test-Plugin Ende zu Ende, 237 viele Compute-Dispatches pro Frame, 238 viele Mipmap-Erzeugungen pro Frame, 246 Audit-Gate miniaudio-Namensraum, 247 Stub-Parität + Keypad-Konstanten, 250 viele `vio_update_buffer` pro Frame, 251 HDR-Komposit, 252 Micromap-Baker, 253 Freigabe im laufenden Frame, 254 Upscaler-Vorbereitung auf dem Worker, 255 UTF-8-Pfade der Upscaler, 256 ausdrückliches Präsentieren, 257 Sampler-Aufteilung, 258 Clear im Frame merkt keine Farbe, 259 Cubemap auf beliebiger Unit, 260 Sampler-Units wie GL, 261 `vio_wait_events`/`vio_wake`, 262 Fenster-Ereignisse, 263 Fenster-Details, 264 URL öffnen / Datei zeigen, 265 Datei-Drop, 266 Dialoge, 267 Menüs, 268 Benachrichtigungen/Fortschritt/Portal, 269 Tray, 270 IME-Komposition, 271 mehrere Fenster, 272 Unterfenster, 273 Barrierefreiheit, 274 Cocoa ohne Akzent-Wähler beim Halten, 275 Instanzpuffer je Gerät, 276 RT-Anlegen im Frame, 277 Textur-Units nach den Grenzen des Backends, 278 Uniform-Blöcke über den alten Grenzen, 279 Storage-Buffer in Mesh-/Task-Stages, 280 anisotroper Bindless-Sampler, 281 Bindless in Mesh-Pipelines, 282 `adapter`-Option, 283 Storage-vec4-Arrays auf D3D-Hardware, 284 SDF-Font, 285 Buffer + 13 Sampler (Metal-Tabellen), 286 D3D12-SRV-Deskriptoren: Freigabe und volle Frames, 287 Texturtabelle bei Indirect- und Storage-Draws, 292–299 System-Webview, 300 lose Uniforms je Stage, 301 D3D12: Sampler-Tabellen großer Shader je Frame dedupliziert, 302 keine Schrift, 303 RT-Textur-Slots, 304 Schrift-'em_size', 305 auf offenen Branches, 306 Shader Model 6.10, 307 Tiefe als Storage-Image, 308 `vio_mesh` aus Roh-Strings, 309 sRGB-Texturen, 310 VioMesh-Puffer auf D3D), headless OpenGL für GPU-Tests (`../skipif_gl.inc`), Backend-spezifische Tests skippen sauber wenn das Backend fehlt.
- **Audit-Gate**: `tests/core/070_audit_gate_no_gl_outside_backend.phpt` — kein `glXxx()`/`GL_*` außerhalb `src/backends/opengl/`.
- **Audit-Gate Plattform**: `tests/core/212_audit_gate_no_glfw_outside_platform.phpt` — kein `glfwXxx`/`GLFW_*` außerhalb
  `src/platform/glfw/`. Fenster, Input, Monitore, Gamepads, GL-Kontext und Vulkan-Surface laufen über die
  `vio_platform`-Vtable (`include/vio_platform.h`, `vio_plat()`); Backends holen HWND/NSWindow über `native_handle`.
  `vio_platform()` liefert den Namen der aktiven Plattform, `VIO_PLATFORM=<name>` erzwingt eine.
- **Win32-Plattform** (`src/platform/win32/vio_platform_win32.c`, WIN32-PLATFORM-PLAN Phase 1, Test 213): auf Windows
  Default vor GLFW. Eigene Fensterklasse + WndProc, DPI-Awareness Per-Monitor V2 (sichtbare Fenster skalieren mit
  dem Monitor wie `GLFW_SCALE_TO_MONITOR`, headless ist ein `WS_POPUP` in exakt der Pixelgröße), Tasten über GLFWs
  Scancode-Tabelle (Extended-Bit, AltGr-Fake-Ctrl, Shift-Release beider Seiten), Text mit Surrogatpaaren, Raw Input
  bei `VIO_CURSOR_DISABLED`, Vollbild über `ChangeDisplaySettingsExW`, Monitore primär zuerst, XInput zur Laufzeit
  geladen (GLFW-Konvention: Y oben = −1, Trigger −1..1). OpenGL über WGL: Dummy-Fenster für die ARB-Einstiege,
  Leiter 4.6 → 3.0 (Core ab 3.2), kombinierter Loader (`wglGetProcAddress`, GL 1.0/1.1 aus `opengl32.dll`); Kontexte
  unter 3.0 werden abgelehnt (ohne Grafiktreiber liefert Windows nur Microsofts GDI-GL 1.1 – das GL-Backend riefe
  fehlende Einstiege auf, `0xC0000409` auf der CI). Damit hängt das GL-Backend an `HAVE_OPENGL` statt `HAVE_GLFW`: ein
  Windows-Build ohne `--with-glfw` hat alle Backends (`config.w32` definiert `HAVE_OPENGL` immer).
- **X11-Plattform** (`src/platform/x11/vio_platform_x11.c`, A3, Test 214): auf Linux Default vor GLFW, gebaut wenn
  pkg-config `x11` und `xrandr` findet (`--with-x11`, Default an). Tasten über die XKB-Tastennamen (physische Lage,
  GLFWs Abbildung, Keysym-Fallback), Text über XIM/`Xutf8LookupString`, erkennbares Auto-Repeat, Buttons 4–7 als Räder,
  gegriffener und zurückgesetzter Zeiger bei `VIO_CURSOR_DISABLED`, Monitore/Modi über XRandR 1.3 (ohne: ein Monitor
  in Bildschirmgröße), Vollbild über `_NET_WM_STATE_FULLSCREEN` + XRandR-Moduswechsel, Gamepads über evdev
  (xpad-Konvention), Vulkan über `VK_KHR_xlib_surface`. GLX: `libGL.so.1` per `dlopen`, Leiter über
  `glXCreateContextAttribsARB`, Boden 3.0; ein eigener X-Error-Handler nimmt fehlgeschlagene Sprossen auf (Xlibs
  Standard-Handler beendet den Prozess). `vio_poll_events` macht vorher einen Round-Trip (`XSync`), sonst kamen per
  `XSendEvent` gesendete Ereignisse einen Poll zu spät. Mit X11 definiert `config.m4` `HAVE_OPENGL`.
- **Cocoa-Plattform** (`src/platform/cocoa/vio_platform_cocoa.m`, über den `.c`-Shim wie Metal, A3): auf macOS Default
  vor GLFW. NSWindow mit eigener View als First Responder, Tasten über die virtuellen Keycodes (GLFWs Tabelle),
  Modifier über `flagsChanged`, Text aus den Zeichen des Events (keine IME-Komposition), präzises Scrollen mit GLFWs
  Faktor 0,1, Zeiger-Deltas bei `VIO_CURSOR_DISABLED`; Größen in Punkten, Framebuffer in Pixeln, y ab oben. Monitore
  über NSScreen/CoreGraphics, Vollbild über ein randloses Fenster über der Menüleiste + `CGDisplaySetDisplayMode`,
  Gamepads über GameController, OpenGL über `NSOpenGLContext` (4.1 Core, dann 3.2 Core), Vulkan über
  `VK_EXT_metal_surface`. Die Frameworks (Cocoa, QuartzCore, IOKit, GameController schwach) hängen direkt am Modul –
  `PHP_ADD_FRAMEWORK` erreicht die phpize-Linkzeile nicht, AppKit kam früher über libglfw.
- **Wayland-Plattform** (`src/platform/wayland/vio_platform_wayland.c`, A3, Test 215): auf Linux vor X11, wenn
  `WAYLAND_DISPLAY` gesetzt ist (wie GLFW 3.4; `VIO_PLATFORM=x11` nimmt XWayland). xdg-shell-Toplevels, Server-Rahmen
  über xdg-decoration, Buffer-Scale aus den Outputs; Tasten über evdev-Keycodes, Text/Modifier/Wiederholrate über
  xkbcommon (Wiederholung clientseitig), gesperrter Zeiger + relative Bewegung bei `VIO_CURSOR_DISABLED`, Pfeil aus dem
  Cursor-Theme (wayland-cursor); Outputs als Monitore, Vollbild auf einem Output ohne Moduswechsel, keine
  Fensterpositionen (Wayland-Grenze, immer 0,0). OpenGL über EGL auf `wl_egl_window` (libEGL/libwayland-egl per `dlopen`,
  Leiter 4.6 → 3.0), Vulkan über `VK_KHR_wayland_surface`. Headless-Fenster swappen ohne Vsync (verborgene Surfaces
  bekommen keine Frame-Callbacks). `config.m4` erzeugt die Protokoll-Glue (xdg-shell, xdg-decoration, relative-pointer,
  pointer-constraints) mit `wayland-scanner` nach `gen/` (`--with-wayland`, Default an). Gamepads teilen sich X11 und
  Wayland über `src/platform/linux/vio_evdev_gamepad.h`. Die Linux-CI fährt die Suite zweimal: Xvfb (X11) und headless
  weston (Wayland, pixman).
- **Metal-Objekte in C-Structs**: als `CFBridgingRetain`'d `void *` halten, in den destroy-Hooks `CFRelease`n (ARC trackt keine Refs in C-Structs).
- **Commits**: Conventional Commits (`feat(scope):`, `fix(scope):`, …) — semantic-release leitet daraus Version + CHANGELOG ab.
- **2D Farben**: ARGB als uint32 (0xAARRGGBB), z.B. `0xFFFF0000` = rot, alpha=FF (`0xFF0000FF` ist deckendes Blau, `0x00FF00FF` unsichtbar).

## Pläne & Roadmap

Größere Umbauten werden vor der Umsetzung als `*-PLAN.md` im Wurzelverzeichnis
festgehalten (deutsch, phasiert, mit Audit-Gate-/Test-Kontrakt). Bestehende:

- **Temporale Hochskalierung (TAA → FSR 3.1 → DLSS)** – S0 (8 Attachments, `VIO_RT_DEPTH`, Raw-Readback,
  `'storage'`-Targets, Tests 222–225) und S3 (native Upscaler: Provider-Schicht `src/upscale/`, Vtable-Slots
  `upscaler_*`, FSR 3.1 auf D3D12 + Vulkan, `--with-ffx`, Tests 226–228) und S4 (DLSS Super Resolution über NGX als
  Plugin `vio_dlss.dll` hinter der Plugin-ABI `include/vio_upscale_plugin.h`, Adapter im privaten Repo `php-vio-dlss`,
  Provider-Render-Größe `vio_upscaler_render_size`, Modellwahl `'preset'`, Tests 229, 234–236 hier, DLSS-Tests im Plugin-Repo) umgesetzt.
  Offen: S1/S2 (Engine), S5 XeSS.
- `OPENGL-REFACTOR-PLAN.md` — ✅ implementiert. OpenGL als echtes Backend hinter
  der Vtable; erzwungen durch `tests/core/070_audit_gate_no_gl_outside_backend.phpt`
  (kein `glXxx()`/`GL_*` außerhalb `src/backends/opengl/`).
- **`D3D-VULKAN-GAP-PLAN.md` — ✅ Phasen 0–4 umgesetzt (2026-09-09), Phase 5 offen.**
  Ehrliche Feature-Flags, D3D12-Sampler-Heap, D3D11/D3D12-Render-Targets im Backend
  (Cube-RT, Mipmaps, Readback, MSAA auf D3D11 + GL), Anisotropie, Vulkan-Present-Mode,
  D3D12-Upload-Queue; Audit-Gate `099`. Phase 5 listet, was D3D/Vulkan nativ können und
  noch fehlt (Vulkan-3D-Entscheidung, D3D12-RT-MSAA + Stencil als PSO-State-PR, uint16,
  Timestamps, Indirect, Pipeline-Cache, DXC/SM6, HDR-Swapchain, VRS/Multiview).
- **`D3D12-MIPGEN-STALL-PLAN.md` — ✅ umgesetzt (Befund aus Code Rescue, 2026-10-03).**
  `vio_generate_mipmaps` im Frame zeichnet auf D3D12 in die offene Frame-Liste auf (Deskriptor-Ring
  `mipgen_heap`, danach `d3d12_restore_graphics_state_after_compute`), statt zweimal die GPU zu leeren:
  Repro 10,8 → 0,09 ms. Nebenbefunde: `GEOMETRY` auf D3D = 0 kam vom Vulkan SDK 1.3.296 der Windows-CI
  (jetzt 1.4.341), `name[i]` für Matrix-/Vektor-Arrays löst die Array-Schrittweite auf (Tests 145, 146).
- **D3D12-Compute-Deskriptoren mit Fence-Rückgabe (Befund aus PHPolygon v0.50.1, 2026-10-10).** Jeder Compute-Dispatch
  und `vio_trace_rays` nimmt sich einen freien Block (8 SRVs + 8 UAVs) aus `compute_srv_heap`
  (`d3d12_compute_alloc_block`). Ein in die Frame-Liste aufgezeichneter Block gehört dem Frame-Slot
  (`compute_block_owner`), bis `begin_frame` auf dessen Fence gewartet hat; synchrone Dispatches warten selbst und
  halten keinen. Ist keiner frei, verdoppelt sich der Heap (Start 64, Grenze 16384 Blöcke; der alte wird geparkt bzw.
  per Fence freigegeben, die Bindless-Tabelle wandert mit) – kein GPU-Wait pro Dispatch, an der Grenze einmal Flush.
  Vorher: Ring aus 16 Blöcken ohne Fence → ab 17 Dispatches/Frame fremde Puffer (Engine-GPU-Partikel ab ~5 Emittern),
  WARP verlor ab 36 Dispatches/Frame das Device (Test 237). Gemessen (Headless, 4096 Floats je Dispatch): RTX 2080
  12/36/64 Dispatches 0,24/0,37/0,50 ms pro Frame, unverändert gegenüber vorher; WARP linear ~0,035 ms je Dispatch
  (4/8 Dispatches wie vorher, die alten Werte ab 12 waren kaputt).
- **D3D12-Mipgen-Deskriptoren mit Fence-Rückgabe (2026-10-10, v2.32.2).** Compute-Heap und `mipgen_heap` teilen sich
  jetzt einen Allokator: `vio_d3d12_block_heap` (Header) mit `d3d12_block_heap_alloc/_release_slot/_create/_destroy`;
  `begin_frame` gibt nach dem Fence-Wait beider Blöcke frei (`d3d12_descriptor_blocks_release`). `vio_generate_mipmaps`,
  die Tiefen-Mip-Kette und der Depth-MSAA-Resolve nehmen je Aufruf einen Block (32 Deskriptoren) über
  `d3d12_mipgen_alloc_block` – vor dem Griff auf `cmd_list`, weil an der Wachstumsgrenze die offene Liste geflusht wird.
  Start 64, Verdopplung bis 8192 Blöcke. Vorher: 64-Block-Ring ohne Fence → ab dem 65. Aufruf im Frame (bzw. ~21
  pro Frame bei drei Frames im Flug) fremde Views, 32 von 96 Texturen alt, WARP verlor ab 48 Aufrufen/Frame das
  Device (Test 238). Gemessen (Headless, 256²-Texturen, Median): RTX 2080 21/48/96 Aufrufe 0,47–0,57/0,91–1,16/1,70–2,16 ms
  pro Frame, im Rauschen gleich wie vorher; WARP linear ~0,15 ms je Aufruf.
- **Sampler-Aufteilung, ausdrückliches Präsentieren, Clip-Z auf Metal (Anforderung aus Code Rescue, 2026-11-02).**
  (1) **Überholt seit 2.42 (SAMPLER-LIMITS-PLAN):** die feste Aufteilung gibt es nicht mehr, jede Unit sampelt normal oder vergleichend, die Zahl der Units kommt vom Backend (`vio_texture_units`); `vio_backend_info()['samplers']` meldet `total` = `regular` = `comparison`, `comparison_base` = 0, dazu `textures` und `sampler_states`. Damals: normale Sampler 0..11, Vergleichs-Sampler 12..15 (`VIO_SHADOW_SAMPLER_BASE`/`_END` in `vio_shader_reflect.h`;
  HLSL-Register, Sampler-Plan, Replay in `php_vio.c`, Vulkan-Bindings, D3D12-Sampler-Table + statische Sampler). 16 bleibt
  die Obergrenze, weil D3D11 und Metal je Stage nur 16 Sampler binden; `vio_backend_info()['samplers']` meldet `total`,
  `regular`, `comparison`, `comparison_base` (Vtable `shadow_sampler_base`). Test 257.
  (2) `vio_begin($ctx, ['present' => bool])`, `VIO_FEATURE_EXPLICIT_PRESENT` (von vio selbst, jedes Backend; Vtable
  `set_frame_present` vor `begin_frame`): `true` präsentiert auch mit gebundenem Target, `false` holt kein Swapchain-Bild,
  präsentiert nicht und kopiert nicht in den Headless-Capture (D3D11 kein Spiegel, D3D12 keine Rotation, Vulkan der
  Offscreen-Pfad, Metal ein Wegwerf-Ziel `discard_texture`, OpenGL zeichnet in den nie getauschten Fenster-Backbuffer
  statt in den Headless-FBO). Ohne Option bleibt die alte Regel (Target am Frame-Ende gebunden = kein Present; Vulkan:
  vor `vio_begin` gebunden = kein Present, einmal `E_DEPRECATED`). Ein nicht präsentierter Frame überspringt beim nächsten
  `begin_frame` das Warten auf das Frame-Latency-Objekt (D3D11/D3D12: es kam für ihn kein Signal, vorher 1 s Timeout).
  OpenGL bindet ein vor `vio_begin` gebundenes Target nach `begin_frame` neu (Vtable `bound_render_target`), statt es
  headless zu verlieren bzw. mitzulöschen. Test 256.
  (3) Clip-Z auf Metal wie D3D/Vulkan (siehe „Metal-3D-Pipeline“); `vio_backend_info()['conventions']` =
  `rt_origin_top`, `clip_z_remap` (Vtable), `depth_stored` = `'(ndc_z + 1) / 2'` – eine Engine braucht keine
  Umrechnung je Backend mehr. Test 123 prüft es.
- **Clear-Farbe nur außerhalb des Frames gemerkt (Befund aus Code Rescue, 2026-11-02).** `vio_clear` im Frame löscht sofort das
  gebundene Ziel und lässt die gemerkte Bildschirm-Farbe in Ruhe (D3D11/D3D12 taten das schon); Vulkan, OpenGL und Metal merkten auch
  den Clear eines Render-Targets, der nächste Frame löschte den Bildschirm dann damit. Test 258.
- **Freigabe im laufenden Frame (2026-10-30).** `d3d12_release_when_idle` ist der eine Weg für alles, was eine Kommandoliste noch
  referenzieren kann: im offenen Frame in den wachsenden Park-Speicher des Slots (`d3d12_park_object`, frei nach dessen Fence in `begin_frame`),
  sonst hinter die letzte Signalisierung (`d3d12_retire_object_later`), ohne Gerät sofort. Texturen, Cubemaps, Puffer, Render-Targets und
  Compute-Pipelines laufen darüber; `wait_for_gpu` half nie, weil die offene Liste noch nicht übergeben ist. Beschleunigungsstrukturen übergeben
  den Frame bis dahin und warten. Ein `VioTexture` / `VioCubemap`, das in ein Render-Target zeigt, hält es über `owner` am Leben: Die
  Pending-Bind-Tabelle hält die Textur über die letzte PHP-Referenz auf das Target hinaus, dessen Wrapper sonst schon frei wären (alle Backends).
  Vulkan schließt beim Freigeben des gebundenen Targets den Pass. Test 253.
- **D3D12-Buffer-Uploads über Ring + Batch (Befund aus Code Rescue, 2026-10-23).** `vio_update_buffer` auf einem
  DEFAULT-Heap-Buffer (Storage, Mesh-Daten) legte je Aufruf einen Committed-UPLOAD-Buffer an und übergab eine eigene Liste
  (RTX 2080: ~0,4–0,5 ms je Aufruf, GPU-Partikel-Emitter ~0,8 ms/Frame gegenüber 0,2 ms auf Vulkan). Jetzt: persistent
  gemappter UPLOAD-Ring (`uring`, 1 MiB, verdoppelt bis 64 MiB, Bytes zählen monoton, Spannen `{fence, end}` je
  Übergabe, Freigabe per Fence) und eine Batch-Liste (`ubatch_list`, 8 Allokatoren), in die die `CopyBufferRegion`s
  aufgezeichnet werden. Übergeben wird der Batch vor jedem `ExecuteCommandLists` (alle laufen über
  `d3d12_execute_lists`) und in `vio_d3d12_wait_for_gpu` – also vor der Frame-Liste, einem Sync-Dispatch, einem Readback,
  genau wie die alte Einzelübergabe. Überlappende Kopien in denselben Buffer trennt eine Transition COPY_DEST → COMMON.
  Kopien über 8 MiB nehmen weiter einen eigenen Staging-Buffer. `destroy_buffer` mit offener Kopie übergibt den Batch und
  gibt per Fence frei. Gemessen (`examples/bench_update_buffer.php`, Median, RTX 2080): 8 × 4 KiB/Frame 2,9–3,9 ms → 0,02 ms
  (2,8 µs/Aufruf, Vulkan 1,1 µs), 32 × 1 KiB 13,9 → 0,05 ms, 8 × 4 × 64 KiB 15,5 → 0,19 ms; WARP 8 × 4 KiB 1,2 → 0,008 ms.
  Test 250. Vulkan/Metal schreiben direkt in host-sichtbaren Speicher (kein Staging, kein Submit) – kein Muster dieser Art,
  aber ein Buffer, den ein noch laufender Frame liest, wird dort sofort überschrieben.
- **`SHADER-FEATURES-PLAN.md` — 📋 geplant (2026-10-06).** Shader-Model-6.0–6.9-Features und ihre
  Metal-/Vulkan-/GL-Gegenstücke als portable `VIO_FEATURE_*`: Phase 0 Infrastruktur (Metal-Leiter ✅,
  SM6-Branch, `describe` überall, SM-Pinning, Agility SDK), 1 Intrinsics (Subgroups, Quad, Barycentrics,
  Float16, Base Vertex, Atomic64, Compute-Derivate), 2 Multiview, 3 VRS Tier 2, 4 Bindless, 5 Mesh-Shader,
  6 Raytracing (Ray Query → Pipeline → SER/OMM), 7 Sampler Feedback, 8 Neural Shading, 9 Work Graphs.
- **Shader Model 6 (D3D12)**: das Profil ist das höchste 6.x, das das Device meldet
  (`CheckFeatureSupport(SHADER_MODEL)` von 6.9 abwärts) und DXC + dxil.dll noch kompilieren und
  signieren (`vio_dxc_highest_minor`, Probe-Compute-Shader). `d3d12_hlsl_target()` gibt SPIRV-Cross
  dasselbe Ziel (ab 60 Wave-Intrinsics, ab 62 templated `Load/Store<T>`), `d3d12_stage_supported`
  probt GS/HS/DS mit dem Compiler, der später kompiliert (DXC unter SM 6), Cache je Ziel. GLSL mit
  `GL_KHR_shader_subgroup` kompiliert glslang gegen Vulkan 1.1 / SPIR-V 1.3, `GL_EXT_ray_query` und die
  Raytracing-Stages gegen Vulkan 1.2 / SPIR-V 1.4, alles andere bleibt 1.0.
- **`AGILITY-1621-PLAN.md` — 🚧 Phasen 0–2 umgesetzt (2026-12-02).** Agility SDK 1.621.0, WARP 1.0.23, DXC 1.10;
  Shader Model 6.10 = `610` (Kodieren/Dekodieren nur über `d3d12_sm_encode` / `d3d12_sm_minor`, SPIRV-Cross-Ziel
  höchstens 69), Caps `uav_of_depth` und `variable_groupshared`. Phase 3: `'depth_only' + 'storage'` (`VIO_FEATURE_DEPTH_STORAGE`, Test 307); Hi-Z per Compute gemessen und verworfen
  (Grafik-Kette 0,04 ms bei 1080p auf der RTX 2080). Offen: LinAlg-Matrizen
  und `gl_SubgroupID` brauchen SPIRV-Cross. RTX 2080 mit Treiber 621.47: 6.9, 6.10 bisher nur auf WARP getestet.
- **`SM69-PLAN.md` — ✅ umgesetzt (2026-10-08).** Shader Model 6.9 komplett: Phase 0 CI-Beleg auf NuGet-WARP +
  Agility 1.619 + DXC 1.9 (`VIO_D3D_WARP`, `VIO_D3D12_AGILITY_SDK`, `VIO_DXC_DIR`), 1 16-Bit-Sonderwerte (218),
  2 Long Vectors (216, D3D12 über den HLSL-Compute-Override), 3 SER (219), 4 Opacity Micromaps (220). Nebenbefund:
  D3D12-RT-Wechsel ohne Unbind (217). Feature-Flags sind seitdem ein 128-Bit-Satz (`vio_feature_set`).
  Cooperative Vectors sind nicht in 6.9 – sie wandern in die SM-6.10-Linearalgebra (`SPIRV-CROSS-HLSL-COOPMAT-PLAN.md`).
- **`BACKEND-SELECTION-PLAN.md` — 📋 geplant (2026-10-07).** Die Stärken aller Backends bündeln, ohne
  mehrere APIs parallel zu betreiben: `describe` + Adapter-Scan (`vio_adapters`), Scoring für `auto`
  (`prefer` / `require`, Herstellerprofile), Kalibrierlauf mit Cache, Technik-Ketten je Effekt in PHPolygon,
  `native`/`emulated` in den Caps, Interop nur als Brücke (z. B. GPU-Encoding für `vio_recorder`).
- **`VULKAN-MODERN-PLAN.md` — ✅ umgesetzt (2026-10-08, A37 + A18).** Vulkan 1.2+/1.3-Kern: Timeline-Semaphore
  für alle Übergaben, Synchronization2-Barrieren, Dynamic Rendering statt Render-Pass-/Framebuffer-Objekten,
  darauf das Shading-Rate-Bild (Test 160 auf Vulkan, Test 206).
- **`DESKTOP-APP-PLAN.md` — ✅ Phasen 0–5 umgesetzt (2026-11-05).** Native Desktop-Anwendungen über `vio_platform`: 0 Event-Loop
  (`vio_wait_events`, `vio_wake`, Fenster-Ereignisse; Tests 261/262), 1 Cursor/Icon/Größengrenzen/Oben/Deckkraft, URL öffnen,
  Datei zeigen (Tests 263/264), 2a Datei-Drop, Datei-Dialoge, Message-Box (Tests 265/266), 2b Menüleiste und
  Kontextmenü (Test 267), 2c-1 D-Bus-Dienste unter Linux, Benachrichtigungen, Fortschritt (Test 268), 2c-2 Tray (Test 269),
  3 IME-Komposition auf Win32, Cocoa, X11 und Wayland (Test 270), 4 mehrere Fenster auf jedem Backend (`VioWindow`,
  Swapchain je Fenster über `create_swapchain`/`set_swapchain`; D3D12 trennt Frame-Slot und Back-Buffer, OpenGL rendert in
  ein FBO und blittet über einen geteilten Kontext; Test 271), Unterfenster (`'parent'`, `'modal'`; Test 272), 5 Barrierefreiheit über AccessKit unter Linux (AT-SPI), Windows (UIA) und macOS (NSAccessibility; Test 273).
  Offen: Linux aarch64 (kein AccessKit-Paket). Linux ohne Portal/Dienst → `false`; macOS als App-Bundle, CLI nur zur Entwicklung.
- **`WEBVIEW-PLAN.md` — 🚧 macOS und Linux umgesetzt (2026-11-06, Issue #120).** System-Webview für NativePHP-Apps ohne
  Electron: WKWebView bzw. WPE WebKit / WebKitGTK, Custom Scheme → PHP im selben Prozess, Brücke, Streaming, Cookie-Speicher,
  Redirects (Tests 292–299). Offen: Win32 (WebView2) – Anweisungen dafür in `WEBVIEW-PLAN.md` Abschnitt 5.
- `TEXT-SHAPING-PLAN.md` — HarfBuzz + SheenBidi (siehe „Text Shaping" oben).
- `VULKAN-2D-PLAN.md`, `v2-architecture.md`, `IMPLEMENTATION_PLAN.md` — Kontext.
- **`METAL-GEOMETRY-PLAN.md` — ✅ umgesetzt (2026-10-05).** Geometry-Stage auf Metal per Compute-
  Emulation (VS- und GS-Kernel aus SPIR-V-Umbau → SPIRV-Cross-GLSL → glslang, `vio_metal_kernel.h`,
  Durchreich-Vertex-Funktion); Tests 109/135/137–139/143 laufen auf Metal. Upstream-Alternativen
  (SPIRV-Cross #2654 / #2200, Mesh-Stage-basiert, Drafts mit Konflikten) sind nicht absehbar mergebar.
- **`METALGPU-REPLACEMENT-PLAN.md` — 🚧 Phasen 1–3 umgesetzt.** php-metal-gpu (`ext-metal`) und
  PHPolygons Standalone-`MetalRenderer3D` durch vio-Metal ersetzen. Phase 1 erweitert die
  vio-API auf allen Backends (Cubemap-Render-Target + `vio_generate_mipmaps`, `depth_write`/
  `color_mask`/Blend-Modi, `vio_read_render_target`, konsistente Headless-Größen,
  Pipeline-Destruktor); Phase 2 portiert die GPU-Environment-Cubemap nach `VioRenderer3D`;
  Phase 3 entfernt ext-metal aus PHPolygon; Phase 4 archiviert das Repo.
- **`API-ROADMAP.md` — 🚧 R1 MRT, R2 Storage-Images, R7 Dispatch-Geometrie + Async umgesetzt**
  (2.10-Paket, Tests 096–098); offen: R3 Stencil, R4 uint16-Indices/Texture-Arrays/
  Kompression, R5 GPU-Timestamps, R6 Indirect Draw, R8 Pipeline-Cache; gated:
  Mesh-Shader/Ray-Tracing/Upscaling. Immer für Metal+GL+D3D11+D3D12 gleichzeitig.
- Metal-3D-Pipeline: ✅ implementiert, Feature-Parität mit D3D11/D3D12 (siehe
  „Metal-3D-Pipeline" oben). PHPolygons Standalone-`MetalRenderer3D` (ext-metal /
  php-metal-gpu) ist damit auf macOS nicht mehr nötig. Vulkan-3D, -Cubemaps, -HDR/Depth/MSAA-RTs und echtes
  RT-MSAA auf OpenGL/D3D sind inzwischen umgesetzt (siehe Feature-Matrix).

### Verifikation / CI

- `.github/workflows/build.yml` — Tri-Platform Build+Test+Package (Linux
  x86_64/arm64, macOS arm64, Windows x64; PHP 8.5). Linux/macOS fahren die volle
  Test-Suite; Linux headless via **Xvfb + Mesa-Software-GL** (`LIBGL_ALWAYS_SOFTWARE=1`);
  Windows testet die D3D-Backends auf **WARP** – einmal auf dem System-WARP (SM 6.2, Untergrenze) und
  einmal die ganze Suite auf **NuGet-WARP 1.0.23 + Agility SDK 1.621.0 + DXC 1.10** (SM 6.10, FL 12.2, DXR 1.2, `VIO_REQUIRE_SM610=1`)
  mit `VIO_REQUIRE_*=d3d12` für alles, was dort gemeldet wird (Subgroups … Work Graphs, Long Vectors, SER, OMM).
- **Kein macOS x86_64** (seit 2026-12): der Job auf `macos-15-intel` ist entfernt, es gibt kein Intel-Mac-Binary mehr
  (Homebrew hat für Intel keine Bottles, der Lauf dauerte bis zu 3,5 h). Die Mac1-only-Ersatzwege bleiben im Code und
  laufen über `VIO_METAL_GPU_FAMILY=mac1` (Test 291).
- `.github/workflows/release.yml` — semantic-release auf `main`: ruft build.yml als
  Gate, taggt, schreibt CHANGELOG.md, triggert den Release-Build der Binaries.
- `configure.ac` erlaubt einen PHP-freien Autotools-Durchlauf, um die „kompiliert ohne
  jede Dependency"-Zusage von `config.m4` zu prüfen.

## Herd-Integration

Laravel Herd liefert PHP 8.2/8.4/8.5 (`~/Library/Application Support/Herd/bin/php{82,84,85}`),
das PATH-`php` ist ein Wrapper auf die aktive Version. Herd hat **kein phpize** — bauen
gegen die Homebrew-Formel mit identischer Modul-API und das `.so` dann in Herd einbinden:

| Herd | Modul-API | Homebrew-Formel |
|---|---|---|
| php85 (8.5.x) | 20250925 | `php` |
| php84 (8.4.x) | 20240924 | `php@8.4` |
| php82 (8.2.x) | 20220829 | `php@8.2` |

- Extension: `~/Library/Application Support/Herd/config/php/extensions/vio.so`
- Config: `~/Library/Application Support/Herd/config/php/{82,84,85}/php.ini` → `extension=vio.so`
- PHPolygon verlangt `php >= 8.5` → Ziel ist Herd `php85` + Homebrew `php`.

## D3D11 / D3D12 / Vulkan — Stand nach dem GAP-Plan (2026-09-09)

`D3D-VULKAN-GAP-PLAN.md` (Phasen 0–4 umgesetzt, Phase 5 = Folgearbeit). Was sich für
Aufrufer geändert hat:

- **Feature-Flags sind ehrlich**: Vulkan meldete damals `3D_PIPELINE/INSTANCED_DRAW/DEPTH_BIAS/
  TESSELLATION/GEOMETRY = 0` (heute alle 1, GEOMETRY/TESSELLATION nach Device-Feature),
  D3D11/D3D12 melden `TESSELLATION/GEOMETRY` nur 1, wenn das gelinkte SPIRV-Cross die Stage nach
  HLSL bringt (s. „Geometry- und Tessellation-Stages"), D3D12 `RENDER_TARGET_MSAA = 0` (PSO braucht `SampleDesc`, Phase 5),
  D3D12 `TEXTURE_SWIZZLE = 1`. `074` pinnt jetzt auch d3d11/d3d12/vulkan.
- **`auto` überspringt Backends ohne 3D-Pipeline**, wenn ein späterer Kandidat eine hat
  (Registry-Pass 0 verlangt den vollständigen 3D-Satz – MRT, Cube-Targets, Cubemaps, Texture-Arrays –,
  den Vulkan seit GAP-PHASE5 Block 10c meldet; Linux wählt damit wieder Vulkan vor OpenGL. Kann das
  gewählte Backend kein Device öffnen, versucht `vio_create('auto')` den nächsten Kandidaten). Test `100`.
- **Audit-Gate `099`** friert `strcmp(ctx->backend->name, …)` (66) und `#if HAVE_D3D11/
  D3D12/VULKAN` (46, seit `vio_gpu_info` über den Slot `gpu_info` läuft) in `php_vio.c` ein — neue Backend-Fähigkeiten gehen über Vtable-Slots.
  Render-Target-Erstellung/-Bind/-Unbind/-Readback und Cubemap-Upload für D3D11/D3D12
  liegen jetzt in `src/backends/d3d1x/` (`create_render_target`, `bind_render_target`,
  `unbind_render_target`, `bind_render_target_face`, `render_target_cubemap`,
  `generate_mipmaps`, `read_render_target`, `upload_cubemap`, `update_texture`).
- **D3D12-Sampler**: `filter`/`wrap`/`anisotropy` einer Textur werden honoriert (vorher 8
  statische LINEAR/WRAP-Sampler). Root-Param [4] ist eine Sampler-Table s0–s11, gefüllt aus
  einem Kombi-Heap (`vio_d3d12_sampler_combo()`), Shadow-Comparison-Sampler blieben bis 2.41 statisch
  auf s12–s15 (bis 2.39: s0–s7 / s8–s11); seit 2.42 kommt auch der Vergleichs-Sampler aus dem Kombi-Heap, statische Sampler in Space 0 gibt es nicht mehr (SAMPLER-LIMITS-PLAN). Wer `pending_srvs` schreibt, nimmt `vio_d3d12_bind_srv_slot()`; wer Heaps
  bindet, nimmt `vio_d3d12_bind_graphics_heaps()`.
- **`vio_texture(['anisotropy' => 1..16])`** auf D3D11, D3D12, Vulkan (`samplerAnisotropy`
  wird aktiviert, wenn vorhanden), OpenGL (`GL_TEXTURE_MAX_ANISOTROPY`) und Metal
  (`MTLSamplerDescriptor.maxAnisotropy`, GAP-PHASE5 Block 11). `mipmaps => true` wird auf
  D3D12 umgesetzt (CPU-Kette beim Upload).
- **Cube-Render-Targets + `vio_generate_mipmaps`** auf D3D11 (`GenerateMips`) und D3D12
  (Compute-Downsample pro Level – SRV Level n, UAV Level n+1, bilineares `SampleLevel` =
  2×2-Box; Ressourcen mit Mip-Kette bekommen `ALLOW_UNORDERED_ACCESS`, wenn das Format
  typed UAV-Stores kann, sonst bleibt der CPU-Box-Filter; GAP-PHASE5 Block 11). `vio_read_render_target($rt,
  $face)` auf D3D11. `vio_texture_update` auf D3D12.
- **RT-MSAA** (`'samples' => N`) ist auf D3D11 (Resolve beim Unbind/Readback) und OpenGL
  (Multisample-Renderbuffer + Blit) implementiert; vorher ignorierten beide `samples`
  bei `RENDER_TARGET_MSAA = 1`. Seit A24 auch MRT, Cube/Array und Depth-only (siehe oben).
- **Vulkan `vsync: false`** wählt `IMMEDIATE` (Fallback MAILBOX → FIFO); `true` = FIFO.
- **Headless-Fenster sind undekoriert** und `vio_begin` resized D3D-Swapchains im
  Headless-Modus nicht mehr auf die Fenstergröße: vorher war ein 32×32-Headless-Backbuffer
  auf D3D11/D3D12/Vulkan 348 px breit (Windows-Mindestbreite dekorierter Fenster) und
  `vio_read_pixels` lieferte ab Zeile 1 die falschen Pixel — jeder D3D-Pixeltest mit
  kleinen Größen prüfte Müll. Jetzt sind alle Backends 1:1 (`strlen(read_pixels) == w*h*4`).
- **D3D12-Upload-Queue**: Textur-/Cubemap-/Buffer-Uploads und RT-Initial-Clears laufen
  über einen Allocator-Ring (3) + eine Upload-Command-List mit Fence-Signal statt
  `wait_for_gpu()` pro Ressource; Staging-Buffer werden in `begin_frame` per Fence
  freigegeben. Ordnung ist durch die eine DIRECT-Queue garantiert (Test `103`: mid-frame
  erzeugte/aktualisierte Texturen sind im selben Frame sichtbar). Statische Mesh-VB/IB
  liegen im DEFAULT-Heap. SRV-Tables starten aus einem vorgebauten Null-Block
  (1 `CopyDescriptorsSimple` statt 16 `CreateShaderResourceView`).
- **Vulkan**: persistenter Transient-Pool + Fence für Uploads/Dispatches. **D3D11**:
  `gpu_flush` yieldet statt zu spinnen. **FXC**: `OPTIMIZATION_LEVEL3` (Release).
- Debug: `VIO_DUMP_HLSL=1` druckt das transpilierte Grafik-HLSL (wie `VIO_DUMP_CS_HLSL`).
- **2D-Batch hält Referenzen** auf `VioFont`/`VioTexture` seiner Items (`vio_2d_item.owner`),
  ein Font darf also nach `vio_text` vor `vio_draw_2d` freigegeben werden (vorher Crash auf D3D).
- **`in mat4`-Vertex-Attribute** werden aus der Reflection auf 4 Locations expandiert
  (`vio_vertex_attrib.matrix_columns/matrix_column`); D3D-Input-Layouts nutzen die SPIRV-Cross-
  Semantik `TEXCOORD{loc}_{col}`. `vio_draw_instanced_from_buffer` bindet Uniforms wie `vio_draw`.
- **Gallery**: `examples/gallery.php [backend] [outdir] [scene,…]` rendert alle Feature-Pfade
  headless nach `docs/gallery/*.png` (README-Abschnitt „Gallery"). Auf D3D12 fehlt nur MSAA
  (dort auf D3D11 gerendert).

## Bekannte Einschränkungen

- **Native Upscaler (FSR 3.1, TEMPORAL-S3)**: nur D3D12 und Vulkan, nur mit Hardware-GPU – WARP nimmt Kontext und
  Dispatch an und stürzt beim Ausführen der FSR-Compute-Pässe ab, daher `supported = false` (headless:
  `'headless_hardware' => true`). Dispatch nur zwischen `vio_begin`/`vio_end`. Die FidelityFX-Laufzeit 3.1.4 selbst
  erzeugt je Dispatch eine Vulkan-Validation-Meldung (Shader deklariert `rw_luma_history` als `rgba8`, das SDK legt
  RGBA16F an) – vios Messenger filtert genau diese. FidelityFX liefert nur Windows-DLLs: `config.m4` hat `--with-ffx`
  opt-in, spc-Builds bleiben ohne.
- **DLSS (TEMPORAL-S4)**: nur D3D12/Vulkan, nur NVIDIA RTX, nur mit dem Plugin `vio_dlss.dll` (privates Repo, nie in
  php-vio oder dessen Releases; die CI kennt es nicht). Linux-Plugin (`libvio_dlss.so`, `libnvidia-ngx-dlss.so.*`-Suche)
  ist ungetestet; macOS/D3D11/GL haben kein DLSS. Die Projekt-ID muss wie eine zufällige GUID aussehen – der Treiber
  lehnt „sprechende“ IDs mit `invalid parameter` ab (Grund nennt `vio.dlss_project_id`). Die Vulkan-
  Synchronisations-Validierung meldet bei Reset-Frames WRITE_AFTER_WRITE-Hazards **innerhalb** von NGX
  (`vkCmdPipelineBarrier[nv.ngx.dlss.Evaluate]` → `vkCmdClearColorImage` auf `nv.ngx.dlss.resource`) – NVIDIA-intern,
  nicht von vio behebbar; die normale Validation ist sauber. `sharpness` ignoriert DLSS (seit 2.5.1 entfernt);
  `reactive` geht als „Bias Current Color Mask“ an NGX, `transparency` wird nicht benutzt.
- **Vulkan-3D** (GAP-PHASE5 Block 10a–10c) hat den vollständigen Satz: 3D-Pipeline, Instancing,
  Depth-Bias, Stencil, Vertex-Storage, Indirect Draw, HDR-/Depth-only-/MSAA-/Cube-Targets, MRT,
  Cubemaps, Mipmaps, Texture-Arrays/BC/KTX2 und Variable Rate Shading (wenn das Device
  `VK_KHR_fragment_shading_rate` hat) und die HDR10-Swapchain (Block 10d). Bekannt: Laufen D3D12-Debug-Layer
  und Vulkan-Validation mit HDR10-Swapchains nacheinander im selben Prozess (Test 118 im Debug-Harness),
  stirbt das Zerstören des zweiten Vulkan-HDR-Kontexts; ohne einen der beiden Layer läuft dieselbe Folge.
- **D3D12 RT-MSAA** (GAP-PHASE5 Block 1): jede `vio_d3d12_pipeline` hält ihre PSO-Beschreibung und
  baut beim Binden lazily die Variante für die Sample-Zahl des gebundenen Targets (2/4/8);
  die RT-Farbe liegt in multisampled Ressourcen, die Resolve-Ziele (SRV/Readback) werden beim
  Unbind per `ResolveSubresource` gefüllt. Kein `'samples'` auf der Pipeline nötig.
- **Input-Layout auf D3D/Vulkan/Metal** folgt dem Mesh-Layout (OPEN-ITEMS-PLAN A31, Test 174): `vio_mesh`
  merkt sich je Location den Byte-Offset (`vio_mesh_layout`, Schlüssel = Hash der Offsets), `php_vio.c`
  reicht ihn vor jedem Draw-Pfad über den Vtable-Slot `apply_mesh_layout` weiter, und die Backends wählen
  eine Variante je Layout (D3D11 Input-Layout, D3D12/Metal PSO-Variante, Vulkan Pipeline-Variante).
  Eingänge, die das Mesh nicht hat, behalten den dichten Offset; Meshes ohne `layout` laufen unverändert.
  Vorher lasen Meshes mit Lücken oder anderer Reihenfolge auf D3D **und Vulkan** falsche Offsets. Grenze:
  die emulierte Geometry-Stage auf Metal backt dichte Offsets in ihren Vertex-Kernel.
- `vio_mouse_position`/`vio_mouse_delta` teilen auf Windows durch den GLFW-Content-Scale
  (physische → logische Cursor-Pixel); im Headless-Modus ist der Scale 1 (injizierte
  Koordinaten sind logisch) — vorher schlug `026` auf jedem HiDPI-Windows-Host fehl.
- Metal: max. 8 PSO-Varianten (Zielformat × Mesh-Stride × Samples) pro Pipeline und 8
  2D-Varianten; Texturen sind `MTLStorageModeShared` (Apple Silicon); Geometry- und Tessellation-
  Stages laufen über Compute-Kernel (siehe „Metal-3D-Pipeline"). Grenzen der GS-Emulation (Warning
  bei `vio_shader`): GS hinter Tessellation (Metals Tessellator gibt die erzeugten Dreiecke nicht
  heraus, die Emulation bräuchte einen eigenen Tessellator), Struct-Varyings außerhalb von
  Interface-Blöcken. Seit A28 (Test 205) laufen Strip-Adjacency (Assembly nach GL-Tabelle 10.1),
  Texturen in VS/GS (die Kernel-Encoder binden sie nach Namen aus der Sampler-Map: Fragment, GS, VS),
  Interface-Blöcke (`vio_spirv_flatten_io_blocks` teilt sie vor dem Umbau je Member auf, auch im
  Fragment-Shader) und `gl_PrimitiveID` aus dem GS (Record-Slot 1.w → flaches `int` auf Location 30). Variable Rate Shading gibt es nicht: Metals Rasterization-Rate-Maps
  verkleinern das physische Target und lassen sich nicht transparent auf `vio_set_shading_rate` abbilden.
- `vio_clear`: vor `vio_begin` wird die Farbe gelatcht und beim Frame-Start angewendet; **im
  Frame cleart jedes Backend sofort** das gebundene Ziel (Swapchain oder RT) — OpenGL seit
  Phase 1 des Replacement-Plans wie D3D11/D3D12/Metal. Neue RTs starten mit Depth 1.0 /
  Farbe 0 (GL, Metal), damit „bind + draw ohne clear" depth-testet.
- **Uniforms auf OpenGL (SPIR-V-Pfad)**: `vio_spirv_to_glsl()` lässt SPIRV-Cross UBOs als plain
  uniforms emittieren, und glslang packt lose `uniform mat4 u_mvp;` eines `#version 450`-Shaders in
  `gl_DefaultUniformBlock` — beides wird zu **einem** struct-typisierten Uniform (`uniform Matrices _19;`),
  die GL-Namen lauten `_19.uProjection`. `opengl_set_uniform()` löst deshalb über
  `gl_uniform_location()` auf: exakter Treffer, sonst `<struct>.name`-Suffix-Match über die aktiven
  Uniforms (Array-Indizes werden gegen die `[0]`-Form normalisiert, `u_lights[2].pos` → exaktes
  Element), gecacht pro (Programm, Name), Cache-Einträge sterben mit `glDeleteProgram`. Vorher wurde
  **jedes** `vio_set_uniform` eines nicht-RAW-Shaders auf GL still verworfen (Test 108). Auf den cbuffer-Backends
  hält die Reflection ein Array von Skalaren/Vektoren/Matrizen als einen Eintrag mit Schrittweite
  (`vio_uniform_entry.stride`); `vio_uniform_lookup` löst `name[i]` daraus auf (Test 146). `vio_uniform_buffer`
  + `vio_bind_buffer` speisen benannte Uniform-Blöcke von Grafik-Shadern auf jedem Backend (OPEN-ITEMS-PLAN A32,
  Test 175): der Puffer hält eine CPU-Kopie, `vio_bind_buffer` merkt ihn je Binding (0–15), und vor jedem Draw
  übernimmt jeder Block den Inhalt des Puffers an seinem Binding (cbuffer-Backends: Kopie in den Stage-cbuffer;
  GL: Member einzeln über `set_uniform`, float/vecN/mat3/mat4/int samt Arrays). Ein gebundener Puffer gewinnt
  also gegen `vio_set_uniform` auf denselben Membern. Der erste UBO jeder Grafik-Stage liegt im HLSL auf `b0`,
  egal welches GLSL-Binding (vorher lehnte D3D12 `layout(binding = 1)` ab); nur der erste Block je Stage.
  Sampler-Unit ist auf D3D/Vulkan/Metal wie auf GL der Wert aus `vio_set_uniform('u_tex', unit)`, ohne Set das
  `layout(binding)` bzw. 0 (`vio_shader_object.sampler_unit`); beim Draw bekommt jeder Sampler die Textur seiner Unit
  (`vio_flush_pending_textures`), mehrere Sampler dürfen sich eine Unit teilen, eine Unit ohne Sampler bindet nichts (Test 260). Getrennte Texturen + Sampler in Set 0 (`texture(sampler2D(u_tex,
  u_smp), uv)`, Test 180): GL und Vulkan verschmelzen jedes Paar zu einem Sampler mit dem Namen der Textur
  (`vio_spvc_combine_separate`), D3D bindet die Textur über ihre Unit, Metal behält sie getrennt; in der
  Sampler-Liste stehen sie hinter den kombinierten Samplern (HLSL `t{sampled + j}`). Der Sampler-Zustand ist der
  der Textur, auf Metal linear/repeat. Neben der Bindless-Tabelle (Set 1) wird nicht verschmolzen.
- **Vergleichs-Sampling auf OpenGL**: Tiefentexturen tragen kein `GL_TEXTURE_COMPARE_MODE` (sie werden
  auch roh per `sampler2D` gelesen). Vor jedem 3D-Draw bindet das Backend stattdessen an jede Unit, die
  ein `sampler*Shadow` des aktuellen Programms liest, ein Sampler-Objekt mit `GL_COMPARE_REF_TO_TEXTURE`
  (LEQUAL, linear, Rand weiß) und löst es nach dem Draw wieder (`gl_shadow_begin/end`; Locations je
  Programm gecacht). Vorher war `sampler2DShadow` auf GL undefiniert und lieferte die rohe Tiefe.
  D3D11-Tiefen-Cubes (`vio_render_target_cubemap`) haben dafür einen eigenen Vergleichs-Sampler
  (`d3d11_sampler_cmp`). Test 141.
- **GL-Namen sind per Kontext** (`gl_generation` in jedem vio-Objekt, `vio_opengl_context_generation()`):
  ein VioShader/VioMesh/VioTexture/… aus Kontext 1 wird von PHP oft erst freigegeben, wenn
  Kontext 2 schon current ist (Neuzuweisung in einer Backend-Schleife, GC nach `vio_destroy`);
  die GL-Destruktoren löschen nur Namen der lebenden Generation, sonst wird der Kontext-2-
  Shader mit demselben Namen gekillt (zweiter OpenGL-Kontext rendert schwarz — Test 107).
  Tests, die über `['auto', …, 'opengl']` iterieren, deduplizieren per `vio_backend_name()`.
- **Headless-Größen** sind 1:1: `vio_framebuffer_size`/`vio_window_size` = Config-Größe,
  `vio_content_scale`/`vio_pixel_ratio` = 1 — unabhängig vom Retina-Faktor des versteckten
  GLFW-Fensters; Viewport/2D-Projektion in `vio_begin` folgen dem.
- Pipelines geben ihre Backend-Objekte im Free-Handler frei (`destroy_pipeline`; D3D12 parkt
  PSOs bis zum Fence des aufzeichnenden Frames).
- **Vulkan headless auf macOS (MoltenVK, Retina)** rendert in doppelter Größe; `vio_read_pixels` liefert nur
  das obere linke Viertel (bei Test 153 entdeckt; die CI fährt Vulkan nicht auf macOS). Pixel-Tests mit
  Vulkan lokal auf dem Mac deshalb nur mit symmetrischen/positionsunabhängigen Prüfungen bewerten.
- Vulkan braucht 1.3 oder 1.2 mit `VK_KHR_dynamic_rendering` + `VK_KHR_synchronization2` (VULKAN-MODERN-PLAN);
  ältere Treiber/Loader bekommen eine Warnung, `auto` nimmt dann das nächste Backend.
- Vulkan auf macOS braucht `VK_DRIVER_FILES=/usr/local/etc/vulkan/icd.d/MoltenVK_icd.json` + `DYLD_LIBRARY_PATH=/usr/local/lib` (SIP blockiert letzteres in Subprozessen). Auto-Auswahl vermeidet Vulkan auf macOS zugunsten von Metal.
- VideoToolbox-Encoder kann in headless fehlschlagen → Fallback auf libx264
- `php_vio.c` ist monolithisch (~9050 Zeilen) — alle PHP-Funktionen in einer Datei; Audit-Gate
  `099` hält die Zahl der Backend-Zweige darin auf dem heutigen Stand oder darunter.
- Ohne `--with-spirv-cross` kann Metal kein
  GLSL→MSL übersetzen und jeder Shader scheitert (Homebrew-Formel `spirv-cross` wie in der CI, oder lokal aus `.deps/` über `Makefile.macos`).
- SPIRV-Cross vor `vulkan-sdk-1.4.363.0` hat den Struct-Array-Stride-Bug im MSL-Backend
  (siehe Build); Test 094 schlägt dort auf Metal fehl. Seit Homebrew `spirv-cross` 1.4.363.0
  läuft 094 in der macOS-CI wieder mit (der frühere Skip `VIO_SKIP_SPIRV_CROSS_LAYOUT_TEST`
  und `deps-patches/` sind entfernt). Windows (Vulkan SDK 1.4.341.0) betrifft das nicht:
  094 prüft den Metal-Pfad.
- Text-Shaping braucht HarfBuzz (`--with-harfbuzz`); ohne es rendern Arabisch/
  Thai/Ligaturen nicht (`VIO_HAS_SHAPING == 0`, Legacy-Codepoint-Pfad). Der
  vcpkg-HarfBuzz (`harfbuzz[core,freetype]`) ist dynamisch — `harfbuzz.dll` +
  Abhängigkeiten (`freetype.dll`, `brotli*`, `bz2`, `libpng`, `zlib`) müssen zur
  Laufzeit neben `php.exe` liegen. Für ein self-contained `vio.dll` wäre
  `harfbuzz[core]:x64-windows-static-md` (ohne FreeType, statisch, /MD) die
  sauberere Deployment-Variante.
- Shaping: Vertikaltext (`'vertical' => true`) ohne weichen Umbruch und ohne seitlich gedrehte Latein-Läufe (alles aufrecht).
- **Tessellierte Isolines auf WARP**: Der Software-Rasterizer (vios Headless-D3D11/D3D12-Device und die
  Windows-CI) verliert die Linien-Primitive tessellierter Isolines – ein eigenständiges D3D11-Programm ohne vio
  zeichnet dort nichts, in vio kommen je Frame zufällig Linien an. Der Tessellator selbst stimmt (Punkt-Ausgabe
  liefert exakt Dichte × (Detail + 1) Punkte), gewöhnliche Linien auch. Auf Hardware (RTX 2080) zeichnen
  generiertes und handgeschriebenes HLSL korrekt und stabil. Test 144 prüft Isolines auf D3D deshalb nur über
  einen Fenster-Kontext auf D3D11 und D3D12 mit echtem Adapter (`vio_gpu_info()` ≠ „Microsoft Basic Render Driver“).
- **Ray Query auf lavapipe/aarch64**: Mesa 25.2 (Ubuntu 24.04, CI-Runner `ubuntu-24.04-arm`) stürzt im JIT-kompilierten
  BVH-Bau ab (Store über eine Adresse außerhalb des Puffers beim ersten `vkCmdBuildAccelerationStructuresKHR`); derselbe
  Code läuft auf x86_64 mit derselben Mesa-Version. vio meldet dort `VIO_FEATURE_RAY_QUERY = 0`
  (`VIO_VK_FORCE_RAY_QUERY=1` schaltet es zum Prüfen neuerer Mesa-Stände wieder ein); die Linux-CI verlangt Ray Query nur auf x86_64.
- **Tessellations-Domain-Ursprung**: Vulkan setzt `VK_TESSELLATION_DOMAIN_ORIGIN_LOWER_LEFT` (vorher oben links →
  umgekehrte Winding, GL-korrekte Patches verschwanden bei Backface-Culling). Metal nutzte die MSL-Option
  `tess_domain_origin_lower_left` plus Winding-Umkehr: das legte `outer[1]`/`outer[3]` von Quads auf die
  Gegenkante und cullte jedes Dreiecks-Patch – Metal braucht keins von beidem (Test 144 auf der macOS-CI).
- **Mesh-Shader**: Die Mesh-Stage belegt den Vertex-Slot des Shader-Objekts (Uniforms/Reflection wie ein
  Vertex-Shader; eine Task-Stage liest denselben Block: D3D12 über den GS-CBV-Slot der Mesh-Root-Signatur,
  Metal `setObjectBuffer`). SPIRV-Cross wendet auf `gl_MeshVerticesEXT[i].gl_Position` keinen Clip-Fixup an;
  `vio_mesh_fix_positions` schreibt jede Zuweisung um (Vulkan y-Flip + z, D3D12 nur z). Texturen in Mesh- und
  Task-Stage (A30, Test 197): Sampler-Map und Register wie bei den Extra-Stages; D3D12-Mesh-Root-Signatur mit
  SRV-/Sampler-Tabellen für AMPLIFICATION (GS-Slots) und MESH (HS-Slots), Vergleichs-Sampler für alle Stages,
  Storage-Buffer der Mesh-/Task-Stage in Register-Space 2: Bindings 0..3 behalten ihre GLSL-Nummer
  (t0..t3, Root-SRVs [3] und [22..24], in der Mesh-Variante für alle Stages sichtbar – Task und Mesh lesen
  denselben Buffer; Test 279; vorher nur ein Root-SRV, nur Mesh-sichtbar, Bindings nach Reihenfolge); Metal bindet per Name über
  `setMeshTexture`/`setObjectTexture`. MSL reserviert `quad` (u. a.) – eine GLSL-Funktion dieses Namens bricht den Metal-Compile.
- **`gl_PatchVerticesIn` auf OpenGL** mit SPIRV-Cross vor `vulkan-sdk-1.3.275` (Ubuntu 24.04: 1.3.268): das
  GLSL-Backend schreibt `gl_BuiltIn_14`; `vio_spirv_to_glsl` ersetzt es (`vio_glsl_fix_patch_vertices`).
