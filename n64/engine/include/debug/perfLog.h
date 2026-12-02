/**
 * Performance evaluation only (branch perf/n1-eval): frame-stage timers that are logged once per
 * measurement window, so the numbers can be read off a log (emulator or cartridge) instead of the overlay.
 *
 * Nothing here runs unless a window is open (begin() or setAuto()), and printing happens between windows.
 */
#pragma once
#include <libdragon.h>
#include <t3d/t3dmodel.h>

namespace P64 { class Scene; }

namespace P64::Debug::PerfLog
{
  enum Phase : uint8_t
  {
    U_AUDIO,     // AudioManager::update, both calls
    U_READY,     // pending onReady + the event graph's frame-ready pass
    U_GLOBAL,    // global scripts: SCENE_UPDATE hooks
    U_EMIT,      // AnimController + particle emitters
    U_SPAWN,     // objects queued by addObject, and their component init
    U_STATE,     // enable / disable pass over all objects
    U_EVENTS,    // old message queue + the three event bus drains
    U_FIXED,     // fixedUpdate of every component, all physics steps of the frame
    U_COLL,      // collision scene step, all physics steps of the frame
    U_INTERP,    // rigid body render interpolation
    U_OBJ,       // the object update loop (every component's update)
    U_CAM,       // camera update
    U_DELETE,    // deferred object deletes
    W_GPU,       // nextFrame: waiting for the previous render pass to finish (RSP + RDP)
    W_VSYNC,     // nextFrame: waiting for a free frame buffer (frame cap / vertical blank)
    D_PRE,       // SCENE_PRE_DRAW hooks + beginFrame
    D_OBJ,       // the object draw loop (every component's draw)
    D_POST3D,    // SCENE_POST_DRAW_3D hooks
    D_LAYERS,    // endCamera: layer queues (transparent 3D, particles)
    D_2D,        // SCENE_DRAW_2D hooks
    D_END,       // endFrame + interpolation restore
    D_OVERLAY,   // debug overlay
    PHASE_COUNT
  };

  enum Counter : uint8_t
  {
    N_FIXED_STEPS,   // physics steps
    N_OBJECTS,       // objects in the scene
    N_ENABLED,       // of those, enabled
    N_DRAW_OBJS,     // objects whose draw loop ran at least one component
    N_CULLED,        // objects cut short by IS_CULLED
    N_HIDDEN,        // objects cut short by HIDDEN
    COUNTER_COUNT
  };

  extern bool active;                       // a window is open
  extern uint64_t phase[PHASE_COUNT];       // ticks, summed over the window
  extern uint32_t counter[COUNTER_COUNT];   // summed over the window
  extern uint32_t drawCalls[32];            // draw() calls per component type, summed over the window
  extern uint64_t collStage[12];            // collision stage timers, summed over every step of the window

  // experiment switches, read by the scene loops (all off: the engine behaves as shipped)
  extern uint32_t skipDrawMask;   // bit = component id: its draw() calls are left out
  extern bool skip2D;             // the SCENE_DRAW_2D hooks are left out
  extern bool compTimers;         // false: the per-component / per-script timers of the scene loops are skipped
  // culling (scene/components/model.cpp, animModel.cpp):
  //   CULL_STATIC    a static model whose bounding sphere is outside the view is not drawn at all
  //   CULL_PARTS     a big static model is drawn part by part, the parts outside the view are left out
  //   CULL_ANIM      an animated model that was not drawn last frame skips its skeleton update
  //   CULL_ANIMATED  an animated model whose (grown) bounding sphere is outside the view is not drawn
  constexpr uint32_t CULL_STATIC = 1, CULL_PARTS = 2, CULL_ANIM = 4, CULL_ANIMATED = 32;
  // Every static object is culled unless a measurement turns it off: this is what the engine does by default.
  constexpr uint32_t CULL_DEFAULT = CULL_STATIC | CULL_PARTS;
  // Self-test of the pixel check only: also leaves out every fourth part that is in view, which must show up
  // as differing pixels. If the check reports none with this on, the check is not looking at the right frames.
  constexpr uint32_t CULL_SELFTEST = 64;
  // measurement only, with CULL_PARTS: SPLIT_ALL draws every part (no view test), MAT_ONCE sets only the first
  // material of a model (wrong colours): their difference is what the model's material switches cost
  constexpr uint32_t SPLIT_ALL = 8, MAT_ONCE = 16;
  extern uint32_t cullMode;
  extern uint32_t culledModels;   // window counters, see Counter
  extern uint32_t culledParts;
  extern uint32_t drawnParts;
  extern uint32_t staticModels;   // static model draws that reached the culling test

  // What the camera culled, for the report's map: during the last frame of a window every static model
  // records its state, and the window prints one line per model ([PERF] M) and the camera ([PERF] V).
  extern bool snap;
  extern bool snapWindows;   // the tour switches the record on; free-play windows stay short
  constexpr uint32_t SNAP_MASK_WORDS = 8;   // drawn-part bits of one model, up to 256 parts
  /// state: 'D' drawn whole, 'C' culled whole, 'P' drawn in parts (mask holds the parts that were drawn)
  void snapModel(uint32_t asset, uint32_t uid, char state, uint32_t parts, uint32_t verts, const fm_vec3_t &centerMeters,
                 float radiusMeters, const fm_vec3_t &pos, const fm_vec3_t &scale, const fm_quat_t &rot, float vertexScale,
                 const uint32_t* mask);
  /// names a model asset in the log once ([PERF] A: path, vertex count, bounding box), so the records can refer to it
  void noteAsset(uint32_t assetIdx, const T3DModel* model);

  inline void add(Phase p, uint64_t ticks) { if(active) phase[p] += ticks; }
  inline void count(Counter c, uint32_t n = 1) { if(active) counter[c] += n; }

  /** RAII bracket: PerfLog::Scope s{PerfLog::U_OBJ}; */
  struct Scope
  {
    Phase p;
    uint64_t t0;
    explicit Scope(Phase ph) : p{ph}, t0{get_ticks()} {}
    ~Scope() { add(p, get_ticks() - t0); }
  };

  /** Measure the next 'frames' frames under this tag, then print. Ignored while a window is open. */
  void begin(const char* tag, uint32_t frames);
  /** Free-running windows of 'frames' frames (0 turns it off), for playing by hand. */
  void setAuto(uint32_t frames);
  bool busy();

  /** Top of Scene::update: closes the frame that just ended. */
  void frameBoundary(Scene& scene);
  /** After each collision step: adds that step's stage timers. */
  void collisionStep(Scene& scene);

  // render pass markers (swapChain / pipeline)
  void drawBegin(uint32_t fbIndex);
  void drawEnd(uint32_t fbIndex);
  void rspMark(uint32_t fbIndex);   // queues a marker: the RSP reaches it after the frame's last command
  void rdpDone(uint32_t fbIndex);   // RDP finished the frame (interrupt context)

  /** One-off: what one log line costs on this machine (cartridge USB vs emulator). */
  void measureLogCost();

  // Pixel check: is a culled frame the same picture? The scene is frozen (no update) and drawn three times,
  // without the 2D pass: culling off, culling off again (the control: what differs between two frames anyway),
  // then with 'cull'. The frame buffers are compared and one [PERF] X line is printed. busy() covers it.
  void pixelCheck(const char* tag, uint32_t cull);
  /// true while the pixel check holds the scene still: Scene::update() draws and does nothing else
  bool frozen();
}
