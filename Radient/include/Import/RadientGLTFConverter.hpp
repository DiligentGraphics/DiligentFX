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

#include "absl/types/span.h"

#include "BasicMath.hpp"
#include "RadientImportedDocument.hpp"
#include "RadientMeshImportServices.h"

#include <memory>

namespace Diligent
{

struct IRadientMaterialDefinitionAsset;
struct IRadientMaterialWriter;
struct IRadientTextureAsset;
struct RadientStandardMaterialDefinitionCreateInfo;

namespace GLTF
{

class Document;
struct Material;
struct Model;
struct TinyGltfModelView;
struct TinyGltfPrimitiveView;

} // namespace GLTF

namespace RadientGLTFConverter
{

/// Infers the immutable standard-material schema required by a GLTF material.
RADIENT_STATUS ConvertMaterialDefinition(
    const GLTF::Material&                        Material,
    RadientStandardMaterialDefinitionCreateInfo& DefinitionCI);

/// Copies GLTF material values and resolved texture assets into a material writer.
///
/// \p Definition must describe the schema returned by ConvertMaterialDefinition().
/// The function does not commit \p Writer.
RADIENT_STATUS PopulateMaterial(
    const GLTF::Material&                   Material,
    absl::Span<IRadientTextureAsset* const> Textures,
    IRadientMaterialDefinitionAsset&        Definition,
    IRadientMaterialWriter&                 Writer);

struct MeshVertexDataResult
{
    /// Conversion or mesh-data creation status. Successful creation may be pending.
    RADIENT_STATUS Status = RADIENT_STATUS_INVALID_DATA;

    /// Vertex-data handle created by the import services, or null on failure.
    RefCntAutoPtr<IRadientMeshVertexData> pVertexData;

    /// Number of vertices described by the POSITION accessor, or zero on failure.
    Uint32 VertexCount = 0;

    /// Bounds of all finite positions in the vertex stream used for packing.
    RadientBounds PositionBounds{};

    /// A partial box cannot be used for a draw covering the entire accessor.
    bool HasNonFinitePositions = false;
};

struct MeshIndexDataResult
{
    /// Conversion or mesh-data creation status. Successful creation may be pending.
    RADIENT_STATUS Status = RADIENT_STATUS_INVALID_DATA;

    /// Index-data handle created by the import services, or null on failure.
    RefCntAutoPtr<IRadientMeshIndexData> pIndexData;

    /// Number of resulting triangle-list indices, or zero on failure.
    Uint32 IndexCount = 0;
};

/// Creates reusable Radient vertex data for a GLTF primitive.
///
/// The primitive must have a valid POSITION accessor. Other supported default
/// GLTF attributes are added when present. The import services copy attribute
/// metadata and retain source blobs that reference the document's vertex bytes
/// without copying them. The caller may release its document reference after
/// this function succeeds, even if processing is still pending.
///
/// Invalid source data returns a default result. A null document returns
/// RADIENT_STATUS_INVALID_ARGUMENT. Blob and mesh-data creation failures return
/// their status with no handle, count, or bounds; rejected mesh data is reported
/// as RADIENT_STATUS_INVALID_DATA.
MeshVertexDataResult CreateMeshVertexData(IRadientMeshImportServices&                  MeshImportServices,
                                          const GLTF::TinyGltfModelView&               GltfModel,
                                          const GLTF::TinyGltfPrimitiveView&           GltfPrimitive,
                                          const std::shared_ptr<const GLTF::Document>& pDocument);

/// Creates reusable Radient index data for a GLTF primitive.
///
/// TRIANGLES indices use a supported tightly packed unsigned type and are
/// referenced without copying through a blob that retains the document. Trailing
/// indices that do not form a complete triangle are ignored. A non-indexed
/// TRIANGLES primitive returns the default result without a handle.
/// TRIANGLE_STRIP and TRIANGLE_FAN indices are expanded into an owning triangle
/// list, preserving winding and source index width. Without an index accessor,
/// these modes generate local uint16 or uint32 indices from the POSITION
/// accessor's count. Degenerate triangles are retained. No vertex data is copied.
/// The import services retain the index blob with read access; the caller may
/// release its document reference after success, even with processing pending.
///
/// Point and line modes return RADIENT_STATUS_UNSUPPORTED. Invalid source data
/// returns a default result. A null document returns RADIENT_STATUS_INVALID_ARGUMENT.
/// Blob and mesh-data creation failures return their status with no handle or
/// count; rejected mesh data is reported as RADIENT_STATUS_INVALID_DATA.
MeshIndexDataResult CreateMeshIndexData(IRadientMeshImportServices&                  MeshImportServices,
                                        const GLTF::TinyGltfModelView&               GltfModel,
                                        const GLTF::TinyGltfPrimitiveView&           GltfPrimitive,
                                        const std::shared_ptr<const GLTF::Document>& pDocument);

/// Converts GLTF scene metadata and immutable animation and skin resources.
/// pAssetManager is required when GLTFModel contains animations or skins.
/// Malformed or unsupported animation channels and clips are logged and
/// skipped; they do not fail conversion of an otherwise usable scene.
/// Scene.Materials follows the source material order. When provided, pDocument
/// supplies authored extension objects and the fixed emissive-strength multiplier.
RADIENT_STATUS ExtractSceneGraph(const GLTF::Model&               GLTFModel,
                                 RadientImport::ImportedDocument& Scene,
                                 IRadientAssetManager*            pAssetManager = nullptr,
                                 const GLTF::Document*            pDocument     = nullptr);

} // namespace RadientGLTFConverter

} // namespace Diligent
