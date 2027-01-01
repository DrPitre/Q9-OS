"""Create a Q9 WINMAN wallpaper stream from a PNG, JPEG or other Pillow image."""
import argparse
from pathlib import Path
import struct

KEY = 0xce01


def image_stream(width, height, rgb):
    if (not 0 < width <= 2048 or not 0 < height <= 2048 or
            width * height > 1920 * 1080 or len(rgb) != 3 * width * height):
        raise ValueError('Unsupported image dimensions or RGB length')
    load = struct.pack('>BBHBHHI', 27, 0x6e, KEY, 0x89, width, height, len(rgb))
    select = struct.pack('>BBH', 27, 0x68, KEY)
    return load + rgb + select


def clear_stream():
    return struct.pack('>BBHBBH', 27, 0x68, 0, 27, 0x2a, KEY)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', nargs='?', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--clear', action='store_true', help='Write a stream that removes the wallpaper')
    args = parser.parse_args()
    if args.clear == (args.image is not None):
        parser.error('Specify either an input image or --clear')
    if args.clear:
        data = clear_stream()
    else:
        from PIL import Image, ImageOps
        with Image.open(args.image) as original:
            image = ImageOps.exif_transpose(original).convert('RGB')
            image.thumbnail((1920, 1080), Image.Resampling.LANCZOS)
            data = image_stream(image.width, image.height, image.tobytes())
    args.output.write_bytes(data)


if __name__ == '__main__':
    main()
