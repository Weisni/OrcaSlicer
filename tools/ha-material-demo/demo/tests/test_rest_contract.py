"""Check that the v1 OpenAPI route contract matches the component's views."""
import ast
import json
import re
import unittest
from pathlib import Path


class RestContractTests(unittest.TestCase):
    def test_openapi_paths_methods_and_local_references_match_component(self):
        here = Path(__file__).resolve()
        root = here.parents[4]
        spec = json.loads((root / "docs/HLSD/quack-materials-v1.openapi.json").read_text(
            encoding="utf-8-sig"))
        component = here.parents[1] / "custom_components/quack_materials"
        prefix, = [server["url"] for server in spec["servers"]]
        self.assertEqual(prefix, "/api/quack_materials/v1")
        verbs = {"get", "post", "put", "patch", "delete"}
        actual = {}

        for file in component.glob("*.py"):
            tree = ast.parse(file.read_text(encoding="utf-8-sig"))
            classes = {item.name: item for item in ast.walk(tree) if isinstance(item, ast.ClassDef)}

            def methods(cls):
                local = {item.name for item in cls.body if isinstance(
                    item, (ast.FunctionDef, ast.AsyncFunctionDef))} & verbs
                for base in cls.bases:
                    if isinstance(base, ast.Name) and base.id in classes:
                        local |= methods(classes[base.id])
                return local

            for cls in classes.values():
                for decl in cls.body:
                    if not isinstance(decl, ast.Assign) or not any(
                            isinstance(target, ast.Name) and target.id in {"url", "extra_urls"}
                            for target in decl.targets):
                        continue
                    for part in ast.walk(decl.value):
                        if (isinstance(part, ast.Constant) and isinstance(part.value, str)
                                and part.value.startswith(prefix + "/")):
                            route = part.value[len(prefix):]
                            self.assertNotIn(route, actual)
                            actual[route] = methods(cls)

        expected = {path: operations.keys() & verbs for path, operations in spec["paths"].items()}
        self.assertEqual(actual, expected)

        def resolve(pointer):
            self.assertTrue(pointer.startswith("#/"), pointer)
            value = spec
            for token in pointer[2:].split("/"):
                value = value[token.replace("~1", "/").replace("~0", "~")]
            return value

        def check_refs(value):
            if isinstance(value, dict):
                for key, child in value.items():
                    if key == "$ref":
                        resolve(child)
                    else:
                        check_refs(child)
            elif isinstance(value, list):
                for child in value:
                    check_refs(child)

        check_refs(spec)
        for path, definitions in spec["paths"].items():
            for method in expected[path]:
                with self.subTest(path=path, method=method):
                    params = definitions.get("parameters", []) + definitions[method].get("parameters", [])
                    params = [resolve(p["$ref"]) if "$ref" in p else p for p in params]
                    self.assertEqual(set(re.findall(r"\{([^}]+)\}", path)),
                        {p["name"] for p in params if p["in"] == "path" and p["required"]})
