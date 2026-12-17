#pragma once
#include "finite.h"
#include "skin_data.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>
#include <immintrin.h>

// Animated skin bounds taken directly from joint transforms.
//
// A skin palette entry is bind * joint * basis. Instead of building that product for every
// mesh and joint each frame, the static bind transform is folded into the stored extents once:
// each box is the extent, in one joint's own space, of the vertices that joint influences.
// A pose then needs only the avatar's joint matrices, shared by all of its meshes.
//
// Matrices are 16 floats, row-major, row-vector convention (DirectX::XMFLOAT4X4 layout).
namespace prism::avatar {

// One joint's influence over one draw section. slot indexes the mesh binding's joint list.
struct JointBox {
    float center[3]{};
    std::uint32_t slot=0;
    float extent[3]{};
    std::uint32_t reserved=0;
};
static_assert(sizeof(JointBox)==32);

// Boxes grouped by draw section, followed by one group for the whole mesh. The whole group
// is consulted only when no section contributes a box, and may be left empty otherwise.
struct JointBoxSet {
    std::vector<JointBox> boxes;
    std::vector<std::uint32_t> first; // sections()+2 offsets once built
    std::size_t sections() const {return first.size()<2 ? 0 : first.size()-2;}
    bool ready() const {return first.size()>=2;}
    std::span<const JointBox> section(std::size_t index) const {
        return std::span<const JointBox>(boxes).subspan(first[index],first[index+1]-first[index]);
    }
    std::span<const JointBox> whole() const {return section(sections());}
};

// Accumulates one group at a time. finish() appends the group and reports whether every
// transformed point was finite; a set with a nonfinite group must be discarded.
class JointBoxBuilder {
public:
    explicit JointBoxBuilder(std::size_t slots):low_(slots*3),high_(slots*3),used_(slots,0) {}
    // (x,y,z,1) * bind, ignoring the projective column exactly as the vertex shader does.
    void add(std::size_t slot,const float* bind,float x,float y,float z) {
        if(slot>=used_.size()) {finite_=false;return;}
        float point[3];
        for(unsigned k=0;k<3;++k)point[k]=x*bind[k]+y*bind[4+k]+z*bind[8+k]+bind[12+k];
        if(!is_finite(point[0]) || !is_finite(point[1]) || !is_finite(point[2])) {finite_=false;return;}
        auto* low=&low_[slot*3];auto* high=&high_[slot*3];
        if(!used_[slot]) {
            used_[slot]=1;touched_.push_back(std::uint32_t(slot));
            for(unsigned k=0;k<3;++k)low[k]=high[k]=point[k];
            return;
        }
        for(unsigned k=0;k<3;++k) {low[k]=std::min(low[k],point[k]);high[k]=std::max(high[k],point[k]);}
    }
    bool finish(JointBoxSet& out) {
        if(out.first.empty())out.first.push_back(0);
        std::sort(touched_.begin(),touched_.end());
        constexpr float epsilon=std::numeric_limits<float>::epsilon();
        for(const auto slot:touched_) {
            JointBox box;box.slot=slot;
            for(unsigned k=0;k<3;++k) {
                const float low=low_[slot*3+k],high=high_[slot*3+k];
                const float center=.5f*low+.5f*high;
                // Rounding of the midpoint must never leave an endpoint outside the box.
                const float half=std::max(high-center,center-low);
                box.center[k]=center;
                box.extent[k]=half+(std::abs(center)+half)*(4*epsilon);
            }
            out.boxes.push_back(box);used_[slot]=0;
        }
        touched_.clear();out.first.push_back(std::uint32_t(out.boxes.size()));
        const bool finite=finite_;finite_=true;return finite;
    }
private:
    std::vector<float> low_,high_;
    std::vector<unsigned char> used_;
    std::vector<std::uint32_t> touched_;
    bool finite_=true;
};

// A joint matrix prepared once per pose for every box that refers to it.
struct JointBoxTransform {
    __m128 row[3],translation;
    __m128 magnitude[3],reach; // absolute values, for extents and rounding slack
};
inline void prepare_joint_box_transforms(const float* world,std::size_t count,std::vector<JointBoxTransform>& out) {
    out.resize(count);
    const __m128 sign=_mm_set1_ps(-0.f);
    for(std::size_t i=0;i<count;++i,world+=16) {
        auto& joint=out[i];
        for(unsigned r=0;r<3;++r) {
            joint.row[r]=_mm_loadu_ps(world+4*r);
            joint.magnitude[r]=_mm_andnot_ps(sign,joint.row[r]);
        }
        joint.translation=_mm_loadu_ps(world+12);
        joint.reach=_mm_andnot_ps(sign,joint.translation);
    }
}

// Conservative bounds of a group of boxes in a pose, converted from joint (SL) space to Prism
// space (x, z, -y). joint_of_slot points at the binding's joint index for slot 0; successive
// slots are stride bytes apart. Returns false when the group is empty or refers outside joints.
inline bool evaluate_joint_boxes(std::span<const JointBox> boxes,const std::uint32_t* joint_of_slot,std::size_t stride,
                                 std::span<const JointBoxTransform> joints,float minimum[3],float maximum[3]) {
    if(boxes.empty())return false;
    const __m128 sign=_mm_set1_ps(-0.f);
    const __m128 slack=_mm_set1_ps(4*std::numeric_limits<float>::epsilon());
    __m128 low=_mm_set1_ps(std::numeric_limits<float>::max()),high=_mm_set1_ps(std::numeric_limits<float>::lowest());
    for(const auto& box:boxes) {
        const auto index=*reinterpret_cast<const std::uint32_t*>(reinterpret_cast<const unsigned char*>(joint_of_slot)+box.slot*stride);
        if(index>=joints.size())return false;
        const auto& joint=joints[index];
        const __m128 cx=_mm_set1_ps(box.center[0]),cy=_mm_set1_ps(box.center[1]),cz=_mm_set1_ps(box.center[2]);
        const __m128 ex=_mm_set1_ps(box.extent[0]),ey=_mm_set1_ps(box.extent[1]),ez=_mm_set1_ps(box.extent[2]);
        const __m128 center=_mm_add_ps(_mm_add_ps(_mm_mul_ps(cx,joint.row[0]),_mm_mul_ps(cy,joint.row[1])),
                                       _mm_add_ps(_mm_mul_ps(cz,joint.row[2]),joint.translation));
        const __m128 extent=_mm_add_ps(_mm_add_ps(_mm_mul_ps(ex,joint.magnitude[0]),_mm_mul_ps(ey,joint.magnitude[1])),
                                       _mm_mul_ps(ez,joint.magnitude[2]));
        // Every term's magnitude bounds the rounding error of both sums above.
        const __m128 scale=_mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_andnot_ps(sign,cx),joint.magnitude[0]),_mm_mul_ps(_mm_andnot_ps(sign,cy),joint.magnitude[1])),
                                      _mm_add_ps(_mm_mul_ps(_mm_andnot_ps(sign,cz),joint.magnitude[2]),joint.reach));
        const __m128 reach=_mm_add_ps(extent,_mm_mul_ps(_mm_add_ps(scale,extent),slack));
        low=_mm_min_ps(low,_mm_sub_ps(center,reach));high=_mm_max_ps(high,_mm_add_ps(center,reach));
    }
    alignas(16) float a[4],b[4];_mm_store_ps(a,low);_mm_store_ps(b,high);
    minimum[0]=a[0];minimum[1]=a[2];minimum[2]=-b[1];
    maximum[0]=b[0];maximum[1]=b[2];maximum[2]=-a[1];
    return is_finite(a[0]) && is_finite(a[1]) && is_finite(a[2]) && is_finite(b[0]) && is_finite(b[1]) && is_finite(b[2]);
}

// Certifies bind * joint without forming it. The published rule for a palette matrix is:
// finite, affine to 1e-6, and a relative determinant of at least 1e-10 (see valid_skin_palette).
// certainly_valid() is sufficient for that rule, never necessary: when it fails, the caller
// forms that one product and applies the rule itself, so the outcome is unchanged.
struct SkinFactorCheck {
    double relative=0; // |determinant| of the linear part divided by its largest magnitude cubed
    double scale=0;    // largest magnitude in the linear part
    double reach=0;    // largest magnitude in the translation
    bool affine=false; // finite, with a projective column within tolerance of (0,0,0,1)
};
inline SkinFactorCheck check_skin_factor(const float* matrix,float tolerance) {
    SkinFactorCheck out;
    for(unsigned i=0;i<16;++i)if(!is_finite(matrix[i]))return out;
    if(std::abs(matrix[3])>tolerance || std::abs(matrix[7])>tolerance || std::abs(matrix[11])>tolerance || std::abs(matrix[15]-1)>tolerance)return out;
    for(unsigned row=0;row<3;++row)for(unsigned column=0;column<3;++column)out.scale=std::max(out.scale,double(std::abs(matrix[4*row+column])));
    for(unsigned column=0;column<3;++column)out.reach=std::max(out.reach,double(std::abs(matrix[12+column])));
    const auto determinant=mesh::relative_skin_determinant(std::span<const float,16>(matrix,16));
    if(!is_finite(determinant))return out;
    out.relative=std::abs(determinant);out.affine=true;return out;
}
// bind must have been checked with the palette's own 1e-6 tolerance (strictly inside it) and
// joint with zero tolerance, so the product inherits bind's projective column unchanged.
inline bool certainly_valid(const SkinFactorCheck& bind,const SkinFactorCheck& joint) {
    // |det(AB)| / max|AB|^3 >= rel(A) rel(B) / 27, with a tenfold margin for float rounding.
    return bind.affine && joint.affine && bind.relative*joint.relative>=27e-9 &&
        3*bind.scale*joint.scale<=1e30 && 3*bind.reach*joint.scale+2*joint.reach<=1e30;
}
}
