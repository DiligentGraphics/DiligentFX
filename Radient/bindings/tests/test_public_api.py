"""Integration tests for Radient's selected public binding API."""

import argparse
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "BuildTools/Bindings"))
from binding_api import BindingAPI
from binding_model import unalias
from configuration import load_config
from clang_parser import extract_api
from generate import build_model


API_TARGET = "x86_64-pc-windows-msvc" if sys.platform == "win32" else "x86_64-unknown-linux-gnu"
CLANG_ARGS = []
DEFAULT_API_CONFIG = ROOT / "Radient/bindings/API.json"
API_CONFIG = DEFAULT_API_CONFIG


def declarations(model):
    return {declaration["name"]: declaration for declaration in model["declarations"]}


def extract_public(headers, names):
    model, _ = extract_api(ROOT, ["Radient/interface/" + header for header in headers],
                           ["Diligent::" + name for name in names], API_TARGET, CLANG_ARGS)
    return declarations(model)


class PublicAPITest(unittest.TestCase):
    def test_shared_model_and_browser_extension(self):
        config = load_config(API_CONFIG)
        shared_model = build_model(ROOT, config, API_TARGET, CLANG_ARGS)
        shared = declarations(shared_model)
        self.assertTrue(all("/javascript/" not in d["source"]["file"] for d in shared.values()))
        self.assertNotIn("Diligent::CreateRadientBrowserEngine", shared)

        # Compare the real browser extension against the same platform-specific
        # base used by production extraction.
        browser_path = ROOT / "Radient/bindings/javascript/Model.json"
        extension = json.loads(browser_path.read_text(encoding="utf-8"))
        self.assertEqual((browser_path.parent / extension["extends"]).resolve(), DEFAULT_API_CONFIG.resolve())
        extension["extends"] = str(API_CONFIG.resolve())
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "BrowserModel.json"
            path.write_text(json.dumps(extension), encoding="utf-8")
            browser_config = load_config(path)
        browser = declarations(build_model(ROOT, browser_config, API_TARGET, CLANG_ARGS))
        self.assertIn("Diligent::CreateRadientBrowserEngine", browser)
        for name, declaration in shared.items():
            self.assertEqual(browser[name], declaration, name)
        # Only explicitly selected Core statistics may extend the browser API outside BrowserNative.h.
        external = {name for name, d in browser.items()
                    if name not in shared and not d["source"]["file"].endswith("BrowserNative.h")}
        self.assertEqual(external, set(extension["exports"]["include"]))

        # Portable adapter contracts work on native targets without a JS emitter.
        api = BindingAPI(shared_model, load_config(ROOT / "Radient/bindings/Adapters.json"))
        self.assertFalse(api.scopes["Diligent::IRadientDataBlob::BeginRead"]["writable"])
        self.assertTrue(api.scopes["Diligent::IRadientMutableDataBlob::BeginWrite"]["writable"])
        self.assertEqual(api.fixed_arguments["Diligent::CreateRadientDataBlob"]["StorageMode"],
                         "Diligent::RADIENT_DATA_BLOB_STORAGE_MODE_COPY")
        self.assertEqual(api.field_count_functions["Diligent::RadientMaterialParameterDesc::pDefaultValue"],
                         "Diligent::RadientBindings::GetMaterialDefaultByteCount")

    def test_data_blob_contract(self):
        config = load_config(API_CONFIG)
        self.assertTrue(all(Path(header).suffix == ".h" for header in config["headers"]))
        model = build_model(ROOT, config, API_TARGET, CLANG_ARGS)
        self.assertTrue(all(Path(declaration["source"]["file"]).suffix == ".h"
                            for declaration in model["declarations"]))
        types = declarations(model)
        blob = types["Diligent::IRadientDataBlob"]
        mutable = types["Diligent::IRadientMutableDataBlob"]
        self.assertEqual(blob["bases"], ["Diligent::IObject"])
        self.assertEqual(mutable["bases"], ["Diligent::IRadientDataBlob"])
        self.assertEqual([method["name"] for method in mutable["methods"]], ["BeginWrite", "EndWrite", "Resize"])
        self.assertEqual(unalias(blob["methods"][0]["result"]["type"])["bits"], 64)
        info = types["Diligent::RadientDataBlobCreateInfo"]
        self.assertEqual([field["default"] for field in info["fields"]], ["0", "nullptr", "nullptr", "nullptr", "nullptr"])
        callback = unalias(info["fields"][2]["type"])["target"]
        self.assertEqual(callback["kind"], "function")
        self.assertEqual(callback["parameters"][0]["target"]["kind"], "alias")
        create = types["Diligent::CreateRadientDataBlob"]
        self.assertEqual(create["parameters"][-1]["policy"]["ownership"], "owned")
        self.assertEqual(blob["methods"][1]["policy"]["binding"], "manual")
        self.assertEqual(types["Diligent::RADIENT_STATUS"]["values"][-1]["value"], -7)

    def test_scene_selection_and_lifetimes(self):
        config = load_config(API_CONFIG)
        types = declarations(build_model(ROOT, config, API_TARGET, CLANG_ARGS))
        engine = types["Diligent::IRadientEngine"]
        self.assertTrue({"GetAssetManager", "CreateScene", "CreateSceneWriter"}.issubset({m["name"] for m in engine["methods"]}))
        self.assertIn("CreateRenderer", {m["name"] for m in engine["methods"]})
        scene = {m["name"]: m for m in types["Diligent::IRadientScene"]["methods"]}
        self.assertIn("GetMesh", scene)
        roots = scene["GetRootEntities"]["parameters"][1]["policy"]
        self.assertEqual((roots["length"], roots["written"]), ("Capacity", "NumEntitiesWritten"))
        writer = {m["name"]: m for m in types["Diligent::IRadientSceneWriter"]["methods"]}
        self.assertEqual(writer["GetScene"]["result"]["policy"]["ownership"], "borrowed")
        self.assertEqual(writer["SetParent"]["parameters"][-1]["default"], "True")
        self.assertEqual(types["Diligent::InvalidRadientEntityID"]["value"], 0)

    def test_extractor_preserves_data_and_omits_cpp_helpers(self):
        config = {
            "schema_version": 1,
            "headers": ["Radient/interface/RadientTypes.h"],
            "declarations": {
                "Diligent::RadientMatrix4x4": {},
                "Diligent::RadientAssetReference": {
                    "fields": {
                        "URI": {"direction": "in", "nullable": True,
                                "ownership": "borrowed", "lifetime": "call"},
                        "BaseURI": {"direction": "in", "nullable": True,
                                    "ownership": "borrowed", "lifetime": "call"}
                    }
                },
            },
        }
        types = declarations(build_model(ROOT, config, API_TARGET, CLANG_ARGS))
        matrix = types["Diligent::RadientMatrix4x4"]
        reference = types["Diligent::RadientAssetReference"]
        self.assertEqual(matrix["kind"], "record")
        self.assertEqual(matrix["methods"], [])
        self.assertEqual(matrix["fields"][0]["type"]["count"], 16)
        self.assertEqual(matrix["fields"][0]["default"].split().count("1.f"), 4)
        self.assertEqual(reference["methods"], [])
        self.assertEqual([field["name"] for field in reference["fields"]], ["URI", "Version", "BaseURI"])
        self.assertEqual([field["default"] for field in reference["fields"]], ["nullptr", "0", "nullptr"])

    def test_public_constants(self):
        types = extract_public(["RadientAnimation.h", "RadientDataBlob.h", "RadientVertexLayout.h"], [
            "RADIENT_VERTEX_AUTO_OFFSET", "InvalidRadientAnimationObject", "RadientNodeTranslationPropertyName",
            "RadientNodeAnimationSchemaID", "IID_RadientDataBlob"])
        self.assertEqual(types["Diligent::RADIENT_VERTEX_AUTO_OFFSET"]["value"], 4294967295)
        self.assertEqual(types["Diligent::InvalidRadientAnimationObject"]["value"], 18446744073709551615)
        self.assertEqual(types["Diligent::RadientNodeTranslationPropertyName"]["value"], "Translation")
        self.assertEqual(types["Diligent::RadientNodeAnimationSchemaID"]["value"], {
            "Data1": 0xe4add320, "Data2": 0xeeca, "Data3": 0x439f,
            "Data4": [0xa6, 0xc3, 0x1d, 0x8a, 0x25, 0xae, 0xfb, 0xc3],
        })
        self.assertEqual(types["Diligent::IID_RadientDataBlob"]["value"], {
            "Data1": 0x8a49b839, "Data2": 0x9f71, "Data3": 0x45af,
            "Data4": [0xb8, 0xc0, 0x05, 0x8e, 0x75, 0x27, 0x4f, 0x7b],
        })

    def test_public_typedefs(self):
        types = extract_public(["RadientAnimation.h", "RadientDataBlob.h"], [
            "RadientEntityID", "RadientAnimationSchemaID", "RadientDataBlobDestroyCallbackType"])
        entity = types["Diligent::RadientEntityID"]
        self.assertEqual(entity["kind"], "alias")
        self.assertEqual(unalias(entity["type"])["bits"], 64)
        schema = types["Diligent::RadientAnimationSchemaID"]
        self.assertEqual(unalias(schema["type"])["name"], "Diligent::INTERFACE_ID")
        callback = types["Diligent::RadientDataBlobDestroyCallbackType"]["type"]
        self.assertEqual(callback["kind"], "pointer")
        self.assertEqual(callback["target"]["kind"], "function")
        self.assertEqual(callback["target"]["parameters"][0]["kind"], "pointer")

    def test_public_default_arguments(self):
        types = extract_public(["RadientSceneWriter.h", "RadientSkinning.h"], [
            "IRadientSceneWriter", "IRadientSkeletonPose"])
        writer = {method["name"]: method for method in types["Diligent::IRadientSceneWriter"]["methods"]}
        self.assertEqual([param["default"] for param in writer["SetParent"]["parameters"]], [None, None, "True"])
        pose = {method["name"]: method for method in types["Diligent::IRadientSkeletonPose"]["methods"]}
        self.assertEqual([param["default"] for param in pose["ComputeSkinningMatrices"]["parameters"]],
                         [None, None, "False", "True"])

    def test_material_parameter_handles_use_const_references(self):
        types = extract_public(["RadientMaterials.h"], ["IRadientMaterialAsset", "IRadientMaterialWriter"])
        for interface, names in (
                ("IRadientMaterialAsset", ("GetParameter", "GetTexture")),
                ("IRadientMaterialWriter", ("SetParameter", "SetTexture"))):
            methods = {method["name"]: method for method in types["Diligent::" + interface]["methods"]}
            for name in names:
                with self.subTest(interface=interface, method=name):
                    handle = methods[name]["parameters"][0]
                    self.assertEqual(handle["name"], "Handle")
                    self.assertEqual(handle["type"]["kind"], "reference")
                    target = unalias(handle["type"]["target"])
                    self.assertEqual(target["name"], "Diligent::RadientMaterialParameterHandle")
                    self.assertTrue(target["const"])

    def test_standard_material_texture_parameters(self):
        types = extract_public(["RadientStandardMaterialParameters.h"], [
            "RadientStandardMaterialTextureParameterNames", "RadientStandardMaterialTextureParameters",
            "SetStandardMaterialTextureParameters"])
        names = types["Diligent::RadientStandardMaterialTextureParameterNames"]
        fields = ["Texture", "UVSelector", "UVScale", "UVRotation", "UVBias", "WrapU", "WrapV"]
        self.assertEqual([field["name"] for field in names["fields"]], fields)
        self.assertEqual([field["default"] for field in names["fields"]], ["nullptr"] * 7)
        values = types["Diligent::RadientStandardMaterialTextureParameters"]
        self.assertEqual([field["name"] for field in values["fields"]], ["pTexture"] + fields[1:])
        self.assertEqual(values["methods"], [])
        self.assertEqual([field["default"] for field in values["fields"]], [
            "nullptr", "- 1", "{ 1.f , 1.f }", "0.f", "{ }",
            "RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE_WRAP", "RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE_WRAP"])
        setter = types["Diligent::SetStandardMaterialTextureParameters"]
        self.assertEqual(setter["kind"], "function")
        self.assertEqual(unalias(setter["result"]["type"])["name"], "Diligent::RADIENT_STATUS")
        self.assertEqual([param["name"] for param in setter["parameters"]],
                         ["Definition", "Writer", "Names", "Parameters"])
        self.assertTrue(all(param["type"]["kind"] == "reference" for param in setter["parameters"]))

    def test_standard_material_texture_parameter_name_groups(self):
        semantics = [
            "BaseColor", "Diffuse", "MetallicRoughness", "SpecularGlossiness", "Normal", "Occlusion", "Emissive",
            "ClearCoat", "ClearCoatRoughness", "ClearCoatNormal", "SheenColor", "SheenRoughness", "Specular",
            "SpecularColor", "Anisotropy", "Iridescence", "IridescenceThickness", "Transmission", "Thickness"]
        names = ["RadientStandardMaterial" + semantic + "TextureParameterNames" for semantic in semantics]
        types = extract_public(["RadientStandardMaterialParameters.h"], names)
        for semantic, name in zip(semantics, names):
            with self.subTest(semantic=semantic):
                group = types["Diligent::" + name]
                self.assertEqual(group["kind"], "constant")
                self.assertEqual(group["value"], {
                    field: semantic + "Texture" + suffix for field, suffix in (
                        ("Texture", ""), ("UVSelector", "UVSelector"), ("UVScale", "UVScale"),
                        ("UVRotation", "UVRotation"), ("UVBias", "UVBias"), ("WrapU", "WrapU"), ("WrapV", "WrapV"))})

    def test_math_functions_exclude_cpp_overloads(self):
        names = ["MakeAxisRotation", "MakeXRotation", "MakeYRotation", "MakeZRotation"]
        functions = extract_public(["RadientMath.h"], names)
        for name in names:
            with self.subTest(function=name):
                function = functions["Diligent::" + name]
                self.assertEqual(function["result"]["type"]["kind"], "void")
                self.assertEqual(len(function["parameters"]), 3 if name == "MakeAxisRotation" else 2)
                rotation = function["parameters"][-1]
                self.assertEqual(rotation["name"], "Rotation")
                self.assertEqual(rotation["type"]["kind"], "reference")



if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--target", default=API_TARGET)
    parser.add_argument("--config", type=Path, default=API_CONFIG)
    parser.add_argument("--clang-arg", action="append", default=[])
    options, remaining = parser.parse_known_args()
    API_TARGET = options.target
    API_CONFIG = options.config
    CLANG_ARGS = options.clang_arg
    unittest.main(argv=[sys.argv[0]] + remaining)
