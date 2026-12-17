#pragma once

#include "texture_decode.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace prism {

// What the login screen shows for a saved account besides its name: the profile picture, where the account was when it
// last left the world, and a picture of that last frame. One folder per account under the root (beside the user
// preferences); never a password, which stays in the credential store.
struct LoginCard {
    std::string account;        // as saved ("first last")
    std::string name;           // as the grid writes it ("First Last"); empty until a login has told it
    std::string region, parcel; // where the account last left the world; empty when it never has
    int x=0,y=0,z=0;
    std::int64_t seen=0;        // Unix seconds of that moment
    std::string profile_image;  // the profile picture's asset id the avatar file was made from
    bool avatar=false, preview=false; // the pictures on disk
};

class LoginCards {
public:
    // An empty root keeps nothing (bounded and offline runs).
    explicit LoginCards(std::filesystem::path root) : root_(std::move(root)) {}
    LoginCard load(std::string_view account) const;
    bool save(const LoginCard& card) const;
    void remove(std::string_view account) const;
    std::vector<std::string> accounts() const; // every account with a card
    // The profile picture, scaled to a small square, and the last frame, cropped to 16:9 and scaled down. False when
    // nothing was written.
    bool save_avatar(std::string_view account,const texture::Image& image) const;
    bool save_preview(std::string_view account,std::span<const std::uint8_t> rgba,unsigned width,unsigned height) const;
    std::shared_ptr<const texture::Image> avatar(std::string_view account) const;
    std::shared_ptr<const texture::Image> preview(std::string_view account) const;
private:
    std::filesystem::path folder(std::string_view account) const;
    std::filesystem::path root_;
};

// "2 hours ago", "yesterday", "3 weeks ago": how long ago `then` was, seen from `now` (both Unix seconds).
std::string time_ago(std::int64_t then,std::int64_t now);

}
