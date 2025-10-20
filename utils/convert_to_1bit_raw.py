#!/usr/bin/env python3
"""
Convert 1-bit PNG images to compressed raw 1-bit binary format.

Output format:
- Header: 9 bytes
  - Width: 4 bytes (uint32, little-endian)
  - Height: 4 bytes (uint32, little-endian)
  - Compression type: 1 byte
    - 0 = full black (no data)
    - 1 = full white (no data)
    - 2 = RLE compressed (count+value pairs)
    - 3 = uncompressed packed bits

- Data (if not full black/white):
  - For RLE (type 2): pairs of [count byte][value byte]
  - For uncompressed (type 3): packed bits (1 bit per pixel, MSB first)
"""

import sys
import struct
from pathlib import Path
from PIL import Image
import argparse


def rle_compress(data: bytes) -> bytes:
    """
    Simple RLE compression: pairs of [count][value].
    Returns compressed bytes.
    """
    if not data:
        return b''

    compressed = []
    i = 0

    while i < len(data):
        current_byte = data[i]
        count = 1

        # Count consecutive identical bytes (max 255)
        while i + count < len(data) and data[i + count] == current_byte and count < 255:
            count += 1

        # Write count and value
        compressed.append(count)
        compressed.append(current_byte)

        i += count

    return bytes(compressed)


def convert_png_to_1bit_raw(input_path: str, output_path: str, threshold: int = 128):
    """
    Convert a PNG image to compressed raw 1-bit format.

    Args:
        input_path: Path to input PNG file
        output_path: Path to output .raw file
        threshold: Grayscale threshold (0-255) for binarization
    """
    # Load image and convert to grayscale
    img = Image.open(input_path).convert('L')
    width, height = img.size
    pixels = img.load()

    print(f"Converting {input_path}")
    print(f"  Size: {width}x{height}")

    # Pack pixels into bytes
    bytes_per_row = (width + 7) // 8
    packed_data = []

    for y in range(height):
        for x in range(0, width, 8):
            byte_val = 0

            # Pack 8 pixels into one byte
            for bit in range(8):
                px = x + bit
                if px < width:
                    pixel_val = pixels[px, y]
                    is_white = 1 if pixel_val >= threshold else 0
                    byte_val |= (is_white << (7 - bit))

            packed_data.append(byte_val)

    packed_bytes = bytes(packed_data)

    # Determine compression type
    is_full_black = all(b == 0x00 for b in packed_bytes)
    is_full_white = all(b == 0xFF for b in packed_bytes)

    if is_full_black:
        compression_type = 0
        compressed_data = b''
        comp_name = "FULL_BLACK"
    elif is_full_white:
        compression_type = 1
        compressed_data = b''
        comp_name = "FULL_WHITE"
    else:
        # Try RLE compression
        rle_data = rle_compress(packed_bytes)

        # Use RLE if it's smaller, otherwise uncompressed
        if len(rle_data) < len(packed_bytes):
            compression_type = 2
            compressed_data = rle_data
            comp_name = "RLE"
        else:
            compression_type = 3
            compressed_data = packed_bytes
            comp_name = "UNCOMPRESSED"

    # Write output file
    with open(output_path, 'wb') as f:
        # Write header: width, height, compression type
        f.write(struct.pack('<IIB', width, height, compression_type))
        # Write compressed data
        f.write(compressed_data)

    original_size = len(packed_bytes) + 9
    compressed_size = len(compressed_data) + 9
    ratio = (compressed_size / original_size * 100) if original_size > 0 else 0

    print(f"  Compression: {comp_name}")
    print(f"  Size: {compressed_size} bytes ({ratio:.1f}% of original)")
    print(f"  Saved to {output_path}")


def batch_convert(input_dir: str, output_dir: str, pattern: str = "*.png",
                  threshold: int = 128):
    """
    Batch convert all PNG files in a directory.

    Args:
        input_dir: Input directory containing PNG files
        output_dir: Output directory for .raw files
        pattern: Glob pattern for input files
        threshold: Grayscale threshold for binarization
    """
    input_path = Path(input_dir)
    output_path = Path(output_dir)

    # Create output directory
    output_path.mkdir(parents=True, exist_ok=True)

    # Find all matching files
    files = sorted(input_path.glob(pattern))

    if not files:
        print(f"No files matching '{pattern}' found in {input_dir}")
        return

    print(f"Found {len(files)} files to convert")
    print(f"Threshold: {threshold}")
    print()

    total_original = 0
    total_compressed = 0

    for i, file_path in enumerate(files):
        # Create output filename with .raw extension
        output_file = output_path / file_path.with_suffix('.raw').name

        try:
            convert_png_to_1bit_raw(str(file_path), str(output_file), threshold)

            # Track sizes
            output_size = output_file.stat().st_size
            total_compressed += output_size

            # Estimate original uncompressed size
            img = Image.open(str(file_path))
            w, h = img.size
            original_size = ((w + 7) // 8) * h + 9
            total_original += original_size

        except Exception as e:
            print(f"Error processing {file_path}: {e}")

        # Progress indicator
        if (i + 1) % 10 == 0:
            print(f"Progress: {i + 1}/{len(files)}")

    print(f"\nConversion complete! {len(files)} files processed.")
    print(f"Total original size: {total_original / (1024*1024):.2f} MB")
    print(f"Total compressed size: {total_compressed / (1024*1024):.2f} MB")
    print(f"Compression ratio: {total_compressed / total_original * 100:.1f}%")


def main():
    parser = argparse.ArgumentParser(
        description="Convert PNG images to raw 1-bit format for optimized loading"
    )

    subparsers = parser.add_subparsers(dest='command', help='Command to run')

    # Single file conversion
    single_parser = subparsers.add_parser('single', help='Convert a single file')
    single_parser.add_argument('input', help='Input PNG file')
    single_parser.add_argument('output', help='Output .raw file')
    single_parser.add_argument('-t', '--threshold', type=int, default=128,
                              help='Binarization threshold (0-255, default: 128)')

    # Batch conversion
    batch_parser = subparsers.add_parser('batch', help='Batch convert directory')
    batch_parser.add_argument('input_dir', help='Input directory with PNG files')
    batch_parser.add_argument('output_dir', help='Output directory for .raw files')
    batch_parser.add_argument('-p', '--pattern', default='*.png',
                             help='File pattern (default: *.png)')
    batch_parser.add_argument('-t', '--threshold', type=int, default=128,
                             help='Binarization threshold (0-255, default: 128)')

    args = parser.parse_args()

    if not args.command:
        parser.print_help()
        return 1

    if args.command == 'single':
        convert_png_to_1bit_raw(args.input, args.output, args.threshold)
    elif args.command == 'batch':
        batch_convert(args.input_dir, args.output_dir, args.pattern, args.threshold)

    return 0


if __name__ == '__main__':
    sys.exit(main())
