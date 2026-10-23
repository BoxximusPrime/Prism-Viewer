"""Run the production emboss-bump binding lifecycle with displaced sampler units."""
from pathlib import Path
import subprocess
import tempfile
from test_camera_smoothing import ROOT, function


def main():
    path = "indra/newview/lldrawpoolbump.cpp"
    code = r'''
#include <cassert>
#include <vector>
using S32 = int; using U32 = unsigned; using U8 = unsigned char;
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL
#define llassert assert
void stop_glerror() {}
struct LLShaderMgr { enum { DIFFUSE_MAP, BUMP_MAP }; };
struct LLRender { enum { BT_MULT_X2, BT_ALPHA }; };
struct LLViewerTexture {
    bool fetched = true;
    int getID() { return 1; }
    float getMaxVirtualSize() { return 1.f; }
};
using LLViewerFetchedTexture = LLViewerTexture;
struct LLViewerTextureManager {
    static auto staticCastToFetchedTexture(LLViewerTexture* texture) { return texture && texture->fetched ? texture : nullptr; }
};
LLViewerTexture bump_image;
struct BumpImages {
    LLViewerTexture* image = &bump_image;
    auto getBrightnessDarknessImage(LLViewerFetchedTexture*, U8) { return image; }
    void addTextureStats(U8, int, float) {}
} gBumpImageList;
struct LLStandardBumpmap { static constexpr int sStandardBumpmapCount = 4; LLViewerTexture* mImage = &bump_image; } gStandardBumpmapList[4];
enum { BE_NO_BUMP, BE_BRIGHTNESS, BE_DARKNESS };
struct TexUnit {
    int fast = 0, normal = 0;
    LLViewerTexture* image = nullptr;
    void bindFast(LLViewerTexture* value) { ++fast; image = value; }
    void bind(LLViewerTexture* value) { ++normal; image = value; }
};
struct GL {
    TexUnit units[32];
    TexUnit* getTexUnit(int unit) { assert(unit >= 0 && unit < 32); return &units[unit]; }
    void setSceneBlendType(int) {}
} gGL;
struct LLGLSLShader {
    int channels[2] = {5, 9};
    LLGLSLShader* mRiggedVariant = nullptr;
    std::vector<int> enabled, disabled;
    void bind() {}
    static void unbind() {}
    int enableTexture(int uniform) { enabled.push_back(uniform); return channels[uniform]; }
    void disableTexture(int uniform) { disabled.push_back(uniform); }
} gObjectBumpProgram, rigged;
LLGLSLShader* shader = nullptr;
S32 diffuse_channel = -1, bump_channel = -1;
U32 sVertexMask = 0;
constexpr U32 VERTEX_MASK_BUMP = 1;
struct LLDrawPoolBump {
    bool mRigged = false;
    void beginBump();
    void endBump(U32);
    static bool bindBumpMap(U8, LLViewerTexture*, S32);
};
'''
    for signature in ("bool LLDrawPoolBump::bindBumpMap(U8", "void LLDrawPoolBump::beginBump()", "void LLDrawPoolBump::endBump("):
        code += function(path, signature) + "\n"
    code += r'''
int main() {
    rigged.channels[0] = 3; rigged.channels[1] = 7;
    gObjectBumpProgram.mRiggedVariant = &rigged;
    LLViewerTexture source;
    for (bool skin : {false, true}) {
        gGL = GL();
        LLDrawPoolBump pool; pool.mRigged = skin; pool.beginBump();
        const int diffuse = skin ? 3 : 5, bump = skin ? 7 : 9;
        assert(diffuse_channel == diffuse && bump_channel == bump);
        assert(shader == (skin ? &rigged : &gObjectBumpProgram));
        assert(pool.bindBumpMap(BE_BRIGHTNESS, &source, -2));
        assert(gGL.units[diffuse].image == &bump_image && gGL.units[bump].image == &bump_image);
        assert(gGL.units[diffuse].fast == 1 && gGL.units[bump].fast == 1);
        assert(gGL.units[0].fast == 0 && gGL.units[1].fast == 0);
        assert(pool.bindBumpMap(BE_DARKNESS, &source, 11));
        assert(gGL.units[11].normal == 1 && gGL.units[11].fast == 0);
        assert(!pool.bindBumpMap(BE_NO_BUMP, &source, -2));
        assert(!pool.bindBumpMap(200, &source, -2));
        source.fetched = false; assert(!pool.bindBumpMap(BE_BRIGHTNESS, &source, -2)); source.fetched = true;
        pool.endBump(0);
        assert(diffuse_channel == -1 && bump_channel == -1);
        assert(shader->enabled == shader->disabled);
        assert(!pool.bindBumpMap(BE_BRIGHTNESS, &source, -2));
    }
}
'''
    with tempfile.TemporaryDirectory() as folder:
        cpp, exe = Path(folder)/"bump.cpp", Path(folder)/"bump.exe"
        cpp.write_text(code)
        subprocess.run(["g++", "-std=c++17", str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: production static/rigged bump binding uses mapped channels, preserves explicit bind path, and releases its samplers")


if __name__ == "__main__":
    main()
