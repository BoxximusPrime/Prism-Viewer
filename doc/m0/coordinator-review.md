# M0 coordinator review — 2026-11-03

What this change does: Prism establishes an independent C++23 CMake build, runs a compiled HLSL shader through NVRHI/D3D12, and decodes a synthetic LLUDP terrain packet using Prism-owned code. The unchanged viewer codec is an opt-in fixture oracle only; it is absent from the production build.

Review type: independent review by the coordinating agent of the Terra implementation worker's changes. The coordinator also authored the performance evidence documents, so those documents received self-validation rather than an independent review. Expected load is the bounded M0 offline proof, not an authenticated viewer or a frame-critical live decoder.

Reviewed the complete application, parser, headers, shaders, CPU tests, reference generator/stubs, CMake targets and presets, dependency/source manifests and their connected reference behavior. Checked bounds before reads, decompression limits, endian/bit ordering, finite height handling, immutable transform tables, ownership/destruction order, GPU readback validation, and exclusion of legacy production code.

One failure path was corrected during review: a failed DXGI enumeration HRESULT other than `DXGI_ERROR_NOT_FOUND` could reach an invalid adapter dereference. It now fails explicitly before access. Packet tests were strengthened for nonzero offsets, no-ACK packets, every truncated prefix, wrong message/layer type, inconsistent length, oversized offsets, 255-byte and extended zero runs. The terrain oracle checks all 256 nonflat heights to an absolute tolerance of 0.0001.

No remaining blocking code finding at the stated scope. The compute probe verifies both direct and indirect dispatch after clearing the output, so the second result cannot pass merely by reusing the first output. Explicit state invalidation before rebinding follows an observed resource-state reuse requirement; this is not proof of a general NVRHI defect. Carry that behavior into M1 validation before growing the renderer.

Independent validation used a fresh build directory with no `FETCHCONTENT_SOURCE_DIR_*` overrides and the reference generator disabled:

```powershell
cmake -S . -B build/review -G "Visual Studio 17 2022" -A x64 -DBUILD_TESTING=ON -DPRISM_GRAPHICS_VALIDATION=OFF -DPRISM_BUILD_REFERENCE_FIXTURE=OFF
cmake --build build/review --config Release --parallel 2
ctest --test-dir build/review -C Release --output-on-failure -V
```

Result: 2/2 tests passed. GPU: RTX 5090; resource binding tier 3; shader-model query capped at 6.6 returned 6.6; direct heap indexing and enhanced barriers reported supported. Both dispatch readbacks returned `7 10 13 16`. MSVC 19.44.35219.0 and Windows SDK 10.0.26100.0 were selected. Test logs remain under `build/review/Testing/Temporary/LastTest.log`.

`dumpbin /dependents` on the independently built executable shows DXGI, D3D12, Windows and MSVC runtime DLLs. CMake/source inspection establishes that there is no static linkage of the legacy viewer or OpenGL renderer. All reference snapshot hashes were verified against the source manifest. The coordinator also verified the saved baseline artifact hashes, sample counts, unchanged start/end settings and fixed-Midday sky endpoints.

The worker separately ran the Release, graphics-validation and clean-fetch builds; its evidence report records those results. They are not described as coordinator-run validation.

Verdict: Ship the M0 foundation as work in progress. This does not close the milestone's controlled performance baseline or authorize a performance claim.

Not checked: live network/authentication, complete SL terrain/content compatibility, raster drawing/presentation, multi-frame retirement, avatar execution/scaling, matched performance, or other hardware. The single terrain fixture and compute probe are evidence only for their exercised paths.
