"""API selection, adapter contracts, and native type helpers for language backends."""

from copy import deepcopy
import re

from binding_model import ModelError, apply_values_policy, unalias


def cpp_type(t):
    qualifier = "const " if t["const"] else ""
    if t["kind"] in ("alias", "named"):
        return qualifier + t["name"]
    if t["kind"] == "pointer":
        return cpp_type(t["target"]) + "*" + (" const" if t["const"] else "")
    if t["kind"] == "reference":
        return cpp_type(t["target"]) + "&"
    if t["kind"] == "void":
        return qualifier + "void"
    names = {"char_s": "char", "char_u": "char", "schar": "signed char", "uchar": "unsigned char",
             "ushort": "unsigned short", "uint": "unsigned int", "ulong": "unsigned long",
             "longlong": "long long", "ulonglong": "unsigned long long"}
    if t["kind"] == "scalar":
        return qualifier + names.get(t["name"], t["name"])
    raise ModelError(f"Unsupported native type {t['kind']}")


class BindingAPI:
    """A private, adapted view of a validated model, independent of its emitter.

    Backends share selection and adapter validation while supplying their own
    language types, call glue, storage, and runtime behavior.
    """

    def __init__(self, model, adapters=None):
        if model.get("schema_version") != 1:
            raise ModelError("Unsupported binding model schema_version")
        self.conventions = model.get("conventions")
        # Backend selection and policies must not modify the language-neutral model.
        self.types = {d["name"]: deepcopy(d) for d in model["declarations"]}
        if adapters and (not isinstance(adapters, dict) or adapters.get("schema_version") != 1 or
                         adapters.keys() - {"schema_version", "scoped_bytes", "native_only", "field_policies",
                                            "fixed_arguments", "field_count_functions", "optional_outputs"}):
            raise ModelError("Invalid binding adapter configuration")
        self.native_only = set((adapters or {}).get("native_only", []))
        self.fixed_arguments = (adapters or {}).get("fixed_arguments", {})
        self.field_count_functions = (adapters or {}).get("field_count_functions", {})
        if not isinstance(self.field_count_functions, dict):
            raise ModelError("field_count_functions must map descriptor fields to native functions")
        self.configure_selection((adapters or {}).get("field_policies", {}))
        for name, function in self.field_count_functions.items():
            owner, _, member = name.rpartition("::")
            field = next((f for f in self.types.get(owner, {}).get("fields", []) if f["name"] == member), {})
            if (not isinstance(function, str) or not re.fullmatch(r"[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*", function) or
                    unalias(field.get("type", {"kind": "void", "const": False, "volatile": False})).get("kind") != "pointer" or "length" in field.get("policy", {})):
                raise ModelError(f"{name}: field count adapter requires a pointer without a length and a qualified native function name")
        scopes = (adapters or {}).get("scoped_bytes", {})
        if not isinstance(scopes, dict):
            raise ModelError("scoped_bytes must map qualified method names to adapters")
        self.scopes = {}
        self.releases = set()
        for name, scope in scopes.items():
            self.scopes[name] = self.validate_scope(name, scope)
            # Suppress overrides and base declarations, regardless of their binding
            # policy: an inherited public release could invalidate an open scope.
            for owner in self.interface_method_owners(name.rsplit("::", 1)[0], scope["release"]):
                self.releases.add(owner + "::" + scope["release"])

        # A descendant may inherit acquisition but redeclare release. Suppress
        # these overrides too, regardless of policy or declaration order. Checking
        # ancestry preserves unrelated methods that happen to have the same name.
        for declaration in self.types.values():
            if declaration["kind"] != "interface":
                continue
            for method in declaration["methods"]:
                if any(owner + "::" + method["name"] in self.releases
                       for owner in self.interface_method_owners(declaration["name"], method["name"])):
                    self.releases.add(declaration["name"] + "::" + method["name"])
        self.configure_optional_outputs((adapters or {}).get("optional_outputs", {}))

    def configure_optional_outputs(self, outputs):
        """Expose two managed signatures for a method with a trailing optional output."""
        if not isinstance(outputs, dict):
            raise ModelError("optional_outputs must map qualified method names to adapters")
        for name, spec in outputs.items():
            if not isinstance(spec, dict) or spec.keys() != {"parameter", "method"}:
                raise ModelError(f"{name}: optional output requires only parameter and method")
            owner, _, member = name.rpartition("::")
            interface = self.types.get(owner, {})
            method = next((m for m in interface.get("methods", []) if m["name"] == member), None)
            if (interface.get("kind") != "interface" or not method or name in self.scopes or name in self.releases or
                    method.get("policy", {}).get("binding", "automatic") != "automatic"):
                raise ModelError(f"{name}: optional output requires a directly declared automatic interface method")
            if any(base != owner for base in self.interface_method_owners(owner, member)):
                raise ModelError(f"{name}: configure the optional output on the declaring base interface")
            alias = spec["method"]
            if not isinstance(alias, str) or not re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]*", alias):
                raise ModelError(f"{name}: invalid optional output method name")

            params = method["parameters"]
            if not params or params[-1]["name"] != spec["parameter"]:
                raise ModelError(f"{name}: optional output must name the last parameter")
            output = params[-1]
            policy = output.get("policy", {})
            if (unalias(output["type"])["kind"] != "pointer" or output.get("default") != "nullptr" or
                    policy.get("direction") != "out" or policy.get("nullable") is not True or
                    policy.get("binding", "automatic") != "automatic" or "length" in policy or
                    any(p.get("policy", {}).get("written") == output["name"] for p in params)):
                raise ModelError(f"{name}::{output['name']}: expected a single nullable output pointer defaulted to nullptr")

            # Inherit both wrappers from the declaring interface. Calls through
            # the base use its default argument and still dispatch virtually.
            for derived, declaration in self.types.items():
                if declaration["kind"] != "interface" or owner not in self.interface_method_owners(derived, member):
                    continue
                if any(self.interface_method_owners(derived, alias)):
                    raise ModelError(f"{name}: optional output method {alias} conflicts with an existing method")
                if derived == owner:
                    continue
                override = next((m for m in declaration["methods"] if m["name"] == member), None)
                if override:
                    if not self.compatible_optional_override(method, override):
                        raise ModelError(f"{derived}::{member}: incompatible override of optional output method {name}")
                    declaration["methods"].remove(override)

            # The ordinary call uses the C++ default. The second call always
            # supplies storage, even when the value written into it can be null.
            variant = deepcopy(method)
            variant["name"] = alias
            variant["native_name"] = member
            variant["parameters"][-1].pop("default")
            variant["parameters"][-1]["policy"]["nullable"] = False
            params.pop()
            interface["methods"].append(variant)

    @staticmethod
    def compatible_optional_override(base, override):
        """Only share wrappers when the native signature and marshalling contracts agree."""
        params, others = base["parameters"], override["parameters"]
        if (base["const"] != override["const"] or base["result"] != override["result"] or
                base.get("policy") != override.get("policy") or len(params) != len(others)):
            return False
        # Parameter names may differ. A C++ override can omit the trailing
        # default, in which case the model infers a non-null output slot.
        for index, (param, other) in enumerate(zip(params, others)):
            if param["type"] != other["type"]:
                return False
            if index == len(params) - 1 and other.get("default") is None:
                return param["policy"] == dict(other.get("policy", {}), nullable=True)
            if param.get("policy") != other.get("policy") or param.get("default") != other.get("default"):
                return False
        return True

    def configure_selection(self, field_policies):
        """Apply backend selections without modifying the source model."""
        for name in self.native_only:
            declaration = self.types.get(name)
            if declaration and declaration["kind"] in ("enum", "external"):
                continue
            owner, _, member = name.rpartition("::")
            record = self.types.get(owner, {})
            field = next((f for f in record.get("fields", []) if f["name"] == member), None)
            if record.get("kind") != "record" or field is None or field.get("default") is None:
                raise ModelError(f"{name}: native-only selection requires an enum, external type, or a descriptor field with a native default")
            record["fields"].remove(field)
        for owner, overrides in field_policies.items():
            record = self.types.get(owner, {})
            if record.get("kind") != "record" or not isinstance(overrides, dict):
                raise ModelError(f"{owner}: field policies require a selected descriptor")
            policies = {field["name"]: field.get("policy", {}) for field in record["fields"]}
            for member, override in overrides.items():
                policy = dict(policies.get(member, {}), **override)
                if override.get("binding") == "automatic" and "reason" not in override:
                    policy.pop("reason", None)
                policies[member] = policy
            apply_values_policy(record["fields"], policies, owner, is_field=True, types=self.types, conventions=self.conventions)
        for name, arguments in self.fixed_arguments.items():
            function = self.types.get(name, {})
            if function.get("kind") != "function" or not isinstance(arguments, dict):
                raise ModelError(f"{name}: fixed arguments require a selected free function")
            parameters = {p["name"]: p for p in function["parameters"]}
            for parameter, value in arguments.items():
                p = parameters.get(parameter)
                enum = self.types.get(unalias(p["type"]).get("name"), {}) if p else {}
                namespace = enum.get("name", "").rpartition("::")[0]
                values = {namespace + "::" + v["name"] for v in enum.get("values", [])}
                if enum.get("kind") != "enum" or value not in values:
                    raise ModelError(f"{name}::{parameter}: fixed argument must name an enumerator of the parameter type")

    def validate_scope(self, name, spec):
        """Scope adapters describe API semantics explicitly, never by method name."""
        if isinstance(spec, dict) and "rows" in spec:
            return self.validate_row_scope(name, spec)
        if not isinstance(spec, dict) or spec.keys() != {"release", "size", "success"}:
            raise ModelError(f"{name}: scoped bytes require only release, size, and success")
        if type(spec["success"]) is not int:
            raise ModelError(f"{name}: invalid scoped byte access mode or success status")
        owner, _, acquire = name.rpartition("::")
        declaration = self.types.get(owner, {})
        methods = self.interface_methods(owner)
        if declaration.get("kind") != "interface" or any(
                method not in methods for method in (acquire, spec["release"], spec["size"])):
            raise ModelError(f"{name}: scoped byte methods must belong to the selected interface or its bases")
        begin, end, size = (methods[m] for m in (acquire, spec["release"], spec["size"]))
        for method in (begin, end):
            status = self.types.get(unalias(method["result"]["type"]).get("name"), {})
            if (method.get("policy", {}).get("binding") != "manual" or
                    status.get("policy", {}).get("role") != "status"):
                raise ModelError(f"{name}: acquire/release must be manual methods returning a status")
            if self.scalar(method["result"]["type"]) != "i32":
                raise ModelError(f"{name}: scoped access requires a 32-bit signed status")
        if end["parameters"] or size["parameters"] or self.scalar(size["result"]["type"]) not in ("u32", "u64"):
            raise ModelError(f"{name}: release and unsigned size methods must have no arguments")
        if len(begin["parameters"]) != 1:
            raise ModelError(f"{name}: acquire must have one borrowed byte-pointer output")
        param = begin["parameters"][0]
        outer = unalias(param["type"])
        inner = unalias(outer["target"]) if outer["kind"] == "pointer" else {}
        byte = unalias(inner["target"]) if inner.get("kind") == "pointer" else {}
        policy = param.get("policy", {})
        if (byte.get("kind") != "void" or
                inner.get("const") or policy.get("direction") != "out" or
                policy.get("ownership") != "borrowed" or policy.get("nullable") is not False):
            raise ModelError(f"{name}: acquire must return a borrowed void pointer")
        if not -(2 ** 31) <= spec["success"] < 2 ** 31:
            raise ModelError(f"{name}: scoped access requires a 32-bit signed status")
        return dict(spec, writable=not byte["const"])

    def validate_row_scope(self, name, spec):
        """A native adapter describes a read-only mapping with signed row stride."""
        if (spec.keys() != {"rows", "release", "success"} or not isinstance(spec["rows"], str) or
                not re.fullmatch(r"[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*", spec["rows"]) or
                type(spec["success"]) is not int or not -(2 ** 31) <= spec["success"] < 2 ** 31 or
                not isinstance(spec["release"], str)):
            raise ModelError(f"{name}: invalid scoped row adapter")
        owner, _, acquire = name.rpartition("::")
        methods = self.interface_methods(owner)
        begin, end = methods.get(acquire), methods.get(spec["release"])
        if (not begin or not end or len(begin["parameters"]) != 1 or end["parameters"] or
                any(m.get("policy", {}).get("binding") != "manual" for m in (begin, end)) or
                self.types.get(unalias(begin["result"]["type"]).get("name"), {}).get("policy", {}).get("role") != "status" or
                self.scalar(begin["result"]["type"]) != "i32" or unalias(end["result"]["type"])["kind"] != "void"):
            raise ModelError(f"{name}: expected a manual status acquisition and void release")
        param = begin["parameters"][0]
        output = unalias(param["type"])
        if (output["kind"] != "reference" or unalias(output["target"]).get("name") not in self.native_only or
                param.get("policy", {}).get("direction") != "out"):
            raise ModelError(f"{name}: expected a native-only mapping output")
        return dict(spec, writable=False)

    def interface_method_owners(self, name, method):
        """Enumerate every declaration of a method throughout the inheritance chain."""
        pending = [name]
        visited = set()
        while pending:
            owner = pending.pop()
            if owner in visited:
                continue
            visited.add(owner)
            declaration = self.types.get(owner, {})
            if any(m["name"] == method for m in declaration.get("methods", [])):
                yield owner
            pending.extend(declaration.get("bases", []))

    def interface_methods(self, name):
        declaration = self.types.get(name, {})
        methods = {}
        for base in declaration.get("bases", []):
            methods.update(self.interface_methods(base))
        methods.update((m["name"], m) for m in declaration.get("methods", []))
        return methods

    def resolve_output_length(self, query, siblings, context):
        """Validate length_from and return its count type, input, and member expression."""
        source = next((p for p in siblings if p["name"] == query["parameter"]), None)
        source_type = unalias(source["type"]) if source else {}
        inner = unalias(source_type["target"]) if source_type.get("kind") in ("pointer", "reference") else {}
        declaration = self.types.get(inner.get("name"), {})
        if (declaration.get("kind") != "interface" or inner.get("volatile") or
                source.get("policy", {}) != {"direction": "in", "nullable": False, "ownership": "borrowed", "lifetime": "call"}):
            raise ModelError(f"{context}: length_from requires a non-null borrowed interface input")
        method = self.interface_methods(declaration["name"]).get(query["method"])
        if not method or method["parameters"] or not method.get("const"):
            raise ModelError(f"{context}: length_from requires a const no-argument method")
        count_type = method["result"]["type"]
        member = method["name"] + "()"
        if "field" in query:
            result = unalias(count_type)
            record = unalias(result["target"]) if result["kind"] == "reference" else {}
            if (not record.get("const") or record.get("volatile") or
                    self.types.get(record.get("name"), {}).get("kind") != "record"):
                raise ModelError(f"{context}: length_from field requires a const-reference descriptor result")
            field = next((f for f in self.record_fields(record["name"]) if f["name"] == query["field"]), None)
            if not field:
                raise ModelError(f"{context}: unknown length_from field")
            count_type = field["type"]
            member += '.' + field["name"]
        if self.scalar(count_type) not in ("u32", "u64"):
            raise ModelError(f"{context}: length_from must produce an unsigned 32-bit or 64-bit count")
        return count_type, source, member

    def result_length_method(self, owner, name, context):
        """Resolve a length_method count getter on the owner or its base interfaces."""
        method = self.interface_methods(owner).get(name) if owner else None
        if (not method or method["parameters"] or
                self.scalar(method["result"]["type"]) not in ("u32", "u64")):
            raise ModelError(f"{context}: length_method must name an unsigned no-argument method on this interface")
        return method

    def scalar(self, t):
        t = unalias(t)
        if t["volatile"]:
            raise ModelError("Volatile values need an explicit adapter")
        if t["kind"] == "named":
            declaration = self.types.get(t["name"], {})
            if declaration.get("kind") == "enum":
                return self.scalar(declaration["underlying_type"])
        if t["kind"] == "scalar":
            name = t["name"]
            if name in ("bool", "float", "double"):
                return name
            return ("u" if name.startswith("u") or name == "char_u" else "i") + str(t["bits"])
        if t["kind"] == "void":
            return "void"
        raise ModelError(f"Binding API: expected a scalar, got {t['kind']}")

    def record_fields(self, name):
        declaration = self.types[name]
        fields = []
        for base in declaration.get("bases", []):
            if self.types.get(base, {}).get("kind") != "record":
                raise ModelError(f"{name}: descriptor bases must be selected records")
            fields.extend(self.record_fields(base))
        fields.extend(declaration["fields"])
        if len({f["name"] for f in fields}) != len(fields):
            raise ModelError(f"{name}: inherited descriptor fields must have distinct names")
        return fields
