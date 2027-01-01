"""Check the JavaScript subset without changing Radient's native API model."""

from copy import deepcopy
import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "BuildTools/Bindings"))
from javascript.generate import Generator
from configuration import load_config

MODEL = json.loads(Path(sys.argv.pop(1)).read_text(encoding="utf-8"))
ADAPTERS = load_config(Path(__file__).resolve().parents[1] / "API.json")


class RadientGenerationTest(unittest.TestCase):
    def test_native_model_is_preserved(self):
        original = deepcopy(MODEL)
        Generator(MODEL, "Radient", ["RadientDataBlob.h", "RadientEngine.h"], ADAPTERS).generate()
        self.assertEqual(MODEL, original)
        declarations = {d["name"]: d for d in MODEL["declarations"]}
        info = declarations["Diligent::RadientDataBlobCreateInfo"]
        self.assertEqual(len(info["fields"]), 5)
        self.assertEqual(info["fields"][1]["policy"]["binding"], "manual")
        modes = declarations["Diligent::RADIENT_DATA_BLOB_STORAGE_MODE"]["values"]
        self.assertEqual(len(modes), 2)

    def test_owning_factories_and_native_defaults(self):
        cpp, js, types = Generator(MODEL, "Radient", ["RadientDataBlob.h", "RadientEngine.h"], ADAPTERS).generate()
        self.assertIn("new (std::nothrow) Diligent::RadientDataBlobCreateInfo{}", cpp)
        self.assertIn("Diligent::RADIENT_DATA_BLOB_STORAGE_MODE_COPY", cpp)
        self.assertNotIn("RADIENT_DATA_BLOB_STORAGE_MODE_REFERENCE", cpp)
        self.assertIn("CreateRadientDataBlob(CreateInfo: RadientDataBlobCreateInfo): Result<IRadientDataBlob | null>", types)
        self.assertIn("Size?: bigint", types)
        self.assertIn("pData?: Uint8Array | null", types)
        for name in ("OnLastReaderReleased", "OnDestroy", "pUserData", "StorageMode"):
            self.assertNotIn(name, types)
            self.assertNotIn(name, js)

    def test_optional_fields_and_required_pointer_contracts(self):
        _, _, types = Generator(MODEL, "Radient", ["Radient.h"], ADAPTERS).generate()
        self.assertIn("Name?: string | null", types)
        self.assertIn("pTexture?: IRadientTextureAsset | null", types)
        self.assertIn("Semantic?: string;", types)
        self.assertIn("pSkeleton?: IRadientSkeletonAsset;", types)
        self.assertIn("pDataBlob?: IRadientDataBlob;", types)
        self.assertIn("CreateSceneWriter(pScene: IRadientScene)", types)

    def test_standalone_id_types_and_constants(self):
        _, js, types = Generator(MODEL, "Radient", ["Radient.h"], ADAPTERS).generate()
        for name in ("RadientHandle", "RadientFrameID", "RadientAnimationObjectID",
                     "RadientAnimationDestinationElement"):
            with self.subTest(alias=name):
                self.assertIn(f"export type {name} = bigint;", types)
                self.assertNotIn(f"export const {name} =", js)
        self.assertIn("export type RadientAnimationSchemaID = INTERFACE_ID;", types)
        for name in ("InvalidRadientHandle", "InvalidRadientComponentTypeID", "InvalidRadientFrameID"):
            with self.subTest(constant=name):
                self.assertIn(f"export const {name}: bigint;", types)
                self.assertIn(f"readonly {name}: typeof {name};", types)
        self.assertIn("export const RADIENT_MAX_ACTIVE_MORPH_TARGET_COUNT: number;", types)

    def test_supported_types_and_interface_ids_are_discovered_without_individual_exports(self):
        _, js, types = Generator(MODEL, "Radient", ["Radient.h"], ADAPTERS).generate()
        for name in ("RadientFloat4", "RadientBounds", "RadientExtent2D", "RadientBoneIndices4"):
            self.assertIn(f"export interface {name} {{", types)
        for name in ("IID_RadientEngine", "IID_RadientScene", "IID_RadientDataBlob", "IID_RadientMaterialAsset"):
            self.assertIn(f"export const {name} =", js)
            self.assertIn(f"export const {name}:", types)

    def test_inherited_interfaces_and_scopes(self):
        _, _, types = Generator(MODEL, "Radient", ["RadientDataBlob.h", "RadientEngine.h"], ADAPTERS).generate()
        self.assertIn("IRadientMutableDataBlob extends IRadientDataBlob", types)
        self.assertIn("BeginRead(): Result<ReadByteAccess | null>", types)
        self.assertIn("BeginWrite(): Result<WriteByteAccess | null>", types)
        self.assertIn("Resize(NewSize: bigint): number", types)
        self.assertNotIn("EndRead()", types)
        self.assertNotIn("EndWrite()", types)

    def test_scene_api_uses_selected_methods_and_native_defaults(self):
        cpp, js, types = Generator(MODEL, "Radient", ["RadientDataBlob.h", "RadientEngine.h"], ADAPTERS).generate()
        self.assertIn("new (std::nothrow) Diligent::RadientEngineCreateInfo{}", cpp)
        self.assertIn("WorkerThreadCount?: number", types)
        self.assertIn("CreateScene(CreateInfo: RadientSceneCreateInfo): Result<IRadientScene | null>", types)
        self.assertIn("GetScene(): IRadientScene", types)
        self.assertIn("GetLocalTransform(Entity: bigint): Result<StructSnapshot<RadientTransform>>", types)
        self.assertIn("GetRootEntities(Capacity: number): Result<", types)
        self.assertIn("KeepWorldTransform?: boolean", types)
        for name in ("SetCustomComponentData", "IThreadPool", "Backend"):
            self.assertNotIn(name, types)
            self.assertNotIn(name, js)

    def test_scene_instantiation_snapshots_preserve_64_bit_ids(self):
        _, _, types = Generator(MODEL, "Radient", ["Radient.h"], ADAPTERS).generate()
        self.assertIn("GetState(): Result<StructSnapshot<RadientSceneInstantiationState>>", types)
        self.assertIn("pAnimationEntityMaps: Array<StructSnapshot<RadientAnimationEntityMap>> | null", types)
        self.assertIn("pObjects: BigUint64Array | null", types)
        self.assertIn("pEntities: BigUint64Array | null", types)

    def test_resource_configuration_uses_native_defaults_and_integer_widths(self):
        cpp, _, types = Generator(MODEL, "Radient", ["Radient.h"], ADAPTERS).generate()
        self.assertIn("Resources?: RadientResourceManagerCreateInfo", types)
        self.assertIn("new (std::nothrow) Diligent::RadientResourceManagerCreateInfo{}", cpp)
        for name in ("IndexBufferSize", "MorphTargetBufferSize", "VertexPoolSize",
                     "TextureAtlasSize", "TextureAtlasSlices", "TextureAtlasMaxSlices"):
            self.assertIn(f"{name}?: number;", types)
        for name in ("MaxIndexBufferSize", "MaxMorphTargetBufferSize", "TextureAtlasMipLevel0Size"):
            self.assertIn(f"{name}?: bigint;", types)

    def test_camera_and_light_component_signatures(self):
        _, _, types = Generator(MODEL, "Radient", ["RadientDataBlob.h", "RadientEngine.h"], ADAPTERS).generate()
        for component in ("Camera", "Light"):
            self.assertIn(f"Get{component}(Entity: bigint): Result<StructSnapshot<Radient{component}Component>>", types)
            self.assertIn(f"Set{component}(Entity: bigint, {component}: Radient{component}Component): number", types)
        self.assertIn("HasComponent(Entity: bigint, ComponentType: bigint): Result<boolean>", types)
        self.assertIn("RemoveComponent(Entity: bigint, ComponentType: bigint): number", types)
        self.assertIn("export const RADIENT_COMPONENT_TYPE_CAMERA: bigint", types)
        self.assertIn("export const RADIENT_COMPONENT_TYPE_LIGHT: bigint", types)
        self.assertIn("ClippingRange?: RadientFloat2", types)
        self.assertIn("EnableColorTemperature?: boolean", types)

    def test_renderer_and_view_signatures(self):
        _, _, types = Generator(MODEL, "Radient", ["Radient.h"], ADAPTERS).generate()
        self.assertIn("CreateRenderer(Desc: RadientRendererDesc): Result<IRadientRenderer | null>", types)
        self.assertIn("GetSize(): StructSnapshot<RadientExtent2D>", types)
        self.assertIn("SetScene(pScene: IRadientScene | null): number", types)
        self.assertIn("BeginFrame(Attribs: RadientFrameAttribs): number", types)
        self.assertIn("Render(Attribs: RadientRenderAttribs): number", types)
        self.assertIn("pView?: IRadientView;", types)
        self.assertIn("RenderTexture(Attribs: RadientRenderTextureAttribs): number", types)
        self.assertIn("DstRect?: RadientRect;", types)
        self.assertIn("Swizzle?: RadientTextureComponentMapping;", types)
        self.assertIn("readonly RADIENT_TEXTURE_COMPONENT_SWIZZLE_A: 6;", types)
        # Keep WebGPU device settings in the browser descriptor alongside the nested Radient options.
        self.assertIn("export interface RadientBrowserEngineCreateInfo {", types)
        self.assertIn("Engine?: RadientEngineCreateInfo;", types)
        self.assertIn("NumShaderCompilationThreads?: number;", types)
        # Import through a call-scoped byte span and export an owned, read-only blob.
        self.assertIn("pRenderStateCacheData?: Uint8Array | null;", types)
        self.assertIn("RenderStateCacheSize?: number;", types)
        # The browser selects compression and can inspect both lookups and serialized records.
        self.assertIn("ShaderCacheCompressionMode?: number;", types)
        self.assertIn("readonly RADIENT_SHADER_CACHE_COMPRESSION_MODE_HIGH: 2;", types)
        self.assertIn("ExportRadientRenderStateCache(pEngine: IRadientEngine): Result<IRadientDataBlob | null>", types)
        self.assertIn("GetRadientRenderStateCacheStats(pEngine: IRadientEngine): Result<StructSnapshot<RenderStateCacheStats>>", types)
        self.assertIn("GetRadientArchiveStats(pData: Uint8Array, Size: number): Result<StructSnapshot<ArchiveStats>>", types)
        self.assertIn("NumArchiveHits: bigint;", types)
        self.assertIn("NumStandaloneShaders: number;", types)
        self.assertIn("CreateRadientBrowserEngine(CreateInfo: RadientBrowserEngineCreateInfo): "
                      "Result<IRadientEngine | null>", types)
        self.assertIn("CreateRadientCanvasRenderTarget(pEngine: IRadientEngine, "
                      "EnableCapture?: boolean): Result<IRadientRenderTarget | null>", types)
        self.assertIn("ResizeRadientCanvas(pTarget: IRadientRenderTarget, Width: number, Height: number): number", types)
        self.assertIn("PresentRadientFrame(pEngine: IRadientEngine, ppTargets: ReadonlyArray<IRadientRenderTarget>, "
                      "TargetCount: number): number", types)
        for native in ("pDeviceContext", "pSwapChain", "pColorRTV", "pDepthDSV", "GetColorRTV", "GetDepthDSV"):
            self.assertNotIn(native, types)


if __name__ == "__main__":
    unittest.main()
