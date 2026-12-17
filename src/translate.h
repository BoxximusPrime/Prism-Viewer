#pragma once
// Chat translation on this computer: TranslateGemma 4B run by a private llama.cpp server.
// The service downloads the inference engine and model on first use, keeps one server
// process for as long as translation is on, and answers requests on a worker thread.
// Nothing leaves the computer except the two one-time downloads.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace prism::translate {

struct Language {std::string_view code,name;};
// Every language the model's template names. Codes are ISO 639-1 (plus "fil").
std::span<const Language> languages();
// Accepts a name ("portuguese"), a code ("pt") or a tagged code ("pt-BR"), ignoring case.
std::optional<Language> find_language(std::string_view text);
// The Windows display language, or English when Windows names one the model lacks.
Language system_language();

// Text helpers, public for tests.
// Links are replaced by opaque markers before inference and restored afterwards.
struct Protected {std::string text,prefix;std::vector<std::string> links;};
Protected protect_links(std::string_view text,std::string_view prefix);
// Empty when a marker is missing, duplicated or the model invented a link.
std::optional<std::string> restore_links(std::string_view translated,const Protected&);
// False for text with no language to detect: no letters outside links, or one Latin letter.
bool has_language(std::string_view text);
// Model turn markers are removed from chat text so a message cannot end its own turn.
std::string without_model_tokens(std::string_view text);
std::string detection_prompt(std::string_view text);
// llama.cpp GBNF that allows exactly one language name.
std::string detection_grammar();
std::string translation_prompt(const Language& source,const Language& target,std::string_view text);

enum class State {off,downloading,verifying,starting,ready,error};
struct Status {
    State state=State::off;
    std::string message;                // what is happening, or why it failed
    std::uint64_t received=0,total=0;   // download progress in bytes, while downloading
};

struct Request {
    std::uint64_t id=0;
    std::string text;
    Language target;
    // Incoming chat: leave messages alone when their language is unclear.
    // Outgoing chat: assume `fallback` wrote it.
    std::optional<Language> fallback;
};
struct Result {
    std::uint64_t id=0;
    bool ok=false,translated=false;  // ok without translated: already in the target language
    std::string source;              // detected language name, when translated
    std::string text,error;          // translation (or the original when not translated)
};

class Service final {
public:
    // The cache holds the engine, the model and logs; it is shared with other Prism installs.
    static std::filesystem::path default_cache();
    explicit Service(std::filesystem::path cache=default_cache());
    ~Service();
    Service(const Service&)=delete;
    Service& operator=(const Service&)=delete;

    // On: prepares (downloading if needed) and starts the engine. Off: stops it and fails waiting requests.
    void set_enabled(bool enabled);
    bool enabled() const {return enabled_;}
    Status status() const;
    // Requests are answered in order. Queued while the engine starts; refused while off.
    void submit(Request);
    std::vector<Result> poll();
    // True when the model is already on disk, so turning on needs no download.
    bool model_installed() const;
    static constexpr std::uint64_t model_bytes=2489909760ull;

private:
    void run(std::stop_token);
    void prepare(std::stop_token);
    Result answer(const Request&,std::stop_token);
    void fail_queued(const std::string& error);
    void set_status(State,std::string message,std::uint64_t received=0,std::uint64_t total=0);
    struct Engine;

    std::filesystem::path cache_;
    bool enabled_=false;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    Status status_;
    std::deque<Request> queue_;
    std::vector<Result> results_;
    std::unique_ptr<Engine> engine_;
    std::jthread worker_;
};

// Zip reading, public for tests: the entries whose name `keep` accepts, written into `directory`.
// Only stored and deflated entries at the archive's top level are supported.
bool extract_zip(std::span<const unsigned char> archive,const std::filesystem::path& directory,
                 bool (*keep)(std::string_view name),std::string& error);

}
