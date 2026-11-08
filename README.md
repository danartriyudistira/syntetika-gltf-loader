# FFGL Plugin Development — Catatan & Starter Project

Panduan ringkas sistem FFGL di Resolume Arena + dua plugin contoh yang sudah bisa di-build.

```
ffgl-plugins/
├─ CMakeLists.txt          # build semua plugin sekaligus
├─ ffgl.def                # export plugMain (wajib)
├─ external/ffgl/          # FFGL SDK (resolume/ffgl master) + GLEW
├─ third_party/
│  ├─ glm/                 # GLM 1.1.0 (header-only)
│  └─ tinygltf/            # tinygltf 2.9.7 + json.hpp + stb_image.h
├─ assets/                 # model uji (Box, Triangle, DamagedHelmet, Fox, BoomBox, NormalTest)
├─ plugins/
│  ├─ PulseWarp/           # contoh EFFECT  (BPM-synced radial warp)
│  ├─ MandalaGen/          # contoh SOURCE  (generator mandala, BPM-synced)
│  └─ GltfLoader/          # SOURCE 3D glTF/GLB (M1-M9: path, transform, parse, render, PBR, animation, HDRI)
└─ bin/                    # hasil build (DLL siap copy)
```

---

## 1. FFGL itu apa

FFGL (FreeFrame GL) adalah standar plugin video real-time berbasis OpenGL yang dipakai Resolume.
Satu file `.dll` = satu plugin, di-load oleh host (Arena/Wire) lewat satu fungsi export: **`plugMain`**.

Jenis plugin (`CFFGLPluginInfo` constructor, parameter `type`):

| Konstanta   | Jenis     | Muncul di Arena sebagai              |
|-------------|-----------|--------------------------------------|
| `FF_EFFECT` | Effect    | Effects (clip / layer / group / comp) |
| `FF_SOURCE` | Generator | Sources (clip source)                |
| `FF_MIXER`  | Mixer     | Blend mode / transition              |

Catatan penting:
- Effect **wajib** punya input texture (1 input). Source punya 0 input.
- Plugin di-load sekali saat aplikasi start. Setelah copy DLL baru, **restart Resolume**.
- Ukuran/format texture input dan output ditentukan host; plugin tidak mengatur resolusi komposisi.
- Origin texture FFGL adalah **kiri-bawah** (OpenGL). Jangan asumsikan kiri-atas.
- Setelah `ProcessOpenGL` selesai, GL state harus dikembalikan (gunakan helper `Scoped*Binding` dari SDK).

---

## 2. Arsitektur SDK

SDK Resolume punya dua lapis API:

### a. Lapis C lama — `CFFGLPlugin`
Kontrol penuh: `InitGL`, `ProcessOpenGL`, `DeInitGL`, `SetFloatParameter`, `GetFloatParameter`, `SetTextParameter`, dsb.
Contoh di repo SDK: `Add`, `AddSubtract`, `Gradients`, `Particles`, `Events`.

### b. Lapis C++ — `ffglqs` (quickstart)  ← dipakai project ini
Turunan `CFFGLPlugin` yang menyederhanakan pembuatan plugin berbasis fragment shader:

```cpp
class MyPlugin : public ffglqs::Effect   // atau ffglqs::Source
{
public:
    MyPlugin()
    {
        SetFragmentShader(R"( void main() { ... } )");   // body shader saja
        AddParam(ffglqs::ParamRange::Create("Amount", 0.5f, {0.0f, 1.0f}));
    }
};

static CFFGLPluginInfo PluginInfo =
    MyPlugin::CreatePlugin<MyPlugin>(ffglqs::PluginInfo("XXXX", "My Plugin"));
```

Yang otomatis ditangani `ffglqs`:
- Compile vertex + fragment shader (`#version 410 core`).
- Kirim semua parameter sebagai uniform (nama param = nama uniform).
- Kirim uniform bawaan host tiap frame.
- Teruskan `SetFloatParameter` / `GetFloatParameter` / display value ke param.
- Gambar fullscreen quad dengan `FFGLScreenQuad`.

### Uniform bawaan yang selalu tersedia

| Uniform       | Isi                                              |
|---------------|--------------------------------------------------|
| `time`        | detik sejak plugin di-load                       |
| `deltaTime`   | durasi frame sebelumnya (detik)                  |
| `frame`       | nomor frame                                      |
| `resolution`  | resolusi viewport (vec2, pixel)                  |
| `bpm`         | BPM komposisi                                    |
| `phase`       | bar phase 0..1 (sinkron BPM — ini kunci animasi) |
| `i_uv`        | koordinat UV 0..1                                |
| `inputTexture`| (effect saja) texture input, sampler unit 0      |
| `maxUV`       | (effect) UV maksimum texture input               |

`phase` naik 0→1 per bar dan reset tiap bar, jadi animasi otomatis tempo-synced tanpa
menghitung waktu sendiri. `time` untuk gerak bebas (drift), `phase` untuk gerak musikal.

---

## 3. Parameter

Semua param di `ffglqs` dibuat lewat `AddParam(...)`:

| Kelas / helper              | Tipe FFGL        | Tampilan di Resolume      |
|-----------------------------|------------------|---------------------------|
| `ParamRange::Create`        | `FF_TYPE_STANDARD` | slider (range bebas)    |
| `ParamRange::CreateInteger` | `FF_TYPE_INTEGER`  | slider integer          |
| `Param::Create(nama)`       | `FF_TYPE_STANDARD` | slider 0..1             |
| `ParamBool::Create`         | `FF_TYPE_BOOLEAN`  | toggle                  |
| `ParamTrigger::Create`      | `FF_TYPE_EVENT`    | tombol (one-shot)       |
| `ParamText::Create`         | `FF_TYPE_TEXT`     | text field              |
| `ParamOption::Create`       | opsi/element       | dropdown                |
| `ParamFFT::Create`          | `FF_USAGE_FFT`     | audio FFT (buffer)      |
| `AddRGBColorParam(nama)`    | 3 param R/G/B      | color picker RGB        |
| `AddHueColorParam(nama)`    | 4 param H/S/B/A    | color picker HSV        |

Aturan:
- **Nama parameter = nama uniform GLSL.** Jadi tanpa spasi, tanpa karakter aneh: `RingFreq`, `ColorSpeed`.
- Urutan `AddParam` = urutan index param (host menyimpan nilai berdasarkan index).
- Range ditentukan `ParamRange::Range(min, max)`; default value harus di dalam range.
- `ParamRange::CreateInteger` dipakai kalau mau nilai bulat (mis. jumlah segmen).
- Param FFT otomatis di-smoothing oleh `Audio` (attack/decay) di `ffglqs`.
- Plugin ID (`"XXXX"` di `PluginInfo`) **harus 4 karakter ASCII unik** antar plugin.
- Nama plugin praktis dibatasi ±16 karakter pada spec lama; jangan pakai nama panjang.

---

## 4. Lifecycle

```
LoadLibrary
  └─ plugMain(FF_INITIALISE, ...)          // sekali per library
       └─ instantiate plugin (constructor)  // sekali, DAFTARKAN param di sini
            └─ plugMain(FF_INSTANTIATE, ...) per instance/patch
                 ├─ InitGL(viewport)        // buat GL resource (shader, FBO, VBO)
                 ├─ ProcessOpenGL(...)      // tiap frame, render ke FBO host
                 └─ DeInitGL()              // hapus GL resource
```

Yang perlu diingat:
- Konstruktor: daftarkan parameter, set `SetMinInputs`/`SetMaxInputs` (sudah diurus `ffglqs`).
- `InitGL`: hanya boleh pakai GL — buat resource yang butuh context.
- `ProcessOpenGL`: render. **Jangan** buat/hapus resource berat di sini.
- `DeInitGL`: bebaskan semua GL resource.
- Host bisa membuat banyak instance plugin dalam satu proses (tiap clip = instance).

---

## 5. Build

Prasyarat Windows: Visual Studio 2022 (MSVC x64), CMake ≥ 3.20. GLEW sudah dibundel di SDK.

```powershell
cd "C:\Users\holut\OneDrive\Desktop\Syntetika FFGL"
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
# hasil: bin\PulseWarp.dll, bin\MandalaGen.dll
```

Proyek ini memakai:
- **Static CRT** (`/MT`) → DLL tidak butuh VC redist tertentu.
- **GLEW static** (`GLEW_STATIC`, `glew32s.lib`).
- Hanya dependensi `OPENGL32.dll` + `KERNEL32.dll` (sudah dicek via `dumpbin /dependents`).

Untuk menambah plugin baru:
1. Buat folder `plugins/NamaPlugin/NamaPlugin.cpp` (copy salah satu contoh).
2. Tambahkan `add_ffgl_plugin(NamaPlugin plugins/NamaPlugin/NamaPlugin.cpp)` di `CMakeLists.txt`.
3. Ganti ID 4 huruf dan nama di `PluginInfo`, rename class.

---

## 6. Install & test

Copy DLL ke folder plugin Resolume:

```
C:\Users\holut\OneDrive\Documents\Resolume Arena\Extra Effects
```

(Bisa juga folder lain yang didaftarkan di Preferences → FFGL Plugin Directories.)

Lalu **restart Resolume**:
- `MandalaGen` → tab **Sources** → "Mandala Gen"
- `PulseWarp` → daftar **Effects** → "Pulse Warp"

Debug:
- `FFGLLog::LogToHost("pesan")` → muncul di log Resolume (Help → Show Log).
- Kalau shader gagal compile, plugin gagal `InitGL` dan tidak muncul / hitam — cek log.
- RenderDoc bisa dipakai untuk capture frame; plugin muncul sebagai draw call di dalam proses Arena.
- Build Debug menghasilkan DLL besar; selalu test versi Release.

---

## 7. Jebakan umum

| Masalah | Penyebab / solusi |
|---|---|
| Plugin tidak muncul | DLL bukan x64, tidak export `plugMain`, nama/ID bentrok, Arena belum restart |
| Layar hitam di effect | Lupa bind `inputTexture`, atau `i_uv` di luar area (`maxUV` tidak dipakai) |
| Gambar terbalik | Origin FFGL kiri-bawah; jangan flip UV |
| Glitch setelah effect | GL state tidak dikembalikan — pakai `ScopedShaderBinding`, `Scoped2DTextureBinding`, dll. |
| Animasi tidak sync BPM | Pakai uniform `phase` / `bpm`, bukan `time` |
| Crash saat load | GL call di konstruktor (belum ada context), atau resource tidak dibebaskan di `DeInitGL` |
| Parameter tidak muncul | `AddParam` setelah `SetFragmentShader` boleh, tapi harus di konstruktor; nama param tidak valid GLSL |
| Nilai param aneh | `FF_TYPE_STANDARD` default di-clamp 0..1 oleh manager; set range eksplisit lewat `SetParamRange` (sudah otomatis di `ParamRange`) |

---

## 8. Contoh di project ini

### PulseWarp (effect)
- `Amount` 0..1 — kekuatan warp radial
- `Frequency` 1..20 — jumlah gelombang radial
- `Chroma` 0..1 — pemisahan warna radial
- `Tint` (RGB) — warna glow di puncak gelombang
- Animasi memakai `sin(r * Frequency * 2π - phase * 2π * 2)` → dua pulse per bar.

### MandalaGen (source)
- `Segments` 2..24 — jumlah lipatan kaleidoskop
- `RingFreq` 1..30 — kerapatan ring
- `Detail` 0..8 — distorsi sudut
- `Zoom` 0.2..3
- `Hue` 0..1, `ColorSpeed` 0..4 — cycling warna per bar (`phase`)
- Output punya alpha (`mask`), jadi bisa di-blend di layer.

Keduanya memakai `phase` sehingga langsung mengikuti BPM komposisi (120 BPM saat ini).

### GltfLoader (source) — Milestone 1
- Parameter `ModelPath` bertipe **FF_TYPE_FILE** (bukan TEXT) → Resolume menampilkan
  tombol pilih file dan menyimpan path di komposisi.
- `ffglqs` belum punya wrapper untuk FF_TYPE_FILE, jadi param didaftarkan lewat
  `SetFileParamInfo()` lalu dicerminkan ke vector `params` agar index uniform tetap sinkron.
- `SetTextParameter` / `GetTextParameter` / `GetParameterDisplay` di-override karena
  base class hanya mengenali `ParamText`.
- Path dinormalisasi (`file:///`, `%20`, path relatif) dan divalidasi (magic `glTF`
  untuk GLB, awal `{` untuk JSON glTF) sebelum dipakai.
- Ekstensi file param **tanpa titik**: `{ "gltf", "glb" }`. Dengan titik, Resolume
  menolak semua file meski daftar "Accepted" menampilkan `.gltf, .glb`.
- Output Milestone 1 adalah tampilan standby + status bar (kuning/merah/hijau);
  dirender ulang penuh di Milestone 4.

### Object transform (Milestone 1.5)
- Parameter: `PositionX/Y/Z`, `RotationX/Y/Z`, `Scale`, `Spin`, `Preview`.
  Nama internal tanpa spasi (harus identifier GLSL valid); label UI elegan
  lewat `SetParamDisplayName()` ("Position X", "Spin (turns/bar)", dst).
- `ModelMatrix = T * Ry * Rx * Rz * S` dibangun dengan GLM di `Update()`,
  plus `InvModelMatrix` untuk ray preview. Dikirim sebagai `mat4` memakai
  `glUniformMatrix4fv` karena `FFGLShader::Set` tidak punya overload mat4.
- `Spin` memakai `barPhase` (0..1 per bar) × 360° × nilai spin → rotasi
  sinkron BPM tanpa timer sendiri.
- Preview cube (analytic ray-box di fragment shader) memakai matriks yang sama,
  jadi Milestone 4 tinggal mengganti ray-box dengan mesh glTF tanpa mengubah
  pipeline transform.
- Jebakan yang sudah dilewati: parameter boolean otomatis dideklarasikan
  sebagai `uniform bool`, jadi jangan deklarasikan ulang di shader
  (duplicate declaration → shader gagal compile → output hitam).

### Parsing glTF (Milestone 2)
- `GltfModel.h/.cpp` = representasi CPU murni, tanpa OpenGL:
  `GltfScene` (meshes → primitives → vertices/indices, materials, drawItems,
  bounds) + `GltfModelLoader::Load(path, scene)`.
- `drawItems` sudah men-flatten node hierarchy: satu entry per primitive
  instance dengan matriks world (parent × local, dari `matrix` atau T/R/S).
  Mesh yang dipakai beberapa node otomatis ter-instance tanpa duplikasi data.
- Accessor dibaca manual: bufferView offset + byteStride + componentType
  (byte/ubyte/short/ushort/uint/float, plus `normalized`), jadi model dengan
  UV `UNSIGNED_SHORT` atau warna vertex `UNSIGNED_BYTE` tetap benar.
- Mode `TRIANGLE_STRIP` dan `TRIANGLE_FAN` dikonversi ke triangle list;
  triangle dengan index di luar range dibuang.
- Normal dihitung ulang (smooth, area-weighted) bila `NORMAL` tidak ada.
- NaN/tidaknya: semua akses buffer divalidasi ke ukuran buffer sebelum dibaca.
- Bounds world dihitung saat load (dipakai untuk auto-fit camera di M4).
- Gambar belum dimuat: `TINYGLTF_NO_STB_IMAGE` + image loader no-op, supaya
  model bertekstur (mis. DamagedHelmet) tetap bisa di-parse. Tekstur menyusul
  di Milestone 5.
- Parse hanya terjadi saat path berubah, hasilnya disimpan di `GltfScene`.
  Tidak ada parsing di render loop.

### Tool uji parser
```
cmake --build build --config Release --target gltf_probe
build\Release\gltf_probe.exe "assets\Box.glb" "assets\DamagedHelmet.glb" "assets\Fox.glb"
```
Mencetak jumlah mesh/primitive/vertex/triangle/material/node/animasi + bounds.

### Upload GPU & render 3D (Milestone 3 + 4)
- `GltfRenderer.h/.cpp`: primitives di-upload **sekali** saat path berubah
  (VAO + VBO interleaved + EBO uint32), bukan di render loop.
- Lookup `[mesh][primitive] → GPU primitive` supaya mesh yang dipakai
  beberapa node tidak ter-upload berkali-kali.
- Rendering memakai FBO internal (color RGBA8 + depth renderbuffer) karena
  FBO host belum tentu punya depth attachment:
  1. bind FBO sendiri, clear, depth test on, cull back face
  2. draw semua `drawItems` dengan `MVP = projection * view * nodeWorld * modelMatrix`
  3. composite texture FBO ke `pGL->HostFBO` lewat fullscreen quad
  4. restore seluruh GL state (FBO, viewport, depth/cull/blend/scissor, depth mask)
- Kamera auto-fit dari bounding sphere model; `CameraYaw/Pitch/Distance`
  mengatur orbit, `Exposure` + tone map Reinhard mencegah clipping putih.
- Normal matrix per draw: `transpose(inverse(mat3(world)))`, jadi skala
  non-uniform tetap benar.
- Material: baseColor + emissive + doubleSided (culling dimatikan per draw).
- Background transparan (alpha 0) supaya bisa di-blend di layer Arena.

Keterbatasan saat ini: tekstur material belum dimuat (M5), animasi & skinning
belum diputar (baru di-parse).

### Tekstur baseColor (Milestone 5)
- `stb_image.h` ditambahkan; `TINYGLTF_NO_STB_IMAGE` dan
  `TINYGLTF_NO_EXTERNAL_IMAGE` dilepas supaya tinygltf bisa decode gambar
  embedded (GLB) maupun file eksternal (.gltf + .png/.jpg).
- `GltfImage`: selalu dikonversi ke RGBA8 (1/2/3/4 channel dinormalisasi),
  jadi grayscale/alpha/dua-channel tetap aman.
- Material menyimpan `baseColorImage` (image index, bukan texture index) plus
  wrap mode dari sampler (repeat / clamp / mirror).
- `GltfRenderer` membuat satu GL texture per image: `GL_RGBA8`, mipmap,
  `LINEAR_MIPMAP_LINEAR`, upload **sekali** saat load.
- Shader mesh:
  - texture di unit **1** (unit 0 dipakai composite pass)
  - `pow(texel, 2.2)` untuk decode sRGB → linear
  - output akhir di-encode balik `pow(col, 1/2.2)` setelah tone map
  - `uHasTexture` memilih tekstur atau baseColorFactor saja
- Wrap mode di-set per draw dari sampler material, jadi satu image bisa
  dipakai beberapa material dengan setting berbeda.
- Belum: alpha blending, KHR_texture_transform, texCoord selain TEXCOORD_0.

### PBR: metallic/roughness, occlusion, emissive (Milestone 7)
- Material sekarang membawa `metallicRoughnessImage`, `occlusionImage` (+
  strength), `emissiveImage`, plus factor `metallic`, `roughness`, `emissive`.
- Pemetaan channel sesuai spec glTF: **G = roughness, B = metallic**,
  **R = occlusion**, emissive RGB.
- Shader diganti dari Lambert ke PBR Cook-Torrance: GGX NDF, Smith
  geometry, Fresnel Schlick, dua lampu analitik (key + fill).
- Karena belum ada IBL, environment didekati secara prosedural: gradien
  sky/ground + sun spot pada vektor refleksi, dipadukan dengan Fresnel
  environment untuk logam.
- Color space: baseColor & emissive map di-decode sRGB (`pow 2.2`);
  normal/metalRough/occlusion tetap linear. Output tetap tone map Reinhard +
  encode gamma.
- Texture unit: 0 composite, 1 baseColor, 2 normal, 3 metalRough,
  4 occlusion, 5 emissive. Semua unit dilepas kembali setelah pass.
- Hasil: DamagedHelmet tampil sebagai logam rusak dengan AO dan refleksi,
  BoomBox tampil sebagai boombox metalik dengan label PLAY.
- Belum: IBL sebenarnya (HDRI), alpha blending, KHR_texture_transform,
  texCoord selain TEXCOORD_0.

### Animasi skeletal (Milestone 8)
- Data: `GltfNode` (TRS default + parent + matrix), `GltfSkin` (joint list +
  inverse bind), `GltfAnimation` (channel per node/path dengan times + values
  yang sudah di-decode saat load).
- Vertex: `uvec4 joints` + `vec4 weights` (dinormalisasi), VBO attribute 5
  (`glVertexAttribIPointer`) dan 6.
- Pose dihitung per frame di `UpdatePose()`:
  1. salin TRS default tiap node
  2. override dari channel animasi (lerp / slerp / step) pada waktu saat ini
  3. world = parentWorld × local, memakai urutan `nodeOrder` (parent dulu)
  4. palette skin = `inverse(nodeWorld) × jointWorld × inverseBind`
- Palette dikirim sebagai `uniform mat4 uJoints[96]` (di-clamp 96 joint) dan
  shader melakukan skinning posisi/normal/tangent dengan 4 bobot.
- Playback: parameter `Animation Clip` (0 = off, 1..16 = indeks animasi;
  ParamRange integer) dan `Animation Speed` (0..3). Waktu dihitung dari
  `steady_clock` di ProcessOpenGL (karena base class tidak dipanggil di jalur
  3D), di-wrap dengan `fmod(duration)`.
- Interpolasi CUBICSPLINE saat ini diperlakukan sebagai LINEAR (mengambil
  nilai tengah keyframe). STEP didukung.
- Belum: blend antar animasi, morph target, animasi material, retargeting.

### IBL / HDRI environment (Milestone 9)
- File param kedua: `HdriPath` (FF_TYPE_FILE, ekstensi `hdr`), dipisah dari
  `ModelPath`; override text/display menangani kedua index.
- Loading: `stbi_loadf` → RGB float → `GL_RGB16F` + mipmap penuh
  (`LINEAR_MIPMAP_LINEAR`, wrap S repeat, T clamp). Upload terjadi sekali saat
  path berubah, di ProcessOpenGL (butuh context).
- Sampling di shader: proyeksi equirect `u = atan(z,x)/2π + 0.5`,
  `v = acos(y)/π`.
  - Diffuse IBL: sampel pada LOD maksimum (≈ area average).
  - Specular IBL: sampel pada `roughness × maxLod` + aproksimasi
    `EnvBRDFApprox` (Karis) untuk F0/roughness/NdotV.
  - Occlusion mengalikan hasil ambient.
- Background: shader terpisah merender quad fullscreen; arah sinar
  direkonstruksi dari `uCamRight/uCamUp/uCamForward/uTanHalfFov/uAspect`,
  lalu di-tone map + gamma. Diaktifkan oleh `Show HDRI Background`.
- Parameter: `IBL Intensity` (0..3, default 1) berlaku untuk ambient dan
  background.
- Tanpa HDRI, plugin tetap memakai environment prosedural (sky/ground).
- Belum: prefilter GGX khusus/irradiance convolution (sekarang aproksimasi
  mip), format `.exr`.

### Rotasi environment (Milestone 10)
- Parameter `Environment Rotation` (-180..180°, default 0).
- Rotasi diterapkan pada vektor arah **sebelum** proyeksi equirect, di
  `EnvSample()` pada shader mesh **dan** shader background, jadi refleksi
  material dan latar HDRI selalu konsisten.
- Berguna untuk mengarahkan sumber cahaya/refleksi tanpa memutar model atau
  kamera.
- Verifikasi: rotasi 0° → 90° mengubah **19.977 / 22.600 piksel (88%)**,
  rata-rata selisih 203 — background dan pantulan logam ikut berputar.

### Slider material & alpha (Milestone 11)
- Slider global (berlaku ke semua material, berupa multiplier):
  - `Roughness` 0..2 (default 1)
  - `Metallic` 0..2 (default 1)
  - `Opacity` 0..1 (default 1)
  - `Emission` 0..8 (default 1)
  - `Alpha Cutoff` 0..1 (default 0.5)
  - `Alpha Mode`: Opaque / Alpha Test / Blend (default **Alpha Test**)
- Base Color tidak diubah (tetap dari material glTF).
- Alpha Map eksternal (file param ketiga, `png/jpg/jpeg/tga/bmp`): decode di
  worker thread, upload `GL_R8` + mipmap ke texture unit 7, dikalikan ke
  alpha global. Dipakai dengan `TEXCOORD_0`.
- Alpha dihitung: `baseColorFactor.a × baseColorTex.a × Opacity × AlphaMap`.
  - Alpha Test: fragmen di bawah cutoff di-discard (depth tetap on, tanpa
    sorting).
  - Blend: `SRC_ALPHA / ONE_MINUS_SRC_ALPHA`, depth write tetap on agar fade
    tidak menembus permukaan dalam model.
- Verifikasi: roughness 0↔2 = 5.805 px berubah (avg 15,6); metallic 0↔2 =
  9.224 px (avg 62,7); emission 1↔8 membuat aksen BoomBox menyala; opacity
  0.35 membuat Fox memudar; alpha map garis membuat Fox berlubang garis.

### Perbaikan bug (hasil analisa ulang)
- **Opacity tidak berefek di mode Alpha Test** (sebelumnya alpha dipaksa 1
  setelah discard). Sekarang alpha hasil test tetap diteruskan ke output,
  sehingga host bisa mem-fade seluruh source tanpa harus pindah ke Blend.
- **Hasil async usang bisa masuk setelah path dibatalkan/diisi path invalid.**
  Generation sekarang dinaikkan juga saat path dikosongkan atau gagal
  divalidasi, jadi model HDRI/alpha map lama tidak muncul lagi.
- **State leak `GL_UNPACK_ALIGNMENT`**: setelah upload tekstur/HDRI/alpha map
  nilainya dikembalikan ke 4 (default GL).
- **Worker tidak hidup lagi bila host memanggil InitGL ulang setelah
  DeInitGL.** InitGL sekarang memulai ulang worker bila thread sudah berhenti.
- Verifikasi: Opacity 0.3 dengan mode Alpha Test membuat Fox memudar
  (bukan hilang total); request Helmet yang dibatalkan dengan path invalid
  tidak menampilkan model (kembali ke tampilan standby).

### Environment tanpa HDR (Milestone 12)
- `Environment Map` (param internal `HdriPath`) sekarang menerima
  `.hdr`, `.jpg`, `.jpeg`, `.png`, `.bmp`, `.tga`.
- `.hdr` tetap `stbi_loadf` (float). LDR dibaca `stbi_load` 8-bit lalu
  dikonversi **sRGB→linear di worker thread** sebelum upload.
- Gambar >4096 px sisi terpanjang otomatis di-downsample (box) di worker,
  sehingga VRAM dan waktu upload tetap terkendali.
- Parameter baru `Env Mode`:
  - **Auto** (default): pakai file environment bila sudah siap, jika tidak
    memakai prosedural.
  - **Procedural**: selalu gradien sky/ground + sun spot.
  - **Off**: tanpa ambient/refleksi (direct light saja).
- `Environment Rotation` berlaku untuk file **dan** prosedural.
- Background (`Show Environment Background`) juga mendukung prosedural,
  bukan hanya file.
- Verifikasi: JPG equirect tampil sebagai background + refleksi; rotasi 0→30°
  menggeser pola/refleksi (2.316/22.600 px, avg 7); Auto vs Procedural 99,7%
  piksel berubah; Auto vs Off 99,8% (jauh lebih gelap).

### Optimasi performa (Paket 1)
- **Shader/FBO tidak lagi dibuat ulang saat ganti model.** `Release()` dipecah
  menjadi `ReleaseScene()` (VAO/VBO/EBO/tekstur + cache pose) dan `Release()`
  (semua, termasuk shader/quad/FBO). `Upload()` hanya memanggil
  `ReleaseScene()`, jadi `EnsureShaders()` dan FBO dipakai ulang.
- **Pose statis di-cache sekali saat upload.** Kalau `Animation Clip = 0`,
  `UpdatePose()` tidak dipanggil tiap frame; `poseIsStatic` menjaga cache.
  Animasi aktif tetap update per frame.
- **Buffer pose prealokasi**: translasi/rotasi/scale/local/world dan palette
  skin sekarang member vector yang hanya tumbuh saat jumlah node berubah
  (flat array + offset), tidak ada alokasi heap per frame.
- **CPU copy dibebaskan setelah upload**: `scene.images[].rgba` dan
  `mesh.primitives[].vertices/indices` di-`swap` keluar setelah data masuk
  GPU. Metadata node/skin/animasi tetap disimpan (kecil) untuk pose.
- Efek: hilang recompile shader 10–50 ms tiap ganti model, hitch per frame
  dari malloc hilang, RAM turun sekitar setengah untuk model bertekstur besar.
- Verifikasi: 4 kali ganti model beruntun (Helmet → Fox → BoomBox → Helmet)
  semua render benar; model statis menghasilkan frame identik; animasi Fox
  tetap berjalan.
- Belum di paket ini: async loading, texture quality/render scale, sharing
  resource antar instance (paket berikutnya).

### Optimasi performa (Paket 2: async loading + streamed upload)
- **Parsing & decoding pindah ke worker thread** (`std::thread`, mutex +
  condition_variable): glTF parse, decode gambar, dan decode HDRI `.hdr`
  (`stbi_loadf`) semuanya di luar GL thread. Tidak ada GL call di worker.
- **Generation counter** membuang hasil yang sudah usang saat user cepat
  berganti model; hasil terbaru selalu menang.
- **Upload GPU ber-budget**: `BeginUpload()` menyiapkan rencana (tekstur +
  primitive), `StepUpload()` mengerjakan maksimal **4 ms per frame**, lalu
  `FinishUpload()` menukar resource secara atomik. Model lama tetap tampil
  sampai model baru siap (tidak ada layar hitam).
- `renderer.CancelUpload()` membatalkan upload parsial saat path diganti.
- HDRI juga async: pixel dibaca di worker, upload tekstur hanya satu kali di
  frame berikutnya.
- Shader/quad/FBO tetap dipakai ulang; `FinishUpload()` hanya mengganti
  VAO/VBO/EBO/tekstur.
- Efek: tidak ada lagi hitch 20–100 ms saat ganti model/HDRI; frame time
  tetap terjaga, dengan konsekuensi model baru muncul 2–5 frame kemudian.
- Verifikasi: ganti cepat Fox → BoomBox → Helmet (request berturut-turut)
  hanya model terakhir yang dipakai; HDRI 1.7 MB tampil tanpa freeze; animasi
  Fox tetap jalan.
- Sisa paket berikutnya: texture quality, render scale, sharing resource
  antar instance.

### Optimasi performa (Paket 3: texture quality + render scale)
- **Texture Quality** (dropdown Full/Half/Quarter): gambar di-downsample
  dengan box filter **di worker thread** saat parsing, jadi upload tetap
  ringan dan tidak menambah hitch. Faktor 1×/2×/4× per sisi.
  - Full: 2048² per gambar → ±112 MB VRAM untuk Helmet (5 gambar + mip).
  - Half: 1024² → ±28 MB.
  - Quarter: 512² → ±7 MB.
- Mengubah quality memicu **reload asinkron** otomatis (model lama tetap
  tampil sampai tekstur baru siap).
- **Render Scale** 0.25–1.0: scene 3D dirender ke FBO berukuran
  `viewport × scale`, lalu di-upscale linear saat composite ke frame host.
  Fill-rate turun kuadratik (0.5× = 25% piksel). Aspect ratio tetap.
  FBO texture dipaksa `GL_LINEAR` agar upscale halus.
- Verifikasi:
  - `gltf_probe` dengan `GLTF_DOWNSAMPLE=2`: gambar Helmet menjadi
    512×512 (statistik warna tetap).
  - Full vs Quarter di Arena: 2.996/22.600 piksel berubah (13%), detail
    kecil (tulisan di visor) lebih lembut.
  - Render Scale 1.0 → 0.5: 3.449/22.600 piksel berubah (15%), framing
    dan aspect tetap benar.
- Sisa: sharing resource antar instance (model sama di banyak clip).

### Optimasi performa (Paket 4: resource sharing antar instance)
- Registry proses-wide: `key = path absolut + "#" + textureQuality` →
  `weak_ptr<GltfSharedScene>`.
- Scene GPU (`VAO/VBO/EBO`, tekstur, lookup, bounds) disimpan di
  `GltfSharedScene` dan dipegang `shared_ptr` oleh tiap instance. Instance
  kedua dengan model+kualitas sama **melewati seluruh upload** (`BeginUpload`
  mendeteksi cache, `StepUpload` langsung selesai, `FinishUpload` attach).
- Ownership: registry hanya `weak_ptr`, jadi scene hidup selama masih ada
  instance. Saat instance terakhir melepas, custom deleter menghapus tekstur
  dan buffer GL (dipanggil dari Clean/Release saat context aktif).
- Pose (`drawWorld`, palette skin) tetap per instance karena animasi dan
  waktu bisa berbeda; yang dibagi hanya geometri + tekstur.
- Verifikasi:
  - Dua layer memakai Helmet yang sama → dua model tampil, hanya satu upload.
  - Eject salah satu layer → layer lain tetap render (refcount benar).
  - Trigger ulang → model langsung muncul (cache hit, tanpa upload).
  - Restart Arena → tidak ada crash saat registry dibersihkan.
- Catatan: sharing mengasumsikan satu GL context untuk seluruh proses
  (kondisi normal di Arena). Jika host membuat context baru, resource lama
  harus dianggap tidak valid.

### Normal mapping (Milestone 6)
- `GltfVertex` menyimpan `vec4 tangent` (xyz + handedness w); VBO attribute
  location 4.
- TANGENT diambil dari glTF bila ada (VEC3/VEC4). Jika tidak ada atau nol,
  tangent dihitung dari posisi + UV per triangle; fallback frame ortogonal
  untuk UV degenerate.
- Material menyimpan `normalImage` dan `normalScale` dari `normalTexture`.
- Shader membentuk TBN per fragment:
  `N' = normalize(mat3(T,B,N) * ((tex*2-1) * scale))`, `B = cross(N,T) * sign`.
- Normal map di-bind ke texture unit 2 dan **tidak** di-decode sRGB (data
  linear), berbeda dari baseColor di unit 1.
- Parameter `Normal Map Strength` (0..2, default 1) mengalikan `normalScale`
  material.
- Catatan uji: normal map DamagedHelmet dan BoomBox ber-kontras rendah, jadi
  efeknya halus. Asset `NormalTest.gltf` + `normal_test.png` (garis kontras
  tinggi) dipakai untuk memverifikasi normal mapping terlihat jelas.
- Bug yang ditemukan: `InspectFile` menolak `.gltf` yang diawali UTF-8 BOM.
  Sekarang BOM dilewati sebelum cek karakter `{`.

---

## 9. Referensi

- SDK: https://github.com/resolume/ffgl (branch master = FFGL 2.2+)
- Wiki: https://github.com/resolume/ffgl/wiki
- Contoh lain: https://github.com/flyingrub/ffgl/tree/more/
- Spec FreeFrameGL: `external/ffgl/lib/ffgl/FFGL.h` (komentar lengkap tiap fungsi)
