import os

from PIL import Image

# Rasterizes UI/logo-mark.png into the hi-res header the About panel draws.
# The 24px Solar atlas cell looked blurry at header size, so the mark gets its
# own texture. Run from anywhere: python tools/generate_forma_mark.py
WIDTH, HEIGHT = 128, 80
FIT_W, FIT_H = 120, 72

here = os.path.dirname(os.path.abspath(__file__))
src = os.path.join(here, "..", "..", "UI", "logo-mark.png")
out = os.path.join(here, "..", "src", "renderer", "ui", "forma_mark.hpp")

mark = Image.open(src).convert("RGBA")
# Threshold: near-transparent noise past the artwork offsets the visible mark.
bbox = mark.getchannel("A").point(lambda v: 255 if v > 32 else 0).getbbox()
if bbox is None:
    raise SystemExit(f"{src} has no visible pixels")
mark = mark.crop(bbox)
scale = min(FIT_W / mark.width, FIT_H / mark.height)
mark = mark.resize((max(1, round(mark.width * scale)), max(1, round(mark.height * scale))), Image.LANCZOS)
canvas = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
canvas.alpha_composite(mark, ((WIDTH - mark.width) // 2, (HEIGHT - mark.height) // 2))
rgba = canvas.tobytes()

lines = [
    "#pragma once",
    "",
    "// Forma mark (UI/logo-mark.png) at header resolution for the About panel.",
    "// Regenerate with tools/generate_forma_mark.py. Do not edit by hand.",
    "namespace module::core::graphics::ui",
    "{",
    f"inline constexpr int forma_mark_width = {WIDTH};",
    f"inline constexpr int forma_mark_height = {HEIGHT};",
    "",
    "inline const unsigned char forma_mark_rgba[] = {",
]
for i in range(0, len(rgba), 24):
    lines.append("    " + " ".join(f"0x{b:02X}," for b in rgba[i:i + 24]))
lines.append("};")
lines.append("} // namespace module::core::graphics::ui")
with open(out, "w", encoding="utf-8", newline="\n") as f:
    f.write("\n".join(lines) + "\n")
print("wrote", out, WIDTH, "x", HEIGHT)
