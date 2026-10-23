/**
 * @file lldrawpool.cpp
 * @brief LLDrawPool class implementation
 *
 * $LicenseInfo:firstyear=2002&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "lldrawpool.h"
#include "llhairmesh.h"
#include "llrender.h"
#include "llfasttimer.h"
#include "llviewercontrol.h"

#include "lldrawable.h"
#include "lldrawpoolalpha.h"
#include "lldrawpoolavatar.h"
#include "lldrawpoolbump.h"
#include "lldrawpoolmaterials.h"
#include "lldrawpoolpbropaque.h"
#include "lldrawpoolsimple.h"
#include "lldrawpoolsky.h"
#include "lldrawpooltree.h"
#include "lldrawpoolterrain.h"
#include "lldrawpoolwater.h"
#include "lldrawpoolwaterexclusion.h"
#include "llface.h"
#include "llviewerobjectlist.h" // For debug listing.
#include "pipeline.h"
#include "llspatialpartition.h"
#include "llviewercamera.h"
#include "lldrawpoolwlsky.h"
#include "llglslshader.h"
#include "llglcommonfunc.h"
#include "llvoavatar.h"
#include "llvovolume.h"
#include "llviewershadermgr.h"
#include "glm/gtc/type_ptr.hpp"

extern bool gCubeSnapshot;

S32 LLDrawPool::sNumDrawPools = 0;

//=============================
// Draw Pool Implementation
//=============================
LLDrawPool *LLDrawPool::createPool(const U32 type, LLViewerTexture *tex0)
{
    LLDrawPool *poolp = NULL;
    switch (type)
    {
    case POOL_SIMPLE:
        poolp = new LLDrawPoolSimple();
        break;
    case POOL_GRASS:
        poolp = new LLDrawPoolGrass();
        break;
    case POOL_ALPHA_MASK:
        poolp = new LLDrawPoolAlphaMask();
        break;
    case POOL_FULLBRIGHT_ALPHA_MASK:
        poolp = new LLDrawPoolFullbrightAlphaMask();
        break;
    case POOL_FULLBRIGHT:
        poolp = new LLDrawPoolFullbright();
        break;
    case POOL_GLOW:
        poolp = new LLDrawPoolGlow();
        break;
    case POOL_ALPHA_PRE_WATER:
        poolp = new LLDrawPoolAlpha(LLDrawPool::POOL_ALPHA_PRE_WATER);
        break;
    case POOL_ALPHA_POST_WATER:
        poolp = new LLDrawPoolAlpha(LLDrawPool::POOL_ALPHA_POST_WATER);
        break;
    case POOL_AVATAR:
    case POOL_CONTROL_AV:
        poolp = new LLDrawPoolAvatar(type);
        break;
    case POOL_TREE:
        poolp = new LLDrawPoolTree(tex0);
        break;
    case POOL_TERRAIN:
        poolp = new LLDrawPoolTerrain(tex0);
        break;
    case POOL_SKY:
        poolp = new LLDrawPoolSky();
        break;
    case POOL_VOIDWATER:
    case POOL_WATER:
        poolp = new LLDrawPoolWater();
        break;
    case POOL_BUMP:
        poolp = new LLDrawPoolBump();
        break;
    case POOL_MATERIALS:
        poolp = new LLDrawPoolMaterials();
        break;
    case POOL_WL_SKY:
        poolp = new LLDrawPoolWLSky();
        break;
    case POOL_GLTF_PBR:
        poolp = new LLDrawPoolGLTFPBR();
        break;
    case POOL_GLTF_PBR_ALPHA_MASK:
        poolp = new LLDrawPoolGLTFPBR(LLDrawPool::POOL_GLTF_PBR_ALPHA_MASK);
        break;
    case POOL_WATEREXCLUSION:
        poolp = new LLDrawPoolWaterExclusion();
        break;
    default:
        LL_ERRS() << "Unknown draw pool type!" << LL_ENDL;
        return NULL;
    }

    llassert(poolp->mType == type);
    return poolp;
}

LLDrawPool::LLDrawPool(const U32 type)
{
    mType = type;
    sNumDrawPools++;
    mId = sNumDrawPools;
    mShaderLevel = 0;
    mSkipRender = false;
}

LLDrawPool::~LLDrawPool()
{

}

LLViewerTexture *LLDrawPool::getDebugTexture()
{
    return NULL;
}

//virtual
void LLDrawPool::beginRenderPass( S32 pass )
{
}

//virtual
S32  LLDrawPool::getNumPasses()
{
    return 1;
}

//virtual
void LLDrawPool::beginDeferredPass(S32 pass)
{

}

//virtual
void LLDrawPool::endDeferredPass(S32 pass)
{

}

//virtual
S32 LLDrawPool::getNumDeferredPasses()
{
    return 0;
}

//virtual
void LLDrawPool::renderDeferred(S32 pass)
{

}

//virtual
void LLDrawPool::beginPostDeferredPass(S32 pass)
{

}

//virtual
void LLDrawPool::endPostDeferredPass(S32 pass)
{

}

//virtual
S32 LLDrawPool::getNumPostDeferredPasses()
{
    return 0;
}

//virtual
void LLDrawPool::renderPostDeferred(S32 pass)
{

}

//virtual
void LLDrawPool::endRenderPass( S32 pass )
{
    //make sure channel 0 is active channel
    gGL.getTexUnit(0)->activate();
}

//virtual
void LLDrawPool::beginShadowPass(S32 pass)
{

}

//virtual
void LLDrawPool::endShadowPass(S32 pass)
{

}

//virtual
S32 LLDrawPool::getNumShadowPasses()
{
    return 0;
}

//virtual
void LLDrawPool::renderShadow(S32 pass)
{

}

//=============================
// Face Pool Implementation
//=============================
LLFacePool::LLFacePool(const U32 type)
: LLDrawPool(type)
{
    resetDrawOrders();
}

LLFacePool::~LLFacePool()
{
    destroy();
}

void LLFacePool::destroy()
{
    if (!mReferences.empty())
    {
        LL_INFOS() << mReferences.size() << " references left on deletion of draw pool!" << LL_ENDL;
    }
}

void LLFacePool::dirtyTextures(const std::set<LLViewerFetchedTexture*>& textures)
{
}

void LLFacePool::enqueue(LLFace* facep)
{
    mDrawFace.push_back(facep);
}

// virtual
bool LLFacePool::addFace(LLFace *facep)
{
    addFaceReference(facep);
    return true;
}

// virtual
bool LLFacePool::removeFace(LLFace *facep)
{
    removeFaceReference(facep);

    vector_replace_with_last(mDrawFace, facep);
    mSavedDrawFace.erase(std::remove(mSavedDrawFace.begin(), mSavedDrawFace.end(), facep), mSavedDrawFace.end());

    return true;
}

// Not absolutely sure if we should be resetting all of the chained pools as well - djs
void LLFacePool::resetDrawOrders()
{
    mDrawFace.resize(0);
}

void LLFacePool::saveDrawOrder()
{
    llassert(mSavedDrawFace.empty());
    mSavedDrawFace.swap(mDrawFace);
}

void LLFacePool::restoreDrawOrder()
{
    mDrawFace.swap(mSavedDrawFace);
    mSavedDrawFace.clear();
}

LLViewerTexture *LLFacePool::getTexture()
{
    return NULL;
}

void LLFacePool::removeFaceReference(LLFace *facep)
{
    if (facep->getReferenceIndex() != -1)
    {
        if (facep->getReferenceIndex() != (S32)mReferences.size())
        {
            LLFace *back = mReferences.back();
            mReferences[facep->getReferenceIndex()] = back;
            back->setReferenceIndex(facep->getReferenceIndex());
        }
        mReferences.pop_back();
    }
    facep->setReferenceIndex(-1);
}

void LLFacePool::addFaceReference(LLFace *facep)
{
    if (-1 == facep->getReferenceIndex())
    {
        facep->setReferenceIndex(static_cast<S32>(mReferences.size()));
        mReferences.push_back(facep);
    }
}

void LLFacePool::pushFaceGeometry()
{
    for (LLFace* const& face : mDrawFace)
    {
        face->renderIndexed();
    }
}

bool LLFacePool::verify() const
{
    bool ok = true;

    for (std::vector<LLFace*>::const_iterator iter = mDrawFace.begin();
         iter != mDrawFace.end(); iter++)
    {
        const LLFace* facep = *iter;
        if (facep->getPool() != this)
        {
            LL_INFOS() << "Face in wrong pool!" << LL_ENDL;
            facep->printDebugInfo();
            ok = false;
        }
        else if (!facep->verify())
        {
            ok = false;
        }
    }

    return ok;
}

void LLFacePool::printDebugInfo() const
{
    LL_INFOS() << "Pool " << this << " Type: " << getType() << LL_ENDL;
}

bool LLFacePool::LLOverrideFaceColor::sOverrideFaceColor = false;

void LLFacePool::LLOverrideFaceColor::setColor(const LLColor4& color)
{
    gGL.diffuseColor4fv(color.mV);
}

void LLFacePool::LLOverrideFaceColor::setColor(const LLColor4U& color)
{
    gGL.diffuseColor4ubv(color.mV);
}

void LLFacePool::LLOverrideFaceColor::setColor(F32 r, F32 g, F32 b, F32 a)
{
    gGL.diffuseColor4f(r,g,b,a);
}


//=============================
// Render Pass Implementation
//=============================
LLRenderPass::LLRenderPass(const U32 type)
: LLDrawPool(type)
{

}

LLRenderPass::~LLRenderPass()
{

}

void LLRenderPass::renderGroup(LLSpatialGroup* group, U32 type, bool texture)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    LLSpatialGroup::drawmap_elem_t& draw_info = group->mDrawMap[type];

    for (LLSpatialGroup::drawmap_elem_t::iterator k = draw_info.begin(); k != draw_info.end(); ++k)
    {
        LLDrawInfo *pparams = *k;
        if (pparams)
        {
            pushBatch(*pparams, texture);
        }
    }
}

void LLRenderPass::renderRiggedGroup(LLSpatialGroup* group, U32 type, bool texture)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    LLSpatialGroup::drawmap_elem_t& draw_info = group->mDrawMap[type];
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;

    for (LLSpatialGroup::drawmap_elem_t::iterator k = draw_info.begin(); k != draw_info.end(); ++k)
    {
        LLDrawInfo* pparams = *k;
        if (pparams)
        {
            if (uploadMatrixPalette(pparams->mAvatar, pparams->mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
            {
                pushBatch(*pparams, texture);
            }
        }
    }
}

void LLRenderPass::pushBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    if (texture)
    {
        auto* begin = gPipeline.beginRenderMap(type);
        auto* end = gPipeline.endRenderMap(type);
        for (LLCullResult::drawinfo_iterator i = begin; i != end; )
        {
            LLDrawInfo* pparams = *i;
            LLCullResult::increment_iterator(i, end);

            llassert(pparams); // figure out how null got here, it shouldn't be happening
            if (pparams)
            {
                pushBatch(*pparams, texture, batch_textures);
            }
        }
    }
    else
    {
        pushUntexturedBatches(type);
    }
}

// Match the identity sent by applyModelMatrix. Entry still needs every blocker;
// zero-identity exit fragments are discarded by all focused-depth shaders.
bool LLRenderPass::skipSSSDepth(const LLDrawInfo& params)
{
    if (LLPipeline::sShadowRender && gPipeline.mHairDepthPass != 0)
        return (gPipeline.mHairDepthPass == 1) == (params.mHair && !params.mFullbright);
    return LLPipeline::sShadowRender && gPipeline.mSSSDepthPass == 2 &&
        (!gPipeline.mSSSDepthOpaque || params.mFullbright || !params.mSSSObject);
}

void LLRenderPass::pushUntexturedBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LLDrawInfo* pparams = *i;
        LLCullResult::increment_iterator(i, end);

        if (pparams && pparams->mCount && !skipSSSDepth(*pparams))
        {
            if (!LLPipeline::sShadowRender ||
                LLGLSLShader::sCurBoundShaderPtr != &gDeferredShadowProgram || pparams->mAvatar)
            {
                pushUntexturedBatch(*pparams);
                continue;
            }

            U32 start = pparams->mStart;
            U32 finish = pparams->mEnd;
            U32 count = pparams->mCount;
            // Focused SSS depth additionally requires an identical object identity.
            // Merge only consecutive index ranges; never draw gaps or mutate draw infos.
            while (i != end)
            {
                LLDrawInfo* next = *i;
                if (!next || !next->mCount || next->mAvatar ||
                    next->mVertexBuffer != pparams->mVertexBuffer ||
                    next->mModelMatrix != pparams->mModelMatrix ||
                    next->mHairObject != pparams->mHairObject ||
                    U64(pparams->mOffset) + count != next->mOffset ||
                    (gPipeline.mHairDepthPass != 0 &&
                     (next->mHair && !next->mFullbright) != (pparams->mHair && !pparams->mFullbright)) ||
                    (gPipeline.mSSSDepthPass != 0 &&
                     (next->mFullbright ? nullptr : next->mSSSObject) !=
                     (pparams->mFullbright ? nullptr : pparams->mSSSObject)))
                {
                    break;
                }
#if LL_DARWIN
                if (llmax(finish, U32(next->mEnd)) - llmin(start, U32(next->mStart)) > U32(gGLManager.mGLMaxVertexRange) ||
                    U64(count) + next->mCount > U32(gGLManager.mGLMaxIndexRange))
                {
                    break;
                }
#endif
                start = llmin(start, U32(next->mStart));
                finish = llmax(finish, U32(next->mEnd));
                count += next->mCount;
                LLCullResult::increment_iterator(i, end);
            }
            applyModelMatrix(*pparams);
            pparams->mVertexBuffer->setBuffer();
            pparams->mVertexBuffer->drawRange(LLRender::TRIANGLES, start, finish, count, pparams->mOffset);
        }
    }
}

void LLRenderPass::pushRiggedBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;

    if (texture)
    {
        const LLVOAvatar* lastAvatar = nullptr;
        U64 lastMeshId = 0;
        bool skipLastSkin = false;
        auto* begin = gPipeline.beginRenderMap(type);
        auto* end = gPipeline.endRenderMap(type);
        for (LLCullResult::drawinfo_iterator i = begin; i != end; )
        {
            LLDrawInfo* pparams = *i;
            LLCullResult::increment_iterator(i, end);

            if (pparams && !skipSSSDepth(*pparams) &&
                uploadMatrixPalette(pparams->mAvatar, pparams->mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
            {
                pushBatch(*pparams, texture, batch_textures);
            }
        }
    }
    else
    {
        pushUntexturedRiggedBatches(type);
    }
}

void LLRenderPass::pushUntexturedRiggedBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LLDrawInfo* pparams = *i;
        LLCullResult::increment_iterator(i, end);

        if (pparams && !skipSSSDepth(*pparams) &&
            uploadMatrixPalette(pparams->mAvatar, pparams->mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
        {
            pushUntexturedBatch(*pparams);
        }
    }
}

void LLRenderPass::pushMaskBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    auto* shader = LLGLSLShader::sCurBoundShaderPtr;
    const bool merge = texture && LLPipeline::sShadowRender &&
        (shader == &gDeferredShadowAlphaMaskProgram ||
         shader == &gDeferredShadowFullbrightAlphaMaskProgram || shader == &gDeferredTreeShadowProgram);
    bool alpha_set = false;
    F32 last_alpha = 0.f;
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LLDrawInfo* pparams = *i;
        LLCullResult::increment_iterator(i, end);
        if (pparams && pparams->mCount && !skipSSSDepth(*pparams))
        {
            if (!alpha_set || last_alpha != pparams->mAlphaMaskCutoff)
            {
                shader->setMinimumAlpha(pparams->mAlphaMaskCutoff);
                last_alpha = pparams->mAlphaMaskCutoff;
                alpha_set = true;
            }
            if (!merge || pparams->mAvatar)
            {
                pushBatch(*pparams, texture, batch_textures);
                continue;
            }
            U32 start = pparams->mStart;
            U32 finish = pparams->mEnd;
            U32 count = pparams->mCount;
            // Keep texture bindings and focused-depth identity identical.
            // Combine adjacent indices only.
            while (i != end)
            {
                LLDrawInfo* next = *i;
                if (!next || !next->mCount || next->mAvatar ||
                    next->mVertexBuffer != pparams->mVertexBuffer ||
                    next->mModelMatrix != pparams->mModelMatrix ||
                    next->mHairObject != pparams->mHairObject ||
                    U64(pparams->mOffset) + count != next->mOffset ||
                    next->mAlphaMaskCutoff != pparams->mAlphaMaskCutoff ||
                    next->mTexture != pparams->mTexture ||
                    next->mTextureMatrix != pparams->mTextureMatrix ||
                    (gPipeline.mHairDepthPass != 0 &&
                     (next->mHair && !next->mFullbright) != (pparams->mHair && !pparams->mFullbright)) ||
                    (gPipeline.mSSSDepthPass != 0 &&
                     (next->mFullbright ? nullptr : next->mSSSObject) !=
                     (pparams->mFullbright ? nullptr : pparams->mSSSObject)) ||
                    (batch_textures && next->mTextureList != pparams->mTextureList))
                {
                    break;
                }
#if LL_DARWIN
                if (llmax(finish, U32(next->mEnd)) - llmin(start, U32(next->mStart)) > U32(gGLManager.mGLMaxVertexRange) ||
                    U64(count) + next->mCount > U32(gGLManager.mGLMaxIndexRange))
                {
                    break;
                }
#endif
                start = llmin(start, U32(next->mStart));
                finish = llmax(finish, U32(next->mEnd));
                count += next->mCount;
                LLCullResult::increment_iterator(i, end);
            }
            pushBatchRange(*pparams, batch_textures, start, finish, count);
        }
    }
}

void LLRenderPass::pushRiggedMaskBatches(U32 type, bool texture, bool batch_textures)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* shader = LLGLSLShader::sCurBoundShaderPtr;
    const bool merge = texture && LLPipeline::sShadowRender &&
        (shader == gDeferredShadowAlphaMaskProgram.mRiggedVariant ||
         shader == gDeferredShadowFullbrightAlphaMaskProgram.mRiggedVariant ||
         shader == gDeferredTreeShadowProgram.mRiggedVariant);
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;
    bool alpha_set = false;
    F32 last_alpha = 0.f;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LLDrawInfo* pparams = *i;

        LLCullResult::increment_iterator(i, end);

        llassert(pparams); // figure out how null got here, it shouldn't be happening

        if (pparams && pparams->mCount && !skipSSSDepth(*pparams))
        {
            if (!alpha_set || last_alpha != pparams->mAlphaMaskCutoff)
            {
                LLGLSLShader::sCurBoundShaderPtr->setMinimumAlpha(pparams->mAlphaMaskCutoff);
                last_alpha = pparams->mAlphaMaskCutoff;
                alpha_set = true;
            }

            if (uploadMatrixPalette(pparams->mAvatar, pparams->mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
            {
                if (!merge)
                {
                    pushBatch(*pparams, texture, batch_textures);
                    continue;
                }
                U32 start = pparams->mStart;
                U32 finish = pparams->mEnd;
                U32 count = pparams->mCount;
                // Primitive endpoints preserve each section's identity inside one GPU draw.
                const bool batch_ids = gPipeline.mSSSDepthPass != 0 &&
                    shader == gDeferredTreeShadowProgram.mRiggedVariant && count % 3 == 0 && count / 3 <= 16777216;
                F32 depth_batches[32 * 2]; // Matches treeShadowF.glsl.
                U32 depth_batch_count = 0;
                if (batch_ids)
                {
                    depth_batches[0] = F32(count / 3);
                    depth_batches[1] = gPipeline.getSSSDepthID(pparams->mFullbright ? nullptr : pparams->mSSSObject);
                    depth_batch_count = 1;
                }
                // Shadow masks only need diffuse alpha, but must retain skinning and depth identity.
                while (i != end && depth_batch_count < 32)
                {
                    LLDrawInfo* next = *i;
                    if (!next || !next->mCount || !next->mSkinInfo || count % 3 != 0 || next->mCount % 3 != 0 ||
                        next->mAvatar != pparams->mAvatar || next->getSkinHash() != pparams->getSkinHash() ||
                        next->mVertexBuffer != pparams->mVertexBuffer ||
                        next->mModelMatrix != pparams->mModelMatrix || next->mModelXform != pparams->mModelXform ||
                        next->mHairObject != pparams->mHairObject ||
                        U64(pparams->mOffset) + count != next->mOffset ||
                        next->mAlphaMaskCutoff != pparams->mAlphaMaskCutoff ||
                        next->mTexture != pparams->mTexture || next->mTextureMatrix != pparams->mTextureMatrix ||
                        (gPipeline.mHairDepthPass != 0 &&
                         (next->mHair && !next->mFullbright) != (pparams->mHair && !pparams->mFullbright)) ||
                        (gPipeline.mSSSDepthPass != 0 && !batch_ids &&
                         (next->mFullbright ? nullptr : next->mSSSObject) !=
                         (pparams->mFullbright ? nullptr : pparams->mSSSObject)) ||
                        skipSSSDepth(*next) ||
                        (batch_ids && (U64(count) + next->mCount) / 3 > 16777216) ||
                        (batch_textures && next->mTextureList != pparams->mTextureList))
                    {
                        break;
                    }
#if LL_DARWIN
                    if (llmax(finish, U32(next->mEnd)) - llmin(start, U32(next->mStart)) > U32(gGLManager.mGLMaxVertexRange) ||
                        U64(count) + next->mCount > U32(gGLManager.mGLMaxIndexRange))
                    {
                        break;
                    }
#endif
                    start = llmin(start, U32(next->mStart));
                    finish = llmax(finish, U32(next->mEnd));
                    count += next->mCount;
                    if (batch_ids)
                    {
                        depth_batches[depth_batch_count * 2] = F32(count / 3);
                        depth_batches[depth_batch_count * 2 + 1] =
                            gPipeline.getSSSDepthID(next->mFullbright ? nullptr : next->mSSSObject);
                        ++depth_batch_count;
                    }
                    LLCullResult::increment_iterator(i, end);
                }
                pushBatchRange(*pparams, batch_textures, start, finish, count,
                    depth_batches, depth_batch_count > 1 ? depth_batch_count : 0);
            }
        }
    }
}

void LLRenderPass::applyModelMatrix(const LLDrawInfo& params)
{
    if (LLPipeline::sShadowRender && LLGLSLShader::sCurBoundShaderPtr)
    {
        gPipeline.setSSSDepthUniforms(*LLGLSLShader::sCurBoundShaderPtr,
            params.mFullbright ? nullptr : params.mSSSObject);
        gPipeline.setHairDepthUniforms(*LLGLSLShader::sCurBoundShaderPtr, params.mHair && !params.mFullbright);
    }
    // Shadow shaders do not write the G-buffer's skin-scattering marker.
    if (!LLPipeline::sShadowRender && LLGLSLShader::sCurBoundShaderPtr)
    {
        static LLCachedControl<bool> sss_enabled(gSavedSettings, "BoxxySSSEnabled", true);
        static const LLStaticHashedString sss_object("sss_object"), ssgi_avatar("ssgi_avatar"), hair_object("hair_object");
        LLGLSLShader::sCurBoundShaderPtr->uniform1f(ssgi_avatar, params.mSSGIAvatar ? 1.f : 0.f);
        const bool hair = params.mHair && !params.mFullbright &&
            !gCubeSnapshot && !LLPipeline::sImpostorRender && !LLPipeline::sRenderingHUDs &&
            LLVOVolume::isHairInRange(params.mHairObject);
        LLGLSLShader::sCurBoundShaderPtr->uniform1f(hair_object, hair ? 1.f : 0.f);
        if (hair) gPipeline.bindHairSettings(*LLGLSLShader::sCurBoundShaderPtr);
        const bool skin = params.mSSS && sss_enabled && !gCubeSnapshot && !LLPipeline::sImpostorRender;
        LLGLSLShader::sCurBoundShaderPtr->uniform1f(sss_object, skin ? 1.f : 0.f);
        if (skin && LLGLSLShader::sCurBoundShaderPtr->getUniformLocation(sss_object) >= 0)
        {
            gPipeline.mHasSSSGeometry = true;
            params.mSSSFrameTag = gPipeline.mSSSFrameTag;
        }
    }
    applyModelMatrix(params.mModelMatrix, params.mModelXform);
    static LLCachedControl<bool> hair_physics(gSavedSettings, "BoxxyHairPhysicsEnabled", false);
    static const LLStaticHashedString hair_root_radius("hair_root_radius");
    // applyModelMatrix already cleared the bend; ordinary geometry needs no guide setup.
    if (params.mHair && hair_physics && LLGLSLShader::sCurBoundShaderPtr &&
        LLGLSLShader::sCurBoundShaderPtr->getUniformLocation(hair_root_radius) >= 0)
    {
        applyHairDeform(getHairDeform(params));
    }
}

LLMatrix4 LLRenderPass::getModelMatrix(const LLDrawInfo& params, LLVector3& origin)
{
    LLMatrix4 model = getModelMatrix(params.mModelMatrix, params.mModelXform, origin);
    if (params.mAvatar && params.mSkinInfo)
        origin = params.mAvatar.get()->updateSkinInfoMatrixPalette(params.mSkinInfo).mRenderOrigin;
    return model;
}

LLHairDeform LLRenderPass::getHairDeform(const LLDrawInfo& params)
{
    LLHairDeform hair;
    if (!params.mHair || !params.mHairObject || gCubeSnapshot || LLPipeline::sImpostorRender || LLPipeline::sRenderingHUDs)
        return hair;
    const auto* volume = dynamic_cast<const LLVOVolume*>(params.mHairObject);
    LLVector3 pivot;
    LLQuaternion head_rotation;
    if (!volume || !volume->getHairPhysicsFrame(pivot, head_rotation)) return hair;
    LLVector3 origin;
    const LLMatrix4 model = getModelMatrix(params, origin);
    pivot -= origin;
    const glm::mat4 model_gl = glm::make_mat4(&model.mMatrix[0][0]);
    // Cancel large world coordinates and orient the ropes with the head.
    const LLMatrix4 head_inverse(~head_rotation);
    const glm::mat4 to_local = glm::make_mat4(&head_inverse.mMatrix[0][0]) * glm::translate(glm::mat4(1.f),
        -glm::vec3(pivot.mV[0], pivot.mV[1], pivot.mV[2])) * model_gl;
    if (fabsf(glm::determinant(to_local)) < 1.e-10f) return hair;
    hair.localFromModel = LLMatrix4(glm::value_ptr(to_local));
    hair.modelFromLocal = LLMatrix4(glm::value_ptr(glm::inverse(to_local)));
    static LLCachedControl<F32> root_radius(gSavedSettings, "BoxxyHairPhysicsRootRadius", 0.15f);
    hair.guideFrame = LLHairMesh::guideFrame();
    if (hair.guideFrame)
    {
        hair.radius = llclamp(F32(root_radius), .03f, .35f);
        hair.guideBinding = LLHairMesh::guideBinding(volume->getID());
    }
    return hair;
}

void LLRenderPass::applyHairDeform(const LLHairDeform& hair, bool previous)
{
    auto* shader = LLGLSLShader::sCurBoundShaderPtr;
    if (!shader) return;
    shader->uniform1f(LLStaticHashedString(previous ? "hair_previous_root_radius" : "hair_root_radius"), hair.radius);
    LLHairMesh::bindGuides(*shader, hair.guideFrame, previous);
    shader->uniform1i(LLStaticHashedString(previous ? "hair_previous_guide_bind" : "hair_guide_bind"), hair.guideBinding);
    if (hair.radius <= 0.f) return;
    shader->uniformMatrix4fv(LLStaticHashedString(previous ? "hair_previous_local_from_model" : "hair_local_from_model"),
        1, false, &hair.localFromModel.mMatrix[0][0]);
    shader->uniformMatrix4fv(LLStaticHashedString(previous ? "hair_previous_model_from_local" : "hair_model_from_local"),
        1, false, &hair.modelFromLocal.mMatrix[0][0]);
}

LLMatrix4 LLRenderPass::getModelMatrix(const LLMatrix4* model_matrix, const LLXformMatrix* model_xform, LLVector3& origin)
{
    LLMatrix4 model;
    origin.clear();
    if (model_matrix)
    {
        model = *model_matrix;
        if (model_xform)
        {
            origin = model_xform->getRoot()->getPosition();
            model.setTranslation(model_xform->getWorldPositionRelativeTo(origin));
        }
    }
    return model;
}

void LLRenderPass::applyModelMatrix(const LLMatrix4* model_matrix, const LLXformMatrix* model_xform)
{
    static const LLStaticHashedString hair_root_radius("hair_root_radius");
    if (LLGLSLShader::sCurBoundShaderPtr)
        LLGLSLShader::sCurBoundShaderPtr->uniform1f(hair_root_radius, 0.f);
    if (model_matrix != gGLLastMatrix)
    {
        gGLLastMatrix = model_matrix;
        gGL.matrixMode(LLRender::MM_MODELVIEW);
        gGL.loadMatrix(gGLModelView);
        if (model_xform)
        {
            LLVector3 origin;
            const LLMatrix4 model = getModelMatrix(model_matrix, model_xform, origin);
            const glm::dmat4 view = glm::translate(glm::dmat4(glm::make_mat4(gGLModelView)),
                glm::dvec3(origin.mV[0], origin.mV[1], origin.mV[2]));
            const glm::mat4 modelview(view * glm::dmat4(glm::make_mat4(&model.mMatrix[0][0])));
            gGL.loadMatrix(glm::value_ptr(modelview));
        }
        else if (model_matrix)
        {
            gGL.multMatrix((GLfloat*) model_matrix->mMatrix);
        }
        gPipeline.mMatrixOpCount++;
    }
}

void LLRenderPass::pushBatch(LLDrawInfo& params, bool texture, bool batch_textures)
{
    llassert(texture);
    pushBatchRange(params, batch_textures, params.mStart, params.mEnd, params.mCount);
}

void LLRenderPass::pushBatchRange(LLDrawInfo& params, bool batch_textures, U32 start, U32 end, U32 count,
                                const F32* sss_depth_batches, U32 sss_depth_batch_count)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    if (!count || skipSSSDepth(params))
    {
        return;
    }

    applyModelMatrix(params);

    if (sss_depth_batch_count)
    {
        auto* shader = LLGLSLShader::sCurBoundShaderPtr;
        shader->uniform1i(LLStaticHashedString("sss_depth_batch_count"), sss_depth_batch_count);
        shader->uniform2fv(LLStaticHashedString("sss_depth_batches"), sss_depth_batch_count, sss_depth_batches);
    }

    bool tex_setup = false;

    {
        if (batch_textures && params.mTextureList.size() > 1)
        {
            for (U32 i = 0; i < params.mTextureList.size(); ++i)
            {
                if (params.mTextureList[i].notNull())
                {
                    gGL.getTexUnit(i)->bindFast(params.mTextureList[i]);
                }
                else if (LLPipeline::sShadowRender)
                {
                    // Sparse indexed batches must not inherit a previous draw's texture.
                    gGL.getTexUnit(i)->bindFast(LLViewerFetchedTexture::sWhiteImagep);
                }
            }
        }
        else
        { //not batching textures or batch has only 1 texture -- might need a texture matrix
            if (params.mTexture.notNull())
            {
                gGL.getTexUnit(0)->bindFast(params.mTexture);
                if (params.mTextureMatrix)
                {
                    tex_setup = true;
                    gGL.getTexUnit(0)->activate();
                    gGL.matrixMode(LLRender::MM_TEXTURE);
                    gGL.loadMatrix((GLfloat*) params.mTextureMatrix->mMatrix);
                    gPipeline.mTextureMatrixOps++;
                }
            }
            else
            {
                gGL.getTexUnit(0)->unbindFast(LLTexUnit::TT_TEXTURE);
            }
        }
    }

    params.mVertexBuffer->setBuffer();
    params.mVertexBuffer->drawRange(LLRender::TRIANGLES, start, end, count, params.mOffset);

    if (tex_setup)
    {
        gGL.matrixMode(LLRender::MM_TEXTURE0);
        gGL.loadIdentity();
        gGL.matrixMode(LLRender::MM_MODELVIEW);
    }
}

void LLRenderPass::pushUntexturedBatch(LLDrawInfo& params)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;

    if (!params.mCount || skipSSSDepth(params))
    {
        return;
    }

    applyModelMatrix(params);

    params.mVertexBuffer->setBuffer();
    params.mVertexBuffer->drawRange(LLRender::TRIANGLES, params.mStart, params.mEnd, params.mCount, params.mOffset);
}

// static
bool LLRenderPass::hasRiggedPalette(LLDrawInfo& params)
{
    return params.mAvatar && params.mSkinInfo &&
        !params.mAvatar->updateSkinInfoMatrixPalette(params.mSkinInfo).mMatrixPalette.empty();
}

bool LLRenderPass::uploadMatrixPalette(LLDrawInfo& params)
{
    // upload matrix palette to shader
    return !skipSSSDepth(params) && uploadMatrixPalette(params.mAvatar, params.mSkinInfo);
}

//static
bool LLRenderPass::uploadMatrixPalette(LLVOAvatar* avatar, LLMeshSkinInfo* skinInfo)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR;

    if (!avatar)
    {
        return false;
    }
    const LLVOAvatar::MatrixPaletteCache& mpc = avatar->updateSkinInfoMatrixPalette(skinInfo);
    U32 count = static_cast<U32>(mpc.mMatrixPalette.size());

    if (count == 0)
    {
        //skin info not loaded yet, don't render
        return false;
    }

    LLGLSLShader::sCurBoundShaderPtr->setMatrixPaletteOrigin(mpc.mRenderOrigin);
    LLGLSLShader::sCurBoundShaderPtr->uniformMatrix3x4fv(LLViewerShaderMgr::AVATAR_MATRIX,
        count,
        false,
        (GLfloat*)&(mpc.mGLMp[0]));

    return true;
}

// Returns true if rendering should proceed
//static
bool LLRenderPass::uploadMatrixPalette(LLVOAvatar* avatar, LLMeshSkinInfo* skinInfo, const LLVOAvatar*& lastAvatar, U64& lastMeshId, bool& skipLastSkin)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR;

    llassert(skinInfo);
    llassert(LLGLSLShader::sCurBoundShaderPtr);

    if (!avatar)
    {
        return false;
    }

    if (avatar == lastAvatar && skinInfo->mHash == lastMeshId)
    {
        return !skipLastSkin;
    }

    const LLVOAvatar::MatrixPaletteCache& mpc = avatar->updateSkinInfoMatrixPalette(skinInfo);
    U32 count = static_cast<U32>(mpc.mMatrixPalette.size());
    // skipLastSkin -> skin info not loaded yet, don't render
    skipLastSkin = !bool(count);
    lastAvatar = avatar;
    lastMeshId = skinInfo->mHash;

    if (!skipLastSkin)
    {
        LLGLSLShader::sCurBoundShaderPtr->setMatrixPaletteOrigin(mpc.mRenderOrigin);
        LLGLSLShader::sCurBoundShaderPtr->uniformMatrix3x4fv(LLViewerShaderMgr::AVATAR_MATRIX,
            count,
            false,
            (GLfloat*)&(mpc.mGLMp[0]));
    }

    return !skipLastSkin;
}

// Returns true if rendering should proceed
//static
bool LLRenderPass::uploadMatrixPalette(LLVOAvatar* avatar, LLMeshSkinInfo* skinInfo, const LLVOAvatar*& lastAvatar, U64& lastMeshId, const LLGLSLShader*& lastAvatarShader, bool& skipLastSkin)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR;

    llassert(skinInfo);
    llassert(LLGLSLShader::sCurBoundShaderPtr);

    if (!avatar)
    {
        return false;
    }

    if (avatar == lastAvatar && skinInfo->mHash == lastMeshId && lastAvatarShader == LLGLSLShader::sCurBoundShaderPtr)
    {
        return !skipLastSkin;
    }

    const LLVOAvatar::MatrixPaletteCache& mpc = avatar->updateSkinInfoMatrixPalette(skinInfo);
    U32 count = static_cast<U32>(mpc.mMatrixPalette.size());
    // skipLastSkin -> skin info not loaded yet, don't render
    skipLastSkin = !bool(count);
    lastAvatar = avatar;
    lastMeshId = skinInfo->mHash;
    lastAvatarShader = LLGLSLShader::sCurBoundShaderPtr;

    if (!skipLastSkin)
    {
        LLGLSLShader::sCurBoundShaderPtr->setMatrixPaletteOrigin(mpc.mRenderOrigin);
        LLGLSLShader::sCurBoundShaderPtr->uniformMatrix3x4fv(LLViewerShaderMgr::AVATAR_MATRIX,
            count,
            false,
            (GLfloat*)&(mpc.mGLMp[0]));
    }

    return !skipLastSkin;
}

void setup_texture_matrix(LLDrawInfo& params)
{
    if (params.mTextureMatrix)
    { //special case implementation of texture animation here because of special handling of textures for PBR batches
        gGL.getTexUnit(0)->activate();
        gGL.matrixMode(LLRender::MM_TEXTURE);
        gGL.loadMatrix((GLfloat*)params.mTextureMatrix->mMatrix);
        gPipeline.mTextureMatrixOps++;
    }
}

void teardown_texture_matrix(LLDrawInfo& params)
{
    if (params.mTextureMatrix)
    {
        gGL.matrixMode(LLRender::MM_TEXTURE0);
        gGL.loadIdentity();
        gGL.matrixMode(LLRender::MM_MODELVIEW);
    }
}

void LLRenderPass::pushGLTFBatches(U32 type, bool textured)
{
    if (textured)
    {
        pushGLTFBatches(type);
    }
    else
    {
        pushUntexturedGLTFBatches(type);
    }
}

void LLRenderPass::pushGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushGLTFBatch");
        LLDrawInfo& params = **i;
        LLCullResult::increment_iterator(i, end);

        pushGLTFBatch(params);
    }
}

void LLRenderPass::pushUntexturedGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushGLTFBatch");
        LLDrawInfo& params = **i;
        LLCullResult::increment_iterator(i, end);

        pushUntexturedGLTFBatch(params);
    }
}

// static
void LLRenderPass::pushGLTFBatch(LLDrawInfo& params)
{
    if (skipSSSDepth(params)) return;
    auto& mat = params.mGLTFMaterial;

    if (mat.notNull())
    {
        mat->bind(params.mTexture);
    }

    LLGLDisable cull_face(mat.notNull() && mat->mDoubleSided ? GL_CULL_FACE : 0);

    setup_texture_matrix(params);

    applyModelMatrix(params);

    params.mVertexBuffer->setBuffer();
    params.mVertexBuffer->drawRange(LLRender::TRIANGLES, params.mStart, params.mEnd, params.mCount, params.mOffset);

    teardown_texture_matrix(params);
}

// static
void LLRenderPass::pushUntexturedGLTFBatch(LLDrawInfo& params)
{
    if (skipSSSDepth(params)) return;
    auto& mat = params.mGLTFMaterial;

    LLGLDisable cull_face(mat->mDoubleSided ? GL_CULL_FACE : 0);

    applyModelMatrix(params);

    params.mVertexBuffer->setBuffer();
    params.mVertexBuffer->drawRange(LLRender::TRIANGLES, params.mStart, params.mEnd, params.mCount, params.mOffset);
}

void LLRenderPass::pushRiggedGLTFBatches(U32 type, bool textured)
{
    if (textured)
    {
        pushRiggedGLTFBatches(type);
    }
    else
    {
        pushUntexturedRiggedGLTFBatches(type);
    }
}

void LLRenderPass::pushRiggedGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;

    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushRiggedGLTFBatch");
        LLDrawInfo& params = **i;
        LLCullResult::increment_iterator(i, end);

        pushRiggedGLTFBatch(params, lastAvatar, lastMeshId, skipLastSkin);
    }
}

void LLRenderPass::pushUntexturedRiggedGLTFBatches(U32 type)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    const LLVOAvatar* lastAvatar = nullptr;
    U64 lastMeshId = 0;
    bool skipLastSkin = false;

    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    for (LLCullResult::drawinfo_iterator i = begin; i != end; )
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("pushRiggedGLTFBatch");
        LLDrawInfo& params = **i;
        LLCullResult::increment_iterator(i, end);

        pushUntexturedRiggedGLTFBatch(params, lastAvatar, lastMeshId, skipLastSkin);
    }
}


// static
void LLRenderPass::pushRiggedGLTFBatch(LLDrawInfo& params, const LLVOAvatar*& lastAvatar, U64& lastMeshId, bool& skipLastSkin)
{
    if (!skipSSSDepth(params) &&
        uploadMatrixPalette(params.mAvatar, params.mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
    {
        pushGLTFBatch(params);
    }
}

// static
void LLRenderPass::pushUntexturedRiggedGLTFBatch(LLDrawInfo& params, const LLVOAvatar*& lastAvatar, U64& lastMeshId, bool& skipLastSkin)
{
    if (!skipSSSDepth(params) &&
        uploadMatrixPalette(params.mAvatar, params.mSkinInfo, lastAvatar, lastMeshId, skipLastSkin))
    {
        pushUntexturedGLTFBatch(params);
    }
}

