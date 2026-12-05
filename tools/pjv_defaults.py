import argparse
import hashlib
import json
import math
from pathlib import Path
import re


TYPES = {"bool": "PJV_BOOL", "number": "PJV_NUMBER", "string": "PJV_STRING"}


def unique_object(pairs):
    obj = {}
    for name, value in pairs:
        if name in obj:
            raise ValueError(f"duplicate name: {name!r}")
        obj[name] = value
    return obj


def parse_integer(text):
    return -0.0 if text == "-0" else int(text)


def c_string(text):
    if not isinstance(text, str) or "\0" in text:
        raise ValueError("strings must be UTF-8 text without embedded NUL")
    body = "".join(chr(byte) if 32 <= byte <= 126 and byte not in (34, 63, 92)
                   else f"\\{byte:03o}" for byte in text.encode("utf-8"))
    return f'"{body}"'


def number(value):
    if type(value) not in (int, float):
        raise ValueError("expected a number")
    result = float(value)
    if not math.isfinite(result) or (type(value) is int and int(result) != value):
        raise ValueError("number cannot be represented as a finite C double")
    return result


def value_literal(kind, data, *, integer_only, limits):
    if data is None:
        raise ValueError("omit 'default' for an absent default; null is not supported")
    if kind == "bool" and type(data) is bool:
        return "{ .type = PJV_BOOL, .as.boolean = " + ("true" if data else "false") + " }", [kind, data]
    if kind == "number":
        value = number(data)
        if integer_only:
            if not value.is_integer():
                raise ValueError("integer-only default must be an integer")
            if limits is not None and not limits[0] <= value <= limits[1]:
                raise ValueError("integer-only default is outside its range")
        literal = value.hex()
        return f"{{ .type = PJV_NUMBER, .as.number = {literal} }}", [kind, literal]
    if kind == "string":
        return f"{{ .type = PJV_STRING, .as.string = {c_string(data)} }}", [kind, data]
    raise ValueError(f"default does not match type {kind!r}")


def numeric_range(kind, bounds):
    if kind != "number" or not isinstance(bounds, list) or len(bounds) != 2:
        raise ValueError("range requires a numeric parameter and [min, max]")
    low, high = map(number, bounds)
    if low > high:
        raise ValueError("range min exceeds max")
    return low, high


def table_lines(symbol, groups, api_names):
    rows, keys, identity = [], [], []
    if not isinstance(groups, dict):
        raise ValueError(f"{symbol}: expected an object of groups")
    for group, params in sorted(groups.items()):
        if not group or not isinstance(params, dict):
            raise ValueError(f"{symbol}: expected a named group object")
        for key, entry in sorted(params.items()):
            location = f"{symbol}/{group}/{key}"
            fields = {"type", "default", "range", "api_name", "integer_only"}
            if not key or not isinstance(entry, dict) or entry.keys() - fields:
                raise ValueError(f"{location}: invalid parameter definition")
            kind = entry.get("type")
            if not isinstance(kind, str) or kind not in TYPES:
                raise ValueError(f"{location}: invalid type")
            integer_only = entry.get("integer_only", False)
            if type(integer_only) is not bool or (integer_only and kind != "number"):
                raise ValueError(f"{location}: integer_only must be a boolean and can only be enabled for numbers")
            limits = numeric_range(kind, entry["range"]) if "range" in entry else None
            default, tag = ("{0}", ["absent"])
            if "default" in entry:
                default, tag = value_literal(kind, entry["default"], integer_only=integer_only, limits=limits)
            bounds = ""
            if limits is not None:
                low, high = limits
                bounds = f", .bounds = &(const pjv_bounds){{ {low.hex()}, {high.hex()} }}"
            constraint = "true" if integer_only else "false"
            key_literal = f"{{ {c_string(group)}, {c_string(key)} }}"
            rows.append(f"    {{ .key = {key_literal}, .type = {TYPES[kind]},\n"
                        f"      .default_value = {default}{bounds}, .integer_only = {constraint} }},")
            identity.append([group, key, tag])
            if "api_name" in entry:
                api_name = entry["api_name"]
                if not isinstance(api_name, str) or not re.fullmatch(r"[A-Z][A-Z0-9_]*", api_name):
                    raise ValueError(f"{location}: invalid api_name: {api_name!r}")
                if api_name in api_names:
                    raise ValueError(f"{location}: duplicate api_name: {api_name!r}")
                api_names.add(api_name)
                keys.append(f"static const pjv_ref PJV_KEY_{api_name} = {{ PJV_FILE_{symbol}, {key_literal} }};")
    canonical = json.dumps(identity, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    digest = hashlib.sha256(canonical).hexdigest()
    table = f"pjv_params_{symbol}" if rows else "NULL"
    lines = [f"#define PJV_FILE_{symbol} {c_string(symbol)}"]
    if rows:
        lines.extend([f"static const pjv_param {table}[] = {{", *rows, "};"])
    lines.extend([
        f"#define PJV_FILE_FIELDS_{symbol} \\",
        f'    .name = PJV_FILE_{symbol}, .default_id = "sha256:{digest}", \\',
        f"    .params = {table}, .param_count = {len(rows)}",
    ])
    return [*lines, *keys, ""]


def generate(data, guard):
    if not isinstance(data, dict):
        raise ValueError("expected an object of files")
    lines = [f"#ifndef {guard}", f"#define {guard}", '#include "pjv.h"', ""]
    api_names = set()
    for symbol, groups in sorted(data.items()):
        if not re.fullmatch(r"[a-zA-Z][a-zA-Z0-9_]*", symbol):
            raise ValueError(f"invalid C symbol: {symbol!r}")
        lines.extend(table_lines(symbol, groups, api_names))
    return "\n".join([*lines, "#endif", ""])


def main():
    parser = argparse.ArgumentParser(description="Generate C parameter tables and default IDs from JSON.")
    parser.add_argument("schema", type=Path)
    parser.add_argument("header", type=Path)
    args = parser.parse_args()
    try:
        data = json.loads(args.schema.read_text(encoding="utf-8"),
                          object_pairs_hook=unique_object, parse_int=parse_integer)
        guard = "PJV_GENERATED_" + re.sub(r"[^A-Z0-9]", "_", args.header.name.upper())
        args.header.write_text(generate(data, guard), encoding="ascii")
    except (ValueError, OSError, OverflowError) as exc:
        parser.exit(1, f"{args.schema}: {exc}\n")


if __name__ == "__main__":
    main()
