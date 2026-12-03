/**
 * @file collide.h
 * @author Kevin Reier <https://github.com/Byterset>
 * @brief Functions to detect collisions between different shapes and objects and record them
 */
#pragma once

#include "rigidBody.h"
#include "meshCollider.h"
#include "epa.h"

namespace P64::Coll {

  struct CollisionScene; // forward declare
  struct ColliderProxy; // forward declare

  /// A swept (CCD) probe: the body is tested part of its way along this step (CollisionScene::detectSweptCollisions).
  /// What an overlap found there means goes by how fast the step closes on that surface, along the contact normal, and
  /// by whether the body was already touching it where the step began (its depth there, estimated along the normal,
  /// reaches the contact threshold):
  /// - closing slower than the threshold allows: nothing. The regular contact pass resolves that much (the floor the
  ///   body runs on, a wall it slides along);
  /// - faster, on a surface it was not touching: a hit. The body stops at this probe, where the regular pass finds it;
  /// - faster, on a surface it was already touching: blocked. The regular pass and the solver hold the body against
  ///   it where it is, and any further probe would push it into or through that surface: the sweep stops, unmoved.
  /// Triggers never count.
  struct SweptProbe {
    fm_vec3_t advance{};      ///< how far the body moved from the start of the step to the probe position
    fm_vec3_t displacement{}; ///< the body's whole displacement this step
    fm_vec3_t halfExtent{};   ///< half the size of the body's solid bounds
    float threshold{0.5f};    ///< fraction of the half extent (along the contact normal) one step may close on a surface
    bool blocked{false};      ///< out: a probe found a blocked surface (see above)
  };

  // probe: set by the swept test, with recordConstraints false; a hit returns true, blocked sets probe->blocked (see SweptProbe)
  bool collideDetectObjectToObject(Collider *colliderA, RigidBody *rigidBodyA, Collider *colliderB, RigidBody *rigidBodyB, bool recordConstraints, SweptProbe *probe = nullptr);
  bool collideDetectObjectToMesh(Collider *collider, RigidBody *rigidBody, const MeshCollider &mesh, bool recordConstraints, SweptProbe *probe = nullptr);
  bool collideDetectObjectToTriangle(ColliderProxy *colliderProxy, RigidBody *rigidBody, const MeshCollider &mesh, int triangleIndex, bool recordConstraints, SweptProbe *probe = nullptr);

  ContactConstraint *collideCacheContactConstraint(
    RigidBody *rigidBodyA, Collider *colliderA, MeshCollider *meshColliderA, Object *objectA,
    RigidBody *rigidBodyB, Collider *colliderB, MeshCollider *meshColliderB, Object *objectB, const EpaResult &result,
    float combinedFriction, float combinedBounce, bool isTrigger, bool respondsA, bool respondsB, int triangleIndex = -1);

} // namespace P64::Coll
