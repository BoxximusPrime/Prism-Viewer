#pragma once
// The Object tab's shape rows: how the numbers shown there map to the wire values of a prim's shape
// (ObjectShape and ObjectUpdate carry the same fields), after the reference viewer's rules. Pure.
#include "session_messages.h"
#include <string>

namespace prism::build {

enum class BaseShape : std::uint8_t { box, cylinder, prism, sphere, torus, tube, ring, sculpted, mesh };
const char* base_shape_name(BaseShape);
std::optional<BaseShape> base_shape_from_name(std::string_view);

// The values of the shape rows. "cut" is the row labelled Path cut, "slice" the row that is Slice, Dimple or
// Profile cut by shape; "hole" is the hole size of torus-like shapes and "taper" is the Taper row.
struct ShapeUi {
    float cut_begin=0,cut_end=1,slice_begin=0,slice_end=1;
    float hollow=0;            // percent
    int hole_shape=0;          // 0 default, 1 circle, 2 square, 3 triangle
    float twist_begin=0,twist_end=0; // degrees
    float hole_x=1,hole_y=.25f;
    float taper_x=0,taper_y=0,shear_x=0,shear_y=0;
    float skew=0,radius_offset=0,revolutions=1;
    bool operator==(const ShapeUi&) const = default;
};

BaseShape detect_base_shape(const session::PrimShape&,bool sculpt,std::uint8_t sculpt_type);
// A flexible prim's path is flexible (0x80) rather than a line.
ShapeUi shape_to_ui(const session::PrimShape&,BaseShape);
// The wire shape for the typed values; `previous` supplies what the rows for this shape do not show.
session::PrimShape shape_from_ui(const ShapeUi&,BaseShape,const session::PrimShape& previous,bool flexible);
// A new shape type: its defaults, keeping the cuts, hollow, hole shape, twist and shear that carry over.
session::PrimShape change_base_shape(const session::PrimShape& current,BaseShape from,BaseShape to,bool flexible);
session::PrimShape default_shape(BaseShape,bool flexible=false);
// Sculpt type byte: the stitching type (1 sphere, 2 torus, 3 plane, 4 cylinder) with mirror and inside-out flags.
inline constexpr std::uint8_t sculpt_invert=0x40,sculpt_mirror=0x80;
inline constexpr std::uint8_t sculpt_mesh_type=5;
inline constexpr char sculpt_default_texture[]="be293869-d0d9-0a69-5989-ad27f1946fd4";

}
