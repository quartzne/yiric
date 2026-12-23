#!/usr/bin/env python3
"""Generate selfhost/compiler/spv_ops.yiri from the SPIR-V grammar.

    python scripts/gen-spv-ops.py [GRAMMAR_DIR] [-o OUT]

GRAMMAR_DIR holds spirv.core.grammar.json and extinst.glsl.std.450.grammar.json.
It defaults to %VULKAN_SDK%/Include/spirv-headers (the SDK's flat layout); the
SPIRV-Headers repository layout (include/spirv/unified1) works too.

The output is committed, so building yiric never needs the SDK. Run this again
only to move to a newer grammar, and name its version in the commit.

Names follow spirv.h and GLSL.std.450.h, so the spec and the C headers can be
searched for the same spelling: SpvOpTypeInt, SpvStorageClassStorageBuffer,
SpvMemorySemanticsAcquireMask, SpvFunctionControlMaskNone, GLSLstd450Sqrt.

Kept: core entries plus KHR and EXT ones. Dropped: vendor extensions (NV,
INTEL, AMD, ARM, QCOM, ...), provisional entries and aliases. yiri targets
Vulkan, and every constant here costs bootstrap time, since the compiler
compiles itself; pass --all-vendors to keep everything.
"""

import argparse
import json
import os
import re
import sys

ENUMS = [
    "Capability",
    "ExecutionModel",
    "AddressingModel",
    "MemoryModel",
    "ExecutionMode",
    "StorageClass",
    "Decoration",
    "BuiltIn",
    "Dim",
    "ImageFormat",
    "FunctionControl",
    "SelectionControl",
    "LoopControl",
    "Scope",
    "MemorySemantics",
    "MemoryAccess",
    "ImageOperands",
    "RayFlags",
    "RayQueryIntersection",
    "RayQueryCommittedIntersectionType",
    "RayQueryCandidateIntersectionType",
    "GroupOperation",
]

KIND_BASE = 100

VENDOR = re.compile(r"(NVX|NV|INTEL|ALTERA|AMDX|AMD|ARM|QCOM|GOOGLE|HUAWEI|MESA|IMG|VALVE)(Mask)?$")


def keep(name, entry, all_vendors):
    if entry.get("provisional"):
        return False
    if all_vendors:
        return True
    return VENDOR.search(name) is None


def snake_upper(camel):
    s = re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", camel)
    s = re.sub(r"(?<=[A-Z])(?=[A-Z][a-z])", "_", s)
    return s.upper()


def snake_lower(camel):
    return snake_upper(camel).lower()


def value_of(v):
    return int(v, 16) if isinstance(v, str) else int(v)


def find_grammar(d):
    for sub in ("", os.path.join("include", "spirv", "unified1"), os.path.join("spirv", "unified1")):
        core = os.path.join(d, sub, "spirv.core.grammar.json")
        glsl = os.path.join(d, sub, "extinst.glsl.std.450.grammar.json")
        if os.path.isfile(core) and os.path.isfile(glsl):
            return core, glsl
    sys.exit("gen-spv-ops: no spirv.core.grammar.json + extinst.glsl.std.450.grammar.json under " + d)


def name_fn(fn, entries):
    out = ["fn " + fn + "(v: int) -> string {"]
    for name, val in entries:
        out.append("    if v == %d { return \"%s\"; }" % (val, name))
    out.append("    return \"\";")
    out.append("}")
    out.append("")
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sdk = os.environ.get("VULKAN_SDK", "")
    if sdk:
        flat = os.path.join(sdk, "Include", "spirv-headers")
        default_grammar_dir = flat if os.path.isdir(flat) else sdk
    else:
        default_grammar_dir = ""
    ap.add_argument("grammar_dir", nargs="?",
                    default=default_grammar_dir)
    ap.add_argument("-o", "--output",
                    default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                                         "selfhost", "compiler", "spv_ops.yiri"))
    ap.add_argument("--all-vendors", action="store_true")
    a = ap.parse_args()
    if not a.grammar_dir:
        sys.exit("gen-spv-ops: VULKAN_SDK is not set; pass the grammar directory")
    core_path, glsl_path = find_grammar(a.grammar_dir)
    with open(core_path, encoding="utf-8") as f:
        core = json.load(f)
    with open(glsl_path, encoding="utf-8") as f:
        glsl = json.load(f)

    kinds = {k["kind"]: k for k in core["operand_kinds"]}
    ver = "%d.%d revision %d" % (core["major_version"], core["minor_version"], core["revision"])
    gver = "version %d revision %d" % (glsl["version"], glsl["revision"])

    L = []
    L.append("module spv_ops;")
    L.append("")
    L.append("const SpvMagicNumber = %d;" % int(core["magic_number"], 16))
    L.append("const SpvVersion = %d;" % ((core["major_version"] << 16) | (core["minor_version"] << 8)))
    L.append("const SpvRevision = %d;" % core["revision"])
    L.append("")

    ops = [(i["opname"], i["opcode"]) for i in core["instructions"] if keep(i["opname"], i, a.all_vendors)]
    ops.sort(key=lambda x: x[1])
    for n, v in ops:
        L.append("const Spv%s = %d;" % (n, v))
    L.append("")

    tables = []
    for idx, kname in enumerate(ENUMS):
        k = kinds[kname]
        is_mask = k["category"] == "BitEnum"
        ents = [(e["enumerant"], value_of(e["value"])) for e in k["enumerants"]
                if keep(e["enumerant"], e, a.all_vendors)]
        ents.sort(key=lambda x: x[1])
        for n, v in ents:
            if is_mask:
                if v == 0:
                    L.append("const Spv%sMaskNone = 0;" % kname)
                else:
                    L.append("const Spv%s%sMask = %d;" % (kname, n, v))
            else:
                L.append("const Spv%s%s = %d;" % (kname, n, v))
        L.append("")
        tables.append((kname, is_mask, ents))

    gl = [(i["opname"], i["opcode"]) for i in glsl["instructions"]]
    gl.sort(key=lambda x: x[1])
    for n, v in gl:
        L.append("const GLSLstd450%s = %d;" % (n, v))
    L.append("")

    for idx, (kname, _, _) in enumerate(tables):
        L.append("const SPVK_%s = %d;" % (snake_upper(kname), KIND_BASE + idx))
    L.append("")

    L.append("fn spv_enum_is_mask(kind: int) -> bool {")
    for kname, is_mask, _ in tables:
        if is_mask:
            L.append("    if kind == SPVK_%s { return true; }" % snake_upper(kname))
    L.append("    return false;")
    L.append("}")
    L.append("")

    L.append("fn spv_enum_name(kind: int, v: int) -> string {")
    for kname, _, _ in tables:
        L.append("    if kind == SPVK_%s { return spv_name_%s(v); }" % (snake_upper(kname), snake_lower(kname)))
    L.append("    return \"\";")
    L.append("}")
    L.append("")

    L.extend(name_fn("spv_op_name", ops))
    for kname, _, ents in tables:
        L.extend(name_fn("spv_name_" + snake_lower(kname), ents))
    L.extend(name_fn("spv_glsl_name", gl))

    text = "\n".join(L).rstrip("\n") + "\n"
    with open(a.output, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("gen-spv-ops: wrote %s (%d opcodes, %d enums, %d GLSL.std.450; SPIR-V %s, GLSL.std.450 %s)" % (
        os.path.normpath(a.output), len(ops), len(tables), len(gl), ver, gver))


if __name__ == "__main__":
    main()
