"""Surface-checker conformance cases shared by the Java and JavaScript backends."""

from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from api_surface import build_surface, format_surface
from binding_model import ModelError


class APISurfaceCases(unittest.TestCase):
    def type_name(self, wasm, native):
        return native if self.target == "native" else wasm

    def surface(self, model=None, adapters=None):
        generator = self.make_generator(model or self.model_data, self.adapters if adapters is None else adapters)
        generator.generate()
        return build_surface(generator, target=self.target)

    def declaration(self, model, name):
        return next(d for d in model["declarations"] if d["name"] == "Diligent::" + name)

    def test_records_signatures_defaults_constants_aliases_and_inheritance(self):
        entries = self.surface()["entries"]
        self.assertEqual(entries["Diligent::MarshalDesc::Count"],
                         {"kind": "field", "type": self.type_name("int:32", "i32"), "default": "- 13"})
        self.assertEqual(entries["Diligent::MarshalInvalidID"]["value"], 2 ** 64 - 1)
        self.assertEqual(entries["Diligent::MarshalEntityAlias"]["type"], "Diligent::MarshalEntityID")
        self.assertEqual(entries["Diligent::MarshalExportChild"]["bases"], ["Diligent::MarshalExportBase"])
        method = entries["Diligent::IMarshalObject::GetSize"]
        self.assertTrue(method["const"])
        self.assertEqual(method["result"]["type"], self.type_name("ulonglong:64", "u64"))
        self.assertEqual(method["parameters"], [])
        self.assertEqual(entries["Diligent::WithDefaults"]["parameters"][1]["default"], "True")
        self.assertEqual(entries["Diligent::BorrowObject"]["result"]["policy"]["ownership"], "borrowed")
        self.assertTrue(any(e["kind"] == "enumerator" for e in entries.values()))
        self.assertEqual(entries["Diligent::MarshalExportNames::Parts"]["type"], self.type_name("uint:32[2]", "u32[2]"))
        self.assertEqual(entries["Diligent::MarshalAnimationName"]["type"], self.type_name("const char_s:8[12]", "const char:8[12]"))

    def test_ignores_documentation_locations_and_declaration_order(self):
        model = deepcopy(self.model_data)
        def change_metadata(item):
            if isinstance(item, dict):
                if "source" in item:
                    item["source"] = {"file": "another/checkout/API.h", "line": 999}
                if "documentation" in item:
                    item["documentation"] = "Changed documentation"
                if "reason" in item:
                    item["reason"] = "Changed explanation"
                for value in item.values():
                    change_metadata(value)
            elif isinstance(item, list):
                for value in item:
                    change_metadata(value)
        change_metadata(model)
        model["declarations"].reverse()
        for declaration in model["declarations"]:
            for key in ("methods", "fields", "values"):
                declaration.get(key, []).reverse()
        original = deepcopy(self.model_data)
        self.assertEqual(format_surface(self.surface(model)), format_surface(self.surface()))
        self.assertEqual(self.model_data, original)

    def test_detects_method_addition_removal_rename_and_signature_changes(self):
        baseline = self.surface()
        for change in ("add", "remove", "rename", "result", "const"):
            with self.subTest(change=change):
                model = deepcopy(self.model_data)
                methods = self.declaration(model, "IMarshalObject")["methods"]
                method = next(m for m in methods if m["name"] == "GetRefCount")
                if change == "add":
                    methods.append(dict(deepcopy(method), name="NewMethod"))
                elif change == "remove":
                    methods.remove(method)
                elif change == "rename":
                    method["name"] = "RenamedMethod"
                elif change == "result":
                    method["result"]["type"] = deepcopy(self.declaration(model, "GetInvalidEntityID")["result"]["type"])
                else:
                    method["const"] = not method["const"]
                self.assertNotEqual(self.surface(model), baseline)

    def test_detects_field_default_array_extent_and_parameter_order_changes(self):
        baseline = self.surface()
        for change in ("field", "default", "array", "order", "argument_default"):
            with self.subTest(change=change):
                model = deepcopy(self.model_data)
                if change == "field":
                    self.declaration(model, "MarshalDesc")["fields"].pop()
                elif change == "default":
                    self.declaration(model, "MarshalDesc")["fields"][0]["default"] = "0"
                elif change == "array":
                    field = self.declaration(model, "MarshalFixedMatrix")["fields"][0]
                    field["type"]["count"] = 17
                else:
                    parameters = self.declaration(model, "WithDefaults")["parameters"]
                    if change == "order":
                        parameters[1:] = reversed(parameters[1:])
                    else:
                        parameters[1]["default"] = "False"
                self.assertNotEqual(self.surface(model), baseline)

    def test_detects_enum_constant_and_typedef_changes(self):
        baseline = self.surface()
        for change in ("enum", "constant", "alias"):
            with self.subTest(change=change):
                model = deepcopy(self.model_data)
                if change == "enum":
                    self.declaration(model, "MARSHAL_MODE")["values"][0]["value"] += 1
                elif change == "constant":
                    self.declaration(model, "MarshalInvalidID")["value"] -= 1
                else:
                    self.declaration(model, "MarshalEntityAlias")["type"] = deepcopy(
                        self.declaration(model, "MarshalEntityID")["type"])
                self.assertNotEqual(self.surface(model), baseline)

    def test_uses_effective_policies_and_adapter_contracts(self):
        baseline = self.surface()
        entries = baseline["entries"]
        self.assertNotIn("Diligent::IMarshalBytes::UnmapRead", entries)
        self.assertNotIn("Diligent::IMarshalReadRelease::UnmapRead", entries)
        self.assertEqual(entries["Diligent::IMarshalBytes::MapRead"]["scope"],
                         {"release": "UnmapRead", "size": "Size", "success": 0, "writable": False})
        self.assertEqual(entries["Diligent::MarshalNestedCountDesc::pComputed"]["count_function"],
                         "Diligent::GetComputedCount")
        adapters = deepcopy(self.adapters)
        adapters["scoped_bytes"]["Diligent::IMarshalBytes::MapRead"]["success"] = 1
        self.assertNotEqual(self.surface(adapters=adapters), baseline)
        adapters = deepcopy(self.adapters)
        fixed = {"Status": "Diligent::MARSHAL_STATUS_OK"}
        adapters["fixed_arguments"] = {"Diligent::CreateMarshalObject": fixed}
        self.assertEqual(self.surface(adapters=adapters)["entries"]["Diligent::CreateMarshalObject"]["fixed_arguments"], fixed)
        model = deepcopy(self.model_data)
        self.declaration(model, "BorrowObject")["result"]["policy"].update(ownership="owned", lifetime="caller")
        self.assertNotEqual(self.surface(model), baseline)

    def test_native_only_fields_are_omitted(self):
        adapters = deepcopy(self.adapters)
        adapters["native_only"] = ["Diligent::MarshalDesc::Weight"]
        baseline = self.surface(adapters=adapters)
        self.assertNotIn("Diligent::MarshalDesc::Weight", baseline["entries"])
        model = deepcopy(self.model_data)
        field = next(f for f in self.declaration(model, "MarshalDesc")["fields"] if f["name"] == "Weight")
        field["default"] = "4.5"
        self.assertEqual(self.surface(model, adapters), baseline)
        self.assertNotEqual(baseline, self.surface())

    def test_optional_output_preserves_the_original_method(self):
        entries = self.surface()["entries"]
        name = "Diligent::IMarshalMutableObject::ReadSize"
        plain, full = entries[name], entries[name + "WithObject"]
        self.assertEqual([p["name"] for p in plain["parameters"]], ["Status", "Size"])
        self.assertEqual(full["native_name"], "ReadSize")
        self.assertEqual(full["parameters"][:-1], plain["parameters"])
        self.assertEqual(full["parameters"][-1], {
            "name": "ppObject", "type": "Diligent::IMarshalObject**",
            "policy": {"direction": "out", "lifetime": "caller", "nullable": False, "ownership": "owned"}})

    def test_optional_output_overrides_inherit_both_signatures(self):
        model = deepcopy(self.model_data)
        methods = self.declaration(model, "IMarshalDerivedOverrides")["methods"]
        output = next(m for m in methods if m["name"] == "ReadValue")["parameters"][-1]
        # Repeating the base default is equivalent to omitting it on the override.
        output["default"] = "nullptr"
        output["policy"]["nullable"] = True
        model["declarations"].reverse()
        entries = self.surface(model)["entries"]
        for name in ("ReadValue", "ReadValueWithCount"):
            self.assertIn("Diligent::IMarshalBaseOverrides::" + name, entries)
            self.assertNotIn("Diligent::IMarshalDerivedOverrides::" + name, entries)

    def test_optional_output_rejects_incompatible_overrides(self):
        for change in ("parameter", "policy", "default"):
            model = deepcopy(self.model_data)
            methods = self.declaration(model, "IMarshalDerivedOverrides")["methods"]
            params = next(m for m in methods if m["name"] == "ReadValue")["parameters"]
            if change == "parameter":
                params.pop()
            elif change == "policy":
                params[-1]["policy"]["direction"] = "in"
            else:
                params[-1]["default"] = "OtherDefault()"
            with self.subTest(change=change), self.assertRaisesRegex(ModelError, "incompatible override"):
                self.make_generator(model, self.adapters)

    def test_optional_output_requires_configuration_on_the_base(self):
        adapters = deepcopy(self.adapters)
        outputs = adapters["optional_outputs"]
        outputs["Diligent::IMarshalDerivedOverrides::ReadValue"] = outputs.pop("Diligent::IMarshalBaseOverrides::ReadValue")
        with self.assertRaisesRegex(ModelError, "declaring base interface"):
            self.make_generator(self.model_data, adapters)

    def test_optional_output_rejects_stale_or_conflicting_adapters(self):
        name = "Diligent::IMarshalMutableObject::ReadSize"
        spec = self.adapters["optional_outputs"][name]
        for outputs, error in [
                ([], "optional_outputs"),
                ({name: dict(spec, unknown=True)}, "requires only"),
                ({name + "Missing": spec}, "directly declared"),
                ({name: dict(spec, parameter="Size")}, "last parameter"),
                ({name: dict(spec, method="Read()")}, "invalid optional output"),
                ({name: dict(spec, method="SetSize")}, "conflicts"),
                ({name: dict(spec, method="GetSize")}, "conflicts")]:
            with self.subTest(outputs=outputs), self.assertRaisesRegex(ModelError, error):
                self.make_generator(self.model_data, dict(self.adapters, optional_outputs=outputs))

    def test_optional_output_requires_a_nullable_output_with_null_default(self):
        for change in ("default", "direction", "nullable"):
            model = deepcopy(self.model_data)
            methods = self.declaration(model, "IMarshalMutableObject")["methods"]
            output = next(m for m in methods if m["name"] == "ReadSize")["parameters"][-1]
            if change == "default":
                output.pop("default")
            else:
                output["policy"][change] = "in" if change == "direction" else False
            with self.subTest(change=change), self.assertRaisesRegex(ModelError, "nullable output pointer"):
                self.make_generator(model, self.adapters)

    def test_check_diffs_without_modifying_baseline_and_update_is_explicit(self):
        surface = self.surface()
        with tempfile.TemporaryDirectory() as directory:
            actual = Path(directory) / "actual.json"
            baseline = Path(directory) / "baseline.json"
            actual.write_text(format_surface(surface), encoding="utf-8")
            command = [sys.executable, "-B", str(Path(__file__).parents[1] / "api_surface.py"),
                       "--actual", str(actual), "--baseline", str(baseline)]
            def run(*args):
                return subprocess.run([*command, *args], capture_output=True, text=True)
            result = run()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("baseline is missing", result.stderr)
            self.assertFalse(baseline.exists())
            self.assertEqual(run("--update").returncode, 0)
            self.assertEqual(run().returncode, 0)
            original = baseline.read_bytes()
            surface["entries"]["Diligent::MarshalInvalidID"]["value"] -= 1
            actual.write_text(format_surface(surface), encoding="utf-8")
            result = run()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("Binding API surface changed", result.stderr)
            self.assertIn("@@", result.stderr)
            self.assertIn("Diligent::MarshalInvalidID", result.stderr)
            self.assertEqual(baseline.read_bytes(), original)
            self.assertEqual(run("--update").returncode, 0)
            self.assertEqual(run().returncode, 0)
            self.assertNotEqual(baseline.read_bytes(), original)

