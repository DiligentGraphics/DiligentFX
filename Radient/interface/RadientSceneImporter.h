/*
 *  Copyright 2026 Diligent Graphics LLC
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 *  In no event and under no legal theory, whether in tort (including negligence),
 *  contract, or otherwise, unless required by applicable law (such as deliberate
 *  and grossly negligent acts) or agreed to in writing, shall any Contributor be
 *  liable for any damages, including any direct, indirect, special, incidental,
 *  or consequential damages of any character arising as a result of this License or
 *  out of the use or inability to use the software (including but not limited to damages
 *  for loss of goodwill, work stoppage, computer failure or malfunction, or any and
 *  all other commercial damages or losses), even if such Contributor has been advised
 *  of the possibility of such damages.
 */

#pragma once

/// \file
/// Defines Radient scene import interfaces.

#include "RadientAssets.h"
#include "RadientAnimation.h"
#include "RadientScene.h"

DILIGENT_BEGIN_NAMESPACE(Diligent)

struct IRadientSceneImporter;

/// Uses the imported scene asset's default scene.
static DILIGENT_CONSTEXPR Uint32 InvalidRadientSceneIndex = ~0u;

/// Maps authored animation objects in one schema to instantiated scene entities.
///
/// Each pair (pObjects[i], pEntities[i]) occurs once. An object may occur in
/// multiple pairs when the selected scene instantiates it more than once.
/// Objects absent from the selected scene have no entries.
struct RadientAnimationEntityMap
{
    /// Object namespace used by RadientAnimationTargetDesc::Schema.
    RadientAnimationSchemaID Schema DEFAULT_INITIALIZER(InvalidRadientAnimationSchemaID);

    /// Authored identifiers matching RadientAnimationTargetDesc::Object.
    const RadientAnimationObjectID* pObjects DEFAULT_INITIALIZER(nullptr);

    /// Corresponding entity IDs in the destination scene.
    const RadientEntityID* pEntities DEFAULT_INITIALIZER(nullptr);

    /// Number of elements in each array.
    Uint32 MappingCount DEFAULT_INITIALIZER(0);
};
typedef struct RadientAnimationEntityMap RadientAnimationEntityMap;


/// Snapshot of a single scene instantiation.
struct RadientSceneInstantiationState
{
    /// Import root returned by ImportScene() or InstantiateScene(). The root
    /// is available while pending and on success. It has no authored object.
    RadientEntityID RootEntity DEFAULT_INITIALIZER(InvalidRadientEntityID);

    /// Resolved scene index on success, including when the default was requested.
    Uint32 SceneIndex DEFAULT_INITIALIZER(InvalidRadientSceneIndex);

    /// At most one map per animation schema. All maps become available together
    /// when instantiation succeeds.
    const RadientAnimationEntityMap* pAnimationEntityMaps DEFAULT_INITIALIZER(nullptr);

    /// Number of elements in pAnimationEntityMaps.
    Uint32 AnimationEntityMapCount DEFAULT_INITIALIZER(0);
};
typedef struct RadientSceneInstantiationState RadientSceneInstantiationState;


// {148155C3-B658-4866-8AC4-852919A59888}
static DILIGENT_CONSTEXPR INTERFACE_ID IID_RadientSceneInstantiation =
    {0x148155c3, 0xb658, 0x4866, {0x8a, 0xc4, 0x85, 0x29, 0x19, 0xa5, 0x98, 0x88}};


#define DILIGENT_INTERFACE_NAME IRadientSceneInstantiation
#include "../../../DiligentCore/Primitives/interface/DefineInterfaceHelperMacros.h"

#define IRadientSceneInstantiationInclusiveMethods \
    IObjectInclusiveMethods;                       \
    IRadientSceneInstantiationMethods RadientSceneInstantiation

// clang-format off

/// Provides the status and result of a single scene instantiation.
///
/// The animation entity maps include authored objects even when no clip targets
/// them. They do not report channel binding success or track subsequent scene edits.
///
/// - RadientNodeAnimationSchemaID maps each node to its entity, including
///   skeleton joint nodes present in the scene hierarchy.
/// - RadientMorphWeightsAnimationSchemaID maps a node to the entity owning
///   its morph component.
/// - RadientLightAnimationSchemaID maps a light to every entity that instantiates it.
DILIGENT_BEGIN_INTERFACE(IRadientSceneInstantiation, IObject)
{
    /// Writes a snapshot to State and returns the corresponding instantiation status.
    /// This method is thread-safe. Concurrent calls must use separate output objects.
    ///
    /// - RADIENT_STATUS_PENDING sets only RootEntity and leaves all other fields
    ///   at their default values.
    /// - RADIENT_STATUS_OK returns the complete state. All referenced arrays
    ///   are immutable and remain valid for the lifetime of this object.
    /// - On failure, State is reset to its default values and the method returns
    ///   the instantiation error, including RADIENT_STATUS_CANCELLED if the
    ///   importer was destroyed while the request was pending.
    VIRTUAL RADIENT_STATUS METHOD(GetState)(THIS_ RadientSceneInstantiationState REF State) CONST PURE;
};
DILIGENT_END_INTERFACE

#include "../../../DiligentCore/Primitives/interface/UndefInterfaceHelperMacros.h"

#if DILIGENT_C_INTERFACE

#    define IRadientSceneInstantiation_GetState(This, ...) CALL_IFACE_METHOD(RadientSceneInstantiation, GetState, This, __VA_ARGS__)

#endif

// clang-format on


/// Imported scene instantiation attributes.
struct RadientSceneInstantiateInfo
{
    /// Optional name for the root entity created by the import.
    const Char* Name DEFAULT_INITIALIZER(nullptr);

    /// Optional parent entity for the imported scene graph root.
    RadientEntityID Parent DEFAULT_INITIALIZER(InvalidRadientEntityID);

    /// Root entity flags.
    RADIENT_ENTITY_FLAGS RootFlags DEFAULT_INITIALIZER(RADIENT_ENTITY_FLAG_VISIBLE);

    /// Root entity local transform.
    RadientTransform RootTransform DEFAULT_INITIALIZER({});

    /// Optional scene index to instantiate. InvalidRadientSceneIndex uses the asset default scene.
    Uint32 SceneIndex DEFAULT_INITIALIZER(InvalidRadientSceneIndex);

    /// Optional external animation registry associated with the destination
    /// scene. When provided, the importer attempts to compile each clip against
    /// its instantiated scene-node transforms and own visibility, corresponding
    /// skeleton poses, and per-node morph-target weight objects, then registers
    /// the resulting bindings with their scene instance. Binding and
    /// registration failures are logged and skipped, leaving the scene usable
    /// without the affected animations. Other currently unsupported targets
    /// remain available through the scene asset's clip catalog but are not
    /// registered. GetScene() must
    /// return the destination scene; otherwise, instantiation fails with
    /// RADIENT_STATUS_INVALID_ARGUMENT. The importer retains the registry while
    /// an asynchronous instantiation is pending. The caller is responsible for
    /// removing associations after later scene changes.
    IRadientAnimationRegistry* pAnimationRegistry DEFAULT_INITIALIZER(nullptr);
};
typedef struct RadientSceneInstantiateInfo RadientSceneInstantiateInfo;


// {8A6DE7D7-7588-48C6-8AE0-827DB3DA7C19}
static DILIGENT_CONSTEXPR INTERFACE_ID IID_RadientSceneImporter =
    {0x8a6de7d7, 0x7588, 0x48c6, {0x8a, 0xe0, 0x82, 0x7d, 0xb3, 0xda, 0x7c, 0x19}};


#define DILIGENT_INTERFACE_NAME IRadientSceneImporter
#include "../../../DiligentCore/Primitives/interface/DefineInterfaceHelperMacros.h"

#define IRadientSceneImporterInclusiveMethods \
    IObjectInclusiveMethods;                  \
    IRadientSceneImporterMethods RadientSceneImporter

// clang-format off

/// Imports external scene descriptions into a Radient scene.
///
/// Malformed or unsupported animation channels and clips are logged and
/// omitted without preventing an otherwise valid scene from being imported.
/// Caller-contract, cancellation, global-state, and storage failures are still
/// reported to the caller.
///
/// ImportScene() and InstantiateScene() skip animation entity map collection
/// when ppInstantiation is null. Otherwise, the importer collects the maps
/// independently of the animation registry.
///
/// On RADIENT_STATUS_OK or RADIENT_STATUS_PENDING, *ppInstantiation receives
/// a strong reference to the instantiation object if requested. The importer
/// retains its own reference while the request is pending. On immediate failure,
/// the importer sets the requested output to null.
DILIGENT_BEGIN_INTERFACE(IRadientSceneImporter, IObject)
{
    /// Loads a scene asset from a URI and instantiates its scene graph.
    /// If loading continues asynchronously, this method creates the import root,
    /// schedules the scene graph instantiation, and returns RADIENT_STATUS_PENDING.
    VIRTUAL RADIENT_STATUS METHOD(ImportScene)(THIS_
                                               const RadientSceneLoadInfo REF        LoadInfo,
                                               const RadientSceneInstantiateInfo REF InstantiateInfo,
                                               IRadientSceneAsset**                  ppScene,
                                               RadientEntityID REF                   RootEntity,
                                               IRadientSceneInstantiation**          ppInstantiation DEFAULT_VALUE(nullptr)) PURE;

    /// Instantiates a previously loaded scene asset into the scene graph.
    /// If the scene metadata is still loading, this method creates the import root,
    /// schedules the scene graph instantiation, and returns RADIENT_STATUS_PENDING.
    VIRTUAL RADIENT_STATUS METHOD(InstantiateScene)(THIS_
                                                    IRadientSceneAsset*                   pScene,
                                                    const RadientSceneInstantiateInfo REF InstantiateInfo,
                                                    RadientEntityID REF                   RootEntity,
                                                    IRadientSceneInstantiation**          ppInstantiation DEFAULT_VALUE(nullptr)) PURE;

    /// Completes pending asynchronous imports whose assets have finished loading.
    VIRTUAL RADIENT_STATUS METHOD(ProcessPendingImports)(THIS) PURE;
};
DILIGENT_END_INTERFACE

#include "../../../DiligentCore/Primitives/interface/UndefInterfaceHelperMacros.h"

#if DILIGENT_C_INTERFACE

#    define IRadientSceneImporter_ImportScene(This, ...)             CALL_IFACE_METHOD(RadientSceneImporter, ImportScene,            This, __VA_ARGS__)
#    define IRadientSceneImporter_InstantiateScene(This, ...)        CALL_IFACE_METHOD(RadientSceneImporter, InstantiateScene,       This, __VA_ARGS__)
#    define IRadientSceneImporter_ProcessPendingImports(This)        CALL_IFACE_METHOD(RadientSceneImporter, ProcessPendingImports,  This)

#endif

// clang-format on

DILIGENT_END_NAMESPACE // namespace Diligent
