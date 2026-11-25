import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from PIL import Image, ImageDraw, ImageFont


SOURCES = (
    "src/stock/controller.cpp",
    "src/stock/program.cpp",
    "src/stock/sysex.cpp",
    "src/stock/panel.cpp",
    "src/display.cpp",
)

SCREENS = (
    ("home", "Home / internal"),
    ("external", "Home / external"),
    ("knob-overlay", "Home / knob feedback"),
    ("load", "Load Program"),
    ("save", "Save To"),
    ("program", "Program Edit"),
    ("global", "Global / browse"),
    ("global-edit", "Global / edit"),
    ("pad", "Pad Edit"),
    ("arp", "Arp / browse"),
    ("arp-edit", "Arp / edit"),
    ("knob", "Knob Edit"),
)


def capture(project, compiler, directory):
    runner = directory / ("capture.exe" if os.name == "nt" else "capture")
    harness = Path(__file__).resolve().with_name("capture.cpp")
    subprocess.run(
        [compiler, "-std=c++17", "-O2", "-Wall", "-Wextra", "-Iinclude",
         "-Isrc/stock", "-Isrc/hal", *SOURCES, str(harness), "-o", str(runner)],
        cwd=project,
        check=True,
    )
    subprocess.run([str(runner), "."], cwd=directory, check=True)


def montage(directory, output, frame_output):
    try:
        font = ImageFont.truetype("DejaVuSans.ttf", 14)
    except OSError:
        font = ImageFont.load_default()

    if frame_output:
        frame_output.mkdir(parents=True, exist_ok=True)
    with Image.open(directory / "home.ppm") as home:
        width, height = home.width * 2, home.height * 2

    columns, gutter, caption_height = 3, 16, 22
    rows = (len(SCREENS) + columns - 1) // columns
    step_x, step_y = width + gutter, height + caption_height + 4
    image = Image.new("RGB", (gutter + columns * step_x, gutter + rows * step_y), "#111e26")
    paint = ImageDraw.Draw(image)

    for index, (name, caption) in enumerate(SCREENS):
        with Image.open(directory / f"{name}.ppm") as screen:
            if frame_output:
                screen.save(frame_output / f"{name}.png")
            x = gutter + step_x * (index % columns)
            y = 12 + step_y * (index // columns)
            paint.text((x, y), caption, fill="#c3d8da", font=font)
            image.paste(screen.resize((width, height), Image.Resampling.NEAREST), (x, y + caption_height))

    output.parent.mkdir(parents=True, exist_ok=True)
    image.save(output, format="PNG")


def main():
    parser = argparse.ArgumentParser(description="Render MPK mini IV panel screenshots from a firmware source tree.")
    parser.add_argument("project", type=Path, help="extracted firmware project containing src/stock")
    parser.add_argument("-o", "--output", type=Path, default=Path("MPK-mini-IV-UI-preview.png"),
                        help="output PNG path")
    parser.add_argument("--frames", type=Path, help="also save each original-size PNG into this directory")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"), help="host C++17 compiler executable")
    args = parser.parse_args()

    missing = [source for source in SOURCES if not (args.project / source).is_file()]
    if missing:
        parser.error("project source files missing: " + ", ".join(missing))
    compiler = shutil.which(args.cxx)
    if compiler is None:
        parser.error(f"C++17 compiler not found: {args.cxx}")
    try:
        with tempfile.TemporaryDirectory(prefix="mpk4-preview-") as temp:
            directory = Path(temp)
            capture(args.project.resolve(), str(Path(compiler).absolute()), directory)
            montage(directory, args.output, args.frames)
    except subprocess.CalledProcessError as error:
        parser.exit(1, f"Preview generation failed (exit code {error.returncode}).\n")
    print(args.output.resolve())


if __name__ == "__main__":
    main()
