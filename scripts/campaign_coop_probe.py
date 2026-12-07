"""Apply/remove the disposable NPUB30154 Battle-to-Campaign developer probe.

This is deliberately outside preparation, packaging and release workflows.
Both test peers must opt in and select the same chapter/mission. It does not
negotiate Campaign capability or implement synchronized results/progression.
"""
import argparse
import hashlib
from pathlib import Path

TITLE_SHA256 = "31c0bba8b4cd6fc90a374b387c76e69c591081c0dc8fc8ee7b82e4fa3594c533"
SIGNATURE = "void func_000981F4(ppu_context* ctx) {\n    PPU_MM_SNAP\n"
INCLUDE = '#include "ppu_recomp.h"\n'
BEGIN = "    // TB_CAMPAIGN_PROBE_BEGIN\n"
END = "    // TB_CAMPAIGN_PROBE_END\n"
HEADERS = "// TB_CAMPAIGN_PROBE_HEADERS\n#include <cstdlib>\n#include <cstring>\n#include <cstdio>\n"
ANCHORS = (
    "        ctx->lr = 0x0009823C; func_0001EFE0(ctx); DRAIN_TRAMPOLINE(ctx);\n",
    "        vm_write32(ctx->gpr[30] + 0xA4, ctx->gpr[5]);\n",
)


def clean(source):
    """Remove only our exact delimited insertion, preserving other patchers."""
    if not any(marker in source for marker in (BEGIN, END, HEADERS)):
        return source
    if any(source.count(marker) != 1 for marker in (BEGIN, END, HEADERS)):
        raise ValueError("Incomplete or ambiguous Campaign probe insertion")
    start, end = source.index(BEGIN), source.index(END)
    if start != source.index(SIGNATURE) + len(SIGNATURE) or end < start:
        raise ValueError("Campaign probe is outside the expected match entry")
    return (source[:start] + source[end + len(END):]).replace(HEADERS, "", 1)


def insertion(chapter, mission):
    if not 0 <= chapter < 10 or not 0 <= mission < 5:
        raise ValueError("Use zero-based chapter 0..9 and mission 0..4")
    return BEGIN + f'''#if TB_DEVELOPER_DIAGNOSTICS
    if (const char* probe = std::getenv("TB_CAMPAIGN_COOP_PROBE");
        probe && !std::strcmp(probe, "battle-to-campaign")) {{
        const uint32_t app = vm_read32(0x00AF1B38);
        const uint32_t network = vm_read32(0x00AFCDF0);
        if (app && network && vm_read8(network + 8) && vm_read32(app + 0x28) == 0) {{
            const uint32_t scene = vm_read32(app + 0x20);
            if (scene) {{
                vm_write32(app + 0x28, 1);
                vm_write32(app + 0x2C, {chapter});
                vm_write32(app + 0x30, {mission});
                vm_write32(scene + 0xFB8 + 0x520, 2);
                std::fprintf(stderr, "[campaign-probe] chapter={chapter} mission={mission} humans=2 online=1\\n");
            }}
        }}
    }}
#endif
''' + END


def patch(directory, elf, *, restore=False, chapter=0, mission=0):
    if hashlib.sha256(Path(elf).read_bytes()).hexdigest() != TITLE_SHA256:
        raise ValueError("Campaign probe requires the verified NPUB30154 EBOOT")
    paths = list(Path(directory).glob("ppu_recomp_*.cpp"))
    matches = []
    for path in paths:
        source = path.read_text()
        if SIGNATURE.split("(")[0] in source:
            matches.append((path, source))
    if len(matches) != 1:
        raise ValueError("Missing or ambiguous StateMatch::Enter")
    path, source = matches[0]
    candidate = clean(source)
    if candidate.count(SIGNATURE) != 1 or candidate.count(INCLUDE) != 1:
        raise ValueError("Unexpected StateMatch translation layout")
    start = candidate.index(SIGNATURE)
    end = candidate.index("\n}\n", start)
    body = candidate[start:end]
    if any(body.count(anchor) != 1 for anchor in ANCHORS):
        raise ValueError("Unexpected StateMatch instruction anchors")
    if not restore:
        candidate = candidate.replace(INCLUDE, INCLUDE + HEADERS, 1)
        candidate = candidate.replace(SIGNATURE, SIGNATURE + insertion(chapter, mission), 1)
    if candidate != source:
        path.write_text(candidate)
    return path


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("apply", "restore"))
    parser.add_argument("directory", type=Path)
    parser.add_argument("--elf", type=Path, required=True)
    parser.add_argument("--chapter", type=int, default=0)
    parser.add_argument("--mission", type=int, default=0)
    args = parser.parse_args()
    path = patch(args.directory, args.elf, restore=args.action == "restore",
                 chapter=args.chapter, mission=args.mission)
    print(f"Campaign developer probe {args.action}: {path}")
