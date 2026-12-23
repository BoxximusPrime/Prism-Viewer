#pragma once
// The poseBOX live link (doc/posebox-link.md): poseBOX, the person's animation editor (E:\Poser), shows the pose it is
// editing, playing or scrubbing on the player's avatar, seen only in this viewer. It is the old viewer's protocol, so
// poseBOX works with either: lines of text over TCP on 127.0.0.1:17635, listened for only while in-world. Every
// connection is asked about, with the six-digit code poseBOX shows. The pose goes through Pose studio, which holds the
// avatar in it; Pose studio's own stop, a teleport, a logout or ten silent seconds end the link.
// Everything runs on the application thread, on sockets that never block.
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace prism {
class Ui;
namespace pose { class Studio; }

class PoseBoxLink {
public:
    PoseBoxLink()=default;
    ~PoseBoxLink();
    PoseBoxLink(const PoseBoxLink&)=delete;
    PoseBoxLink& operator=(const PoseBoxLink&)=delete;
    // Once a frame. `available`: the player's avatar is in-world and staying there.
    void update(pose::Studio&,Ui&,bool available);
    // Accepts for the person, to check the link in an offline world; false when nothing is asked.
    bool accept_offline(Ui&);
private:
    using Clock=std::chrono::steady_clock;
    static constexpr std::uintptr_t no_socket=~std::uintptr_t(0);
    // Connected, asked for by poseBOX, before the person, accepted and waiting for the avatar's joints, posing, and
    // sending a last line before closing.
    enum class State : std::uint8_t {greeting,requested,asking,starting,live,closing};
    void listen();
    void accept();
    void read(pose::Studio&);
    void line(std::string_view,pose::Studio&);
    void flush();
    void finish(const char* reply);
    void drop();
    std::uintptr_t listener_=no_socket,client_=no_socket;
    bool winsock_=false;
    State state_=State::greeting;
    enum class Answer : std::uint8_t {none,accepted,declined} answer_=Answer::none;
    bool asked_=false;  // the question on screen is this link's
    bool posing_=false; // the studio's pose is this link's
    int version_=0;
    std::string code_,input_,output_,pose_;
    Clock::time_point heard_{},next_listen_{},next_accept_{};
};

}
