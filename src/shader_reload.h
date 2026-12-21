#pragma once
// Shader hot reload: edit a file under shaders/ while the viewer runs and see it on the next frame.
//
// ShaderReload wraps the NVRHI device. Every shader and pipeline made through device() is recorded.
// A watcher thread polls the shader sources; when one changes it rebuilds the prism_all_shaders target
// (the same dxc commands as the build, so no command lines are duplicated here). apply(), between
// frames, then compares each .dxil in the build directory with what it held before: shaders created
// from a changed file get its new bytecode in place, and every pipeline using them is rebuilt and
// swapped in place. Code keeping the old shader or pipeline handles draws with the new code without
// knowing. All or nothing: if any pipeline rejects the new bytecode (a changed binding signature,
// say), every shader goes back to its old bytecode and the frame carries on as before.
//
// Only shader code reloads. A change that needs new bindings, formats or C++ constants still needs a
// rebuild and restart.
//
// The same device builds pipelines on worker threads. While deferring (the renderer's constructor), a
// pipeline is handed out at once with no state object and built beside everything else; nothing may
// draw with it until building() is empty, and Renderer::draw shows the loading screen meanwhile.
// rebuild_pipelines builds every live one again the same way, keeping the old state objects in use
// until all are done. NVRHI's root signature cache is an unguarded map, so a pipeline whose signature
// may be new to it is made alone, and ones whose signature it already holds are made together.
#include <nvrhi/nvrhi.h>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace prism {

class ShaderReload {
public:
    struct Options {
        std::filesystem::path binaries;               // where the .dxil files are built
        std::vector<std::filesystem::path> sources;   // directories to watch; none for no watcher
        std::filesystem::path cmake;                  // `cmake --build <build> --config <config> --target <target>`
        std::filesystem::path build;
        std::string config,target;
    };
    struct Report {
        std::vector<std::string> files;   // .dxil files whose bytecode changed
        std::size_t shaders=0,pipelines=0;
        std::vector<std::string> errors;  // compiler errors, one per distinct line
        bool rejected=false;              // a pipeline refused the new bytecode; nothing changed
        double build_seconds=0,apply_ms=0;
    };
    ShaderReload(nvrhi::IDevice* device,Options options);
    ~ShaderReload();
    ShaderReload(const ShaderReload&)=delete;
    ShaderReload& operator=(const ShaderReload&)=delete;

    // The wrapped device. Everything reloadable must be created through it.
    nvrhi::IDevice* device() const;
    // Main thread, between frames. Applies a finished rebuild and prints what happened. `rescan`
    // compares the .dxil files without waiting for a rebuild (tests, or files built by hand).
    // Returns a report when there was something to apply.
    std::optional<Report> apply(bool rescan=false);
    // Compiled with source and build paths, and the source directory is still there.
    static std::optional<Options> development_options();

    struct Progress {std::size_t done=0,total=0;};
    struct Built {std::size_t pipelines=0,failed=0; double seconds=0; unsigned threads=0; bool rebuild=false;};
    // Main thread, around the pipelines to build on the workers.
    void defer_pipelines(bool on);
    // Any thread. While held the workers take no job. A pipeline the main thread makes itself (the interface's)
    // waits for every job in flight, each a compile of seconds on a first run, so those are made before the
    // workers start: with the workers running, the interface's eleven took 8 s and more (2026-12-17).
    void hold_build(bool on);
    // Draw thread, between frames. False when a build is already under way.
    bool rebuild_pipelines();
    // A build under way; any thread.
    std::optional<Progress> building() const;
    // Draw thread, between frames: swaps in a finished build and says what it was. With wait, waits for it.
    // A failed rebuild swaps nothing in.
    std::optional<Built> finish_build(bool wait);

private:
    struct Device;
    struct Watcher;
    nvrhi::RefCountPtr<Device> device_;
    std::unique_ptr<Watcher> watcher_;
};

}
