// info: object, material, vertex descriptor, weight descriptor (0 static); maps: six texture
// descriptors; indexData: page first index, section index count, reserved.
struct DrawRecord { uint4 info, maps0, maps1; float4 faceTint; uint4 indexData, indexView; float4 center; };
struct ObjectValues {
    row_major float4x4 world;
    float4 normalRows[3], tint, objectScale, sphere;
    uint4 skin; // palette base, morph parameters, reserved
    uint4 visibility; // unused (the views are in visibility.hlsl's objectViews), input ordinal, skin center base, reserved
};
struct DrawCommand {uint draw, indexCount;};
