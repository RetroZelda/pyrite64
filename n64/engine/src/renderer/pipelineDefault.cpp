/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#include <algorithm>
#include <cmath>

#include "../debug/overlay.h"
#include "renderer/pipeline.h"
#include "debug/debugDraw.h"
#include "lib/memory.h"
#include "renderer/drawLayer.h"
#include "scene/globalState.h"
#include "scene/scene.h"
#include "vi/swapChain.h"

namespace
{
  // Fork: the frozen frame's blur. Draws all of 'src' over all of 'dst', which becomes the color image,
  // whatever their sizes: each dst pixel samples src under its middle, moved by (ox, oy) texels. The RDP
  // filters with texel centres on whole coordinates, so with the median filter a 2:1 shrink gives each pixel
  // the average of the 2x2 texels under it, and a same-size pass moved by 0.5 the average of a pixel and its
  // neighbours on one side. TMEM is loaded in strips of whole rows, each with every row its filter reaches;
  // the tile clamps at the strip's ends, which are the picture's own edges where they matter.
  void resample(const surface_t &src, const surface_t &dst, float ox = 0.0f, float oy = 0.0f)
  {
    rdpq_set_color_image(&dst);

    const float kx = (float)src.width / (float)dst.width;
    const float ky = (float)src.height / (float)dst.height;
    // a TMEM row is padded to 8 bytes, and a 32-bit texture fills both halves of TMEM at half the pitch
    const bool is32 = TEX_FORMAT_BITDEPTH(surface_get_format(&src)) == 32;
    const int pitch = ((src.width * 2) + 7) & ~7;
    const int rowsMax = (is32 ? 2048 : 4096) / pitch;
    const int lastRow = src.height - 1;

    // the src row a dst row samples, the filter reaching one row further
    auto rowOf = [&](int y) { return (int)floorf(((float)y + 0.5f) * ky - 0.5f + oy); };

    // the tile starts one texel in, so no coordinate is negative (texel = coordinate - 1) and clamping works
    rdpq_texparms_t parms{};
    parms.s.translate = 1.0f;
    parms.t.translate = 1.0f;

    int y = 0;
    while(y < dst.height)
    {
      const int r0 = std::clamp(rowOf(y), 0, lastRow);
      int n = 1;
      while(y + n < dst.height && std::min(rowOf(y + n) + 1, lastRow) - r0 + 1 <= rowsMax)++n;
      const int r1 = std::clamp(rowOf(y + n - 1) + 1, 0, lastRow);

      surface_t strip = surface_make_sub(const_cast<surface_t*>(&src), 0, r0, src.width, r1 - r0 + 1);
      rdpq_tex_upload(TILE0, &strip, &parms);

      const float s0 = 0.5f * kx - 0.5f + ox + 1.0f;
      const float t0 = ((float)y + 0.5f) * ky - 0.5f + oy - (float)r0 + 1.0f;
      rdpq_texture_rectangle_scaled(TILE0, 0, y, dst.width, y + n,
        s0, t0, s0 + kx * (float)dst.width, t0 + ky * (float)n);
      y += n;
    }
  }

  // Fork: a view of 'w' x 'h' RGBA16 pixels at 'at', which moves on to the next 64-byte boundary (the RDP's
  // rule for a color image)
  surface_t viewAt(uint8_t* &at, uint16_t w, uint16_t h)
  {
    uint16_t stride = (w * 2 + 7) & ~7;
    surface_t s = surface_make(at, FMT_RGBA16, w, h, stride);
    at += (stride * h + 63) & ~63;
    return s;
  }
}

void P64::RenderPipeline::setupLayer()
{
  rdpq_mode_begin();
    rdpq_set_mode_standard();
    rdpq_mode_antialias(AA_NONE);
    rdpq_mode_zbuf(true, true);
    rdpq_mode_persp(true);
    rdpq_mode_filter(FILTER_BILINEAR);
    rdpq_mode_dithering(DITHER_NONE_NONE);
    rdpq_mode_blender(0);
    rdpq_mode_fog(0);
  rdpq_mode_end();
}

void P64::RenderPipeline::endCamera(Camera&)
{
  DrawLayer::draw3D();
  DrawLayer::drawPtx();
}

void P64::RenderPipelineDefault::init()
{
  tex_format_t fmt = (scene.getConf().flags & SceneConf::FLAG_SCR_32BIT) ? FMT_RGBA32 : FMT_RGBA16;
  for(auto &fb : surfFbColor) {
    fb = surface_alloc(fmt, state.screenSize[0], state.screenSize[1]);
  }

  VI::SwapChain::setFrameBuffers(surfFbColor);

  VI::SwapChain::setDrawPass([this](surface_t *surf, uint32_t fbIndex, auto done) {
    surfColor = surf;
    surfDepth = &Mem::allocDepthBuffer(state.screenSize[0], state.screenSize[1]);

    rdpq_attach(surf, surfDepth);
    scene.draw(VI::SwapChain::getDeltaTime());

    if(capturedThisPass && freeze == Freeze::CAPTURE) {
      // Fork: the frozen frame: this framebuffer stays as the cameras left it, without the debug overlay
      VI::SwapChain::holdFrame(fbIndex);
      heldFbIndex = fbIndex;
      freeze = Freeze::HELD;
    } else {
      Debug::Overlay::draw(surf);
    }
    capturedThisPass = false;
    rdpq_detach_cb((void(*)(void*))((void*)done), (void*)fbIndex);
  });
}

P64::RenderPipelineDefault::~RenderPipelineDefault()
{
  if(freeze == Freeze::HELD)VI::SwapChain::releaseFrame();
  for(auto &fb : surfFbColor) {
    if(fb.buffer)surface_free(&fb);
  }
  Mem::freeDepthBuffer();
}

void P64::RenderPipelineDefault::beginFrame()
{
  if(freeze == Freeze::HELD) {
    // Fork: the frozen frame covers the screen, and the z-buffer holds its blurred copy: no clears
    drawFrozenFrame();
    return;
  }

  setupLayer();

  // Fork: after a frozen frame the z-buffer holds the blurred copy, cleared even where depth is kept
  if((scene.getConf().flags & SceneConf::FLAG_CLR_DEPTH) || clearDepthOnce) {
    t3d_screen_clear_depth();
    clearDepthOnce = false;
  }
  if(scene.getConf().flags & SceneConf::FLAG_CLR_COLOR) {
    t3d_screen_clear_color(scene.getConf().clearColor);
  }
}

void P64::RenderPipelineDefault::endFrame()
{
  if(freeze == Freeze::CAPTURE) {
    // Fork: the frozen frame is taken here, after the cameras and before any 2D, which it leaves out
    captureFrame();
    capturedThisPass = true;
  } else {
    DrawLayer::draw2D();
  }

  DrawLayer::nextFrame();
}

void P64::RenderPipelineDefault::freezeFrame()
{
  if(freeze != Freeze::NONE)return;
  const bool is32 = TEX_FORMAT_BITDEPTH(surface_get_format(&surfFbColor[0])) == 32;
  assertf(state.screenSize[0] <= (is32 ? 512 : 1024),
    "freezeFrame: a %d-bit framebuffer %d pixels wide is too wide to shrink", is32 ? 32 : 16, (int)state.screenSize[0]);
  freeze = Freeze::CAPTURE;
}

void P64::RenderPipelineDefault::setFrozenBlur(float amount, float dim)
{
  frozenBlur = amount;
  frozenDim = dim;
}

void P64::RenderPipelineDefault::releaseFrame()
{
  if(freeze == Freeze::HELD) {
    VI::SwapChain::releaseFrame();
    clearDepthOnce = true;
  }
  freeze = Freeze::NONE;
  frozenBlur = 0.0f;
  frozenDim = 1.0f;
}

void P64::RenderPipelineDefault::captureFrame()
{
  // the frame is read back as a texture: everything drawn so far must be in memory first. A full sync, as
  // libdragon's own offscreen drawing has (rdpq_detach) before its surface is used as a texture; once a pause
  rdpq_sync_full(nullptr, nullptr);

  // the blurred copies live in the z-buffer: the 3D is drawn, and nothing needs depth until releaseFrame()
  uint8_t *at = (uint8_t*)surfDepth->buffer;
  surfBlur = viewAt(at, surfDepth->width / 2, surfDepth->height / 2);
  surfBlurStep[0] = viewAt(at, surfDepth->width / 4, surfDepth->height / 4);
  surfBlurStep[1] = viewAt(at, surfDepth->width / 4, surfDepth->height / 4);
  assert(at <= (uint8_t*)surfDepth->buffer + surfDepth->stride * surfDepth->height);

  rdpq_set_mode_standard();
  rdpq_mode_begin();
    rdpq_mode_combiner(RDPQ_COMBINER_TEX);
    rdpq_mode_filter(FILTER_MEDIAN);
    rdpq_mode_dithering(DITHER_NONE_NONE);
    rdpq_mode_antialias(AA_NONE);
    rdpq_mode_zbuf(false, false);
    rdpq_mode_blender(0);
  rdpq_mode_end();

  resample(*surfColor, surfBlur);                          // half size: each pixel the average of 2x2
  resample(surfBlur, surfBlurStep[0]);                     // quarter size, the same again
  resample(surfBlurStep[0], surfBlurStep[1], 0.5f, 0.5f);  // each pixel with its right and lower neighbours,
  resample(surfBlurStep[1], surfBlurStep[0], -0.5f, -0.5f); // then its left and upper ones: a [1 2 1] blur
  rdpq_mode_filter(FILTER_BILINEAR);
  resample(surfBlurStep[0], surfBlur);                     // back up to half size, stretched again each frame

  rdpq_set_color_image(surfColor);
}

void P64::RenderPipelineDefault::drawFrozenFrame()
{
  const float amount = std::clamp(frozenBlur, 0.0f, 1.0f);
  const float dim = std::clamp(frozenDim, 0.0f, 1.0f);

  if(amount < 1.0f) {
    // the kept frame as it was, under the cross-fade
    surface_t *kept = VI::SwapChain::getFrameBuffer(heldFbIndex);
    if(TEX_FORMAT_BITDEPTH(surface_get_format(kept)) == 16) {
      rdpq_set_mode_copy(false);
    } else {
      rdpq_set_mode_standard();
      rdpq_mode_combiner(RDPQ_COMBINER_TEX);
    }
    rdpq_tex_blit(kept, 0, 0, nullptr);
  }

  if(amount > 0.0f) {
    const auto d = (uint8_t)(dim * 255.0f + 0.5f);
    rdpq_set_mode_standard();
    rdpq_mode_begin();
      rdpq_mode_combiner(RDPQ_COMBINER1((TEX0,0,PRIM,0), (0,0,0,PRIM)));
      rdpq_mode_blender(amount < 1.0f ? RDPQ_BLENDER_MULTIPLY : 0);
      rdpq_mode_filter(FILTER_BILINEAR);
      rdpq_mode_dithering(DITHER_SQUARE_NONE);
    rdpq_mode_end();
    rdpq_set_prim_color(RGBA32(d, d, d, (uint8_t)(amount * 255.0f + 0.5f)));
    resample(surfBlur, *surfColor);
  }

  // the 2D layers and the debug overlay go on from the standard mode, depth off
  rdpq_set_mode_standard();
}
