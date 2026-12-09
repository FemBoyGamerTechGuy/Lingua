#!/usr/bin/env python3
"""geo2c.py — convert world GeoJSON to a compact C array for the Lingua map.

Input:  countries.geo.json (johan/world.geo.json layout: features with
        ISO-A3 `id`, `properties.name`, Polygon/MultiPolygon geometries).
Output: gui/worldmap_data.c  (+ worldmap_data.h decls via --header)

Storage layout (all little-endian int16, value = degrees * 100):
    wm_coords[]      flat [lon,lat, lon,lat, ...] for every ring point
    wm_ring_start[]  index of each ring's first point
    wm_ring_len[]    points in each ring
    wm_countries[]   { a3, name, cc2 (ISO 3166-1 alpha-2), first ring, rings }

The A3->A2 table below is standard ISO 3166 data.  The converter REFUSES to
emit output if any country in the input lacks a mapping — nothing silently
disappears from the map.

Usage: python3 scripts/geo2c.py --input countries.geo.json --out-c gui/worldmap_data.c --out-h gui/worldmap_data.h
"""
import argparse
import json
import sys

# ISO 3166-1 alpha-3 -> alpha-2 (standard, fixed data)
A3_TO_A2 = {
    "AFG": "AF", "AGO": "AO", "ALB": "AL", "ARE": "AE", "ARG": "AR",
    "ARM": "AM", "ATA": "AQ", "ATF": "TF", "AUS": "AU", "AUT": "AT",
    "AZE": "AZ", "BDI": "BI", "BEL": "BE", "BEN": "BJ", "BFA": "BF",
    "BGD": "BD", "BGR": "BG", "BHS": "BS", "BIH": "BA", "BLR": "BY",
    "BLZ": "BZ", "BOL": "BO", "BRA": "BR", "BRN": "BN", "BTN": "BT",
    "BWA": "BW", "CAF": "CF", "CAN": "CA", "CHE": "CH", "CHL": "CL",
    "CHN": "CN", "CIV": "CI", "CMR": "CM", "COD": "CD", "COG": "CG",
    "COL": "CO", "CRI": "CR", "CUB": "CU", "CYP": "CY", "CZE": "CZ",
    "DEU": "DE", "DJI": "DJ", "DNK": "DK", "DOM": "DO", "DZA": "DZ",
    "ECU": "EC", "EGY": "EG", "ERI": "ER", "ESP": "ES", "EST": "EE",
    "ETH": "ET", "FIN": "FI", "FJI": "FJ", "FLK": "FK", "FRA": "FR",
    "GAB": "GA", "GBR": "GB", "GEO": "GE", "GHA": "GH", "GIN": "GN",
    "GMB": "GM", "GNB": "GW", "GNQ": "GQ", "GRC": "GR", "GRL": "GL",
    "GTM": "GT", "GUF": "GF", "GUY": "GY", "HND": "HN", "HRV": "HR",
    "HTI": "HT", "HUN": "HU", "IDN": "ID", "IND": "IN", "IRL": "IE",
    "IRN": "IR", "IRQ": "IQ", "ISL": "IS", "ISR": "IL", "ITA": "IT",
    "JAM": "JM", "JOR": "JO", "JPN": "JP", "KAZ": "KZ", "KEN": "KE",
    "KGZ": "KG", "KHM": "KH", "KOR": "KR", "KOS": "XK", "KWT": "KW",
    "LAO": "LA", "LBN": "LB", "LBR": "LR", "LBY": "LY", "LKA": "LK",
    "LSO": "LS", "LTU": "LT", "LUX": "LU", "LVA": "LV", "MAR": "MA",
    "MDA": "MD", "MDG": "MG", "MEX": "MX", "MKD": "MK", "MLI": "ML",
    "MMR": "MM", "MNE": "ME", "MNG": "MN", "MOZ": "MZ", "MRT": "MR",
    "MWI": "MW", "MYS": "MY", "NAM": "NA", "NCL": "NC", "NER": "NE",
    "NGA": "NG", "NIC": "NI", "NLD": "NL", "NOR": "NO", "NPL": "NP",
    "NZL": "NZ", "OMN": "OM", "PAK": "PK", "PAN": "PA", "PER": "PE",
    "PHL": "PH", "PNG": "PG", "POL": "PL", "PRI": "PR", "PRK": "KP",
    "PRT": "PT", "PRY": "PY", "PSE": "PS", "QAT": "QA", "ROU": "RO",
    "RUS": "RU", "RWA": "RW", "ESH": "EH", "SAU": "SA", "SDN": "SD",
    "SEN": "SN", "SLB": "SB", "SLE": "SL", "SLV": "SV", "SOM": "SO",
    "SRB": "RS", "SUR": "SR", "SVK": "SK", "SVN": "SI", "SWE": "SE",
    "SWZ": "SZ", "SYR": "SY", "TCD": "TD", "TGO": "TG", "THA": "TH",
    "TJK": "TJ", "TKM": "TM", "TLS": "TL", "TTO": "TT", "TUN": "TN",
    "TUR": "TR", "TWN": "TW", "TZA": "TZ", "UGA": "UG", "UKR": "UA",
    "URY": "UY", "USA": "US", "UZB": "UZ", "VEN": "VE", "VNM": "VN",
    "VUT": "VU", "YEM": "YE", "ZAF": "ZA", "ZMB": "ZM", "ZWE": "ZW",
    "SSD": "SS", "CUW": "CW", "SXM": "SX",
    # territories present in the dataset (ISO 3166-1 assignments)
    "BMU": "BM", "MLT": "MT", "CS-KM": "KM",   # Bermuda, Malta, Comoros
    # Kosovo in some datasets uses KOS already mapped above; France includes
    # overseas departments in its polygons (GUF mapped; PYF/MTQ not present).
}

# Features the dataset labels id "-99" (no ISO A3).  Northern Cyprus and
# Somaliland have no ISO 3166-1 alpha-2 code; both are covered by the tz
# database under existing zones (Asia/Nicosia, Africa/Mogadishu), so the
# safest representation for the installer is to drop their outlines rather
# than invent codes.  They are listed EXPLICITLY (not silently skipped).
DROP_WITH_ID_MINUS99 = {"Northern Cyprus", "Somaliland"}


def rings_of(geometry):
    if geometry["type"] == "Polygon":
        yield geometry["coordinates"][0]          # outer ring only
    elif geometry["type"] == "MultiPolygon":
        for poly in geometry["coordinates"]:
            yield poly[0]                          # outer ring of each polygon
    else:
        raise ValueError("unsupported geometry " + geometry["type"])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--input", required=True)
    ap.add_argument("--out-c", required=True)
    ap.add_argument("--out-h", required=True)
    args = ap.parse_args()

    data = json.load(open(args.input))
    feats = sorted(data["features"], key=lambda f: (f.get("id") or ""))

    coords = []            # flat [lon,lat]*100
    ring_start = []
    ring_len = []
    countries = []          # (a3, name, cc2, first_ring, ring_count, bbox)

    for f in feats:
        a3 = f.get("id")
        name = f["properties"]["name"]
        if a3 in (None, "-99"):
            if name in DROP_WITH_ID_MINUS99:
                continue        # documented above; both inherit existing tz zones
            sys.exit(f"ERROR: feature {name!r} has no ISO A3 id — decide its "
                     "mapping in scripts/geo2c.py (nothing is dropped silently)")
        if a3 not in A3_TO_A2:
            sys.exit(f"ERROR: feature id {a3!r} ({name!r}) has no A3->A2 mapping — "
                     "add it to A3_TO_A2 in scripts/geo2c.py")
        first_ring = len(ring_start)
        count = 0
        lonmin = latmin = 999999
        lonmax = latmax = -999999
        for ring in rings_of(f["geometry"]):
            ring_start.append(len(coords) // 2)
            ring_len.append(len(ring))
            count += 1
            for lon, lat in ring:
                coords.append(int(round(lon * 100)))
                coords.append(int(round(lat * 100)))
                lonmin = min(lonmin, lon); lonmax = max(lonmax, lon)
                latmin = min(latmin, lat); latmax = max(latmax, lat)
        countries.append((a3, name, A3_TO_A2[a3], first_ring, count,
                          (int(round(lonmin * 100)), int(round(latmin * 100)),
                           int(round(lonmax * 100)), int(round(latmax * 100)))))

    assert len(coords) % 2 == 0

    # ---------------------------------------------------------- C source
    out = []
    w = out.append
    w("/*")
    w(" * worldmap_data.c — country outlines for the Lingua timezone map.")
    w(" * GENERATED by scripts/geo2c.py from countries.geo.json — do not edit.")
    w(" * Coordinates are int16, degrees * 100 (lon,lat pairs per ring).")
    w(" * SPDX-License-Identifier: GPL-3.0-or-later")
    w(" */")
    w('#include "worldmap_data.h"\n')
    w(f"#define WM_NCOORDS {len(coords)}")
    w(f"#define WM_NRINGS  {len(ring_start)}")
    w(f"#define WM_NCOUNTRIES {len(countries)}\n")

    w("const int16_t wm_coords[WM_NCOORDS] = {")
    line = []
    for i in range(0, len(coords), 16):
        w("    " + ",".join(str(v) for v in coords[i:i + 16]) + ",")
    w("};\n")

    w("const uint16_t wm_ring_start[WM_NRINGS] = {")
    for i in range(0, len(ring_start), 16):
        w("    " + ",".join(str(v) for v in ring_start[i:i + 16]) + ",")
    w("};\n")

    w("const uint16_t wm_ring_len[WM_NRINGS] = {")
    for i in range(0, len(ring_len), 16):
        w("    " + ",".join(str(v) for v in ring_len[i:i + 16]) + ",")
    w("};\n")

    w("const WmCountry wm_countries[WM_NCOUNTRIES] = {")
    for a3, name, cc2, first, count, bbox in countries:
        w(f'    {{ "{a3}", "{name}", "{cc2}", {first}, {count}, '
          f'{{ {bbox[0]}, {bbox[1]}, {bbox[2]}, {bbox[3]} }} }},')
    w("};\n")

    w(f"const int wm_n_countries = WM_NCOUNTRIES;")
    w(f"const int wm_n_rings = WM_NRINGS;")
    w(f"const int wm_n_coords = WM_NCOORDS;")

    open(args.out_c, "w").write("\n".join(out) + "\n")

    # ---------------------------------------------------------- header
    h = []
    h.append("/*")
    h.append(" * worldmap_data.h — generated alongside worldmap_data.c.")
    h.append(" * SPDX-License-Identifier: GPL-3.0-or-later")
    h.append(" */")
    h.append("#ifndef LINGUA_WORLDMAP_DATA_H")
    h.append("#define LINGUA_WORLDMAP_DATA_H")
    h.append("")
    h.append("#include <stdint.h>")
    h.append("")
    h.append("typedef struct {")
    h.append("    const char *a3;        /* ISO 3166-1 alpha-3, \"FRA\" */")
    h.append("    const char *name;      /* English display name */")
    h.append("    const char *cc;        /* ISO 3166-1 alpha-2, \"FR\" (Lingua code) */")
    h.append("    uint16_t    first_ring;")
    h.append("    uint16_t    ring_count;")
    h.append("    int16_t     bbox[4];   /* lonMin, latMin, lonMax, latMax (deg*100) */")
    h.append("} WmCountry;")
    h.append("")
    h.append(f"#define WM_MAX_COUNTRIES {len(countries)}")
    h.append("")
    h.append("extern const int16_t   wm_coords[];")
    h.append("extern const uint16_t  wm_ring_start[];")
    h.append("extern const uint16_t  wm_ring_len[];")
    h.append("extern const WmCountry wm_countries[];")
    h.append("extern const int wm_n_countries;")
    h.append("extern const int wm_n_rings;")
    h.append("extern const int wm_n_coords;")
    h.append("")
    h.append("#endif")
    open(args.out_h, "w").write("\n".join(h) + "\n")

    print(f"generated {args.out_c}: {len(countries)} countries, "
          f"{len(ring_start)} rings, {len(coords) // 2} points")


if __name__ == "__main__":
    main()
