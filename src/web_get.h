#pragma once

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>

namespace prism {

// A small HTTPS GET for a worker thread, without cookies or redirects. close(), from any thread, ends the request in
// flight and refuses later ones, so closing the viewer never waits for the network.
class WebGet {
public:
    std::optional<std::string> get(const wchar_t* host,const wchar_t* path,std::size_t limit); // the body of a 200 answer
    void close();
private:
    std::mutex mutex_;
    bool closing_=false;
    void* request_=nullptr; // the WinHTTP request in flight
};

}
