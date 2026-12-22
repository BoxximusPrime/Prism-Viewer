#pragma once
// Second Life environment settings (EEP): sky, water and day cycles, how they
// are decoded, blended and evaluated over a day. See doc/environment-settings.md;
// section numbers below refer to it. CPU only; nothing here touches the renderer.
#include "llsd_binary.h"
#include "session_messages.h"
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace prism::session { struct Value; }

namespace prism::environment {
using Uuid=session::Uuid;
using Vec2=std::array<float,2>;
using Vec3=std::array<float,3>;
using Quat=std::array<float,4>; // x, y, z, w as stored in LLSD

// Texture IDs a blend is moving toward, with the blend fraction (section 6).
struct SkyTextures { Uuid sun{},moon{},cloud{},bloom{},rainbow{},halo{}; };
struct WaterTextures { Uuid normal_map{},transparent{}; };

// Section 3. Values are as stored, after clamping; Second Life space (z up).
struct Sky {
    Quat sun_rotation{0,0,0,1},moon_rotation{0,0,0,1};
    Vec3 sunlight_color{.7342f,.7815f,.8999f};
    float sun_scale=1,moon_scale=1,moon_brightness=.5f,star_brightness=250;
    // The seven haze values live in the asset's nested legacy_haze map (3.2).
    Vec3 ambient{.25f,.25f,.25f},blue_density{.2447f,.4487f,.7599f},blue_horizon{.4954f,.4954f,.6399f};
    float haze_density=.7f,haze_horizon=.19f,density_multiplier=.0001f,distance_multiplier=.8f;
    float max_y=1605,gamma=1;
    Vec3 glow{5,.001f,-.4799f};
    Vec3 cloud_color{.4099f,.4099f,.4099f},cloud_pos_density1{1,.526f,1},cloud_pos_density2{1,.526f,1};
    float cloud_scale=.4199f,cloud_shadow=.2699f,cloud_variance=0;
    Vec2 cloud_scroll_rate{.2f,.01f};
    float moisture_level=0,droplet_radius=800,ice_level=0;
    // Absent marks a sky made before PBR (section 16.5).
    std::optional<float> reflection_probe_ambiance;
    // While blending toward a pre-PBR sky, the ambiance still fading toward its 0: Second Life lerps it, so the
    // gamma curve starts only when the blend ends (llsettingssky.cpp, blend; pipeline.cpp, legacy_gamma).
    float fading_probe_ambiance=0;
    SkyTextures textures;
    SkyTextures next; // destination textures while blending
    float texture_blend=0;
    // The settings map this sky was read from (keys Prism does not keep stay in it), so writing it back loses
    // nothing. Null for a sky made here.
    std::shared_ptr<const llsd::Value> source;
};

// Section 4.
struct Water {
    Vec3 fog_color{.0156f,.149f,.2509f};
    float fog_density=2,underwater_fog_mod=.25f,fresnel_scale=.3999f,fresnel_offset=.5f;
    float scale_above=.0299f,scale_below=.2f,blur_multiplier=.04f;
    Vec3 normal_scale{2,2,2};
    Vec2 wave1_direction{1.04999f,-.42f},wave2_direction{1.10999f,-1.16f};
    WaterTextures textures,next;
    float texture_blend=0;
    std::shared_ptr<const llsd::Value> source; // as Sky::source
};

template<class T> struct Keyframe { float position=0; std::shared_ptr<const T> value; };
template<class T> using Track=std::vector<Keyframe<T>>; // sorted by position, positions unique

// Section 5. skies[0] is track 1 (ground level); skies[1..3] are the altitude tracks 2-4.
struct DayCycle {
    std::string name;
    Track<Water> water;
    std::array<Track<Sky>,4> skies;
    std::shared_ptr<const llsd::Value> source; // as Sky::source
};

// Section 12.3: what a region or parcel reply carries.
struct RegionEnvironment {
    DayCycle day;
    std::int32_t day_length=14400,day_offset=57600;
    Vec3 altitudes{1000,2000,3000};
    std::int32_t version=-2,parcel_id=-1;
    bool legacy=false;
};

inline constexpr std::int32_t default_day_length=14400,default_day_offset=57600;
// Section 14.
inline constexpr std::string_view default_day_asset="5646d39e-d3d7-6aff-ed71-30fc87d64a91";

// Decodes a settings asset body: binary, XML or notation LLSD, with or without
// the "<? LLSD/... ?>" header (section 15).
std::optional<llsd::Value> decode_llsd(std::span<const std::uint8_t> bytes);
// Converts the session's XML LLSD tree. UUIDs stay strings; readers accept both.
llsd::Value from_session(const session::Value&);

// Validate and read one settings map (section 2): a missing required key or a
// wrong type rejects it, out-of-range values are clamped.
std::optional<Sky> read_sky(const llsd::Value&);
std::optional<Water> read_water(const llsd::Value&);
std::optional<DayCycle> read_day(const llsd::Value&);
// A settings asset of any kind, keyed by its "type".
struct Settings { std::shared_ptr<const Sky> sky; std::shared_ptr<const Water> water; std::shared_ptr<const DayCycle> day; std::string name; };
std::optional<Settings> read_settings(const llsd::Value&);
// The permission bits a settings map carries in "flags", 0 when it has none.
inline constexpr std::uint32_t no_copy_flag=1,no_modify_flag=2,no_transfer_flag=4,no_save_flag=8;
std::uint32_t settings_flags(const llsd::Value&);

// Section 15, the other way: a settings map Second Life accepts, with every key section 2 requires. A value read
// from an asset starts from its source map, so keys Prism does not keep survive; one made here starts from the
// default day's frames for those keys. name goes in the map's "name". asset_id (and hash) stay only while the
// values still read as the source map did; skies and water always carry "flags" (0 unless the source had some).
// A day's frames are named by a hash of their content, so keyframes sharing a value share one frame.
// A sky made here (no source) with no probe ambiance is written with 0, as Second Life's defaults and its converted
// legacy skies have it: without the key other viewers would adjust it as a pre-PBR sky. kept is for settings Prism reads
// back itself (the kept personal environment): such a sky is then read back, and drawn, as it is now.
llsd::Value write_sky(const Sky&,std::string_view name,bool kept=false);
llsd::Value write_water(const Water&,std::string_view name);
llsd::Value write_day(const DayCycle&,std::string_view name,bool kept=false);
// A settings asset's bytes as the old viewer uploads them (section 15): "<? llsd/notation ?>\n", the notation, and
// the trailing NUL it sends. Send them as they are; decode_llsd reads them back.
std::string format_asset(const llsd::Value&);
// Second Life's defaults for a sky and water with nothing set, default textures included (what the legacy readers
// start from). No source: written, they take the template keys.
Sky default_sky();
Water default_water();
// The old viewer's sun and moon controls, in degrees: azimuth 0-360 and elevation -90..90 for a body's rotation,
// and back. An elevation of exactly 0 is nudged off the horizon as it does. Azimuth runs clockwise seen from above
// (0 east, 90 south, 180 west, 270 north); elevation 90 is straight up (+Z): rotate_x of the result points there.
Vec2 azimuth_elevation(const Quat&);
Quat from_azimuth_elevation(float azimuth,float elevation);

// Section 7: pre-2020 WindLight formats.
std::optional<Sky> read_legacy_sky(const llsd::Value&);
std::optional<Water> read_legacy_water(const llsd::Value&);
// A day list of [position, sky name] pairs with its named skies and one water.
std::optional<DayCycle> read_legacy_day(const llsd::Value& day,const llsd::Value& skies,const llsd::Value& water);

// Section 12.3: the "environment" map of an ExtEnvironment reply, or the
// four-element EnvironmentSettings reply (12.4). Empty when the reply holds no
// usable day cycle, which means the region shows the default day.
std::optional<RegionEnvironment> read_region_reply(const llsd::Value& environment);
std::optional<RegionEnvironment> read_legacy_region_reply(const llsd::Value& reply);
// A day cycle Second Life would accept for a region: water and ground-level sky present.
bool usable(const DayCycle&);

// Section 6.
Sky blend(const Sky& from,const Sky& to,float t);
Water blend(const Water& from,const Water& to,float t);

// Section 9: position in the day, 0 to 1, from Unix time in seconds.
float day_position(double unix_seconds,std::int32_t day_length,std::int32_t day_offset);
// Section 10: sky track 1-4 for a height above the region's zero.
int sky_track(const Vec3& altitudes,float height);
// Sections 5 and 9: a track's value at a day position. track is 1-4; an empty
// track falls back to the next lower non-empty one.
std::optional<Sky> sample_sky(const DayCycle&,float position,int track=1);
std::optional<Water> sample_water(const DayCycle&,float position);

// Section 3.7, in Second Life space: +X rotated by the stored quaternion.
Vec3 sun_direction(const Sky&);
Vec3 moon_direction(const Sky&);
// Unit +X rotated by q.
Vec3 rotate_x(const Quat& q);
// Values outside what a settings asset may hold are brought back in (section 2), as reading one does.
void bound(Sky&);
// The quaternion legacy WindLight conversion builds for an azimuth and
// altitude in radians (azimuth counter-clockwise from east).
Quat from_azimuth_altitude(float azimuth,float altitude);
}
