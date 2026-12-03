/**
* @file culling.cpp
* @brief View culling, see renderer/culling.h
*/
#include "renderer/culling.h"
#include "renderer/renderScale.h"
#include <t3d/t3d.h>

void P64::Renderer::Culling::boundingSphere(const Object &obj, const T3DModel* model, float vertexScale, float grow,
                                            fm_vec3_t &center, float &radius)
{
  const float renderScale = getRenderScale();
  const fm_vec3_t sc = obj.scale * (vertexScale * renderScale);
  const fm_vec3_t c{{
    (float)(model->aabbMin[0] + model->aabbMax[0]) * 0.5f * sc.x,
    (float)(model->aabbMin[1] + model->aabbMax[1]) * 0.5f * sc.y,
    (float)(model->aabbMin[2] + model->aabbMax[2]) * 0.5f * sc.z,
  }};
  const fm_vec3_t h{{
    (float)(model->aabbMax[0] - model->aabbMin[0]) * 0.5f * sc.x,
    (float)(model->aabbMax[1] - model->aabbMin[1]) * 0.5f * sc.y,
    (float)(model->aabbMax[2] - model->aabbMin[2]) * 0.5f * sc.z,
  }};
  radius = sqrtf(fm_vec3_dot(&h, &h)) * grow;
  center = obj.rot * c + obj.pos * renderScale;
}

bool P64::Renderer::Culling::sphereVisible(const Object &obj, const T3DModel* model, float vertexScale, float grow)
{
  fm_vec3_t c;
  float radius;
  boundingSphere(obj, model, vertexScale, grow, c, radius);
  return t3d_frustum_vs_sphere(&t3d_viewport_get()->viewFrustum, (const T3DVec3*)&c, radius);
}

// the view frustum (render units, world space) in the model's vertex space: with world = R (S v) + t,
// a plane n . x + d becomes (S R^-1 n) . v + (d + n . t)
T3DFrustum P64::Renderer::Culling::frustumInModelSpace(const Object &obj, float vertexScale)
{
  const float renderScale = getRenderScale();
  const fm_vec3_t sc = obj.scale * (vertexScale * renderScale);
  const fm_vec3_t t = obj.pos * renderScale;
  fm_quat_t invRot;
  fm_quat_inverse(&invRot, &obj.rot);
  const bool hasRot = fabsf(obj.rot.w) < 0.99999f;

  T3DFrustum fr = t3d_viewport_get()->viewFrustum;
  for(auto &pl : fr.planes) {
    fm_vec3_t n{{pl.v[0], pl.v[1], pl.v[2]}};
    pl.v[3] += fm_vec3_dot(&n, &t);
    if(hasRot) n = invRot * n;
    pl.v[0] = n.x * sc.x; pl.v[1] = n.y * sc.y; pl.v[2] = n.z * sc.z;
  }
  return fr;
}
