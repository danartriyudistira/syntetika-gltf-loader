# Test assets (not committed)

Model dan HDRI uji tidak disimpan di repository karena ukurannya besar.
Letakkan file berikut di folder ini untuk menjalankan pengujian:

| File | Sumber |
|---|---|
| `Box.glb` | https://github.com/KhronosGroup/glTF-Sample-Assets (Models/Box) |
| `DamagedHelmet.glb` | Khronos glTF-Sample-Assets (Models/DamagedHelmet) |
| `Fox.glb` | Khronos glTF-Sample-Assets (Models/Fox) |
| `BoomBox.glb` | Khronos glTF-Sample-Assets (Models/BoomBox) |
| `studio_small_03_1k.hdr` | https://polyhaven.com/a/studio_small_03 |
| `Triangle.gltf`, `NormalTest.gltf`, `normal_test.png`, `alpha_stripes.png`, `equirect_test.jpg` | dibuat lokal untuk pengujian shader |

`gltf_probe.exe` (target `gltf_probe`) bisa dipakai untuk memeriksa file glTF:

```
gltf_probe assets\DamagedHelmet.glb
```
