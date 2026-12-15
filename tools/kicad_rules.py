#!/usr/bin/env python3
"""Apply manufacturer design rules and net classes to a KiCad project.

Writes board constraints, net classes, net-class assignments and the
pre-defined track/via sizes into the project's .kicad_pro (plain JSON).
KiCad must be closed: it rewrites the .kicad_pro when it saves the project.

    tools/kicad_rules.py hardware/tht/ttl2dvi_tht.kicad_pro            # dry run
    tools/kicad_rules.py hardware/tht/ttl2dvi_tht.kicad_pro --apply
    tools/kicad_rules.py my.kicad_pro --profile myprofile.json --apply

A --profile JSON has the same shape as DEFAULT_PROFILE and replaces it.
Tested against KiCad 10 project files (net_settings meta version 5).
"""
import argparse
import copy
import json
import pathlib
import shutil
import sys

# JLCPCB standard 2-layer, with a little margin over their minimums.
DEFAULT_PROFILE = {
    "rules": {
        "min_clearance": 0.2,
        "min_track_width": 0.2,
        "min_via_annular_width": 0.15,
        "min_via_diameter": 0.6,
        "min_through_hole_diameter": 0.3,
        "min_copper_edge_clearance": 0.3,
        "min_hole_to_hole": 0.5,
        "min_hole_clearance": 0.25,
        "min_text_height": 0.8,
        "min_text_thickness": 0.15,
    },
    "classes": {
        "Default": {"clearance": 0.2, "track_width": 0.3, "via_diameter": 0.6, "via_drill": 0.3},
        "Power":   {"clearance": 0.2, "track_width": 0.6, "via_diameter": 0.8, "via_drill": 0.4},
    },
    "assignments": {
        "Power": ["+5V", "+3V3", "GND", "/VBUF", "/VIR"],
    },
    "track_widths": [0.3, 0.6, 0.8],
    "via_dimensions": [[0.6, 0.3], [0.8, 0.4]],
}


def apply_profile(pro, prof):
    ds = pro["board"]["design_settings"]
    ns = pro["net_settings"]
    changes = []

    def setv(where, key, value, label):
        old = where.get(key)
        if old != value:
            where[key] = value
            changes.append(f"{label}: {old} -> {value}")

    for k, v in prof["rules"].items():
        setv(ds["rules"], k, v, f"rules.{k}")

    default = next(c for c in ns["classes"] if c["name"] == "Default")
    for name, values in prof["classes"].items():
        cls = next((c for c in ns["classes"] if c["name"] == name), None)
        if cls is None:
            cls = copy.deepcopy(default)
            cls["name"] = name
            cls["priority"] = len(ns["classes"]) - 1
            ns["classes"].append(cls)
            changes.append(f"class {name}: added")
        for k, v in values.items():
            setv(cls, k, v, f"class {name}.{k}")

    wanted = [{"netclass": c, "pattern": p} for c, pats in prof["assignments"].items() for p in pats]
    kept = [a for a in ns.get("netclass_patterns") or [] if a["pattern"] not in {w["pattern"] for w in wanted}]
    setv(ns, "netclass_patterns", kept + wanted, "netclass_patterns")

    # Entry 0 is KiCad's "use net class" placeholder.
    setv(ds, "track_widths", [0.0] + prof["track_widths"], "track_widths")
    setv(ds, "via_dimensions",
         [{"diameter": 0.0, "drill": 0.0}] + [{"diameter": d, "drill": h} for d, h in prof["via_dimensions"]],
         "via_dimensions")
    return changes


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("project", type=pathlib.Path, help=".kicad_pro file")
    ap.add_argument("--profile", type=pathlib.Path, help="JSON profile replacing the built-in one")
    ap.add_argument("--apply", action="store_true", help="write the file (default: dry run)")
    a = ap.parse_args()

    lock = a.project.with_name("~" + a.project.name + ".lck")
    if lock.exists():
        sys.exit(f"{lock.name} exists: close the project in KiCad first (it would overwrite this change)")

    prof = json.loads(a.profile.read_text()) if a.profile else DEFAULT_PROFILE
    pro = json.loads(a.project.read_text())
    changes = apply_profile(pro, prof)

    print("\n".join(changes) if changes else "already up to date")
    if a.apply and changes:
        shutil.copy2(a.project, a.project.with_suffix(".kicad_pro.bak"))
        a.project.write_text(json.dumps(pro, indent=2) + "\n")
        print(f"written; backup in {a.project.with_suffix('.kicad_pro.bak').name}")
    elif changes:
        print("(dry run; --apply to write)")


if __name__ == "__main__":
    main()
