"""Add Slang's target-specific matrix layout mode to its reflection JSON."""

import ctypes
import json
import os
from pathlib import Path
import sys


def load_compiler(executable):
    directory = Path(executable).resolve().parent
    if sys.platform == "win32":
        names = ("slang-compiler.dll", "slang.dll")
    elif sys.platform == "darwin":
        names = ("libslang-compiler.dylib", "libslang.dylib")
    else:
        names = ("libslang-compiler.so", "libslang.so")
    for parent in (directory, directory.parent / "lib", directory.parent / "lib64"):
        for name in names:
            path = parent / name
            if path.is_file():
                return ctypes.CDLL(str(path))
    raise RuntimeError(f"Cannot locate the Slang compiler library installed with {executable}")


def annotate(path, executable, arguments):
    document = json.loads(path.read_text(encoding="utf-8"))
    library = load_compiler(executable)
    ptr, uint, integer, string = ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_char_p

    def bind(name, result, *arguments):
        function = getattr(library, name)
        function.argtypes = arguments
        function.restype = result
        return function

    session = bind("spCreateSession", ptr, string)(None)
    request = bind("spCreateCompileRequest", ptr, ptr)(session)
    try:
        # Keep the same target, preprocessor settings and entry point as slangc.
        argv = (string * len(arguments))(*(os.fsencode(arg) for arg in arguments))
        parse = bind("spProcessCommandLineArguments", integer, ptr, ctypes.POINTER(string), integer)
        if parse(request, argv, len(argv)) < 0 or bind("spCompile", integer, ptr)(request) < 0:
            diagnostics = bind("spGetDiagnosticOutput", string, ptr)(request)
            raise RuntimeError(diagnostics.decode(errors="replace") if diagnostics else "Slang reflection failed")
        reflection = bind("spGetReflection", ptr, ptr)(request)
        if not reflection:
            raise RuntimeError("Slang returned no program layout")
        field_at = bind("spReflectionTypeLayout_GetFieldByIndex", ptr, ptr, uint)
        field_count = bind("spReflectionTypeLayout_GetFieldCount", uint, ptr)
        element = bind("spReflectionTypeLayout_GetElementTypeLayout", ptr, ptr)
        type_layout = bind("spReflectionVariableLayout_GetTypeLayout", ptr, ptr)
        matrix_order = bind("spReflectionTypeLayout_GetMatrixLayoutMode", uint, ptr)
        variable = bind("spReflectionVariableLayout_GetVariable", ptr, ptr)
        name = bind("spReflectionVariable_GetName", string, ptr)

        def annotate_type(node, layout):
            if not layout:
                raise RuntimeError("Slang returned no type layout for a reflected matrix")
            kind = node["kind"]
            if kind == "matrix":
                order = matrix_order(layout)
                if order not in (1, 2):
                    raise RuntimeError("Slang returned an unknown matrix layout mode")
                node["matrixLayout"] = "row_major" if order == 1 else "column_major"
            elif kind == "struct":
                fields = node["fields"]
                if len(fields) != field_count(layout):
                    raise RuntimeError("Slang reflection field count differs from its JSON")
                for index, field in enumerate(fields):
                    if contains_matrix(field["type"]):
                        annotate_type(field["type"], type_layout(field_at(layout, index)))
            else:
                for key in ("elementType", "resultType"):
                    if key in node and contains_matrix(node[key]):
                        annotate_type(node[key], element(layout))
                nested = node.get("elementVarLayout", {}).get("type")
                if nested and contains_matrix(nested):
                    annotate_type(nested, element(layout))

        def annotate_parameters(parameters, count, get):
            layouts = {}
            for index in range(count):
                param = get(index)
                param_name = name(variable(param))
                if param_name:
                    layouts[param_name.decode()] = type_layout(param)
            for param in parameters:
                if contains_matrix(param["type"]):
                    annotate_type(param["type"], layouts[param["name"]])

        count = bind("spReflection_GetParameterCount", uint, ptr)
        get = bind("spReflection_GetParameterByIndex", ptr, ptr, uint)
        annotate_parameters(document.get("parameters", []), count(reflection), lambda i: get(reflection, i))
        find_entry = bind("spReflection_findEntryPointByName", ptr, ptr, string)
        entry_count = bind("spReflectionEntryPoint_getParameterCount", uint, ptr)
        entry_get = bind("spReflectionEntryPoint_getParameterByIndex", ptr, ptr, uint)
        for entry in document.get("entryPoints", []):
            layout = find_entry(reflection, entry["name"].encode())
            parameters = entry.get("parameters", []) + entry.get("scope", {}).get("parameters", [])
            if parameters:
                if not layout:
                    raise RuntimeError(f"Slang returned no layout for entry point {entry['name']}")
                annotate_parameters(parameters, entry_count(layout), lambda i: entry_get(layout, i))
    finally:
        bind("spDestroyCompileRequest", None, ptr)(request)
        bind("spDestroySession", None, ptr)(session)
    path.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")


def contains_matrix(value):
    if isinstance(value, dict):
        return value.get("kind") == "matrix" or any(contains_matrix(child) for child in value.values())
    if isinstance(value, list):
        return any(contains_matrix(child) for child in value)
    return False


if __name__ == "__main__":
    annotate(Path(sys.argv[1]), sys.argv[2], sys.argv[3:])
