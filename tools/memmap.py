"""Read TI ARM linker maps without SDK dependencies; emit stable Markdown/JSON."""

import argparse
from collections import Counter
from datetime import date
import json
from pathlib import Path
import re
import struct
import sys


class MapError(ValueError):
    """A missing or unsupported map record, rather than an empty report."""


HEX = r"[0-9a-fA-F]{8}"
REGION = re.compile(rf"^\s+(\S+)\s+({HEX})\s+({HEX})\s+({HEX})\s+({HEX})\s+([RWX ]+?)(?:\s+{HEX})?\s*$")
OUTPUT = re.compile(rf"^(\S+)\s+\d+\s+({HEX})\s+({HEX})(?:\s+(.*))?$")
INPUT = re.compile(rf"^\s+({HEX})\s+({HEX})\s+(.+?)\s*$")
BEGIN = "<!-- BEGIN GENERATED MEMORY MAP -->"
END = "<!-- END GENERATED MEMORY MAP -->"


def classify(output, owner, section):
    """Object provenance first; only known bring-up storage is reclaimable."""
    text = (output + " " + owner + " " + section).lower().replace("\\", "/")
    if any(token in text for token in (
        ".bench_", "bench.obj", "bench.c.obj", "vpipe_bench", "lcd_test", "spi_diag",
        "wadupload_test", "test_storage", "flash_stress", "hsm_i2s", "audio_erase",
    )):
        return "bench/test-only"
    if "freertos" in text or output == ".stack":
        return "RTOS" if output != ".stack" else "runtime"
    if any(token in text for token in ("siv_", ".internalram.bss.ota_", "ota_verify.obj")):
        return "SIV OTA"
    if any(token in text for token in ("drivers_", "driverlib", "ti_drivers", ".common:",
                                       "aescmacxxf3.obj", "hsmxxf3.obj", "i2swff3.obj")):
        return "SDK/driver"
    if any(token in owner.lower() for token in (
        "lwip.a", "hostap.a", "nimble.a", "wifi_stack.a", "wifi_host_driver.a",
        "wifi_platform_cc35xx.a", "ble_interface.a", "mbedtls.a", "hsmddk_", "fwu.a",
    )):
        return "SDK/network"
    if any(token in text for token in ("libc.a", "libsysbm.a", "libclang_rt", "<linker>")):
        return "runtime"
    if owner.endswith((".obj", ".o")) and ":" not in owner:
        # spi_screen: split our own objects by subsystem (makefile names
        # LVGL objects lvgl_<path>.obj; UI/asset/display modules keep prefixes).
        name = owner.lower().rsplit("/", 1)[-1]
        if name.startswith("lvgl_"):
            return "LVGL"
        if name.startswith(("ui_", "lv_demo_")):
            return "UI"
        if name.startswith(("asset_", "asset_blob", "video_prefetch", "video_profile")):
            return "assets"
        if name.startswith(("st7789", "lcd_", "lvport")):
            return "display"
        if name.startswith(("wifi", "web", "net_", "http", "packpush", "ota")):
            return "wifi/app"
        return "platform"
    raise MapError(f"cannot classify contributor {owner} ({section}) in {output}")


def block(text, start, end):
    starts = list(re.finditer(r"(?m)^" + re.escape(start) + r"\s*$", text))
    ends = list(re.finditer(r"(?m)^" + re.escape(end) + r"\s*$", text))
    if len(starts) != 1 or len(ends) != 1 or starts[0].end() >= ends[0].start():
        raise MapError(f"expected one {start!r} and one {end!r} heading")
    return text[starts[0].end():ends[0].start()]


def parse_map(text, variant, allow_failed=False):
    regions = []
    for line in block(text, "MEMORY CONFIGURATION", "SEGMENT ALLOCATION MAP").splitlines():
        match = REGION.fullmatch(line)
        if match:
            name, origin, size, used, free, attrs = match.groups()
            region = dict(name=name, origin=int(origin, 16), size=int(size, 16),
                          used=int(used, 16), free=int(free, 16), attributes=attrs.strip())
            if region["used"] + region["free"] != region["size"]:
                raise MapError(f"{name}: used + unused does not equal length")
            regions.append(region)
        elif line.strip() and not (line.lstrip().startswith(("name ", "---"))):
            raise MapError(f"invalid MEMORY CONFIGURATION row: {line.strip()}")
    if not regions or len({r["name"] for r in regions}) != len(regions):
        raise MapError("MEMORY CONFIGURATION is empty or has duplicate regions")
    for left, right in zip(sorted(regions, key=lambda r: r["origin"]),
                           sorted(regions, key=lambda r: r["origin"])[1:]):
        if left["origin"] + left["size"] > right["origin"]:
            raise MapError(f"overlapping memory regions: {left['name']}, {right['name']}")

    sections = []
    current = None
    pending = None
    library = None
    for line in block(text, "SECTION ALLOCATION MAP", "MODULE SUMMARY").splitlines():
        if not line.strip() or line.strip().startswith(("output ", "section ", "--------")):
            continue
        if line.startswith(".") and len(line.split()) == 1:
            if pending:
                raise MapError(f"missing allocation for {pending}")
            pending = line.strip()
            current = None
            continue
        match = OUTPUT.fullmatch(line)
        if match:
            name, origin, size, attrs = match.groups()
            if name == "*":
                if not pending:
                    raise MapError("output continuation without section name")
                name = pending
            elif pending:
                raise MapError(f"missing allocation for {pending}")
            pending = None
            attrs = attrs or ""
            run = re.search(rf"RUN ADDR = ({HEX})", attrs)
            current = dict(name=name, origin=int(origin, 16), size=int(size, 16),
                           run_origin=int(run[1], 16) if run else int(origin, 16),
                           attributes=attrs, inputs=[])
            sections.append(current)
            library = None
            continue
        match = INPUT.fullmatch(line)
        if not match or current is None:
            raise MapError(f"invalid SECTION ALLOCATION MAP row: {line.strip()}")
        origin, size, detail = match.groups()
        if detail.startswith("--HOLE--"):
            owner, input_section, category = "<linker>", "padding/reservation", "runtime"
        else:
            item = re.fullmatch(r"(.*?)\s*\(([^()]+)\)(?:\s+\[.*\])?", detail)
            if not item:
                raise MapError(f"invalid input contributor: {detail}")
            owner, input_section = item.groups()
            owner = owner.strip()
            if owner.startswith(":"):
                if library is None:
                    raise MapError(f"library continuation without library: {detail}")
                owner = library + " : " + owner[1:].strip()
            elif " : " in owner:
                library = owner.split(" : ", 1)[0]
            if not owner:
                owner = "<linker>"
            category = classify(current["name"], owner, input_section)
        entry = dict(origin=int(origin, 16), size=int(size, 16), owner=owner,
                     section=input_section, classification=category)
        if not (current["origin"] <= entry["origin"] and
                entry["origin"] + entry["size"] <= current["origin"] + current["size"]):
            raise MapError(f"input outside output section {current['name']}: {detail}")
        current["inputs"].append(entry)
    if pending or not sections or not any(s["inputs"] for s in sections):
        raise MapError("SECTION ALLOCATION MAP is empty or incomplete")

    def region_for(origin, size):
        matches = [r["name"] for r in regions if r["origin"] <= origin < r["origin"] + r["size"] and
                   origin + size <= r["origin"] + r["size"]]
        if len(matches) != 1:
            raise MapError(f"allocation 0x{origin:08x} + {size} B has no unique memory region")
        return matches[0]

    for section in sections:
        if "FAILED TO ALLOCATE" in section["attributes"]:
            if not allow_failed:
                raise MapError(f"unallocated output section: {section['name']}")
            section.update(allocated=False, region="UNALLOCATED", run_region="UNALLOCATED")
            continue
        # COPY records describe off-target logging, not allocated target memory.
        section["allocated"] = "COPY SECTION" not in section["attributes"]
        section["region"] = region_for(section["origin"], section["size"])
        section["run_region"] = region_for(section["run_origin"], section["size"])
        if section["size"] and sum(i["size"] for i in section["inputs"]) != section["size"]:
            raise MapError(f"{section['name']}: input sizes do not cover output length")
    for region in regions:
        if region["used"] and not any(s["allocated"] and s["size"] and
                                       region["name"] in (s["region"], s["run_region"])
                                       for s in sections):
            raise MapError(f"{region['name']}: used memory has no section allocations")
    return dict(variant=variant, regions=regions, sections=sections)


def allocations(report, region):
    for section in report["sections"]:
        if not section["allocated"] or not section["size"]:
            continue
        if section["region"] == region:
            yield section, "load/run" if section["origin"] == section["run_origin"] else "load"
        if section["run_region"] == region and section["run_origin"] != section["origin"]:
            yield section, "run"


def md(text):
    return str(text).replace("|", "\\|")


def markdown(reports):
    lines = ["## Regions", "", "All sizes are bytes; **HIGH** means above 90% used. Names are as printed",
             "by TI (some shared-region names are truncated). Reserved wireless/peripheral",
             "and off-target LOG regions are not application RAM. The 1-byte PSRAM region",
             "in `=0` is a linker placeholder, not usable memory.", ""]
    heading = ["Region", "Origin"]
    for report in reports:
        heading += [f"{report['variant']} {label}" for label in ("size", "used", "free", "% used")]
    lines += ["| " + " | ".join(map(md, heading)) + " |", "| " + " | ".join(["---"] * len(heading)) + " |"]
    names = dict.fromkeys(r["name"] for report in reports for r in report["regions"])
    for name in names:
        versions = [next((r for r in p["regions"] if r["name"] == name), None) for p in reports]
        origins = sorted({f"0x{r['origin']:08x}" for r in versions if r})
        row = [name, ", ".join(origins)]
        for r in versions:
            if r is None:
                row += ["—"] * 4
            else:
                percent = 100 * r["used"] / r["size"] if r["size"] else 0
                row += [f"{r[k]:,}" for k in ("size", "used", "free")]
                row += [f"{percent:.2f}%" + (" **HIGH**" if percent > 90 else "")]
        lines.append("| " + " | ".join(row) + " |")
    lines += ["", "## Contributors", "", "Output rows show reserved section spans; input rows show the eight largest",
              "input sections per region. These are two views of the same storage, not",
              "additive totals. Output spans may contain alignment padding not charged",
              "in MEMORY CONFIGURATION's used count. Mixed outputs list each class's",
              "input bytes. Linker holes/reservations are classified as runtime.", "",
              "Relocated `.TI.ramfunc` appears at both its flash load and CRAM run address;",
              "COPY logging sections are excluded. All parsed inputs and attributes are",
              "available through `--json`. Our objects are split into LVGL, UI, assets,",
              "display, wifi/app and platform by object name prefix.", ""]
    for report in reports:
        lines += [f"### {md(report['variant'])}", ""]
        for region in report["regions"]:
            entries = list(allocations(report, region["name"]))
            if not entries:
                continue
            lines += [f"#### {region['name']}", "", "| Kind | Contributor | Bytes | Classification |",
                      "| --- | --- | ---: | --- |"]
            for section, placement in sorted(entries, key=lambda e: (-e[0]["size"], e[0]["name"])):
                classes = Counter()
                for item in section["inputs"]:
                    classes[item["classification"]] += item["size"]
                classification = "; ".join(f"{key}: {value:,}" for key, value in sorted(classes.items()))
                lines.append(f"| output ({placement}) | `{section['name']}` | {section['size']:,} | {classification} |")
            inputs = [(s, i, placement) for s, placement in entries for i in s["inputs"]]
            for section, item, placement in sorted(inputs, key=lambda e: (-e[1]["size"], e[1]["owner"], e[1]["section"]))[:8]:
                contributor = f"{item['owner']} ({item['section']}) in {section['name']} [{placement}]"
                lines.append(f"| input | {md(contributor)} | {item['size']:,} | {item['classification']} |")
            lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def host_code_estimate(directory):
    """COFF raw code bytes exclude debug/relocation records and archive overhead."""
    objects = sorted(Path(directory).glob("*.obj"))
    if not objects:
        raise MapError(f"no host engine objects in {directory}")
    total = 0
    for path in objects:
        data = path.read_bytes()
        if len(data) < 20:
            raise MapError(f"invalid COFF object: {path}")
        machine, count = struct.unpack_from("<HH", data)
        optional_size = struct.unpack_from("<H", data, 16)[0]
        if machine != 0x14c or len(data) < 20 + optional_size + 40 * count:
            raise MapError(f"expected Win32 COFF object: {path}")
        for index in range(count):
            offset = 20 + optional_size + 40 * index
            size = struct.unpack_from("<I", data, offset + 16)[0]
            flags = struct.unpack_from("<I", data, offset + 36)[0]
            if flags & 0x20:  # IMAGE_SCN_CNT_CODE
                total += size
    return f"Host Debug Win32 doom_engine: {len(objects)} objects, {total:,} raw code bytes. This includes unlinked code and Debug instrumentation; it is not an ARM flash-size prediction. Target engine size: TBD in M2.1.\n"


def update_document(path, generated, commit):
    text = path.read_text(encoding="utf-8")
    block(text, BEGIN, END)
    prefix, rest = text.split(BEGIN)
    _, suffix = rest.split(END)
    prefix, dates = re.subn(r"(?m)^Date: .*?$", f"Date: {date.today().isoformat()}", prefix)
    prefix, commits = re.subn(r"(?m)^Commit: .*?$", f"Commit: `{commit}` (working tree)", prefix)
    if dates != 1 or commits != 1:
        raise MapError("document header needs one Date: and one Commit: line")
    path.write_text(prefix + BEGIN + "\n\n" + generated.rstrip() + "\n\n" + END + suffix,
                    encoding="utf-8", newline="\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--map", action="append", required=True, type=Path)
    parser.add_argument("--variant", action="append", required=True)
    parser.add_argument("--json", nargs="?", const="-", metavar="FILE", help="JSON instead of Markdown; omit FILE for stdout")
    parser.add_argument("--document", type=Path, help="replace generated markers, preserving the handwritten header/footer")
    parser.add_argument("--commit", default="unknown")
    parser.add_argument("--engine-objects", type=Path, help="optional host doom_engine COFF directory")
    args = parser.parse_args()
    if len(args.map) != len(args.variant) or len(set(args.variant)) != len(args.variant):
        parser.error("supply one unique --variant for each --map")
    if args.json and args.document:
        parser.error("--json and --document are mutually exclusive")
    try:
        reports = [parse_map(path.read_text(encoding="utf-8-sig"), variant)
                   for path, variant in zip(args.map, args.variant)]
        if args.json:
            output = json.dumps(reports[0] if len(reports) == 1 else reports, indent=2) + "\n"
            if args.json == "-":
                print(output, end="")
            else:
                Path(args.json).write_text(output, encoding="utf-8", newline="\n")
        else:
            output = markdown(reports)
            if args.engine_objects:
                output += "\n## Host engine estimate\n\n" + host_code_estimate(args.engine_objects)
            if args.document:
                update_document(args.document, output, args.commit)
            else:
                print(output, end="")
    except (OSError, ValueError, struct.error) as error:
        print(f"memmap: error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
