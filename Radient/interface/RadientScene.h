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
/// Defines Radient scene graph and ECS interfaces.

#include "RadientAssets.h"

#include "../../../DiligentCore/Primitives/interface/Object.h"
#include "../../../DiligentCore/Primitives/interface/FlagEnum.h"

DILIGENT_BEGIN_NAMESPACE(Diligent)

typedef struct IRadientSkeletonPose IRadientSkeletonPose;

// clang-format off

/// Entity flags.
DILIGENT_TYPED_ENUM(RADIENT_ENTITY_FLAGS, Uint32)
{
    RADIENT_ENTITY_FLAG_NONE = 0u,

    /// Entity's own visibility flag. Effective visibility also depends on parent entities.
    RADIENT_ENTITY_FLAG_VISIBLE = 1u << 0u,

    RADIENT_ENTITY_FLAG_LAST = RADIENT_ENTITY_FLAG_VISIBLE,

    /// All currently defined entity flags.
    RADIENT_ENTITY_FLAGS_ALL = (RADIENT_ENTITY_FLAG_LAST << 1u) - 1u
};
DEFINE_FLAG_ENUM_OPERATORS(RADIENT_ENTITY_FLAGS)


/// Camera projection mode.
DILIGENT_TYPED_ENUM(RADIENT_CAMERA_PROJECTION, Uint8)
{
    /// Perspective projection.
    RADIENT_CAMERA_PROJECTION_PERSPECTIVE = 0,

    /// Orthographic projection.
    RADIENT_CAMERA_PROJECTION_ORTHOGRAPHIC
};


/// Light type.
DILIGENT_TYPED_ENUM(RADIENT_LIGHT_TYPE, Uint8)
{
    /// Directional light.
    RADIENT_LIGHT_TYPE_DIRECTIONAL = 0,

    /// Point light.
    RADIENT_LIGHT_TYPE_POINT,
    
    /// Spot light.
    RADIENT_LIGHT_TYPE_SPOT,

    RADIENT_LIGHT_TYPE_COUNT
};

// clang-format on


/// Scene description.
struct RadientSceneDesc
{
    /// Scene name.
    const Char* Name DEFAULT_INITIALIZER(nullptr);
};
typedef struct RadientSceneDesc RadientSceneDesc;


/// Scene creation attributes.
struct RadientSceneCreateInfo
{
    /// Persistent scene description.
    RadientSceneDesc Desc DEFAULT_INITIALIZER({});
};
typedef struct RadientSceneCreateInfo RadientSceneCreateInfo;


/// Scene revisions grouped by renderer-relevant data category.
struct RadientSceneRevisions
{
    /// Mesh, mesh renderer, material binding, skin, or morph data changed.
    RadientRevision Drawables DEFAULT_INITIALIZER(0);

    /// Light component data changed.
    RadientRevision Lights DEFAULT_INITIALIZER(0);

    /// Local transforms or hierarchy changed.
    RadientRevision Transforms DEFAULT_INITIALIZER(0);

    /// Own visibility or hierarchy changed.
    RadientRevision Visibility DEFAULT_INITIALIZER(0);

    /// Camera component data changed.
    RadientRevision Cameras DEFAULT_INITIALIZER(0);

    /// Custom component data changed.
    RadientRevision CustomComponents DEFAULT_INITIALIZER(0);

    /// Advances once per entity creation, subtree destruction, or reparenting.
    RadientRevision Hierarchy DEFAULT_INITIALIZER(0);

#if DILIGENT_CPP_INTERFACE
    constexpr bool operator==(const RadientSceneRevisions& Rhs) const
    {
        return Drawables == Rhs.Drawables &&
            Lights == Rhs.Lights &&
            Transforms == Rhs.Transforms &&
            Visibility == Rhs.Visibility &&
            Cameras == Rhs.Cameras &&
            CustomComponents == Rhs.CustomComponents &&
            Hierarchy == Rhs.Hierarchy;
    }

    constexpr bool operator!=(const RadientSceneRevisions& Rhs) const
    {
        return !(*this == Rhs);
    }
#endif
};
typedef struct RadientSceneRevisions RadientSceneRevisions;


/// Entity creation attributes.
struct RadientEntityDesc
{
    /// Optional entity name. The scene copies the string during CreateEntity().
    /// Null and empty names are stored as an empty string. Names need not be unique.
    const Char* Name DEFAULT_INITIALIZER(nullptr);

    /// Optional parent entity.
    RadientEntityID Parent DEFAULT_INITIALIZER(InvalidRadientEntityID);

    /// Entity flags.
    RADIENT_ENTITY_FLAGS Flags DEFAULT_INITIALIZER(RADIENT_ENTITY_FLAG_VISIBLE);

    /// Initial local transform.
    RadientTransform Transform DEFAULT_INITIALIZER({});
};
typedef struct RadientEntityDesc RadientEntityDesc;


/// Camera component.
struct RadientCameraComponent
{
    /// Camera projection mode.
    RADIENT_CAMERA_PROJECTION Projection DEFAULT_INITIALIZER(RADIENT_CAMERA_PROJECTION_PERSPECTIVE);

    /// Horizontal sensor aperture in millimeters for perspective lens effects.
    /// Perspective projection uses the viewport aspect ratio instead of this value.
    /// In orthographic mode, this is the view width in scene units.
    Float32 HorizontalAperture DEFAULT_INITIALIZER(20.955f);

    /// Vertical sensor aperture in millimeters. Together with FocalLength,
    /// determines the perspective vertical field of view; the horizontal field
    /// of view follows the viewport aspect ratio. In orthographic mode, this is
    /// the view height in scene units.
    Float32 VerticalAperture DEFAULT_INITIALIZER(15.2908f);

    /// Horizontal aperture offset in the same units as HorizontalAperture.
    /// Stored in the component but currently not applied by the renderer.
    Float32 HorizontalApertureOffset DEFAULT_INITIALIZER(0.f);

    /// Vertical aperture offset in the same units as VerticalAperture.
    /// Stored in the component but currently not applied by the renderer.
    Float32 VerticalApertureOffset DEFAULT_INITIALIZER(0.f);

    /// Perspective focal length in millimeters.
    Float32 FocalLength DEFAULT_INITIALIZER(50.f);

    /// Near and far clipping distances in scene units.
    RadientFloat2 ClippingRange DEFAULT_INITIALIZER({0.1f, 1000.f});

    /// Lens aperture for depth-of-field effects. A value of 0 disables depth of field.
    Float32 FStop DEFAULT_INITIALIZER(0.f);

    /// Distance from the camera to the focus plane in scene units.
    Float32 FocusDistance DEFAULT_INITIALIZER(0.f);

#if DILIGENT_CPP_INTERFACE
    constexpr bool operator==(const RadientCameraComponent& Rhs) const
    {
        return (Projection == Rhs.Projection &&
                HorizontalAperture == Rhs.HorizontalAperture &&
                VerticalAperture == Rhs.VerticalAperture &&
                HorizontalApertureOffset == Rhs.HorizontalApertureOffset &&
                VerticalApertureOffset == Rhs.VerticalApertureOffset &&
                FocalLength == Rhs.FocalLength &&
                ClippingRange == Rhs.ClippingRange &&
                FStop == Rhs.FStop &&
                FocusDistance == Rhs.FocusDistance);
    }

    constexpr bool operator!=(const RadientCameraComponent& Rhs) const
    {
        return !(*this == Rhs);
    }
#endif
};
typedef struct RadientCameraComponent RadientCameraComponent;


/// Mesh component.
struct RadientMeshComponent
{
    /// Mesh asset.
    IRadientMeshAsset* pMesh DEFAULT_INITIALIZER(nullptr);

#if DILIGENT_CPP_INTERFACE
    bool operator==(const RadientMeshComponent& Rhs) const
    {
        return pMesh == Rhs.pMesh;
    }

    bool operator!=(const RadientMeshComponent& Rhs) const
    {
        return !(*this == Rhs);
    }
#endif
};
typedef struct RadientMeshComponent RadientMeshComponent;


/// Skin component that associates a mesh with its skin and current skeleton pose.
struct RadientSkinComponent
{
    /// Skin asset. The scene retains a strong reference.
    IRadientSkinAsset* pSkin DEFAULT_INITIALIZER(nullptr);

    /// Current skeleton pose. The scene retains a strong reference. The pose
    /// and skin must reference the same skeleton.
    IRadientSkeletonPose* pPose DEFAULT_INITIALIZER(nullptr);

    /// Transforms skeleton-space pose matrices into the local space of the
    /// mesh entity. This bind-time transform remains unchanged when the entity
    /// moves and is identity when the skeleton and mesh use the same space.
    RadientMatrix4x4 SkeletonToMeshTransform DEFAULT_INITIALIZER({});

#if DILIGENT_CPP_INTERFACE
    bool operator==(const RadientSkinComponent& Rhs) const
    {
        return (pSkin == Rhs.pSkin &&
                pPose == Rhs.pPose &&
                SkeletonToMeshTransform == Rhs.SkeletonToMeshTransform);
    }

    bool operator!=(const RadientSkinComponent& Rhs) const
    {
        return !(*this == Rhs);
    }
#endif
};
typedef struct RadientSkinComponent RadientSkinComponent;


/// Morph component that associates a mesh with its mutable target weights.
struct RadientMorphComponent
{
    /// Mutable morph-target weights. The scene retains a strong reference. The
    /// weights must reference the mesh in the entity's RadientMeshComponent.
    IRadientMorphTargetWeights* pWeights DEFAULT_INITIALIZER(nullptr);

#if DILIGENT_CPP_INTERFACE
    bool operator==(const RadientMorphComponent& Rhs) const
    {
        return pWeights == Rhs.pWeights;
    }

    bool operator!=(const RadientMorphComponent& Rhs) const
    {
        return !(*this == Rhs);
    }
#endif
};
typedef struct RadientMorphComponent RadientMorphComponent;


/// Render every primitive of the mesh.
static DILIGENT_CONSTEXPR Uint32 RADIENT_ALL_PRIMITIVES = ~0u;

/// Mesh renderer component.
struct RadientMeshRendererComponent
{
    /// Per-renderer visibility mask.
    Uint64 VisibilityMask DEFAULT_INITIALIZER(~0ull);

    /// Zero-based index in the mesh asset, or RADIENT_ALL_PRIMITIVES to render
    /// the entire mesh. An out-of-range index renders nothing. Material bindings
    /// always use the original mesh primitive indices.
    Uint32 PrimitiveIndex DEFAULT_INITIALIZER(RADIENT_ALL_PRIMITIVES);

#if DILIGENT_CPP_INTERFACE
    constexpr bool operator==(const RadientMeshRendererComponent& Rhs) const
    {
        return VisibilityMask == Rhs.VisibilityMask &&
            PrimitiveIndex == Rhs.PrimitiveIndex;
    }

    constexpr bool operator!=(const RadientMeshRendererComponent& Rhs) const
    {
        return !(*this == Rhs);
    }
#endif
};
typedef struct RadientMeshRendererComponent RadientMeshRendererComponent;


/// Material override for one mesh primitive.
struct RadientMaterialBinding
{
    /// Primitive index in the mesh asset.
    Uint32 PrimitiveIndex DEFAULT_INITIALIZER(0);

    /// Material to use for this entity. Null selects the mesh primitive's material.
    IRadientMaterialAsset* pMaterial DEFAULT_INITIALIZER(nullptr);

#if DILIGENT_CPP_INTERFACE
    bool operator==(const RadientMaterialBinding& Rhs) const
    {
        return PrimitiveIndex == Rhs.PrimitiveIndex &&
            pMaterial == Rhs.pMaterial;
    }

    bool operator!=(const RadientMaterialBinding& Rhs) const
    {
        return !(*this == Rhs);
    }
#endif
};
typedef struct RadientMaterialBinding RadientMaterialBinding;


/// Per-primitive material overrides.
struct RadientMaterialBindingsComponent
{
    /// Material bindings. The scene stores a copy. Unlisted primitives use their
    /// mesh material. The last entry for a primitive takes precedence. Indices
    /// outside the current mesh's primitive range are ignored during rendering.
    const RadientMaterialBinding* pBindings DEFAULT_INITIALIZER(nullptr);

    /// Number of material bindings.
    Uint32 BindingCount DEFAULT_INITIALIZER(0);

#if DILIGENT_CPP_INTERFACE
    bool operator==(const RadientMaterialBindingsComponent& Rhs) const
    {
        if (BindingCount != Rhs.BindingCount)
            return false;

        if (BindingCount == 0)
            return true;

        if (pBindings == Rhs.pBindings)
            return true;

        if (pBindings == nullptr || Rhs.pBindings == nullptr)
            return false;

        for (Uint32 BindingIndex = 0; BindingIndex < BindingCount; ++BindingIndex)
        {
            if (pBindings[BindingIndex] != Rhs.pBindings[BindingIndex])
                return false;
        }

        return true;
    }

    bool operator!=(const RadientMaterialBindingsComponent& Rhs) const
    {
        return !(*this == Rhs);
    }
#endif
};
typedef struct RadientMaterialBindingsComponent RadientMaterialBindingsComponent;


/// Light component.
struct RadientLightComponent
{
    /// Light type.
    RADIENT_LIGHT_TYPE Type DEFAULT_INITIALIZER(RADIENT_LIGHT_TYPE_DIRECTIONAL);

    /// Light color.
    RadientFloat3 Color DEFAULT_INITIALIZER({1.f, 1.f, 1.f});

    /// Light intensity.
    Float32 Intensity DEFAULT_INITIALIZER(1.f);

    /// Maximum effective distance for point and spot lights, in scene units. A value of 0 means unbounded.
    Float32 Range DEFAULT_INITIALIZER(0.f);

    /// Exposure multiplier as a power of 2.
    Float32 Exposure DEFAULT_INITIALIZER(0.f);

    /// Diffuse contribution multiplier.
    Float32 Diffuse DEFAULT_INITIALIZER(1.f);

    /// Specular contribution multiplier.
    Float32 Specular DEFAULT_INITIALIZER(1.f);

    /// Normalizes power by the light area or angular size.
    Bool Normalize DEFAULT_INITIALIZER(False);

    /// Enables ColorTemperature.
    Bool EnableColorTemperature DEFAULT_INITIALIZER(False);

    /// Color temperature in degrees Kelvin.
    Float32 ColorTemperature DEFAULT_INITIALIZER(6500.f);

    /// Radius for sphere and point-style lights, in scene units.
    Float32 Radius DEFAULT_INITIALIZER(0.5f);

    /// Angular diameter for distant lights, in degrees.
    Float32 Angle DEFAULT_INITIALIZER(0.53f);

    /// Inner spot cone angle in radians.
    Float32 InnerConeAngle DEFAULT_INITIALIZER(0.f);

    /// Outer spot cone angle in radians.
    Float32 OuterConeAngle DEFAULT_INITIALIZER(0.7853981633974483f);

    /// Shaping focus.
    Float32 ShapingFocus DEFAULT_INITIALIZER(0.f);

#if DILIGENT_CPP_INTERFACE
    constexpr bool operator==(const RadientLightComponent& Rhs) const
    {
        return (Type == Rhs.Type &&
                Color == Rhs.Color &&
                Intensity == Rhs.Intensity &&
                Range == Rhs.Range &&
                Exposure == Rhs.Exposure &&
                Diffuse == Rhs.Diffuse &&
                Specular == Rhs.Specular &&
                Normalize == Rhs.Normalize &&
                EnableColorTemperature == Rhs.EnableColorTemperature &&
                ColorTemperature == Rhs.ColorTemperature &&
                Radius == Rhs.Radius &&
                Angle == Rhs.Angle &&
                InnerConeAngle == Rhs.InnerConeAngle &&
                OuterConeAngle == Rhs.OuterConeAngle &&
                ShapingFocus == Rhs.ShapingFocus);
    }

    constexpr bool operator!=(const RadientLightComponent& Rhs) const
    {
        return !(*this == Rhs);
    }
#endif
};
typedef struct RadientLightComponent RadientLightComponent;


/// Generic custom component payload.
struct RadientCustomComponentData
{
    /// Custom component type identifier.
    RadientComponentTypeID ComponentType DEFAULT_INITIALIZER(InvalidRadientComponentTypeID);

    /// Optional component name.
    const Char* Name DEFAULT_INITIALIZER(nullptr);

    /// Optional serialized data schema identifier.
    const Char* Schema DEFAULT_INITIALIZER(nullptr);

    /// Serialized data schema version.
    Uint32 Version DEFAULT_INITIALIZER(0);

    /// Serialized component bytes.
    const void* pData DEFAULT_INITIALIZER(nullptr);

    /// Size of pData in bytes.
    Uint32 DataSize DEFAULT_INITIALIZER(0);
};
typedef struct RadientCustomComponentData RadientCustomComponentData;


// {AD6BA9AB-1FA8-466D-9A1E-5B7ADF1F0562}
static DILIGENT_CONSTEXPR INTERFACE_ID IID_RadientScene =
    {0xad6ba9ab, 0x1fa8, 0x466d, {0x9a, 0x1e, 0x5b, 0x7a, 0xdf, 0x1f, 0x5, 0x62}};


#define DILIGENT_INTERFACE_NAME IRadientScene
#include "../../../DiligentCore/Primitives/interface/DefineInterfaceHelperMacros.h"

#define IRadientSceneInclusiveMethods \
    IObjectInclusiveMethods;          \
    IRadientSceneMethods RadientScene

// clang-format off

/// Scene graph and ECS storage interface.
///
/// Scene access is externally synchronized, including access through any writer
/// or animation destination that modifies this scene. Mutations, CommitChanges(),
/// GetWorldMatrix(), ComputeWorldBounds(), GetEntityEffectiveVisibility(), and
/// rendering require exclusive access and must not overlap other scene accesses.
/// Read-only queries may run concurrently while the scene is otherwise unchanged.
/// For animation, exclusive access spans the entire BeginUpdate()/EndUpdate() scope.
///
/// A scene supports rendering by a single IRadientRenderer instance throughout
/// its lifetime. Multiple views of that renderer may share the scene. Sharing
/// a scene between independent renderers, or reusing an already-rendered scene
/// with a replacement renderer, is unsupported. When replacing the renderer,
/// create and populate a new scene for it.
DILIGENT_BEGIN_INTERFACE(IRadientScene, IObject)
{
    /// Returns the scene description.
    VIRTUAL const RadientSceneDesc REF METHOD(GetDesc)(THIS) CONST PURE;

    /// Returns RADIENT_STATUS_OK if the entity is alive.
    VIRTUAL RADIENT_STATUS METHOD(IsEntityAlive)(THIS_
                                                 RadientEntityID Entity) CONST PURE;

    /// Gets the entity's name. Returns RADIENT_STATUS_OK and a non-null string
    /// for a live entity; unnamed entities return an empty string. Returns
    /// RADIENT_STATUS_NOT_FOUND and sets Name to null if Entity is not alive.
    /// The returned string is owned by the scene and remains valid until the
    /// next entity creation or destruction, until this entity's name is changed,
    /// or until the scene is released. Copy the string if it needs to be retained
    /// across those operations.
    VIRTUAL RADIENT_STATUS METHOD(GetEntityName)(THIS_
                                                 RadientEntityID Entity,
                                                 const Char* REF Name) CONST PURE;

    /// Gets entity flags.
    VIRTUAL RADIENT_STATUS METHOD(GetEntityFlags)(THIS_
                                                  RadientEntityID          Entity,
                                                  RADIENT_ENTITY_FLAGS REF Flags) CONST PURE;

    /// Gets entity's own visibility flag.
    VIRTUAL RADIENT_STATUS METHOD(GetEntityOwnVisibility)(THIS_
                                                          RadientEntityID Entity,
                                                          Bool REF        Visible) CONST PURE;

    /// Gets effective entity visibility, accounting for parent visibility.
    /// Updates dirty visibility caches along the entity's ancestor path as needed.
    /// Requires exclusive access to the scene, even though this is a query.
    VIRTUAL RADIENT_STATUS METHOD(GetEntityEffectiveVisibility)(THIS_
                                                                RadientEntityID Entity,
                                                                Bool REF        Visible) PURE;

    /// Gets cached effective entity visibility without updating dirty derived state.
    /// If the scene has changed, call CommitChanges() first to guarantee the cached value is up to date.
    /// Returns RADIENT_STATUS_OUT_OF_DATE if the cached value may be stale.
    VIRTUAL RADIENT_STATUS METHOD(GetCachedEntityEffectiveVisibility)(THIS_
                                                                      RadientEntityID Entity,
                                                                      Bool REF        Visible) CONST PURE;

    /// Returns the number of live entities without a parent.
    /// Reflects entity creation, destruction, and reparenting immediately,
    /// without requiring CommitChanges().
    VIRTUAL Uint32 METHOD(GetRootEntityCount)(THIS) CONST PURE;

    /// Copies up to Capacity root entity IDs into the caller's array in ascending
    /// ID order. Returns RADIENT_STATUS_OK and sets NumEntitiesWritten to the
    /// smaller of Capacity and the current root count. Use GetRootEntityCount()
    /// to size the array when all roots are needed. Zero Capacity succeeds without
    /// writing any elements, and pEntities may be null in that case.
    /// Returns RADIENT_STATUS_INVALID_ARGUMENT if pEntities is null with nonzero
    /// Capacity; NumEntitiesWritten is set to zero. Does not require CommitChanges().
    VIRTUAL RADIENT_STATUS METHOD(GetRootEntities)(THIS_
                                                    Uint32           Capacity,
                                                    RadientEntityID* pEntities,
                                                    Uint32 REF       NumEntitiesWritten) CONST PURE;

    /// Gets the entity parent, or InvalidRadientEntityID for a root entity.
    VIRTUAL RADIENT_STATUS METHOD(GetParent)(THIS_
                                             RadientEntityID     Entity,
                                             RadientEntityID REF Parent) CONST PURE;

    /// Returns the number of child entities.
    VIRTUAL RADIENT_STATUS METHOD(GetChildCount)(THIS_
                                                 RadientEntityID Entity,
                                                 Uint32 REF      ChildCount) CONST PURE;

    /// Gets child entities starting from StartChild.
    VIRTUAL RADIENT_STATUS METHOD(GetChildren)(THIS_
                                               RadientEntityID  Entity,
                                               Uint32           StartChild,
                                               Uint32           ChildCount,
                                               RadientEntityID* pChildren,
                                               Uint32 REF       NumChildrenWritten) CONST PURE;

    /// Gets local transform.
    VIRTUAL RADIENT_STATUS METHOD(GetLocalTransform)(THIS_
                                                     RadientEntityID      Entity,
                                                     RadientTransform REF Transform) CONST PURE;

    /// Gets the world transform matrix, updating dirty transform caches along
    /// the entity's ancestor path as needed. Requires exclusive access to the
    /// scene, even though this is a query.
    VIRTUAL RADIENT_STATUS METHOD(GetWorldMatrix)(THIS_
                                                  RadientEntityID      Entity,
                                                  RadientMatrix4x4 REF Matrix) PURE;

    /// Gets cached world transform matrix without updating dirty derived state.
    /// If the scene has changed, call CommitChanges() first to guarantee the cached value is up to date.
    /// Returns RADIENT_STATUS_OUT_OF_DATE if the cached value may be stale.
    VIRTUAL RADIENT_STATUS METHOD(GetCachedWorldMatrix)(THIS_
                                                        RadientEntityID      Entity,
                                                        RadientMatrix4x4 REF Matrix) CONST PURE;

    /// Gets camera component.
    VIRTUAL RADIENT_STATUS METHOD(GetCamera)(THIS_
                                             RadientEntityID            Entity,
                                             RadientCameraComponent REF Camera) CONST PURE;

    /// Gets a copy of the mesh component. Returns RADIENT_STATUS_NOT_FOUND
    /// and resets Mesh to its default values if the entity or component is absent.
    /// The mesh pointer is borrowed from the scene and remains valid until the
    /// component is changed or removed, the entity is destroyed, or the scene is
    /// released. The caller may retain the mesh when a longer lifetime is required.
    VIRTUAL RADIENT_STATUS METHOD(GetMesh)(THIS_
                                           RadientEntityID          Entity,
                                           RadientMeshComponent REF Mesh) CONST PURE;

    /// Gets skin component. The returned skin and pose pointers are borrowed
    /// from the scene and remain valid until the component is changed or
    /// removed. The caller may retain either object when a longer lifetime is
    /// required.
    VIRTUAL RADIENT_STATUS METHOD(GetSkin)(THIS_
                                           RadientEntityID          Entity,
                                           RadientSkinComponent REF Skin) CONST PURE;

    /// Gets morph component. The returned weights pointer is borrowed from the
    /// scene and remains valid until the component is changed or removed. The
    /// caller may retain it when a longer lifetime is required.
    VIRTUAL RADIENT_STATUS METHOD(GetMorph)(THIS_
                                            RadientEntityID           Entity,
                                            RadientMorphComponent REF Morph) CONST PURE;

    /// Gets a copy of the mesh renderer component. Returns RADIENT_STATUS_NOT_FOUND
    /// and resets Renderer to its default values if the entity or component is absent.
    VIRTUAL RADIENT_STATUS METHOD(GetMeshRenderer)(THIS_
                                                   RadientEntityID                  Entity,
                                                   RadientMeshRendererComponent REF Renderer) CONST PURE;

    /// Gets the entity's per-primitive material overrides. This does not include
    /// the default materials exposed by IRadientMeshAsset::GetDesc(). Returns
    /// RADIENT_STATUS_NOT_FOUND and resets Bindings to its default values if the
    /// entity or component is absent. An existing empty component returns
    /// RADIENT_STATUS_OK with a null pBindings and zero BindingCount.
    /// The returned array and material pointers are borrowed from the scene and
    /// remain valid until this component is changed or removed, the entity is
    /// destroyed, or the scene is released. To keep the bindings longer, copy
    /// the array and retain the referenced material assets.
    VIRTUAL RADIENT_STATUS METHOD(GetMaterialBindings)(THIS_
                                                       RadientEntityID                      Entity,
                                                       RadientMaterialBindingsComponent REF Bindings) CONST PURE;

    /// Gets a copy of the light component in entity-local space. Returns
    /// RADIENT_STATUS_NOT_FOUND and resets Light to its default values if the
    /// entity or component is absent.
    VIRTUAL RADIENT_STATUS METHOD(GetLight)(THIS_
                                            RadientEntityID           Entity,
                                            RadientLightComponent REF Light) CONST PURE;

    /// Checks if the entity has the requested component.
    VIRTUAL RADIENT_STATUS METHOD(HasComponent)(THIS_
                                                RadientEntityID        Entity,
                                                RadientComponentTypeID ComponentType,
                                                Bool REF               HasComponent) CONST PURE;

    /// Returns renderer-relevant scene revisions. Relevant revisions advance
    /// when the scene is edited, without waiting for CommitChanges().
    VIRTUAL const RadientSceneRevisions REF METHOD(GetSceneRevisions)(THIS) CONST PURE;

    /// Computes the world-space axis-aligned bounds of Root and its descendants.
    /// Includes entities with both mesh and mesh renderer components regardless
    /// of visibility or visibility mask. Uses the selected primitive or the whole
    /// mesh before morphing and skinning. An out-of-range index contributes nothing.
    ///
    /// Updates dirty world transforms as needed and requires exclusive scene access.
    /// Ignores material, texture, and GPU resource status. Returns
    /// RADIENT_STATUS_NOT_FOUND if Root is missing or no geometry contributes,
    /// RADIENT_STATUS_PENDING if mesh geometry is still loading, or a failure
    /// status on error. Bounds is reset to zero unless the result is RADIENT_STATUS_OK.
    VIRTUAL RADIENT_STATUS METHOD(ComputeWorldBounds)(THIS_
                                                      RadientEntityID   Root,
                                                      RadientBounds REF Bounds) PURE;
};
DILIGENT_END_INTERFACE

#include "../../../DiligentCore/Primitives/interface/UndefInterfaceHelperMacros.h"

#if DILIGENT_C_INTERFACE

#    define IRadientScene_GetDesc(This)                          CALL_IFACE_METHOD(RadientScene, GetDesc,                     This)
#    define IRadientScene_IsEntityAlive(This, ...)               CALL_IFACE_METHOD(RadientScene, IsEntityAlive,               This, __VA_ARGS__)
#    define IRadientScene_GetEntityName(This, ...)               CALL_IFACE_METHOD(RadientScene, GetEntityName,              This, __VA_ARGS__)
#    define IRadientScene_GetEntityFlags(This, ...)              CALL_IFACE_METHOD(RadientScene, GetEntityFlags,              This, __VA_ARGS__)
#    define IRadientScene_GetEntityOwnVisibility(This, ...)      CALL_IFACE_METHOD(RadientScene, GetEntityOwnVisibility,      This, __VA_ARGS__)
#    define IRadientScene_GetEntityEffectiveVisibility(This, ...) CALL_IFACE_METHOD(RadientScene, GetEntityEffectiveVisibility, This, __VA_ARGS__)
#    define IRadientScene_GetCachedEntityEffectiveVisibility(This, ...) CALL_IFACE_METHOD(RadientScene, GetCachedEntityEffectiveVisibility, This, __VA_ARGS__)
#    define IRadientScene_GetRootEntityCount(This)               CALL_IFACE_METHOD(RadientScene, GetRootEntityCount,          This)
#    define IRadientScene_GetRootEntities(This, ...)             CALL_IFACE_METHOD(RadientScene, GetRootEntities,             This, __VA_ARGS__)
#    define IRadientScene_GetParent(This, ...)                   CALL_IFACE_METHOD(RadientScene, GetParent,                   This, __VA_ARGS__)
#    define IRadientScene_GetChildCount(This, ...)               CALL_IFACE_METHOD(RadientScene, GetChildCount,               This, __VA_ARGS__)
#    define IRadientScene_GetChildren(This, ...)                 CALL_IFACE_METHOD(RadientScene, GetChildren,                 This, __VA_ARGS__)
#    define IRadientScene_GetLocalTransform(This, ...)           CALL_IFACE_METHOD(RadientScene, GetLocalTransform,           This, __VA_ARGS__)
#    define IRadientScene_GetWorldMatrix(This, ...)              CALL_IFACE_METHOD(RadientScene, GetWorldMatrix,              This, __VA_ARGS__)
#    define IRadientScene_GetCachedWorldMatrix(This, ...)        CALL_IFACE_METHOD(RadientScene, GetCachedWorldMatrix,        This, __VA_ARGS__)
#    define IRadientScene_ComputeWorldBounds(This, ...)          CALL_IFACE_METHOD(RadientScene, ComputeWorldBounds,          This, __VA_ARGS__)
#    define IRadientScene_GetCamera(This, ...)                   CALL_IFACE_METHOD(RadientScene, GetCamera,                   This, __VA_ARGS__)
#    define IRadientScene_GetMesh(This, ...)                     CALL_IFACE_METHOD(RadientScene, GetMesh,                     This, __VA_ARGS__)
#    define IRadientScene_GetSkin(This, ...)                     CALL_IFACE_METHOD(RadientScene, GetSkin,                     This, __VA_ARGS__)
#    define IRadientScene_GetMorph(This, ...)                    CALL_IFACE_METHOD(RadientScene, GetMorph,                    This, __VA_ARGS__)
#    define IRadientScene_GetMeshRenderer(This, ...)             CALL_IFACE_METHOD(RadientScene, GetMeshRenderer,             This, __VA_ARGS__)
#    define IRadientScene_GetMaterialBindings(This, ...)         CALL_IFACE_METHOD(RadientScene, GetMaterialBindings,         This, __VA_ARGS__)
#    define IRadientScene_GetLight(This, ...)                    CALL_IFACE_METHOD(RadientScene, GetLight,                    This, __VA_ARGS__)
#    define IRadientScene_HasComponent(This, ...)                CALL_IFACE_METHOD(RadientScene, HasComponent,                This, __VA_ARGS__)
#    define IRadientScene_GetSceneRevisions(This)                CALL_IFACE_METHOD(RadientScene, GetSceneRevisions,           This)

#endif

// clang-format on

DILIGENT_END_NAMESPACE // namespace Diligent
