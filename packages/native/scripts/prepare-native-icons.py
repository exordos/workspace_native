#!/usr/bin/env python3

import argparse
import math
import re
from pathlib import Path
from xml.etree import ElementTree


SVG_TAG = re.compile(r"""<svg(?=\s|>)(?:[^>"']|"[^"]*"|'[^']*')*>""")
VIEW_BOX = re.compile(r"""(\sviewBox\s*=\s*)(["'])(.*?)\2""", re.DOTALL)
MARGIN_FRACTION = 1 / 24


def svg_number(number):
    return f"{number:.9f}".rstrip("0").rstrip(".")


def add_filtering_margin(source):
    svg = ElementTree.fromstring(source)
    if svg.tag != "{http://www.w3.org/2000/svg}svg":
        raise ValueError("expected an SVG root element")
    bounds = svg.get("viewBox")
    if not bounds:
        raise ValueError("missing SVG viewBox")
    x, y, width, height = (float(part) for part in re.split(r"[\s,]+", bounds.strip()))
    if not all(math.isfinite(value) for value in (x, y, width, height)) or width <= 0 or height <= 0:
        raise ValueError("the SVG viewBox must be finite with a positive width and height")

    x_margin = width * MARGIN_FRACTION
    y_margin = height * MARGIN_FRACTION
    padded = " ".join(svg_number(value) for value in (
        x - x_margin, y - y_margin, width + 2 * x_margin, height + 2 * y_margin,
    ))
    tag = SVG_TAG.search(source)
    if tag is None:
        raise ValueError("missing SVG opening tag")
    header = VIEW_BOX.sub(lambda match: f'{match[1]}"{padded}"', tag[0], count=1)
    if header == tag[0]:
        raise ValueError("could not update the SVG viewBox")

    # Qt rounds a viewBox-derived size but truncates explicit dimensions.
    for attribute, extent in (("width", width), ("height", height)):
        if attribute not in svg.attrib:
            header = header[:-1] + f' {attribute}="{math.floor(extent + 0.5)}">'
    return source[:tag.start()] + header + source[tag.end():]


def main():
    parser = argparse.ArgumentParser(description="Prepare padded SVG resources for Workspace Native")
    parser.add_argument("output_directory", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--tint-mask", action="store_true",
                        help="paint the glyph white so Qt's multiply colorization resolves to the tint color (#1082)")
    args = parser.parse_args()

    sources = [Path(line) for line in args.manifest.read_text(encoding="utf-8").splitlines() if line]
    if len({source.name for source in sources}) != len(sources):
        parser.error("two SVG sources have the same resource name")
    args.output_directory.mkdir(parents=True, exist_ok=True)
    for source in sources:
        try:
            document = add_filtering_margin(source.read_text(encoding="utf-8"))
        except (ElementTree.ParseError, ValueError) as error:
            parser.error(f"{source}: {error}")
        if args.tint_mask:
            # Qt MultiEffect colorization multiplies into the source raster and the
            # SVG renderer resolves currentColor to black, so any tint on the raw
            # glyph stays black (#1082). White keeps the multiply an identity.
            document = document.replace("currentColor", "#ffffff")
        (args.output_directory / source.name).write_text(document, encoding="utf-8")


if __name__ == "__main__":
    main()
