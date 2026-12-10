#!/usr/bin/env python3
"""Validate TOML edits and, unless requested otherwise, refresh the generated tables."""

from pathlib import Path
import runpy


if __name__ == "__main__":
    codegen = Path(__file__).resolve().parents[2] / "pjv_codegen.py"
    runpy.run_path(str(codegen))["main"]("edit")
