# Lighting integration - 2026-10-23

## Result

Committed the lighting snapshot as `4505a57053e` (204 source/test/document files) and fast-forwarded main in E:/BoxxyViewer from db28461692d. No merge conflicts. No remote push. The lighting worktree and branch remain available, including ignored historical experiment patches, images, raw captures and build artifacts. Earlier relative output/.logs links in sprint reports should be opened against E:/BoxxyViewer-Lighting; those artifacts were not copied into Git or deleted.

## Existing main changes preserved

Seven main files already had Pose Studio/Poser Link edits. They were saved as stash `a108f939025709eec50cef93cde05beb961bb61a`, merged separately, then restored uncommitted. Six source/test files match the saved content exactly after line-ending normalization; the FEATURES.md edit matches the original added/removed lines and coexists with lighting entries. Git normalized line endings in four files. The stash is retained as a backup; an independent patch and verification JSON are under output/lighting-merge-2026-10-23/.

Automatic approval review rejected directory-wide staging as potentially including unrelated work. The safer accepted action staged only the explicit 204-path reviewed inventory; no build/runtime/credential files were committed. Three trailing blank lines were removed before committing. The rejection is resolved and no approval remains pending.

## Verification

Main CMake cache points to E:/BoxxyViewer/indra; no worktree build cache or compiled objects were copied. Release build passed using cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2. Canonical executable: E:/BoxxyViewer/build-vc170-64/newview/Release/secondlife-bin.exe. SHA-256: `4ea7e819572e9adcc71a1c9cccf594b0b458bfe3e8da38caf8ddd4cc8f210b9e`. The build includes the separately preserved local Pose Studio/Poser Link edits.

Focused main-checkout tests pass: shadow storage, receiver-benefit estimator, bounded resolve projection, Pose Studio and Poser Link. Preferences/settings/XUI staging checks also pass; all 33 changed shader files byte-match the main Release staging directory. [Results](../../output/lighting-merge-2026-10-23/tests.json), [local-change preservation](../../output/lighting-merge-2026-10-23/preservation.json), [build log](../../output/lighting-merge-2026-10-23/build.log).

No new viewer launch/live performance run is part of this merge check. Prior in-world acceptance belongs to the lighting builds recorded in the earlier reports. Caching remains off; the larger FPS objective, UI/other-device validation and P6/P7 extensions remain open.
