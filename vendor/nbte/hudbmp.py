"""Colour pictures for the head-up display of a 6WA cluster: HUDTerminal 0xC05 ImageAddBitmap.

HUDTerminal polygons take a palette number and the palette has no blue; a picture carries its own colours.
Only the 6WA draws one: the 6WB acknowledges the call and drops the data (docs/carplay-map-hud.md).

NOT car-tested by us. The format (NBT_RLE16, type 0x83, picture 19 inside frame 16) is what others report
from F30 cars with a 6WA; the unpacker of the 6WA firmware, run on the desk, gives back our pictures pixel for
pixel (docs/carplay-map-hud.md). The first car run is tools/hud_colour_trial.py.

A Picture is rows of (r, g, b) or None (nothing drawn). Black is no light on a HUD, so soft edges are mixed
with black. The format has one bit of transparency, but the cluster ignores it: None is drawn as black.
"""
import struct

from . import hudterm
from .nav_arrows import ARROWS

IMAGE_GET_SIZE = 0xC04
IMAGE_ADD_BITMAP = 0xC05

FRAME, PICTURE = 16, 19        # the 6WA's second layout
TWIN = 20                      # the second picture of that layout; two at once spoil each other
ROUTE_FRAME, ROUTE_PICTURES = 1, (5, 6)
WIDTH, HEIGHT = 250, 116       # what PICTURE measures on a HUD of the F30; ask with get_size() first

HEADER = 10                    # handle, x, y (u16 each), type, segment, segments, 0
TYPE_SIZED = 0x83              # NBT_RLE16, the data starts with the picture's width and height
SEGMENT = hudterm.MAX_DATA - HEADER

BLUE = (0, 110, 255)
CYAN = (0, 220, 255)
WHITE = (255, 255, 255)
GREY = (90, 90, 90)


def blank(width=WIDTH, height=HEIGHT):
    """An empty picture."""
    return [[None] * width for _ in range(height)]


def _crossings(outline, y):
    """The x where the outline crosses the horizontal line y, sorted."""
    found = []
    for (x0, y0), (x1, y1) in zip(outline, outline[1:] + outline[:1]):
        if (y0 <= y) != (y1 <= y):
            found.append(x0 + (y - y0) * (x1 - x0) / (y1 - y0))
    return sorted(found)


def fill(picture, outline, colour, samples=4):
    """Fill a polygon (even-odd), edges softened with samples x samples points a pixel."""
    height, width = len(picture), len(picture[0])
    top = max(0, int(min(y for _, y in outline)))
    bottom = min(height, int(max(y for _, y in outline)) + 1)
    for row in range(top, bottom):
        hits = [0] * width
        for line in range(samples):
            xs = _crossings(outline, row + (line + 0.5) / samples)
            for left, right in zip(xs[::2], xs[1::2]):
                for column in range(max(0, int(left)), min(width, int(right) + 1)):
                    hits[column] += sum(left <= column + (s + 0.5) / samples < right for s in range(samples))
        for column, count in enumerate(hits):
            if count:
                share, under = count / samples ** 2, picture[row][column] or (0, 0, 0)
                picture[row][column] = tuple(round(c * share + u * (1 - share)) for c, u in zip(colour, under))


def arrow(name, colour=BLUE, context=GREY, width=WIDTH, height=HEIGHT, margin=6):
    """One of nbte.nav's arrows in the middle of a picture, as large as fits; same scale for every arrow."""
    points = [p for shapes in ARROWS.values() for _, outline in shapes for p in outline]
    x0, x1 = min(x for x, _ in points), max(x for x, _ in points)
    y0, y1 = min(y for _, y in points), max(y for _, y in points)
    scale = min((width - 2 * margin) / (x1 - x0), (height - 2 * margin) / (y1 - y0))
    picture = blank(width, height)
    for is_context, outline in ARROWS[name]:
        fill(picture, [((x - (x0 + x1) / 2) * scale + width / 2, (y - (y0 + y1) / 2) * scale + height / 2)
                       for x, y in outline], context if is_context else colour)
    return picture


def _swap_words(data):
    """The bytes of every 32-bit word reversed."""
    return b"".join(data[i:i + 4][::-1] for i in range(0, len(data), 4))


def _pixel(colour):
    """ARGB1555, 0 for nothing drawn."""
    if colour is None:
        return 0
    r, g, b = colour
    return 0x8000 | r >> 3 << 10 | g >> 3 << 5 | b >> 3


def rle16(picture):
    """NBT_RLE16: ARGB1555 pixels, rows filled up to a multiple of 4 pixels with their last one, run lengths
    over the whole picture; the pixels before and the packets after are byte-swapped in 32-bit words."""
    raw = b""
    for row in picture:
        values = [_pixel(c) for c in row]
        values += values[-1:] * (-len(values) % 4)
        raw += struct.pack("<%dH" % len(values), *values)
    raw = _swap_words(raw)
    units = [raw[i:i + 2] for i in range(0, len(raw), 2)]
    out, at = bytearray(), 0
    while at < len(units):
        end = at + 1
        while end < len(units) and end - at < 128 and units[end] == units[at]:
            end += 1
        if end - at > 1:
            out += bytes([0x80 | end - at - 1]) + units[at]
        else:
            while end < len(units) and end - at < 128 and units[end:end + 1] != units[end + 1:end + 2]:
                end += 1
            out += bytes([end - at - 1]) + b"".join(units[at:end])
        at = end
    out += bytes(-len(out) % 4)
    return _swap_words(bytes(out))


def unrle16(data, width, height):
    """The picture back from rle16() data; ValueError when it does not decode to exactly width x height."""
    stride, data = (width + 3) & ~3, _swap_words(data)
    units, at = [], 0
    while len(units) < stride * height:
        if at >= len(data):
            raise ValueError("picture data too short")
        count, run = (data[at] & 0x7F) + 1, data[at] & 0x80
        step = 2 if run else 2 * count
        body = data[at + 1:at + 1 + step]
        if len(body) != step:
            raise ValueError("picture data cut inside a packet")
        units += [body] * count if run else [body[i:i + 2] for i in range(0, step, 2)]
        at += 1 + step
    if len(units) != stride * height or len(data) - at > 3 or any(data[at:]):
        raise ValueError("picture data does not end with the picture")
    values = struct.unpack("<%dH" % len(units), _swap_words(b"".join(units)))
    rows = [values[y * stride:y * stride + width] for y in range(height)]
    return [[((v >> 10 & 31) << 3, (v >> 5 & 31) << 3, (v & 31) << 3) if v & 0x8000 else None for v in row]
            for row in rows]


def bitmap_messages(picture, handle=PICTURE):
    """The ImageAddBitmap calls of one picture; the cluster draws it when the last one is in."""
    data = struct.pack(">HH", len(picture[0]), len(picture)) + rle16(picture)
    if len(picture[0]) % 2:
        raise ValueError("the 6WA writes pixels in pairs: the width has to be even")
    parts = [data[i:i + SEGMENT] for i in range(0, len(data), SEGMENT)]
    if len(parts) > 255 or len(data) > 0xFFFF:     # the cluster keeps the length in 16 bits
        raise ValueError(f"picture too detailed: {len(data)} bytes")
    return [(hudterm.CLUSTER, IMAGE_ADD_BITMAP,
             struct.pack(">HHHBBBB", handle, 0, 0, TYPE_SIZED, number, len(parts), 0) + part)
            for number, part in enumerate(parts, 1)]


def get_size(handle=PICTURE):
    """Ask a picture's size, changes nothing: the ResultAck carries handle, 01, width and height."""
    return hudterm.CLUSTER, IMAGE_GET_SIZE, struct.pack(">HB", handle, 1)


def _visible(handle, on):
    """Show (1) or hide (0) one element."""
    return hudterm.CLUSTER, hudterm.SET_VISIBILITY, struct.pack(">HB", handle, on)


def _empty(handle):
    """Remove everything drawn in one element."""
    return hudterm.CLUSTER, hudterm.REMOVE_ALL_ITEMS, struct.pack(">H", handle)


def show_messages(picture):
    """Everything to show one picture. The stock route layout is hidden first: shown, its frame covers ours. Its
    owner shows it again with the next hint."""
    return ([_visible(handle, 0) for handle in (*ROUTE_PICTURES, TWIN)] + [_empty(TWIN), _empty(PICTURE)]
            + [_visible(ROUTE_FRAME, 0), _visible(FRAME, 1), _visible(PICTURE, 1)] + bitmap_messages(picture))


def hide_messages():
    """Take the picture off the HUD again."""
    return [_visible(PICTURE, 0), _visible(FRAME, 0), _empty(PICTURE)]
