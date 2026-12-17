# Prism

A Second Life viewer written from scratch in C++23 on Direct3D 12.

[**Website**](https://boxximusprime.github.io/Prism-Viewer/) · [**Releases**](https://github.com/BoxximusPrime/Prism-Viewer/releases) · [Feature status](FEATURES.md) · [Viewer guide](doc/viewer-guide.md)

> [!NOTE]
> Prism is an early, experimental build. Expect rough edges.

## Rendering

| Area | Features |
|---|---|
| **Drawing** | GPU-driven indexed-indirect drawing with GPU and occlusion culling; legacy and PBR materials on Second Life's lighting model |
| **Shadows** | Cascaded sun shadows with soft (PCSS) filtering, up to 8 shadowed projectors, contact shadows |
| **Lighting** | Reflection probes, screen-space global illumination and reflections, auto exposure, HDR display output |
| **Avatars** | Skin subsurface scattering, strand-based hair shading, body physics, impostors for distant crowds |
| **Water & sky** | FFT ocean normals, refraction, reflections and shorelines; region skies and day cycles |
| **Image quality** | Temporal antialiasing, NVIDIA DLSS / DLAA, AMD FSR or DLSS frame generation, motion blur |

Beyond rendering: chat, IMs, voice, inventory, outfits, photo mode, pose studio, particles and more. See [FEATURES.md](FEATURES.md).

## Requirements

- Windows 10 or 11, 64-bit
- A Direct3D 12 GPU (feature level 12.0). DLSS needs an NVIDIA RTX card.

## Building

Needs Visual Studio 2022 and CMake. Dependencies are fetched on first configure.

```powershell
build.bat
run.bat
```

`stage.bat` lays out a self-contained viewer in `build\stage\Prism`. [doc/release.md](doc/release.md) covers packaging a release.

## Documentation

- [Viewer guide](doc/viewer-guide.md): controls, settings and command-line options
- [Keybindings](doc/keybindings.md)
- [`doc/`](doc): design notes for each system

## License

Prism is licensed under the [Mozilla Public License 2.0](LICENSE). Third-party libraries and data keep their own licenses, listed in [`third_party/licenses`](third_party/licenses).
