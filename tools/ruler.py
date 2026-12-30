#!/usr/bin/env python3
"""Where the picture sits in the capture window, from ttl2dvi reports.

Usage:
    python3 tools/ruler.py <report folder or parent> [...] [-v]

Reads report.txt and raw.txt of every report folder found, and prints per
report where the capture window starts and where the picture's left and right
edges are, all in source pixels after the end of the HSYNC pulse (where `bp`
counts from), plus the `bp` that puts the window on the picture's left edge.
A summary follows per timing (line rate + pulse width), which is what the
firmware keys positions on.

Edges are exact when the window starts in a coloured border (the cgapat /
egapat ruler sets one: blue, or dark grey in CGA 320x200). Without a border
(CGA 640x200, or an application's screen) they are the first and last lit
pixel, marked ~, which is only a bound.
"""
import argparse
import os
import re
import sys
from collections import Counter

ALPHABET = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ+/"


def find_reports(paths):
    out = []
    for p in paths:
        for root, _dirs, files in os.walk(p):
            if "report.txt" in files and "raw.txt" in files:
                out.append(root)
    return sorted(out)


def parse_report(path):
    t = open(os.path.join(path, "report.txt"), errors="replace").read()
    st = re.search(r"^state (.*)$", t, re.M)
    if not st:
        return None
    r = dict(kv.split("=", 1) for kv in st.group(1).split() if "=" in kv)
    info = {
        "bp": int(r["bp"]), "phase": int(r["phase"]), "pxcyc": int(r["pxcyc"]),
        "dot": int(r["dot"]), "hpos": int(r.get("hpos", 0)), "bits": int(r.get("bits", 4)),
        "lock": r.get("lock", "start"), "lockset": r.get("lockset", "card"),
    }
    m = re.search(r"SYSCLK: ([\d.]+) MHz", t)
    if m:
        info["sys"] = float(m.group(1)) * 1e6
    else:
        m = re.search(r"sysclk ([\d.]+) MHz[^\n]*<- current", t)
        info["sys"] = float(m.group(1)) * 1e6 if m else None
    m = re.search(r"HSYNC: ([\d.]+) Hz", t)
    info["hsync"] = float(m.group(1)) if m else None
    m = re.search(r"PULSE: (\d+) cyc", t)
    info["pulse"] = int(m.group(1)) if m else None
    m = re.search(r"SOURCE: ([^,\n]+)", t)
    info["source"] = m.group(1).strip() if m else "?"
    return info


def parse_raw(path):
    lines = open(os.path.join(path, "raw.txt")).read().split("\n")
    i = 0
    while i < len(lines) and not lines[i].startswith("W "):
        i += 1
    hdr = lines[i].split()
    f = dict(zip(hdr[0::2], hdr[1::2]))
    rows = []
    for ln in lines[i + 1:]:
        if ln.startswith("@@@"):
            break
        if ln:
            rows.append(ln)
    return int(f["W"]), float(f.get("SPP", 1)), rows


def border_of(lit):
    """The overscan colour: what fills the lines above and below the picture
    (a ruler's border shows there whatever the window does), else what the
    lit rows most often start or end with. None if it is black."""
    full = Counter(r[0] for r in lit if r.strip(r[0]) == "")
    if full:
        return full.most_common(1)[0][0]
    ends = Counter(c for r in lit for c in (r[0], r.rstrip("0")[-1:]) if c and c != "0")
    if ends:
        c, n = ends.most_common(1)[0]
        if n >= len(lit):                       # on most rows, at one end or both
            return c
    return None


def edges(rows, w):
    """Left and right picture edge in samples, and how each was found:
    'exact' next to the border; 'start' the picture is already there at the
    window's first sample (the edge is there or before); 'cut' the picture
    runs to the window's last sample; 'lit' no border, the first/last lit
    sample (a bound)."""
    lit = [r for r in rows if r.strip("0")]
    if not lit:
        return None
    b = border_of(lit)
    L, R = Counter(), Counter()
    n = 0
    for r in lit:
        if b and r.strip(b) == "":
            continue                            # a border-only line
        if b:
            s = r.lstrip(b)
            L[(len(r) - len(s), "exact" if s is not r and len(s) < len(r) else "start")] += 1
            t = r.rstrip("0")
            if t.endswith(b):
                R[(len(t.rstrip(b)), "exact")] += 1
            else:
                R[(None, "cut")] += 1           # picture, or its black, to the end
        else:
            s = r.lstrip("0")
            L[(len(r) - len(s), "lit")] += 1
            t = r.rstrip("0")
            R[(None, "cut") if len(t) == len(r) else (len(t), "lit")] += 1
        n += 1
    if not n:
        return None
    (l, lk), lc = L.most_common(1)[0]
    (rp, rk), rc = R.most_common(1)[0]
    return {"border": b, "left": l, "lkind": lk, "left_share": lc / n,
            "right": rp, "rkind": rk, "right_share": rc / n, "rows": n}


def analyse(path):
    info = parse_report(path)
    if not info or not info["pulse"] or not info["hsync"] or not info["sys"]:
        return None
    w, spp, rows = parse_raw(path)
    e = edges(rows, w)
    sys_hz, dot, pxcyc = info["sys"], info["dot"], info["pxcyc"]
    px = dot / sys_hz                               # source px per sysclk
    pulse = info["pulse"]
    delay = (pulse // pxcyc + info["bp"]) * pxcyc + info["phase"]
    start = (delay - pulse) * px                    # window start after pulse end
    line = dot / info["hsync"]
    nxt = line - pulse * px                         # next rising edge after pulse end
    relock = (3 * pxcyc + 8) * px
    limit = (line if info["lock"] == "end" else nxt) - relock   # where the window must end
    active = 720 if info["bits"] == 2 else 640
    res = dict(info, path=path, w=w, spp=spp, start=start, line=line, next=nxt,
               win_end=start + w / spp, relock=relock, active=active, e=e,
               pulse_px=pulse * px)
    if e:
        res["left_px"] = start + e["left"] / spp
        res["right_px"] = None if e["right"] is None else start + e["right"] / spp
        # bp that opens the window on the left edge (phase kept)
        left_cyc = e["left"] / spp / px
        res["bp_new"] = info["bp"] + int(round(left_cyc / pxcyc))
        new_start = res["left_px"]
        res["fits"] = new_start + active <= limit
        res["over"] = new_start + active - nxt          # >0: picture past the next HSYNC
    return res


def fmt(v, nd=1, w=6):
    return ("%*.*f" % (w, nd, v)) if v is not None else " " * (w - 1) + "-"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("paths", nargs="+")
    ap.add_argument("-v", action="store_true", help="details per report")
    a = ap.parse_args()

    reps = [r for r in (analyse(p) for p in find_reports(a.paths)) if r]
    if not reps:
        sys.exit("no reports found (report.txt + raw.txt)")
    base = os.path.commonpath([r["path"] for r in reps]) if len(reps) > 1 else os.path.dirname(reps[0]["path"])

    print("px after the HSYNC pulse end. win = window start; L/R = picture edges: plain = next to the")
    print("border (exact), < at or before the window start, > past the window end, ~ no border")
    print("(first/last lit px, a bound). next = next HSYNC rising edge; over = how far a 640 px")
    print("picture starting at L ends past it.\n")
    print("%-24s %8s %6s %4s %6s %7s %7s %7s %6s %6s %6s  %s" %
          ("report", "line Hz", "pulse", "bp", "win", "L", "R", "width", "next", "over", "bp_new", ""))
    for r in reps:
        name = os.path.relpath(r["path"], base)
        e = r["e"]
        if not e:
            print("%-24s %8.0f %6.1f %4d %6.1f   no picture" %
                  (name, r["hsync"], r["pulse_px"], r["bp"], r["start"]))
            continue
        mk = {"exact": "", "lit": "~", "start": "<", "cut": ">"}
        lt = mk[e["lkind"]] + ("%.1f" % r["left_px"])
        rt = (">%.1f" % r["win_end"]) if r["right_px"] is None else mk[e["rkind"]] + ("%.1f" % r["right_px"])
        width = r["right_px"] - r["left_px"] if r["right_px"] is not None else None
        note = []
        if e["lkind"] == "start":
            note.append("left at/before window start")
        if r["right_px"] is None:
            note.append("right past window end")
        if min(e["left_share"], e["right_share"]) < 0.6:
            note.append("rows disagree (torn frame?)")
        if not r["fits"]:
            note.append("640 won't fit before the next HSYNC" +
                        ("" if r["lock"] == "end" else "; try lock end"))
        print("%-24s %8.0f %6.1f %4d %6.1f %7s %7s %7s %6.1f %6.1f %6d  %s" %
              (name, r["hsync"], r["pulse_px"], r["bp"], r["start"], lt, rt,
               fmt(width), r["next"], r["over"], r["bp_new"], ", ".join(note)))
        if a.v:
            print("    %s, sysclk %.1f MHz, dot %.4f MHz, pxcyc %d, phase %d, hpos %d, lock %s (%s), W %d, SPP %.4f" %
                  (r["source"], r["sys"] / 1e6, r["dot"] / 1e6, r["pxcyc"], r["phase"], r["hpos"],
                   r["lock"], r["lockset"], r["w"], r["spp"]))
            print("    border %s, %d picture rows, left agrees %.0f%%, right %.0f%%, line %.1f px, relock %.1f px" %
                  (e["border"] or "none", e["rows"], 100 * e["left_share"], 100 * e["right_share"],
                   r["line"], r["relock"]))

    # The firmware's own test for one timing: line within 0.3%, pulse within 2 px.
    groups = {}
    for r in reps:
        if not r["e"]:
            continue
        for (hz, pl), rs in groups.items():
            if abs(r["hsync"] - hz) <= 0.003 * hz and abs(r["pulse_px"] - pl) <= 2:
                rs.append(r)
                break
        else:
            groups[(round(r["hsync"]), round(r["pulse_px"]))] = [r]
    print("\nper timing (from exact left edges where there are any):")
    for (hz, pl), rs in sorted(groups.items()):
        exact = [r for r in rs if r["e"]["lkind"] == "exact"]
        use = exact or rs
        bps = Counter(r["bp_new"] for r in use)
        lefts = sorted(set("%.1f" % r["left_px"] for r in use), key=float)
        print("  %6d Hz, pulse %3d px: picture from %s px, bp %s  (%d report%s%s)" %
              (hz, pl, "/".join(lefts), "/".join(str(b) for b, _ in bps.most_common()),
               len(rs), "s" if len(rs) > 1 else "", "" if exact else ", no exact edge: a bound"))


if __name__ == "__main__":
    main()
