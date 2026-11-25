import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from PIL import Image, ImageDraw, ImageFont


APP_SOURCES = ("controller.cpp", "program.cpp", "sysex.cpp", "panel.cpp")

GROUPS = {
    "home": "Home and local feedback",
    "programs": "Program load, save and protection",
    "global": "Global settings",
    "arp": "Arp Setup",
    "performance": "Note Repeat, Chord and Scale",
    "pattern": "Pattern Edit",
    "editors": "Pad and Knob Edit",
    "hosts": "DAW, SIC and NKS displays",
}


def capture(project, compiler, directory, selected, sources, includes):
    runner = directory / ("capture.exe" if os.name == "nt" else "capture")
    harness = Path(__file__).resolve().with_name("capture.cpp")
    subprocess.run(
        [compiler, "-std=c++17", "-O2", "-Wall", "-Wextra",
         *(f"-I{path}" for path in includes), *sources, str(harness), "-o", str(runner)],
        cwd=project,
        check=True,
    )
    result = subprocess.run(
        [str(runner), ".", *selected], cwd=directory, check=True, stdout=subprocess.PIPE, encoding="utf-8",
    )
    screens = {key: [] for key in GROUPS if key in selected}
    for line in result.stdout.splitlines():
        key, name, caption = line.split("\t", 2)
        screens[key].append((name, caption))
    for key, scenes in screens.items():
        if not scenes:
            raise ValueError(f"No frames captured for {key}")
    return screens


def caption_font(size):
    try:
        return ImageFont.truetype("DejaVuSans.ttf", size)
    except OSError:
        return ImageFont.load_default()


def montage(directory, output, frame_output, screens):
    font, heading_font = caption_font(14), caption_font(18)
    if frame_output:
        frame_output.mkdir(parents=True, exist_ok=True)
    first_group = next(iter(screens.values()))
    with Image.open(directory / f"{first_group[0][0]}.ppm") as first:
        width, height = first.width * 2, first.height * 2

    columns, gutter, heading, caption = 3, 16, 40, 22
    step_x, step_y = width + gutter, height + caption + 10
    heights = {key: heading + ((len(scenes) + columns - 1) // columns) * step_y
               for key, scenes in screens.items()}
    image = Image.new("RGB", (gutter + columns * step_x, gutter + sum(heights.values())), "#111e26")
    paint = ImageDraw.Draw(image)

    top = gutter
    for key, scenes in screens.items():
        paint.text((gutter, top), GROUPS[key], fill="#ecf5f6", font=heading_font)
        paint.line((gutter, top + 29, image.width - gutter, top + 29), fill="#39525d")
        for index, (name, label) in enumerate(scenes):
            with Image.open(directory / f"{name}.ppm") as screen:
                if frame_output:
                    screen.save(frame_output / f"{name}.png")
                x = gutter + step_x * (index % columns)
                y = top + heading + step_y * (index // columns)
                paint.text((x, y), label, fill="#c3d8da", font=font)
                image.paste(screen.resize((width, height), Image.Resampling.NEAREST), (x, y + caption))
        top += heights[key]

    output.parent.mkdir(parents=True, exist_ok=True)
    image.save(output, format="PNG")


def main():
    parser = argparse.ArgumentParser(description="Render MPK mini IV panel screenshots from a firmware source tree.")
    parser.add_argument("project", type=Path, help="firmware source root")
    parser.add_argument("-o", "--output", type=Path, default=Path("MPK-mini-IV-UI-preview.png"),
                        help="output PNG path")
    parser.add_argument("--frames", type=Path, help="also save each original-size PNG into this directory")
    parser.add_argument("--group", action="append", choices=GROUPS, help="capture only this group (repeatable)")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"), help="host C++17 compiler executable")
    args = parser.parse_args()

    project = args.project.resolve()
    app = Path("src/firmware") if (project / "src/firmware").is_dir() else Path("src/stock")
    bsp = Path("lib/mpk4-bsp") if (project / "lib/mpk4-bsp/library.json").is_file() else Path(".")
    sources = [str(app / name) for name in APP_SOURCES] + [str(bsp / "src/display.cpp")]
    includes = (app, bsp / "include", bsp / "src/hal")
    missing = [source for source in sources if not (project / source).is_file()]
    if missing:
        parser.error("project source files missing: " + ", ".join(missing))
    compiler = shutil.which(args.cxx)
    if compiler is None:
        parser.error(f"C++17 compiler not found: {args.cxx}")
    try:
        with tempfile.TemporaryDirectory(prefix="mpk4-preview-") as temp:
            directory = Path(temp)
            screens = capture(project, str(Path(compiler).absolute()), directory, args.group or GROUPS, sources, includes)
            montage(directory, args.output, args.frames, screens)
    except subprocess.CalledProcessError as error:
        parser.exit(1, f"Preview generation failed (exit code {error.returncode}).\n")
    print(f"{sum(map(len, screens.values()))} frames in {len(screens)} groups: {args.output.resolve()}")


if __name__ == "__main__":
    main()
