# RmlUi Win32 platform backend

These files are copied from the MIT-licensed RmlUi 6.3 revision `ba95ffe8bfb6370efb2cdcca927eaad4710c5413`. The [license](../licenses/RmlUi-MIT.txt) applies. Prism uses this backend for Win32 input, IME, and clipboard integration; its renderer is separate.

Original SHA-256 values:

```text
b9260f65a4bc606a2c8f0763b6bb04c9553341e802d415290fbd97aac3540140  RmlUi_Platform_Win32.cpp
adb0be92daa559ff852aae9a47806b4426992617df5eff9773d2d18661d9de60  RmlUi_Platform_Win32.h
16b807d985a379c1f4b695132478a99f4682057b8e3606b446037ad20c37b9df  RmlUi_Include_Windows.h
```

Local changes check UTF conversion results and lengths, use bounded movable clipboard memory with checked allocation/locking and termination, bound IME composition reads, and avoid redefining Windows macros. The source remains identifiable against the pinned upstream files.
