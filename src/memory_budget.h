#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace prism::memory {
enum class Pool : unsigned { mesh, texture, encoded, animation, material, legacy, pipeline, codec, upload, world, ui, capture, count };
inline constexpr unsigned pool_count=unsigned(Pool::count);
// commit_available is what Windows reports against its commit limit as it stands: RAM plus the page
// files at their present size. A page file that may still grow raises that limit when it is reached,
// so commit_growth, what the page files can grow by, is headroom too. Without it a machine on
// Windows' default page file settings (4 GB allocated, 190 GB allowed) was held to the 4 GB: 20 GB of
// RAM and 25 GB of video memory free, and textures in view given up for commit (2026-11-15).
struct Host {
    std::uint64_t physical=0, available=0, commit_available=0, commit_growth=0;
    std::uint64_t commit_headroom() const {return commit_available>UINT64_MAX-commit_growth ? UINT64_MAX : commit_available+commit_growth;}
};
// One configured page file. maximum is its configured limit, or 0 when Windows manages its size:
// then it may reach three times RAM (4 GiB at least) and no more than an eighth of its volume.
struct PageFile { std::uint64_t maximum=0, volume=0, volume_free=0; };
// What the page files can still grow by from their present total, leaving each volume disk_reserve free.
inline constexpr std::uint64_t disk_reserve=std::uint64_t(8)<<30;
std::uint64_t page_file_growth(std::uint64_t physical,std::uint64_t current,const PageFile* files,std::size_t count);
struct Status {
    Host host;
    std::uint64_t managed=0, budget=0;
    std::array<std::uint64_t,pool_count> pools{};
};
// Credit managed allocations so filling a cache does not reduce its own target.
// Physical and commit headroom both constrain the shared process allowance.
std::uint64_t target(Host,std::uint64_t managed);
std::array<std::uint64_t,pool_count> partition(std::uint64_t bytes);
Status status();
void refresh();
// Stress testing (Dev > RAM limit / VRAM limit, --ram-limit / --vram-limit): budgets as on a machine
// with this much RAM and a card with this much video memory (0: the machine's own). Only what the
// budgets are told changes: nothing is paged out or demoted as it would be on such a machine.
void simulate_ram(std::uint64_t bytes);
void simulate_vram(std::uint64_t bytes);
std::uint64_t simulated_ram();
std::uint64_t simulated_vram();
// What DXGI would report on the simulated card: its size as the adapter's dedicated memory, and as
// its budget the share an 8 GB card gave a tester with a desktop and browser open (6.84 GB).
std::uint64_t video_dedicated(std::uint64_t reported);
std::uint64_t video_budget(std::uint64_t reported);

// One account per owner. Multiple owners of a pool share its allowance. Report
// owned CPU bytes only, not a second reference to another cache's allocation.
class Account {
public:
    explicit Account(Pool);
    ~Account();
    Account(const Account&)=delete;
    Account& operator=(const Account&)=delete;
    std::size_t limit() const;
    void usage(std::size_t bytes);
private:
    struct State;
    std::shared_ptr<State> state_;
    friend struct Manager;
};
}
