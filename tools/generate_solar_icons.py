import json, os, subprocess, sys, urllib.request
from PIL import Image

# Real Solar icons (bold-duotone) rendered by headless Edge into an RGBA atlas.
# Requires Pillow and Microsoft Edge. Run from the module/ directory:
#   python tools/generate_solar_icons.py src/renderer/ui/solar_icons.hpp
ICONS = [
    ("ICON_PLAY", "play-bold-duotone"),
    ("ICON_CODE", "code-bold-duotone"),
    ("ICON_TERMINAL", "programming-bold-duotone"),
    ("ICON_SETTINGS", "settings-bold-duotone"),
    ("ICON_DELETE", "trash-bin-minimalistic-bold-duotone"),
    ("ICON_CLIPBOARD", "clipboard-bold-duotone"),
    ("ICON_COPY", "copy-bold-duotone"),
    ("ICON_PLUS", "add-circle-bold-duotone"),
    ("ICON_STOP", "stop-bold-duotone"),
    ("ICON_CLOSE", "close-circle-bold-duotone"),
    ("ICON_SEARCH", "magnifier-bold-duotone"),
    ("ICON_REFRESH", "refresh-bold-duotone"),
    ("ICON_FOLDER", "folder-bold-duotone"),
    ("ICON_SAVE", "diskette-bold-duotone"),
    ("ICON_PLUG", "plug-circle-bold-duotone"),
    ("ICON_GLOBE", "globe-bold-duotone"),
    ("ICON_TREE", "workflow-bold-duotone"),
    ("ICON_PULSE", "pulse-bold-duotone"),
    ("ICON_MINIMIZE", "minimize-bold-duotone"),
    ("ICON_CURSOR", "cursor-bold-duotone"),
    ("ICON_MOVE", "move-bold-duotone"),
    ("ICON_ROTATE", "rotate-clockwise-bold-duotone"),
    ("ICON_SCALE", "scale-bold-duotone"),
    # Not a Solar icon: the Forma mark from ../UI/logo-mark.png, rasterized locally below.
    ("ICON_FORMA_MARK", None),
]

CELL = 48
OUT_CELL = 24  # downscaled atlas cell written to the header
COLS = 8
EDGE = r"C://Program Files (x86)//Microsoft//Edge//Application//msedge.exe"


def main():
    names = [n for _, n in ICONS]
    url = "https://api.iconify.design/solar.json?icons=" + ",".join(names)
    req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
    data = json.load(urllib.request.urlopen(req, timeout=40))
    icons = data["icons"]
    rows = (len(ICONS) + COLS - 1) // COLS
    cells = []
    for _, name in ICONS:
        if name is None:
            cells.append('<div class="c"></div>')
            continue
        body = icons[name]["body"].replace("currentColor", "#ffffff")
        cells.append(f'<div class="c"><svg viewBox="0 0 24 24">{body}</svg></div>')
    html = ("<!DOCTYPE html><html><head><style>"
            "html,body{margin:0;padding:0;background:transparent;overflow:hidden}"
            ".g{display:grid;grid-template-columns:repeat(%d,%dpx);grid-template-rows:repeat(%d,%dpx)}"
            ".c{width:%dpx;height:%dpx;display:flex;align-items:center;justify-content:center}"
            "svg{display:block;width:%dpx;height:%dpx}"
            "</style></head><body><div class=\"g\">%s</div></body></html>"
            % (COLS, CELL, rows, CELL, CELL, CELL, CELL, CELL, "".join(cells)))
    tmp = os.environ.get("TEMP", ".")
    page = os.path.join(tmp, "forma_solar_icons.html")
    shot = os.path.join(tmp, "forma_solar_icons.png")
    with open(page, "w", encoding="utf-8") as f:
        f.write(html)
    if os.path.exists(shot):
        os.remove(shot)
    subprocess.run([EDGE, "--headless=new", "--disable-gpu", "--hide-scrollbars",
                    "--default-background-color=00000000", f"--screenshot={shot}",
                    f"--window-size={COLS * CELL},{rows * CELL}", f"file:///{page.replace(os.sep, '/')}"],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=90)
    img = Image.open(shot).convert("RGBA")
    if img.size != (COLS * CELL, rows * CELL):
        raise SystemExit(f"unexpected screenshot size {img.size}")
    # Local cell: paste the Forma mark (white on transparency in UI/logo-mark.png)
    # into its empty grid cell, fitted with a small margin like the SVG cells.
    for i, (_, name) in enumerate(ICONS):
        if name is not None:
            continue
        mark_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "UI", "logo-mark.png")
        mark = Image.open(mark_path).convert("RGBA")
        # Threshold: near-transparent noise past the artwork would offset the mark in its cell.
        bbox = mark.getchannel("A").point(lambda v: 255 if v > 32 else 0).getbbox()
        if bbox is None:
            raise SystemExit(f"{mark_path} has no visible pixels")
        mark = mark.crop(bbox)
        fit = CELL - 8
        scale = min(fit / mark.width, fit / mark.height)
        mark = mark.resize((max(1, round(mark.width * scale)), max(1, round(mark.height * scale))), Image.LANCZOS)
        white = Image.new("RGBA", mark.size, (255, 255, 255, 255))
        white.putalpha(mark.getchannel("A"))
        cx, cy = (i % COLS) * CELL, (i // COLS) * CELL
        img.alpha_composite(white, (cx + (CELL - mark.width) // 2, cy + (CELL - mark.height) // 2))
    # Texture memory is row-major across the whole atlas, not cell by cell.
    aw, ah = COLS * OUT_CELL, rows * OUT_CELL
    rgba = bytearray(aw * ah * 4)
    for i in range(len(ICONS)):
        cx, cy = (i % COLS) * CELL, (i // COLS) * CELL
        cell = img.crop((cx, cy, cx + CELL, cy + CELL)).resize((OUT_CELL, OUT_CELL), Image.LANCZOS)
        raw = cell.tobytes()
        ox = (i % COLS) * OUT_CELL
        for row in range(OUT_CELL):
            dst = ((i // COLS) * OUT_CELL + row) * aw * 4 + ox * 4
            rgba[dst:dst + OUT_CELL * 4] = raw[row * OUT_CELL * 4:(row + 1) * OUT_CELL * 4]

    lines = []
    lines.append("#pragma once")
    lines.append("")
    lines.append("// Solar Icons (https://solar-icons.dev), bold-duotone style, 24x24 grid.")
    lines.append("// Rasterized from the Iconify \"solar\" mirror of the same set by headless Edge.")
    lines.append("// Last cell (ICON_FORMA_MARK) is the Forma mark from UI/logo-mark.png.")
    lines.append("// Regenerate with tools/generate_solar_icons.py. Do not edit by hand.")
    lines.append("namespace module::core::graphics::ui")
    lines.append("{")
    lines.append("enum icon_id")
    lines.append("{")
    for enum_name, _ in ICONS:
        lines.append(f"    {enum_name},")
    lines.append("    ICON_COUNT")
    lines.append("};")
    lines.append("")
    lines.append(f"inline constexpr int icon_atlas_cell = {OUT_CELL};")
    lines.append(f"inline constexpr int icon_atlas_width = {COLS * OUT_CELL};")
    lines.append(f"inline constexpr int icon_atlas_height = {rows * OUT_CELL};")
    lines.append("")
    lines.append("inline const unsigned char icon_atlas_rgba[] = {")
    for i in range(0, len(rgba), 24):
        lines.append("    " + " ".join(f"0x{b:02X}," for b in rgba[i:i + 24]))
    lines.append("};")
    lines.append("} // namespace module::core::graphics::ui")
    out = sys.argv[1]
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("wrote", out, len(ICONS), "icons,", len(rgba), "bytes")

    # Preview of exactly the bytes the header carries, plus a strip at nav size,
    # so the atlas can be checked without launching the client.
    preview = Image.frombytes("RGBA", (aw, ah), bytes(rgba))
    bg = Image.new("RGBA", (aw, ah), (16, 17, 21, 255))
    bg.alpha_composite(preview)
    strip = Image.new("RGBA", (aw * 3, 40), (16, 17, 21, 255))
    for i in range(len(ICONS)):
        icon = preview.crop(((i % COLS) * OUT_CELL, (i // COLS) * OUT_CELL,
                             (i % COLS) * OUT_CELL + OUT_CELL, (i // COLS) * OUT_CELL + OUT_CELL))
        small = icon.resize((17, 17), Image.LANCZOS)
        strip.alpha_composite(small, (i * 24 * 3, 11))
    canvas = Image.new("RGBA", (max(aw * 3, aw * 4), ah * 4 + 60), (16, 17, 21, 255))
    canvas.paste(bg.resize((aw * 4, ah * 4), Image.NEAREST), (0, 0))
    canvas.alpha_composite(strip, (0, ah * 4 + 10))
    prev_path = os.path.join(os.environ.get("TEMP", "."), "forma_solar_icons_preview.png")
    canvas.convert("RGB").save(prev_path)
    print("preview", prev_path)


if __name__ == "__main__":
    main()
