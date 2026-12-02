/**
 * Performance evaluation only (branch perf/n1-eval), see debug/perfLog.h
 */
#include "debug/perfLog.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <rspq_constants.h>
#include <rspq_profile.h>

#include "scene/scene.h"
#include "scene/camera.h"
#include "assets/assetManager.h"
#include "vi/swapChain.h"
#include "audio/audioManager.h"
#include "../audio/audioManagerPrivate.h"

// libdragon's internal time accounting (src/accounting_internal.h): where the CPU was blocked
extern "C" uint64_t acct_get_ticks(int cat);
// libdragon's count of the syncpoints the RSP has reached (rspq.c)
extern "C" volatile int __rspq_syncpoints_done[4];

namespace P64::Script
{
  extern const char* const scriptNames[];
  extern const size_t numNames;
}

namespace P64::Debug::PerfLog
{
  bool active = false;
  uint64_t phase[PHASE_COUNT]{};
  uint32_t counter[COUNTER_COUNT]{};
  uint32_t drawCalls[32]{};
  uint64_t collStage[12]{};
  uint32_t skipDrawMask = 0;
  bool skip2D = false;
  bool compTimers = true;
  uint32_t cullMode = CULL_DEFAULT;
  uint32_t culledModels = 0;
  uint32_t culledParts = 0;
  uint32_t drawnParts = 0;
  uint32_t staticModels = 0;
  bool snap = false;
  bool snapWindows = false;
}

namespace
{
  using namespace P64::Debug::PerfLog;

  constexpr uint32_t MAX_SCRIPTS = 256;
  constexpr uint32_t MAX_USER = 24;
  constexpr uint32_t ACCT_COUNT = 8;

  struct Acc { uint64_t upd; uint64_t draw; uint32_t n; };
  struct UserAcc { char name[20]; uint64_t upd; uint64_t draw; };

  char tag[64]{};
  bool pending = false;       // begin() was called, the window opens at the next frame boundary
  uint32_t framesLeft = 0;
  uint32_t framesTotal = 0;
  uint32_t autoFrames = 0;
  uint32_t windowId = 0;

  uint64_t lastBoundary = 0;
  uint64_t frameSum = 0;
  uint64_t frameMin = 0;
  uint64_t frameMax = 0;

  Acc comp[32]{};
  Acc script[MAX_SCRIPTS]{};
  UserAcc user[MAX_USER]{};
  uint32_t userCount = 0;

  uint64_t acctStart[ACCT_COUNT]{};
  uint64_t audioTicks = 0;

  // render pass markers, per frame buffer
  volatile uint64_t tDrawBegin[3]{};
  volatile uint64_t tDrawEnd[3]{};
  volatile uint64_t tRspDone[3]{};
  volatile int rspSync[3]{};         // the syncpoint queued at the end of each pass
  volatile uint8_t rspWaiting[3]{};
  bool spHandlerSet = false;

  // SP interrupt: libdragon runs syncpoint callbacks later, from the main thread, so the moment the RSP
  // reaches the end of a pass is taken here. This handler may run before or after libdragon's own, which
  // counts the syncpoint and clears its signal: both orders give the same number.
  void onSpInterrupt()
  {
    const int done = __rspq_syncpoints_done[0] + ((*SP_STATUS & SP_STATUS_SIG_SYNCPOINT) ? 1 : 0);
    for(uint32_t i = 0; i < 3; ++i) {
      if(rspWaiting[i] && (int)((uint32_t)rspSync[i] - (uint32_t)done) <= 0) {
        rspWaiting[i] = 0;
        tRspDone[i] = get_ticks();
      }
    }
  }
  volatile uint64_t gpuCpu = 0;   // drawBegin -> drawEnd
  volatile uint64_t gpuRsp = 0;   // drawBegin -> RSP done
  volatile uint64_t gpuRdp = 0;   // drawBegin -> RDP done
  volatile uint32_t gpuN = 0;
  volatile uint32_t dpLast[4]{};
  volatile uint64_t dpSum[4]{};   // DP_CLOCK, DP_BUSY, DP_PIPE_BUSY, DP_TMEM_BUSY deltas (24 bit counters)

  struct SnapRec
  {
    uint32_t asset; uint32_t uid; uint32_t parts; uint32_t verts;
    fm_vec3_t center; float radius;
    fm_vec3_t pos; fm_vec3_t scale; fm_quat_t rot; float vertexScale;
    uint32_t mask[SNAP_MASK_WORDS];
    char state;
  };
  constexpr uint32_t MAX_SNAP = 96;
  SnapRec snaps[MAX_SNAP];
  uint32_t snapCount = 0;

  // pixel check (see pixelCheck() in the header)
  enum class Chk : uint8_t { Off, Asked, DrawA, DrawB, DrawC };
  Chk chk = Chk::Off;
  char chkTag[64]{};
  uint32_t chkCull = 0;
  uint32_t chkSavedCull = 0;
  bool chkSaved2D = false;
  uint32_t chkLastFb = 0;      // frame buffer of the frame drawn last
  uint32_t chkOlderFb = 0;     // ... and of the frame before that one
  uint32_t chkPrevFb = 0;      // the control frame, kept for the comparison with the culled one
  uint32_t chkFbBefore() { return chkOlderFb; }
  uint32_t chkCtl[6]{};

  // counts the pixels that differ between two frame buffers: out = count, max channel step, box x0,y0,x1,y1
  void compareFrames(uint32_t fbA, uint32_t fbB, uint32_t out[6])
  {
    const surface_t* a = P64::VI::SwapChain::getFrameBuffer(fbA);
    const surface_t* b = P64::VI::SwapChain::getFrameBuffer(fbB);
    out[0] = 0; out[1] = 0; out[2] = a->width; out[3] = a->height; out[4] = 0; out[5] = 0;
    const bool is16 = TEX_FORMAT_BITDEPTH(surface_get_format(a)) == 16;
    for(uint32_t y = 0; y < a->height; ++y) {
      const uint8_t* ra = (const uint8_t*)a->buffer + y * a->stride;
      const uint8_t* rb = (const uint8_t*)b->buffer + y * b->stride;
      if(memcmp(ra, rb, a->width * (is16 ? 2 : 4)) == 0) continue;
      for(uint32_t x = 0; x < a->width; ++x) {
        uint32_t d = 0;
        if(is16) {
          const uint16_t pa = ((const uint16_t*)ra)[x], pb = ((const uint16_t*)rb)[x];
          if((pa >> 1) == (pb >> 1)) continue;   // bit 0 is coverage, not colour
          for(int sh = 1; sh < 16; sh += 5) {
            const int da = (pa >> sh) & 31, db = (pb >> sh) & 31;
            const uint32_t dd = (uint32_t)(da > db ? da - db : db - da);
            if(dd > d) d = dd;
          }
        } else {
          const uint32_t pa = ((const uint32_t*)ra)[x], pb = ((const uint32_t*)rb)[x];
          if((pa >> 8) == (pb >> 8)) continue;
          for(int sh = 8; sh < 32; sh += 8) {
            const int da = (pa >> sh) & 255, db = (pb >> sh) & 255;
            const uint32_t dd = (uint32_t)(da > db ? da - db : db - da);
            if(dd > d) d = dd;
          }
        }
        out[0] += 1;
        if(d > out[1]) out[1] = d;
        if(x < out[2]) out[2] = x;
        if(y < out[3]) out[3] = y;
        if(x > out[4]) out[4] = x;
        if(y > out[5]) out[5] = y;
      }
    }
    if(out[0] == 0) { out[2] = 0; out[3] = 0; }
  }

  // one step of the pixel check per frame boundary; the frame drawn after it uses the state set here
  void pixelCheckStep()
  {
    switch(chk)
    {
      case Chk::Off: break;
      case Chk::Asked:
        chkSavedCull = cullMode; chkSaved2D = skip2D;
        cullMode = 0; skip2D = true;
        chk = Chk::DrawA;
        break;
      case Chk::DrawA:   // frame A (culling off) is on its way, the control frame B comes next
        chk = Chk::DrawB;
        break;
      case Chk::DrawB:   // A and B are drawn: compare them, then draw C with culling
        chkPrevFb = chkLastFb;
        rspq_wait();   // the RDP has finished both
        // A is the buffer drawn before B: no frame was started since, so nothing has reused it
        compareFrames(chkFbBefore(), chkPrevFb, chkCtl);
        cullMode = chkCull;
        chk = Chk::DrawC;
        break;
      case Chk::DrawC:
      {
        rspq_wait();
        uint32_t d[6];
        compareFrames(chkPrevFb, chkLastFb, d);
        debugf("[PERF] X tag=%s cull=%lu ctl=%lu ctlmax=%lu diff=%lu max=%lu box=%lu,%lu,%lu,%lu px=%lu\n", chkTag,
          (unsigned long)chkCull, (unsigned long)chkCtl[0], (unsigned long)chkCtl[1], (unsigned long)d[0], (unsigned long)d[1],
          (unsigned long)d[2], (unsigned long)d[3], (unsigned long)d[4], (unsigned long)d[5],
          (unsigned long)(P64::VI::SwapChain::getFrameBuffer(0)->width * P64::VI::SwapChain::getFrameBuffer(0)->height));
        cullMode = chkSavedCull; skip2D = chkSaved2D;
        chk = Chk::Off;
        break;
      }
    }
  }

  char line[224];
  int lineLen = 0;
  const char* linePrefix = "";

  void lineFlush()
  {
    if(lineLen > 0) {
      debugf("%s\n", line);
      lineLen = 0;
    }
  }

  void lineStart(const char* prefix)
  {
    lineFlush();
    linePrefix = prefix;
    lineLen = snprintf(line, sizeof(line), "[PERF] %s %lu", prefix, (unsigned long)windowId);
  }

  // appends one item; items never straddle lines (a continuation line repeats the prefix)
  void linePut(const char* fmt, ...)
  {
    char item[96];
    va_list va;
    va_start(va, fmt);
    int n = vsnprintf(item, sizeof(item), fmt, va);
    va_end(va);
    if(n < 0) return;
    if(n >= (int)sizeof(item)) n = sizeof(item) - 1;
    if(lineLen + n + 2 >= 180) {
      const char* p = linePrefix;
      lineFlush();
      lineLen = snprintf(line, sizeof(line), "[PERF] %s %lu", p, (unsigned long)windowId);
    }
    line[lineLen++] = ' ';
    memcpy(line + lineLen, item, n);
    lineLen += n;
    line[lineLen] = 0;
  }

  unsigned long us(uint64_t ticks) { return (unsigned long)TICKS_TO_US(ticks); }

  void resetWindow()
  {
    memset(phase, 0, sizeof(phase));
    memset(counter, 0, sizeof(counter));
    memset(drawCalls, 0, sizeof(drawCalls));
    memset(collStage, 0, sizeof(collStage));
    culledModels = 0; culledParts = 0; drawnParts = 0; staticModels = 0;
    snap = false; snapCount = 0;
    memset(comp, 0, sizeof(comp));
    memset(script, 0, sizeof(script));
    for(uint32_t i = 0; i < userCount; ++i) { user[i].upd = 0; user[i].draw = 0; }
    frameSum = 0; frameMin = ~0ull; frameMax = 0;
    audioTicks = 0;
    for(uint32_t i = 0; i < ACCT_COUNT; ++i) acctStart[i] = acct_get_ticks(i);
#if RSPQ_PROFILE
    rspq_profile_reset();
#endif

    disable_interrupts();
    gpuCpu = 0; gpuRsp = 0; gpuRdp = 0; gpuN = 0;
    for(auto &v : dpSum) v = 0;
    enable_interrupts();
  }

  UserAcc* userSlot(const char* name)
  {
    for(uint32_t i = 0; i < userCount; ++i) {
      if(strncmp(user[i].name, name, sizeof(user[i].name) - 1) == 0) return &user[i];
    }
    if(userCount >= MAX_USER) return nullptr;
    UserAcc* u = &user[userCount++];
    strncpy(u->name, name, sizeof(u->name) - 1);
    u->name[sizeof(u->name) - 1] = 0;
    u->upd = 0; u->draw = 0;
    return u;
  }

  void harvest(P64::Scene& scene)
  {
    for(const auto& [id, t] : scene.ticksComponents) {
      if(id >= 32) continue;
      comp[id].upd += t.update; comp[id].draw += t.draw; comp[id].n += (uint32_t)t.count;
    }
    for(const auto& [id, t] : scene.ticksScripts) {
      script[id].upd += t.update; script[id].draw += t.draw; script[id].n += (uint32_t)t.count;
    }
    for(const auto& [name, t] : scene.ticksUserGlobals) {
      if(UserAcc* u = userSlot(name.c_str())) { u->upd += t.update; u->draw += t.draw; }
    }
    counter[N_OBJECTS] += scene.getObjectCount();
  }

  void print(P64::Scene& scene)
  {
    const uint32_t n = framesTotal ? framesTotal : 1;
    heap_stats_t heap;
    sys_get_heap_stats(&heap);

    disable_interrupts();
    const uint64_t gCpu = gpuCpu, gRsp = gpuRsp, gRdp = gpuRdp;
    const uint32_t gN = gpuN ? gpuN : 1;
    uint64_t dp[4];
    for(int i = 0; i < 4; ++i) dp[i] = dpSum[i];
    enable_interrupts();

    // all times: microseconds summed over the window, divide by n for a frame
    lineStart("W");
    linePut("tag=%s", tag);
    linePut("n=%lu", (unsigned long)n);
    linePut("sum=%lu", us(frameSum));
    linePut("min=%lu", us(frameMin));
    linePut("max=%lu", us(frameMax));
    linePut("steps=%lu", (unsigned long)counter[N_FIXED_STEPS]);
    linePut("objs=%lu", (unsigned long)counter[N_OBJECTS]);
    linePut("en=%lu", (unsigned long)counter[N_ENABLED]);
    linePut("drawn=%lu", (unsigned long)counter[N_DRAW_OBJS]);
    linePut("culled=%lu", (unsigned long)counter[N_CULLED]);
    linePut("hidden=%lu", (unsigned long)counter[N_HIDDEN]);
    linePut("heap=%lu", (unsigned long)heap.used);
    linePut("memobj=%lu", (unsigned long)scene.memObjects);
    linePut("cullmodels=%lu", (unsigned long)culledModels);
    linePut("cullparts=%lu", (unsigned long)culledParts);
    linePut("drawparts=%lu", (unsigned long)drawnParts);
    linePut("statics=%lu", (unsigned long)staticModels);
    linePut("cullmode=%lu", (unsigned long)cullMode);

    lineStart("P");
    static const char* const PHASE_NAMES[PHASE_COUNT] = {
      "u_audio", "u_ready", "u_global", "u_emit", "u_spawn", "u_state", "u_events", "u_fixed", "u_coll", "u_interp",
      "u_obj", "u_cam", "u_delete", "w_gpu", "w_vsync", "d_pre", "d_obj", "d_post3d", "d_layers", "d_2d", "d_end",
      "d_overlay",
    };
    for(uint32_t i = 0; i < PHASE_COUNT; ++i) linePut("%s=%lu", PHASE_NAMES[i], us(phase[i]));
    linePut("audio_in=%lu", us(audioTicks));

    lineStart("G");
    linePut("passes=%lu", (unsigned long)gN);
    linePut("cpu=%lu", us(gCpu));
    linePut("rsp=%lu", us(gRsp));
    linePut("rdp=%lu", us(gRdp));
    linePut("dp_clk=%llu", dp[0]);
    linePut("dp_buf=%llu", dp[1]);
    linePut("dp_pipe=%llu", dp[2]);
    linePut("dp_tmem=%llu", dp[3]);
    static const char* const ACCT_NAMES[ACCT_COUNT] = { "user", "irq", "rsp", "display", "rspq", "vi", "joybus", "pi" };
    for(uint32_t i = 0; i < ACCT_COUNT; ++i) linePut("acct_%s=%lu", ACCT_NAMES[i], us(acct_get_ticks(i) - acctStart[i]));

    lineStart("K");
    static const char* const COLL_NAMES[12] = {
      "wake", "world", "intvel", "detbody", "detmesh", "refresh", "presolve", "warm", "velsolve", "integrate",
      "possolve", "finalize",
    };
    for(uint32_t i = 0; i < 12; ++i) linePut("%s=%lu", COLL_NAMES[i], us(collStage[i]));

    // components: id=update/draw/updateCalls/drawCalls
    lineStart("C");
    for(uint32_t i = 0; i < 32; ++i) {
      if(comp[i].n == 0 && comp[i].upd == 0 && comp[i].draw == 0 && drawCalls[i] == 0) continue;
      linePut("%lu=%lu/%lu/%lu/%lu", (unsigned long)i, us(comp[i].upd), us(comp[i].draw),
        (unsigned long)comp[i].n, (unsigned long)drawCalls[i]);
    }

    // scripts: name=update/draw/calls (calls counts update and draw calls together, as the overlay does)
    lineStart("S");
    for(uint32_t i = 0; i < MAX_SCRIPTS; ++i) {
      if(script[i].n == 0 && script[i].upd == 0 && script[i].draw == 0) continue;
      const char* name = i < P64::Script::numNames ? P64::Script::scriptNames[i] : "?";
      linePut("%s=%lu/%lu/%lu", name, us(script[i].upd), us(script[i].draw), (unsigned long)script[i].n);
    }

    lineStart("U");
    for(uint32_t i = 0; i < userCount; ++i) {
      linePut("%s=%lu/%lu", user[i].name, us(user[i].upd), us(user[i].draw));
    }

#if RSPQ_PROFILE
    // RSP profiler (libdragon built with RSPQ_PROFILE): slot=microseconds/samples, summed over the window
    {
      static rspq_profile_data_t prof;
      rspq_profile_get_data(&prof);
      lineStart("R");
      linePut("frames=%llu", prof.frame_count);
      linePut("total=%llu", prof.total_ticks * 2 / 125);
      linePut("rdp_busy=%llu", prof.rdp_busy_ticks * 2 / 125);
      for(uint32_t i = 0; i < RSPQ_PROFILE_SLOT_COUNT; ++i) {
        if(!prof.slots[i].name) continue;
        char name[28];
        uint32_t k = 0;
        for(; k + 1 < sizeof(name) && prof.slots[i].name[k]; ++k) {
          const char c = prof.slots[i].name[k];
          name[k] = (c == ' ' || c == '=') ? '_' : c;
        }
        name[k] = 0;
        linePut("%s=%llu/%llu", name, prof.slots[i].total_ticks * 2 / 125, prof.slots[i].sample_count);
      }
    }
#endif
    lineFlush();

    // what the camera culled in the window's last frame
    if(snapCount > 0) {
      auto &cam = scene.getActiveCamera();
      const fm_vec3_t camPos = cam.getPos();
      fm_vec3_t dir = cam.getTarget() - camPos;
      fm_vec3_norm(&dir, &dir);
      debugf("[PERF] V %lu pos=%.1f,%.1f,%.1f dir=%.3f,%.3f,%.3f fov=%.3f near=%.1f far=%.1f aspect=%.3f models=%lu\n",
        (unsigned long)windowId, (double)camPos.x, (double)camPos.y, (double)camPos.z, (double)dir.x, (double)dir.y, (double)dir.z,
        (double)cam.fov, (double)cam.near, (double)cam.far, (double)cam.aspectRatio, (unsigned long)snapCount);
      for(uint32_t i = 0; i < snapCount; ++i) {
        const SnapRec &r = snaps[i];
        char hex[SNAP_MASK_WORDS * 8 + 1];
        uint32_t words = (r.parts + 31) / 32;
        if(words > SNAP_MASK_WORDS) words = SNAP_MASK_WORDS;
        int at = 0;
        for(uint32_t w = 0; w < words && r.state == 'P'; ++w) at += snprintf(hex + at, sizeof(hex) - at, "%08lx", (unsigned long)r.mask[w]);
        hex[at] = 0;
        debugf("[PERF] M %lu a=%lu u=%lu st=%c n=%lu v=%lu c=%.1f,%.1f,%.1f r=%.1f p=%.2f,%.2f,%.2f s=%.3f,%.3f,%.3f q=%.4f,%.4f,%.4f,%.4f k=%.6f m=%s\n",
          (unsigned long)windowId, (unsigned long)r.asset, (unsigned long)r.uid, r.state, (unsigned long)r.parts, (unsigned long)r.verts,
          (double)r.center.x, (double)r.center.y, (double)r.center.z, (double)r.radius,
          (double)r.pos.x, (double)r.pos.y, (double)r.pos.z, (double)r.scale.x, (double)r.scale.y, (double)r.scale.z,
          (double)r.rot.x, (double)r.rot.y, (double)r.rot.z, (double)r.rot.w, (double)r.vertexScale, at ? hex : "-");
      }
    }
  }
}

void P64::Debug::PerfLog::begin(const char* newTag, uint32_t frames)
{
  if(active || pending || frames == 0) return;
  strncpy(tag, newTag, sizeof(tag) - 1);
  tag[sizeof(tag) - 1] = 0;
  framesTotal = frames;
  framesLeft = frames;
  pending = true;
}

void P64::Debug::PerfLog::setAuto(uint32_t frames)
{
  autoFrames = frames;
}

bool P64::Debug::PerfLog::busy()
{
  return active || pending || chk != Chk::Off;
}

void P64::Debug::PerfLog::pixelCheck(const char* newTag, uint32_t cull)
{
  if(active || pending || chk != Chk::Off) return;
  strncpy(chkTag, newTag, sizeof(chkTag) - 1);
  chkTag[sizeof(chkTag) - 1] = 0;
  chkCull = cull;
  chk = Chk::Asked;
}

bool P64::Debug::PerfLog::frozen()
{
  return chk != Chk::Off && chk != Chk::Asked;
}

void P64::Debug::PerfLog::frameBoundary(Scene& scene)
{
  const uint64_t now = get_ticks();

  if(active)
  {
    const uint64_t dt = now - lastBoundary;
    frameSum += dt;
    if(dt < frameMin) frameMin = dt;
    if(dt > frameMax) frameMax = dt;
    audioTicks += AudioManager::ticksUpdate;
    harvest(scene);
#if RSPQ_PROFILE
    rspq_profile_next_frame();
#endif

    if(--framesLeft == 0) {
      active = false;
      snap = false;
      print(scene);
      ++windowId;
    } else if(framesLeft == 1 && cullMode != 0 && snapWindows) {
      // the frame that starts now is the window's last: static models record what the camera culled
      snapCount = 0;
      snap = true;
    }
  }

  if(chk != Chk::Off) { pixelCheckStep(); lastBoundary = get_ticks(); return; }

  if(!active && !pending && autoFrames) begin("auto", autoFrames);

  if(pending && !active) {
    pending = false;
    resetWindow();
    active = true;
  }
  lastBoundary = get_ticks();
}

void P64::Debug::PerfLog::collisionStep(Scene& scene)
{
  if(!active) return;
  auto &c = scene.getCollision();
  const uint64_t stages[12] = {
    c.ticksWakePrep, c.ticksWorldUpdate, c.ticksIntegrateVel, c.ticksDetectBodyPairs, c.ticksDetectMeshPairs,
    c.ticksRefreshCallbacks, c.ticksPreSolve, c.ticksWarmStart, c.ticksVelocitySolve, c.ticksIntegration,
    c.ticksPositionSolve, c.ticksFinalize,
  };
  for(uint32_t i = 0; i < 12; ++i) collStage[i] += stages[i];
}

void P64::Debug::PerfLog::drawBegin(uint32_t fbIndex)
{
  tDrawBegin[fbIndex % 3] = get_ticks();
  chkOlderFb = chkLastFb;
  chkLastFb = fbIndex;
}

void P64::Debug::PerfLog::drawEnd(uint32_t fbIndex)
{
  tDrawEnd[fbIndex % 3] = get_ticks();
}

void P64::Debug::PerfLog::rspMark(uint32_t fbIndex)
{
  if(!spHandlerSet) {
    spHandlerSet = true;
    register_SP_handler(onSpInterrupt);
  }
  const int sync = rspq_syncpoint_new();
  disable_interrupts();
  rspSync[fbIndex % 3] = sync;
  rspWaiting[fbIndex % 3] = 1;
  enable_interrupts();
}

void P64::Debug::PerfLog::rdpDone(uint32_t fbIndex)
{
  const uint64_t now = get_ticks();
  const uint32_t i = fbIndex % 3;

  // RDP counters: 24 bit, free running
  const uint32_t dpNow[4] = { *DP_CLOCK & 0xFFFFFF, *DP_BUSY & 0xFFFFFF, *DP_PIPE_BUSY & 0xFFFFFF, *DP_TMEM_BUSY & 0xFFFFFF };
  if(active) {
    gpuCpu += tDrawEnd[i] - tDrawBegin[i];
    // no RSP marker for this pass (it did not fire before the RDP finished): count the RDP end instead
    const uint64_t rsp = (!rspWaiting[i] && tRspDone[i] >= tDrawBegin[i]) ? tRspDone[i] : now;
    rspWaiting[i] = 0;
    gpuRsp += rsp - tDrawBegin[i];
    gpuRdp += now - tDrawBegin[i];
    gpuN += 1;
    for(int k = 0; k < 4; ++k) dpSum[k] += (dpNow[k] - dpLast[k]) & 0xFFFFFF;
  }
  for(int k = 0; k < 4; ++k) dpLast[k] = dpNow[k];
}

void P64::Debug::PerfLog::measureLogCost()
{
  constexpr int LINES = 16;
  const uint64_t t0 = get_ticks();
  for(int i = 0; i < LINES; ++i) {
    debugf("[PERF] logcost line %02d: the quick brown fox jumps over the lazy dog 0123456789\n", i);
  }
  const uint64_t t1 = get_ticks();
  debugf("[PERF] L lines=%d total_us=%lu per_line_us=%lu\n", LINES, us(t1 - t0), us((t1 - t0) / LINES));
}

void P64::Debug::PerfLog::noteAsset(uint32_t assetIdx, const T3DModel* model)
{
  static uint32_t seen[64]{};
  if(assetIdx >= 64 * 32 || (seen[assetIdx >> 5] & (1u << (assetIdx & 31)))) return;
  seen[assetIdx >> 5] |= 1u << (assetIdx & 31);
  const char* path = P64::AssetManager::getPathByIndex(assetIdx);
  debugf("[PERF] A %lu path=%s v=%lu bb=%d,%d,%d,%d,%d,%d\n", (unsigned long)assetIdx, path ? path : "?",
    (unsigned long)model->totalVertCount, model->aabbMin[0], model->aabbMin[1], model->aabbMin[2],
    model->aabbMax[0], model->aabbMax[1], model->aabbMax[2]);
}

void P64::Debug::PerfLog::snapModel(uint32_t asset, uint32_t uid, char state, uint32_t parts, uint32_t verts,
  const fm_vec3_t &centerMeters, float radiusMeters, const fm_vec3_t &pos, const fm_vec3_t &scale, const fm_quat_t &rot,
  float vertexScale, const uint32_t* mask)
{
  if(!snap || snapCount >= MAX_SNAP) return;
  SnapRec &r = snaps[snapCount++];
  r.asset = asset;
  r.uid = uid; r.state = state; r.parts = parts; r.verts = verts;
  r.center = centerMeters; r.radius = radiusMeters;
  r.pos = pos; r.scale = scale; r.rot = rot; r.vertexScale = vertexScale;
  for(uint32_t i = 0; i < SNAP_MASK_WORDS; ++i) r.mask[i] = mask ? mask[i] : 0;
}
