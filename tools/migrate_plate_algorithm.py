#!/usr/bin/env python3
"""Repair shipped license-plate algorithm bindings.

The 79996 workflow was imported with three model codes that are not present on
this device (7397894/7455877/7357407).  The proven plate chain that ships with
the x86 resource bundle is 6380473 (detector) + 6954354 (keypoints) + 3630070
(CTC OCR).  This script rewrites the workflow label/param names so the UI,
task expansion and post-processing all agree on car_plate/car_plate_2.

It is idempotent: running it twice produces the same file.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

DETECTOR_CODE = "6380473"
DETECTOR_NAME = "CarPlateDetection"
KEYPOINT_CODE = "6954354"
KEYPOINT_NAME = "CarPlateKeypoint"
OCR_CODE = "3630070"
OCR_NAME = "CarPlateRec"

LABELS = [
    {
        "class_name": "car_plate",
        "label": "0",
        "nameCN": "car_plate",
        "threshold": [0.25],
        "used": True,
        "position": "2",
        "atomicCode": DETECTOR_CODE,
    },
    {
        "class_name": "car_plate_2",
        "label": "1",
        "nameCN": "car_plate_2",
        "threshold": [0.25],
        "used": True,
        "position": "2",
        "atomicCode": DETECTOR_CODE,
    },
]


def replace_plate_names(value: str) -> str:
    return value.replace("single_plate", "car_plate").replace("double_plate", "car_plate_2")


def retarget_action(action: dict) -> None:
    action_id = action.get("actionId")
    config = action.get("configObject") or {}
    web = config.get("webConfig") or {}

    if action_id == "AA_00001":
        web["labelList"] = json.loads(json.dumps(LABELS))
        atomic = web.setdefault("atomic", {})
        atomic["atomicCode"] = DETECTOR_CODE
        atomic["atomicName"] = DETECTOR_NAME
        atomic["labelList"] = json.loads(json.dumps(LABELS))
        for param in web.get("metaDataParams") or []:
            if isinstance(param.get("key"), str):
                param["key"] = replace_plate_names(param["key"])
            if isinstance(param.get("name"), str):
                param["name"] = replace_plate_names(param["name"])
    elif action_id == "AA_00004":
        atomic = web.setdefault("atomic", {})
        atomic["atomicCode"] = KEYPOINT_CODE
        atomic["atomicName"] = KEYPOINT_NAME
    elif action_id == "AA_00011":
        atomic = web.setdefault("atomic", {})
        atomic["atomicCode"] = OCR_CODE
        atomic["atomicName"] = OCR_NAME

    for param in config.get("params") or []:
        if param.get("key") == "atomicCode" and action_id in {"AA_00001", "AA_00004", "AA_00011"}:
            param["value"] = {
                "AA_00001": DETECTOR_CODE,
                "AA_00004": KEYPOINT_CODE,
                "AA_00011": OCR_CODE,
            }[action_id]


def migrate_algorithm(path: Path) -> bool:
    doc = json.loads(path.read_text(encoding="utf-8"))
    changed = False

    process_raw = doc.get("algorithmProcessdata")
    if isinstance(process_raw, str):
        process = json.loads(process_raw)
        for action in process:
            retarget_action(action)
        doc["algorithmProcessdata"] = json.dumps(process, ensure_ascii=False, separators=(",", ":"))
        changed = True
    elif isinstance(process_raw, list):
        for action in process_raw:
            retarget_action(action)
        changed = True

    atomic_raw = doc.get("atomicList")
    if isinstance(atomic_raw, str):
        atomic_list = json.loads(atomic_raw)
    elif isinstance(atomic_raw, list):
        atomic_list = atomic_raw
    else:
        atomic_list = None
    if atomic_list is not None:
        for atomic in atomic_list:
            code = atomic.get("atomicCode")
            if code == "7397894":
                atomic["atomicCode"] = DETECTOR_CODE
                atomic["atomicName"] = DETECTOR_NAME
                atomic["labelList"] = json.loads(json.dumps(LABELS))
            elif code == "7455877":
                atomic["atomicCode"] = KEYPOINT_CODE
                atomic["atomicName"] = KEYPOINT_NAME
            elif code == "7357407":
                atomic["atomicCode"] = OCR_CODE
                atomic["atomicName"] = OCR_NAME
        doc["atomicList"] = (
            json.dumps(atomic_list, ensure_ascii=False, separators=(",", ":"))
            if isinstance(atomic_raw, str)
            else atomic_list
        )
        changed = True

    metadata = doc.get("algorithmMetadata")
    if isinstance(metadata, str) and ("single_plate" in metadata or "double_plate" in metadata):
        doc["algorithmMetadata"] = replace_plate_names(metadata)
        changed = True

    if not changed:
        return False

    path.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return True


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("paths", nargs="+", type=Path)
    args = parser.parse_args()

    for path in args.paths:
        if not path.is_file():
            print(f"skip missing {path}", file=sys.stderr)
            continue
        updated = migrate_algorithm(path)
        print(f"{'updated' if updated else 'unchanged'} {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
