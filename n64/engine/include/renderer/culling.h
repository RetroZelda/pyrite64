/**
* @file culling.h
* @brief View culling: models outside the camera's view are not drawn
*
* Every static model is tested against the view before it is drawn (the bounding sphere of its box), and a static
* model of several parts is also drawn part by part, the parts outside the view left out (Comp::Model). Every animated
* model is tested the same way, with its sphere grown since a clip moves the limbs outside the bind pose, and one that
* is outside the view keeps its clip running but leaves its bone matrices until it is drawn or read (Comp::AnimModel).
* The view is the camera's frustum, near plane to far plane: whatever lies past the far clip plane is culled too.
*
* Build switches (engine flags, e.g. ENGINE_CXXFLAGS += -DP64_CULL_ANIMATED=0 in Makefile.custom):
*   P64_CULL_STATIC     static models and their parts (default 1)
*   P64_CULL_ANIMATED   animated models (default 1)
*/
#pragma once
#include <t3d/t3dmodel.h>
#include "scene/object.h"

#ifndef P64_CULL_STATIC
  #define P64_CULL_STATIC 1
#endif
#ifndef P64_CULL_ANIMATED
  #define P64_CULL_ANIMATED 1
#endif

namespace P64::Renderer::Culling
{
  // an animated model's bind-pose box is grown by this for the view test: a clip moves the limbs outside it
  constexpr float ANIMATED_GROW = 1.6f;
  // a static model with fewer parts is only tested whole
  constexpr uint32_t MIN_PARTS = 4;

  /// The bounding sphere of a model's box in the world (render units); 'grow' widens it
  void boundingSphere(const Object &obj, const T3DModel* model, float vertexScale, float grow, fm_vec3_t &center, float &radius);

  /// false: the model is outside the current viewport's view (near to far plane)
  bool sphereVisible(const Object &obj, const T3DModel* model, float vertexScale, float grow = 1.0f);

  /// The current viewport's frustum in the model's vertex space, for testing its parts' boxes (t3d_frustum_vs_aabb_s16)
  T3DFrustum frustumInModelSpace(const Object &obj, float vertexScale);
}
