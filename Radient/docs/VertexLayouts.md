# Vertex Layouts

`RadientVertexLayout.h` describes the memory organization of dense vertex
streams. A layout is metadata only: it does not own vertex bytes, allocate GPU
buffers, select shader locations, or request a renderer destination layout.
The renderer remains responsible for choosing its stored vertex representation.

## Describing a layout

Each attribute has a case-sensitive semantic, a logical buffer index, a byte
offset within a vertex record, and a scalar encoding. The encoding consists of
component type, component count, and normalization. Each buffer declares a byte
stride, including padding. Offsets and strides can be explicit or automatic.
Attribute order determines automatic placement within each buffer; with explicit
offsets, attribute order does not affect byte placement.

For example, this C++ layout has interleaved positions, normals, and UVs in one
buffer and normalized byte colors in another:

```cpp
#include "RadientVertexLayout.h"
using namespace Diligent;

const RadientVertexAttributeDesc Attributes[] = {
    {"POSITION",   0,  0, RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 3, False},
    {"NORMAL",     0, 12, RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 3, False},
    {"TEXCOORD_0", 0, 24, RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 2, False},
    {"COLOR_0",    1,  0, RADIENT_VERTEX_COMPONENT_TYPE_UINT8,   4, True},
};
const RadientVertexBufferLayoutDesc Buffers[] = {{32}, {4}};
const RadientVertexLayoutDesc Layout = {Attributes, 4, Buffers, 2};
```

For actual C/C++ vertex structures, use `offsetof` and `sizeof` to account for
compiler padding. An attribute offset is relative to the first vertex record,
not a containing file, allocation, or GPU pool. A logical buffer can begin at a
view into a larger allocation; describing that view's data is separate from the
layout.

## Automatic tight packing

`RADIENT_VERTEX_AUTO_OFFSET` and `RADIENT_VERTEX_AUTO_STRIDE` are the C++ defaults
for `ByteOffset` and `ByteStride`. Both use the reserved value `0xFFFFFFFFU`.
Zero remains an explicit offset, and a zero stride is invalid.

An automatic offset is the largest end offset of preceding attributes in the
same buffer, considering attribute array order. With no preceding attributes,
it is zero. Each buffer is resolved independently. Explicit offsets are
preserved and contribute to the end offset; an explicit attribute at a lower
offset never moves subsequent automatic attributes backward. No alignment
padding is inserted.

An automatic stride is the maximum resolved attribute end offset in that buffer,
with no trailing padding. An explicit stride is preserved and includes any
padding between records. Both explicit and resolved strides range from 1 through
`0xFFFFFFFE` and contain every attribute in the buffer. An unreferenced buffer
requires an explicit nonzero stride because there is no record size to infer.

The following describes the same vertex bytes as the explicit example above:

```cpp
const RadientVertexAttributeDesc Attributes[] = {
    {"POSITION",   0, RADIENT_VERTEX_AUTO_OFFSET, RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 3, False},
    {"NORMAL",     0, RADIENT_VERTEX_AUTO_OFFSET, RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 3, False},
    {"TEXCOORD_0", 0, RADIENT_VERTEX_AUTO_OFFSET, RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 2, False},
    {"COLOR_0",    1, RADIENT_VERTEX_AUTO_OFFSET, RADIENT_VERTEX_COMPONENT_TYPE_UINT8,   4, True},
};
const RadientVertexBufferLayoutDesc Buffers[2] = {};
const RadientVertexLayoutDesc Layout = {Attributes, 4, Buffers, 2};
```

The resolved offsets are 0, 12, 24, and 0; buffer strides are 32 and 4 bytes.
These settings describe how source bytes are already packed. The renderer
continues to choose its stored representation independently.

C callers set the automatic values explicitly. The `DILIGENT_`-prefixed macros
`DILIGENT_RADIENT_VERTEX_AUTO_OFFSET` and `DILIGENT_RADIENT_VERTEX_AUTO_STRIDE`
also work in C static initializers. C zero initialization does not select
automatic offsets or strides.

## Metadata ownership

You can modify or release the layout descriptor, attribute and buffer arrays,
and semantic strings as soon as the API call returns. Stack-local arrays and
temporary strings are valid inputs.

`CreateMesh` retains the vertex and index data blobs and acquires read access
before returning. You can then release the array of blob pointers and your own
references to the blobs.

A mutable blob cannot be written or resized while Radient holds read access.
Finish any write scope before calling `CreateMesh`. Use the blob's
`OnLastReaderReleased` callback to learn when all read access has ended and its
storage can be reused; other readers can also delay or reacquire access. A
read-only blob created with `RADIENT_DATA_BLOB_STORAGE_MODE_REFERENCE` requires
its external storage to remain alive and unchanged until the blob is destroyed.
Its `OnDestroy` callback can release that storage's owner. See
[Data Blobs](DataBlobs.md) for the storage modes and access rules.

## Layout requirements

`GetRadientVertexComponentSize` and `GetRadientVertexAttributeSize` report byte
sizes. Layouts require valid encodings, matching array/count pairs, unique
semantics, valid buffer indices, nonzero strides, and attributes contained
within their vertex records. Resolved offsets and strides must fit below the
reserved sentinel value. Automatic and explicit descriptions of the same
bytes are equivalent. Radient leaves the supplied descriptors unchanged.
An empty layout is valid; a nonempty layout needs both attributes and buffers.
Different semantics may alias source bytes. Unaligned source layouts and strides
larger than glTF's limit are permitted. Validation does not require `POSITION`
or enforce renderer/glTF semantic-specific format restrictions. Normalization
is available for signed and unsigned 8-bit and 16-bit components only.

C callers use the same descriptors and the `Diligent_`-prefixed size helper
names, passing an attribute pointer where the C++ helper accepts a reference.
A null attribute pointer returns zero.

## Creating a mesh

`RadientMeshCreateInfo::VertexData.VertexLayout` describes the supplied CPU data.
`ppVertexBuffers` points to one `IRadientDataBlob*` per layout buffer,
and `VertexCount` is shared by all attributes. Attribute offsets are relative
to the start of the corresponding blob. For each attribute, the blob contains
at least `(VertexCount - 1) * ByteStride + ByteOffset + attribute size` bytes
after automatic values are resolved. Padding after the final attribute value
is optional. A buffer with no attributes can supply a null blob pointer.
Blob sizes and data are checked while read access is held. An active writer
prevents mesh creation and results in `RADIENT_STATUS_INVALID_OPERATION`.

`pIndexBuffer` supplies indices through an `IRadientDataBlob` with the same
ownership and read-access rules. It contains `IndexCount` tightly packed `UINT8`,
`UINT16`, or `UINT32` values, selected by `IndexType`, beginning at the blob's first
byte. The blob must contain at least `IndexCount * sizeof(index type)` bytes;
additional bytes are ignored. Index data does not use `VertexLayout`.

Leave `IndexData` empty (null buffer, zero count, and type `NONE`) to create
non-indexed geometry. A primitive's `FirstElement` and `ElementCount` select
indices when index data is present, or vertices otherwise.

Mesh creation requires a nonzero vertex count and a three-component `POSITION`.
For skinned meshes, supply `JOINTS_0` and `WEIGHTS_0` together. Each vertex
has four non-normalized `UINT8` or `UINT16` indices into `RadientSkinDesc::pJoints`
and four corresponding weights. Supply weights in `[0, 1]` that sum
to 1 per vertex.

Other semantics can have one through four components. The default renderer
accepts integer and `FLOAT32` input, including normalized 8-bit and 16-bit
integers. Layouts can describe `FLOAT16` components, but the default
renderer does not accept them as mesh input.

Supply `NORMAL` as an XYZ direction or an octahedral pair of normalized
`INT16` components. A raw `INT16` pair specifies X and Y with Z set to zero.
For meshes with morph targets, author normal deltas relative to **unit-length
base normals**. RGB colors default to opaque alpha, and three-component
tangents default to a handedness of +1.

For the explicit interleaved layout above, populate mutable blobs directly.
Here `FillVertexBuffer` is caller code that writes `VertexCount` records in the
layout for the specified buffer; `FillIndices` writes the mesh indices. Check
each returned status in application code:

```cpp
RefCntAutoPtr<IRadientMutableDataBlob> VertexBlobs[2];
IRadientDataBlob* VertexData[2] = {};
for (Uint32 BufferIndex = 0; BufferIndex < 2; ++BufferIndex)
{
    RadientDataBlobCreateInfo BlobCI;
    BlobCI.Size = Uint64{VertexCount} * Buffers[BufferIndex].ByteStride;
    CreateRadientMutableDataBlob(BlobCI, &VertexBlobs[BufferIndex]);

    void* pData = nullptr;
    VertexBlobs[BufferIndex]->BeginWrite(&pData);
    FillVertexBuffer(BufferIndex, pData, VertexCount);
    VertexBlobs[BufferIndex]->EndWrite();
    VertexData[BufferIndex] = VertexBlobs[BufferIndex];
}

RefCntAutoPtr<IRadientMutableDataBlob> IndexBlob;
RadientDataBlobCreateInfo IndexBlobCI;
IndexBlobCI.Size = Uint64{IndexCount} * sizeof(Uint32);
CreateRadientMutableDataBlob(IndexBlobCI, &IndexBlob);
void* pIndexData = nullptr;
IndexBlob->BeginWrite(&pIndexData);
FillIndices(static_cast<Uint32*>(pIndexData), IndexCount);
IndexBlob->EndWrite();

RadientMeshCreateInfo MeshCI;
MeshCI.VertexData.VertexLayout    = Layout;
MeshCI.VertexData.ppVertexBuffers = VertexData;
MeshCI.VertexData.VertexCount     = VertexCount;
MeshCI.IndexData.pIndexBuffer     = IndexBlob;
MeshCI.IndexData.IndexCount       = IndexCount;
MeshCI.IndexData.IndexType        = RADIENT_INDEX_TYPE_UINT32;
// Set primitives, then call CreateMesh.
```

Existing bytes can instead be supplied through read-only blobs. Use `COPY` to
initialize independent owned storage, or `REFERENCE` to retain external storage
without copying, with the lifetime requirements described above.

## Inspecting stored mesh data

After mesh loading succeeds, `IRadientMeshAsset::GetDesc()` exposes the stored
representation through `RadientMeshAssetDesc`. CPU loading is sufficient; GPU
upload completion is not required. Before loading succeeds, the description has
zero counts and null array pointers.

`pGeometries` contains each geometry's vertex layout, vertex count, index type,
and total index count. Use `RadientMeshGeometryDesc::VertexLayout` to determine
the actual attribute formats, offsets, and strides. They can differ from the
input layout. Offsets and strides are explicit, and logical buffer indices
start at zero and are consecutive.

When inspecting packed attributes, check `ComponentType`, `ComponentCount`,
and `Normalized` together. A `NORMAL` reported as SNORM16 × 2 is an octahedral
direction, with `(-1, -1)` reserved for a zero normal. A `COLOR_0` reported as
UNORM8 × 4 contains RGBA. A `TANGENT` reported as SNORM16 × 4 contains XYZ and
the handedness in W. Read packed `JOINTS_0` as integer indices (UINT16 × 4)
and packed `WEIGHTS_0` as normalized weights (UNORM16 × 4).

`pPrimitives` contains primitive names, geometry indices, draw ranges, and default
materials. Multiple primitives can share a geometry. `GeometryIndex` selects an
entry in `pGeometries`; `FirstElement` and `ElementCount` select a range within
that geometry. They count indices when the geometry's `IndexType` is not `NONE`,
and vertices otherwise. `pMaterial` reports the default material, or null when
none is assigned; scene-instance material overrides do not change this value.

For example, application code can inspect the geometry used by each primitive:

```cpp
const RadientMeshAssetDesc& Desc = pMesh->GetDesc();
for (Uint32 PrimitiveIndex = 0; PrimitiveIndex < Desc.PrimitiveCount; ++PrimitiveIndex)
{
    const RadientMeshPrimitiveDesc& Primitive = Desc.pPrimitives[PrimitiveIndex];
    const RadientMeshGeometryDesc& Geometry = Desc.pGeometries[Primitive.GeometryIndex];
    const bool Indexed = Geometry.IndexType != RADIENT_INDEX_TYPE_NONE;

    // Geometry.VertexLayout describes the stored vertex records.
    // Primitive.FirstElement and Primitive.ElementCount describe the draw range.
    // Primitive.pMaterial is the mesh's default assignment.
}
```

Use `IndexType` and `IndexCount` to identify indexed geometry. Imported meshes
can have indices even when the source geometry had none. For non-indexed
geometry, `IndexType` is `NONE` and `IndexCount` is zero.

The mesh owns the returned descriptor arrays, nested layout arrays, and names,
and retains the default materials. These pointers remain valid while the mesh
is retained. Copying a descriptor alone does not extend their lifetime.
