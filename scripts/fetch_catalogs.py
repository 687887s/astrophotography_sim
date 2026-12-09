"""
下載並編譯完整天文星表與深空天體目錄：
1. HYG v4.1 (整合 Hipparcos + Yale Bright Star Catalog + Gliese，約 11.9 萬顆恆星) -> data/stars_hyg.bin
2. OpenNGC (整合 Messier + NGC + IC，約 1.3 萬筆深空天體) -> data/dso_openngc.bin
"""

from __future__ import annotations

import argparse
import csv
import datetime
import gzip
import io
import json
import math
import struct
import urllib.request
from pathlib import Path

HYG_URL = "https://www.astronexus.com/downloads/catalogs/hygdata_v41.csv.gz"
OPENNGC_URL = "https://raw.githubusercontent.com/mattiaverga/OpenNGC/master/database_files/NGC.csv"
CELESTRAK_URLS = [
    "https://celestrak.org/NORAD/elements/gp.php?GROUP=stations&FORMAT=json",
    "https://celestrak.org/NORAD/elements/gp.php?GROUP=visual&FORMAT=json",
]

OPENNGC_TYPES = {
    "G": "Galaxy",
    "GPair": "Galaxy Pair",
    "GTrpl": "Galaxy Triplet",
    "GGroup": "Galaxy Group",
    "OCl": "Open Cluster",
    "GCl": "Globular Cluster",
    "Cl+N": "Cluster + Nebula",
    "PN": "Planetary Nebula",
    "HII": "HII Nebula",
    "DrkN": "Dark Nebula",
    "EmN": "Emission Nebula",
    "Neb": "Nebula",
    "RfN": "Reflection Nebula",
    "SNR": "Supernova Remnant",
    "Nova": "Nova",
    "Other": "Deep Sky Object",
}


def parse_hms(s: str) -> float | None:
    parts = s.strip().split(":")
    if len(parts) != 3:
        return None
    try:
        return float(parts[0]) + float(parts[1]) / 60.0 + float(parts[2]) / 3600.0
    except ValueError:
        return None


def parse_dms(s: str) -> float | None:
    s = s.strip()
    if not s:
        return None
    sign = -1.0 if s[0] == "-" else 1.0
    if s[0] in ("+", "-"):
        s = s[1:]
    parts = s.split(":")
    if len(parts) != 3:
        return None
    try:
        return sign * (float(parts[0]) + float(parts[1]) / 60.0 + float(parts[2]) / 3600.0)
    except ValueError:
        return None


def pack_cstr(text: str, size: int) -> bytes:
    raw = text.encode("utf-8", "ignore")[: size - 1]
    return raw + b"\x00" * (size - len(raw))


def build_hyg(out_path: Path) -> int:
    print(f"Downloading HYG v4.1 star catalog...", flush=True)
    req = urllib.request.Request(HYG_URL, headers={"User-Agent": "Astrographer-sim/0.1"})
    with urllib.request.urlopen(req, timeout=45) as resp:
        raw_gz = resp.read()
    csv_text = gzip.decompress(raw_gz).decode("utf-8", "replace")
    reader = csv.DictReader(io.StringIO(csv_text))
    stars: list[tuple[float, str, float, float, float, int]] = []
    for row in reader:
        try:
            mag = float(row["mag"])
            if mag < -10.0:  # Skip Sun
                continue
            ra = float(row["ra"])
            dec = float(row["dec"])
        except (ValueError, KeyError):
            continue
        ci_str = (row.get("ci") or "").strip()
        try:
            bv = float(ci_str) if ci_str else 0.0
        except ValueError:
            bv = 0.0
        hip_str = (row.get("hip") or "").strip()
        try:
            hip = int(float(hip_str)) if hip_str else 0
        except ValueError:
            hip = 0

        proper = (row.get("proper") or "").strip()
        bayer = (row.get("bayer") or "").strip()
        con = (row.get("con") or "").strip()
        flam = (row.get("flam") or "").strip()
        if proper:
            name = proper
        elif bayer and con:
            name = f"{bayer} {con}"
        elif flam and con:
            name = f"{flam} {con}"
        elif hip > 0:
            name = f"HIP {hip}"
        else:
            name = f"HYG {row.get('id', '')}"

        stars.append((mag, name, ra, dec, bv, hip))

    stars.sort(key=lambda x: x[0])
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("wb") as f:
        f.write(struct.pack("<4sII", b"HYG1", 1, len(stars)))
        for mag, name, ra, dec, bv, hip in stars:
            f.write(pack_cstr(name, 16))
            f.write(struct.pack("<ffffI", ra, dec, mag, bv, hip))
    print(f"Saved HYG catalog: {out_path} ({len(stars)} stars)", flush=True)
    return len(stars)


def build_openngc(out_path: Path) -> int:
    print(f"Downloading OpenNGC DSO catalog...", flush=True)
    req = urllib.request.Request(OPENNGC_URL, headers={"User-Agent": "Astrographer-sim/0.1"})
    with urllib.request.urlopen(req, timeout=45) as resp:
        csv_text = resp.read().decode("utf-8", "replace")
    reader = csv.DictReader(io.StringIO(csv_text), delimiter=";")
    dsos: list[tuple[float, str, str, str, float, float, float]] = []
    for row in reader:
        obj_type = (row.get("Type") or "").strip()
        if obj_type in ("Dup", "NonEx", "*", "**", ""):
            continue
        ra = parse_hms(row.get("RA") or "")
        dec = parse_dms(row.get("Dec") or "")
        if ra is None or dec is None:
            continue

        raw_name = (row.get("Name") or "").strip()
        m_num = (row.get("M") or "").strip()
        if m_num:
            try:
                obj_id = f"M{int(m_num)}"
            except ValueError:
                obj_id = raw_name
        else:
            obj_id = raw_name

        common = (row.get("Common names") or "").split(",")[0].strip()
        disp_name = common if common else raw_name
        type_str = OPENNGC_TYPES.get(obj_type, obj_type)

        mag = 14.0
        for col in ("V-Mag", "B-Mag"):
            mv = (row.get(col) or "").strip()
            if mv:
                try:
                    mag = float(mv)
                    break
                except ValueError:
                    pass

        size_arcmin = 5.0
        maj = (row.get("MajAx") or "").strip()
        if maj:
            try:
                size_arcmin = max(0.5, float(maj))
            except ValueError:
                pass

        dsos.append((mag, obj_id, disp_name, type_str, ra, dec, size_arcmin))

    dsos.sort(key=lambda x: x[0])
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("wb") as f:
        f.write(struct.pack("<4sII", b"DSO1", 1, len(dsos)))
        for mag, obj_id, disp_name, type_str, ra, dec, size_arcmin in dsos:
            f.write(pack_cstr(obj_id, 16))
            f.write(pack_cstr(disp_name, 40))
            f.write(pack_cstr(type_str, 24))
            f.write(struct.pack("<ffff", ra, dec, mag, size_arcmin))
    print(f"Saved OpenNGC catalog: {out_path} ({len(dsos)} DSOs)", flush=True)
    return len(dsos)


def iso_to_jd(iso_str: str) -> float:
    s = iso_str.strip().rstrip("Z")
    dt = datetime.datetime.fromisoformat(s)
    if dt.tzinfo is None:
        dt = dt.replace(tzinfo=datetime.timezone.utc)
    ts = dt.timestamp()
    return ts / 86400.0 + 2440587.5


def build_satellites(out_path: Path) -> int:
    print("Downloading CelesTrak GP satellite elements...", flush=True)
    seen: dict[int, dict] = {}
    for url in CELESTRAK_URLS:
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "Astrographer-sim/0.1"})
            with urllib.request.urlopen(req, timeout=20) as resp:
                items = json.loads(resp.read().decode("utf-8"))
            for item in items:
                nid = int(item.get("NORAD_CAT_ID", 0))
                if nid > 0 and nid not in seen:
                    seen[nid] = item
        except Exception as exc:
            print(f"CelesTrak warning ({url}): {exc}", flush=True)

    if not seen:
        print("No satellite elements downloaded.", flush=True)
        return 0

    sats = list(seen.values())
    out_path.parent.mkdir(parents=True, exist_ok=True)
    written = 0
    buf = bytearray()
    for it in sats:
        try:
            name = str(it.get("OBJECT_NAME", "SAT")).strip()
            nid = int(it["NORAD_CAT_ID"])
            epoch_jd = iso_to_jd(str(it["EPOCH"]))
            inc = float(it["INCLINATION"])
            raan = float(it["RA_OF_ASC_NODE"])
            ecc = float(it["ECCENTRICITY"])
            argp = float(it["ARG_OF_PERICENTER"])
            ma = float(it["MEAN_ANOMALY"])
            mm = float(it["MEAN_MOTION"])
            bstar = float(it.get("BSTAR", 0.0))
        except (KeyError, ValueError, TypeError):
            continue
        buf += pack_cstr(name, 28)
        buf += struct.pack("<Idfffffff", nid, epoch_jd, inc, raan, ecc, argp, ma, mm, bstar)
        written += 1

    with out_path.open("wb") as f:
        f.write(struct.pack("<4sII", b"SAT1", 1, written))
        f.write(buf)
    print(f"Saved satellites catalog: {out_path} ({written} satellites)", flush=True)
    return written


def main() -> None:
    parser = argparse.ArgumentParser(description="下載並編譯 HYG、OpenNGC 與 CelesTrak 人造衛星軌道目錄")
    parser.add_argument("--out", type=Path, default=Path("data"), help="輸出目錄")
    parser.add_argument("--sats-only", action="store_true", help="僅更新人造衛星軌道 (CelesTrak)")
    args = parser.parse_args()
    if not args.sats_only:
        build_hyg(args.out / "stars_hyg.bin")
        build_openngc(args.out / "dso_openngc.bin")
    build_satellites(args.out / "satellites_gp.bin")


if __name__ == "__main__":
    main()
