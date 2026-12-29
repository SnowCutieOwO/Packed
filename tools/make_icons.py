"""Generate multi-resolution Windows ICO files from the supplied pixel-art PNGs."""
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets"
OUT = ASSETS / "icons"
OUT.mkdir(parents=True, exist_ok=True)


def make(source: Path, target: Path, sizes):
    with Image.open(source).convert("RGBA") as image:
        frames = [image.resize((size, size), Image.Resampling.NEAREST) for size in sizes]
        # Pillow writes a modern multi-image ICO; large entries are PNG-compressed.
        frames[-1].save(target, format="ICO", sizes=[(s, s) for s in sizes],
                        append_images=frames[:-1])


if __name__ == "__main__":
    make(ROOT / "resources" / "icon_main.png", OUT / "packed.ico",
         [16, 24, 32, 48, 64, 128, 256])
    make(ROOT / "resources" / "icon_sfx_default.png", OUT / "sfx.ico",
         [16, 24, 32, 48, 64, 128, 256])
    print("icons written to", OUT)
