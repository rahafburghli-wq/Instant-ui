#!/usr/bin/env python3
"""Build and validate the Instant UI Bedrock resource pack (.mcpack)."""
from __future__ import annotations

import json
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "dist" / "InstantUI-Bedrock-1.26.66.mcpack"
REQUIRED = ("manifest.json", "ui/_global_variables.json")
EXPECTED_VARIABLES = {
    "$transition_time_push_size",
    "$transition_time_pop_size",
    "$transition_time_push",
    "$transition_time_pop",
    "$container_transition_time_push",
    "$container_transition_time_pop",
    "$loading_bar_transition",
}


def validate_sources() -> None:
    manifest_path = ROOT / "manifest.json"
    variables_path = ROOT / "ui" / "_global_variables.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    variables = json.loads(variables_path.read_text(encoding="utf-8"))

    assert manifest.get("format_version") == 2, "Unexpected manifest format"
    header = manifest.get("header", {})
    assert header.get("name") == "Instant UI", "Unexpected pack name"
    assert header.get("version") == [1, 0, 2], "Unexpected resource pack version"
    assert header.get("min_engine_version") == [1, 26, 66], "Unexpected minimum engine version"
    modules = manifest.get("modules", [])
    assert len(modules) == 1 and modules[0].get("type") == "resources", "Expected one resource module"
    uuids = [header.get("uuid"), modules[0].get("uuid")]
    assert len(set(uuids)) == 2 and all(uuids), "Pack UUIDs must be present and unique"

    assert set(variables) == EXPECTED_VARIABLES, "Transition variable list is incomplete or unexpected"
    assert all(isinstance(value, (int, float)) and value == 0 for value in variables.values()), (
        "Every transition value must be numeric zero"
    )


def build_pack() -> Path:
    validate_sources()
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(OUTPUT, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for relative in REQUIRED:
            archive.write(ROOT / relative, arcname=relative)

    with zipfile.ZipFile(OUTPUT, "r") as archive:
        names = set(archive.namelist())
        assert names == set(REQUIRED), f"Unexpected pack entries: {sorted(names)}"
        assert archive.testzip() is None, "ZIP integrity check failed"
        json.loads(archive.read("manifest.json"))
        variables = json.loads(archive.read("ui/_global_variables.json"))
        assert set(variables) == EXPECTED_VARIABLES
        assert all(value == 0 for value in variables.values())

    return OUTPUT


if __name__ == "__main__":
    result = build_pack()
    print(f"Built and validated: {result}")
