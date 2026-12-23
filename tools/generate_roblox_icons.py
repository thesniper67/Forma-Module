import os
import sys

from PIL import Image

# Builds the Explorer class-icon atlas from a Roblox Studio icon pack checkout:
#   git clone https://github.com/iimurpyh/RobloxStudioOldIcons
#   python tools/generate_roblox_icons.py "<pack>/Classic Studio Icon Pack/RobloxCustom/standard"
# One 16x16 PNG per ClassName becomes one atlas cell; names are sorted so the
# index lookup in the header can binary-search them.
COLS = 16
CELL = 16

here = os.path.dirname(os.path.abspath(__file__))
out = os.path.join(here, "..", "src", "renderer", "ui", "roblox_icons.hpp")


def main():
    pack = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("ROBLOX_ICON_PACK", "")
    if not pack or not os.path.isdir(pack):
        raise SystemExit("usage: generate_roblox_icons.py <icon-pack standard dir>")
    names = sorted(f[:-4] for f in os.listdir(pack) if f.endswith(".png"))
    rows = (len(names) + COLS - 1) // COLS
    width, height = COLS * CELL, rows * CELL
    atlas = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    for i, name in enumerate(names):
        icon = Image.open(os.path.join(pack, name + ".png")).convert("RGBA")
        if icon.size != (CELL, CELL):
            raise SystemExit(f"{name}.png is {icon.size}, expected {CELL}x{CELL}")
        atlas.paste(icon, ((i % COLS) * CELL, (i // COLS) * CELL))
    rgba = atlas.tobytes()

    lines = [
        "#pragma once",
        "",
        "// Roblox Studio class icons (iimurpyh/RobloxStudioOldIcons), 16x16 grid, one cell per ClassName.",
        "// Regenerate with tools/generate_roblox_icons.py. Do not edit by hand.",
        "#include <cstring>",
        "#include <string>",
        "",
        "namespace module::core::graphics::ui",
        "{",
        f"inline constexpr int roblox_icon_cell = {CELL};",
        f"inline constexpr int roblox_icon_cols = {COLS};",
        f"inline constexpr int roblox_icon_atlas_width = {width};",
        f"inline constexpr int roblox_icon_atlas_height = {height};",
        f"inline constexpr int roblox_icon_count = {len(names)};",
        "",
        "inline const char* const roblox_icon_names[] = {",
    ]
    for name in names:
        lines.append(f'    "{name}",')
    lines.append("};")
    lines.append("")
    lines.append("inline int roblox_icon_index(const std::string& cls)")
    lines.append("{")
    lines.append("    int lo = 0;")
    lines.append("    int hi = roblox_icon_count - 1;")
    lines.append("    while (lo <= hi)")
    lines.append("    {")
    lines.append("        const int mid = lo + (hi - lo) / 2;")
    lines.append("        const int cmp = std::strcmp(cls.c_str(), roblox_icon_names[mid]);")
    lines.append("        if (cmp == 0)")
    lines.append("            return mid;")
    lines.append("        if (cmp < 0)")
    lines.append("            hi = mid - 1;")
    lines.append("        else")
    lines.append("            lo = mid + 1;")
    lines.append("    }")
    lines.append("    return -1;")
    lines.append("}")
    lines.append("")
    lines.append("inline const unsigned char roblox_icon_rgba[] = {")
    for i in range(0, len(rgba), 24):
        lines.append("    " + " ".join(f"0x{b:02X}," for b in rgba[i:i + 24]))
    lines.append("};")
    lines.append("} // namespace module::core::graphics::ui")
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("wrote", out, len(names), "icons,", width, "x", height)


if __name__ == "__main__":
    main()
