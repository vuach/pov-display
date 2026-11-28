"""Generate polar RGB565 frames for the cheburek POV animation."""
from pathlib import Path
from math import atan2, cos, hypot, sin, tau
from random import Random

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageOps

COLUMNS, LEDS = 256, 46
SIZE = 320
FRAMES_PER_SCENE = 24
FRAME_MS = 85
PITCH = 6.944
FIRST = 5 + PITCH / 2


def make_title():
    font = ImageFont.truetype("C:/Windows/Fonts/ariblk.ttf", 58)
    word = "ЧЕБУРЕК"
    left, top, right, bottom = font.getbbox(word, stroke_width=1)
    mask = Image.new("L", (right - left, bottom - top))
    ImageDraw.Draw(mask).text((-left, -top), word, font=font, fill=255, stroke_width=1)
    return mask.resize((275, 57), Image.Resampling.LANCZOS)


def make_price():
    font = ImageFont.truetype("C:/Windows/Fonts/ariblk.ttf", 50)
    text = "129,99р"
    left, top, right, bottom = font.getbbox(text)
    mask = Image.new("L", (right-left, bottom-top))
    ImageDraw.Draw(mask).text((-left, -top), text, font=font, fill=255)
    return mask.resize((166, 42), Image.Resampling.LANCZOS)


def make_pastry():
    width, height = 268, 138
    outline = [(10, 84), (20, 63), (45, 39), (77, 23), (113, 14), (149, 16),
               (188, 29), (222, 49), (249, 76), (259, 91), (247, 104), (215, 115),
               (173, 122), (127, 126), (86, 123), (47, 114), (22, 103)]
    mask = Image.new("L", (width, height))
    ImageDraw.Draw(mask).polygon(outline, fill=255)
    near_edge = np.asarray(mask.filter(ImageFilter.GaussianBlur(5)), dtype=float) / 255
    interior = np.asarray(mask.filter(ImageFilter.GaussianBlur(16)), dtype=float) / 255
    y, x = np.indices((height, width), dtype=float)
    belly = np.clip((interior-.45)/.52, 0, 1)
    thickness = 1.5 + 16 * belly**1.6

    rng = Random(896)
    toasted = .13 * (1 + np.sin(x*.049+y*.081) * np.cos(x*.075-y*.062))
    blisters = np.zeros_like(x)
    for _ in range(100):
        cx, cy = rng.uniform(16, 258), rng.uniform(18, 120)
        radius = rng.uniform(3, 12)
        radial = ((x-cx)/radius)**2 + ((y-cy)/(.72*radius))**2
        bubble = np.exp(-radial * 1.8)
        blisters += rng.uniform(1.5, 7) * bubble
        toasted += rng.uniform(.10, .62) * np.exp(-radial * .78)
    thickness += blisters * belly

    # The pressed seam catches light along the lower edge of the crescent.
    rim = np.clip((1-near_edge)*3, 0, 1) * (y > 74)
    ridges = (.5+.5*np.cos(x*tau/8 + y*.34))**2 * rim
    thickness += rim * 2 + ridges * 2.6
    base = np.array((237, 160, 69))
    brown = np.array((111, 49, 18))
    crumb = np.random.default_rng(419).normal(0, 3.5, x.shape)
    flecks = np.clip(toasted*.80 + .12*ridges, 0, .86)
    colors = base + (brown-base)*flecks[...,None] + crumb[...,None]
    colors += rim[...,None] * np.array((16, 10, 5))

    # Sample both sides densely so the surface stays filled at grazing angles.
    def upsample(field):
        return np.asarray(Image.fromarray(field.astype(np.float32)).resize(
            (width*2, height*2), Image.Resampling.BILINEAR), dtype=float)

    inside = np.asarray(mask.resize((width*2, height*2), Image.Resampling.BILINEAR)) >= 128
    height_map = upsample(thickness)
    dy, dx = np.gradient(height_map, .5, .5)
    yy, xx = np.indices(inside.shape, dtype=float)
    xx, yy = xx*.5-width/2, yy*.5-height/2
    zz = height_map[inside]
    front = np.column_stack((xx[inside],yy[inside],zz))
    back = front.copy()
    back[:,2] = -zz*.58
    normals_front = np.column_stack((-dx[inside],-dy[inside],np.ones_like(zz)))
    normals_back = np.column_stack((-.58*dx[inside],-.58*dy[inside],-np.ones_like(zz)))
    normals = np.concatenate((normals_front,normals_back))
    normals /= np.linalg.norm(normals,axis=1,keepdims=True)
    color = np.column_stack([upsample(colors[:,:,c])[inside] for c in range(3)])
    return np.concatenate((front,back)), normals, np.concatenate((color,color*.9))


def rotation(axis, angle):
    axis = np.asarray(axis,dtype=float)
    axis /= np.linalg.norm(axis)
    x,y,z = axis
    cross = np.array(((0,-z,y),(z,0,-x),(-y,x,0)))
    c,s = cos(angle),sin(angle)
    return c*np.eye(3)+(1-c)*np.outer(axis,axis)+s*cross


def render_pastry(pastry, angle, price):
    points,normals,colors = pastry
    tilt = rotation((0,0,1),-.29) @ rotation((1,0,0),.34)
    pose = rotation((-.47,.84,.18),angle) @ tilt
    projected = points @ pose.T
    normal = normals @ pose.T
    light = np.clip(normal @ np.array((-.46,-.58,.672)), 0, 1)
    specular = np.clip(normal @ np.array((-.24,-.30,.923)), 0, 1)**12
    shaded = np.clip(colors*(.50+.56*light[:,None]) +
                     specular[:,None]*np.array((43, 31, 20)), 0, 255).astype(np.uint8)

    scale = 2
    size = SIZE*scale
    x = np.rint((.76*projected[:,0]+SIZE/2)*scale).astype(int)
    y = np.rint((.76*projected[:,1]+126)*scale).astype(int)
    keep = (x>=0)&(x<size)&(y>=0)&(y<size)
    pixels = y[keep]*size+x[keep]
    heights = projected[keep,2]
    order = np.lexsort((heights,pixels))
    sorted_pixels = pixels[order]
    last = np.r_[sorted_pixels[1:] != sorted_pixels[:-1],True]
    indices = order[last]
    canvas = np.zeros((size*size,3),dtype=np.uint8)
    canvas[pixels[indices]] = shaded[keep][indices]
    frame = Image.fromarray(canvas.reshape(size,size,3)).resize((SIZE,SIZE),Image.Resampling.LANCZOS)
    frame.paste((255, 205, 105), ((SIZE-price.width)//2, 237), price)
    return frame


def render_title(mask, angle):
    facing = cos(angle)
    if facing < 0:
        mask = ImageOps.mirror(mask)
    width = max(7, round(abs(facing)*mask.width))
    face = mask.resize((width, mask.height), Image.Resampling.LANCZOS)
    frame = Image.new("RGB", (SIZE, SIZE))
    x, y = (SIZE-width)//2, (SIZE-mask.height)//2 - 39
    side = round(12*sin(angle))
    for shift in range(abs(side), 0, -1):
        frame.paste((160, 74, 17), (x + (shift if side > 0 else -shift), y + 2), face)
    frame.paste((255, 185, 68) if facing >= 0 else (217, 128, 36), (x, y), face)
    return frame


def polar_frames(images):
    offsets = (-.29, 0, .29)
    rings = [-(FIRST+(22-led)*PITCH) if led < 23 else FIRST+(led-23)*PITCH
             for led in range(LEDS)]
    positions = []
    for column in range(COLUMNS//2):
        rays = [(sin(tau*(column+.5+a)/COLUMNS), cos(tau*(column+.5+a)/COLUMNS))
                for a in offsets]
        for radius in rings:
            positions.append([(round(159.5-(radius+d*PITCH)*s), round(159.5-(radius+d*PITCH)*c))
                              for s, c in rays for d in offsets])

    for image in images:
        pixels = image.load()
        frame = []
        for points in positions:
            colors = [pixels[x, y] if 0 <= x < SIZE and 0 <= y < SIZE else (0, 0, 0)
                      for x, y in points]
            r, g, b = (sum(channel)//len(points) for channel in zip(*colors))
            frame.append((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3))
        assert len(frame) == COLUMNS//2*LEDS and any(frame)
        yield frame


def main():
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument("--preview", type=Path)
    args = parser.parse_args()
    title, pastry, price = make_title(), make_pastry(), make_price()
    angles = [tau*i/FRAMES_PER_SCENE for i in range(FRAMES_PER_SCENE)]
    images = [render_title(title, angle) for angle in angles]
    images += [render_pastry(pastry, angle, price) for angle in angles]
    frames = list(polar_frames(images))
    with Path(__file__).with_name("cheburek_frames.h").open("w", encoding="ascii", newline="\n") as out:
        out.write("#pragma once\n#include <stdint.h>\n\n")
        out.write(f"constexpr int sourceColumns = {COLUMNS};\n")
        out.write(f"constexpr uint32_t animationFrameMs = {FRAME_MS};\n")
        out.write(f"constexpr int framesPerScene = {FRAMES_PER_SCENE};\n")
        out.write(f"constexpr uint16_t animationFrames[{len(frames)}][{COLUMNS//2} * {LEDS}] = {{\n")
        for frame in frames:
            out.write("  {\n")
            for i in range(0, len(frame), LEDS):
                out.write("    " + ", ".join(f"0x{v:04x}" for v in frame[i:i+LEDS]) + ",\n")
            out.write("  },\n")
        out.write("};\n")
    if args.preview:
        # Reconstruct the actual polar LED samples onto a flat, front-on view.
        sample_indices = []
        for y in range(SIZE):
            for x in range(SIZE):
                dx, dy = x-159.5, y-159.5
                r = hypot(dx, dy)
                ring = round((r-FIRST)/PITCH)
                if r < 5 or not 0 <= ring < 23:
                    sample_indices.append(-1)
                    continue
                c = int((atan2(-dx,-dy)*COLUMNS/tau)%COLUMNS)
                sample_indices.append((c%(COLUMNS//2))*LEDS+(23+ring if c<COLUMNS//2 else 22-ring))
        previews = []
        for frame in frames:
            palette = [((v>>11)*255//31, ((v>>5)&63)*255//63, (v&31)*255//31) for v in frame]
            image = Image.new("RGB", (SIZE, SIZE))
            image.putdata([palette[i] if i >= 0 else (0,0,0) for i in sample_indices])
            previews.append(image)
        # GIF stores delay in centiseconds; alternate 80 and 90 ms to average 85 ms.
        delays = [10*((i+1)*FRAME_MS//10-i*FRAME_MS//10) for i in range(len(previews))]
        previews[0].save(args.preview, save_all=True,
                         append_images=previews[1:] + [previews[FRAMES_PER_SCENE]],
                         duration=delays + [850], loop=0)
        sheet = Image.new("RGB", (SIZE*3, SIZE*2))
        for index, frame in enumerate((0, 2, 4, 24, 28, 32)):
            sheet.paste(previews[frame], (SIZE*(index%3), SIZE*(index//3)))
        sheet.save(args.preview.with_suffix(".png"))


if __name__ == "__main__":
    main()
