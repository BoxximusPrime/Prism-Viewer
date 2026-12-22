#pragma once
// RLV and what the person may read (doc/rlv.md): stand-in names under @shownames, hidden places under @showloc, and
// filtering them out of text. Main thread only.
//
// It knows who and where only by being told: the Ui tells it of everyone around while wants_people(), and of the places
// while wants_places(). Those it was told of stay known until the restriction ends, so that somebody who walks away does
// not get their name back in the chat.
//
// Everything may be asked at any time and costs a counter test while nothing is held. What is asked every frame (hover
// text, tags) is best kept by the caller until revision() moves.
#include "rlv.h"
#include <map>
#include <memory>

namespace prism::session { class Session; }

namespace prism::rlv {
class Names {
public:
    // What it needs of the viewer; main.cpp fills it in. Any may be unset or give nothing (offline).
    struct Access {
        std::function<session::Session*()> session;
        std::function<Uuid()> agent;
    };
    Names(Engine&,Access); // registers its queries, forced actions and checks
    Names(const Names&)=delete;
    Names& operator=(const Names&)=delete;
    // Once a frame, also while minimised, after commands have run.
    void update(Clock::time_point now);
    // A logout or a new login: whatever it has under way is dropped. The engine has told of every entry before.
    void reset();

    // ---- What it is told
    bool wants_people() const {return engine_.present(Behaviour::shownames) || engine_.held(Behaviour::shownearby);}
    bool wants_places() const {return engine_.held(Behaviour::showloc);}
    // Somebody around, or heard: their display name and username ("john.doe", "John Doe" or "John Resident"), either may be
    // empty. The agent may be told of too: a name shared with someone else is then left alone.
    void meet(const Uuid& person,const std::string& display,const std::string& username);
    enum class Place { region, parcel };
    // `been`: the agent is there now. Otherwise the map has read it, and it only takes room no place they were in needs.
    void visit(Place kind,const std::string& name,bool been=true);

    // ---- People
    // Their name is not to be shown (@shownames): never the agent's own, nor an exception's. For somebody seen in the
    // world or heard in chat.
    bool hidden(const Uuid& person) const;
    // The same for a list of people from anywhere (friends, messages, groups, owners): only those who have been around.
    bool hidden_elsewhere(const Uuid& person) const {return hidden(person) && people_.contains(person);}
    // The name to show: `real`, or their stand-in, which stays the same for the same person.
    std::string shown(const Uuid& person,const std::string& real) const {return hidden(person) ? std::string(stand_in(person)) : real;}
    std::string shown_elsewhere(const Uuid& person,const std::string& real) const {return hidden_elsewhere(person) ? std::string(stand_in(person)) : real;}
    static std::string_view stand_in(const Uuid& person);
    // Whether the radar and the lists of who is nearby are empty (@shownearby).
    bool nearby_hidden() const {return engine_.held(Behaviour::shownearby);}
    // Whether somebody's tag may be drawn, that far from the agent's avatar (@shownametags).
    bool tag_shown(const Uuid& person,double metres) const;

    // ---- Text not written by a resident: from objects and the system, titles, tooltips
    // Anything is hidden at all: false means that filter() gives the text back as it is.
    bool filters() const {return engine_.held(Behaviour::shownames) || engine_.held(Behaviour::showloc);}
    // The hidden names in it become stand-ins, the hidden places "(Hidden region)" and "(Hidden parcel)".
    std::string filter(std::string text) const;
    // Text floating over a prim: @shownearby also takes the names of those around out of it.
    std::string filter_hover(std::string text) const;
    // Whether that prim's text may be drawn (@showhovertext and its kin).
    bool hover_shown(const Uuid& prim,bool hud) const;
    bool hides_hover() const {return engine_.present(Behaviour::showhovertext) || engine_.present(Behaviour::showhovertextall) ||
        engine_.present(Behaviour::showhovertexthud) || engine_.present(Behaviour::showhovertextworld);}

    // ---- Places
    bool place_hidden() const {return engine_.held(Behaviour::showloc);}
    static constexpr std::string_view hidden_region="(Hidden region)",hidden_parcel="(Hidden parcel)";

    // Grows when anything above may answer differently. rules() leaves out that somebody or somewhere new became known.
    std::uint64_t revision() const {return revision_;}
    std::uint64_t rules() const {return rules_;}
    // Commands without a login (rlv_script.h says what each does); none for a directive of someone else's.
    std::optional<std::string> offline(std::string_view directive,std::string_view rest,const std::function<Uuid(std::string_view)>& object);
private:
    struct Person { std::string display,username; std::uint64_t seen=0; };
    struct Known { Place kind{}; bool been=false; std::uint64_t seen=0; };
    // What is looked for in a text: folded, with what goes in its stead.
    struct Term { std::string text; std::string with; bool place=false; };
    struct Terms {
        std::vector<Term> list;
        std::array<std::vector<std::uint32_t>,256> first; // by first byte, longest first
        void add(std::string_view text,std::string_view with,bool place);
        void sort();
        std::string replace(std::string text) const;
    };
    Uuid agent() const;
    const Terms& terms(bool hover) const;
    std::string without_links(std::string text) const; // links to hidden places, coordinates and all
    void changed(bool rules);
    void forget_places();
    Engine& engine_;
    Access access_;
    std::optional<Uuid> offline_agent_;
    std::map<Uuid,Person> people_;
    std::map<std::string,Known> places_; // by folded name
    std::size_t mapped_=0;               // how many of them the agent has not been in
    std::uint64_t seen_=0;               // grows with everybody met and every place they are in: who and where was last
    std::uint64_t revision_=1,rules_=1;
    mutable std::unique_ptr<Terms> terms_[2]; // for filter() and filter_hover(), made when first needed
};
}
