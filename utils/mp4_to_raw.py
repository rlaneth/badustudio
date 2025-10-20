#!/usr/bin/env python3
"""
Extract frames from MP4 video and convert directly to compressed 1-bit raw format.

This script combines video frame extraction with 1-bit conversion and RLE compression,
eliminating the need for intermediate PNG files.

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
import argparse
from pathlib import Path
import cv2
import numpy as np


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


def frame_to_1bit_raw(frame: np.ndarray, threshold: int = 128) -> tuple[int, int, bytes]:
    """
    Convert a video frame to 1-bit packed format.

    Args:
        frame: OpenCV BGR frame (numpy array)
        threshold: Grayscale threshold (0-255) for binarization

    Returns:
        Tuple of (width, height, packed_bytes)
    """
    # Convert to grayscale
    gray = cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY)
    height, width = gray.shape

    # Pack pixels into bytes (8 pixels per byte, MSB first)
    bytes_per_row = (width + 7) // 8
    packed_data = []

    for y in range(height):
        for x in range(0, width, 8):
            byte_val = 0

            # Pack 8 pixels into one byte
            for bit in range(8):
                px = x + bit
                if px < width:
                    pixel_val = gray[y, px]
                    is_white = 1 if pixel_val >= threshold else 0
                    byte_val |= (is_white << (7 - bit))

            packed_data.append(byte_val)

    return width, height, bytes(packed_data)


def save_compressed_raw(output_path: str, width: int, height: int, packed_bytes: bytes) -> dict:
    """
    Save 1-bit packed data as compressed raw file.

    Args:
        output_path: Path to output .raw file
        width: Image width
        height: Image height
        packed_bytes: Packed 1-bit data

    Returns:
        Dictionary with compression stats
    """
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

    return {
        'comp_name': comp_name,
        'original_size': original_size,
        'compressed_size': compressed_size,
        'ratio': ratio
    }


def extract_and_convert(
    video_path: str,
    output_dir: str,
    fps: int | None = None,
    threshold: int = 128,
    start_frame: int = 0,
    max_frames: int | None = None
):
    """
    Extract frames from video and convert directly to compressed 1-bit raw format.

    Args:
        video_path: Path to input video file
        output_dir: Output directory for .raw files
        fps: Target frames per second (None = use source FPS)
        threshold: Grayscale threshold for binarization (0-255)
        start_frame: Frame number to start from
        max_frames: Maximum number of frames to extract (None = all)
    """
    # Open video
    cap = cv2.VideoCapture(video_path)

    if not cap.isOpened():
        print(f"Error: Could not open video file: {video_path}")
        return 1

    # Get video properties
    source_fps = cap.get(cv2.CAP_PROP_FPS)
    total_frames = int(cap.get(cv2.CAP_PROP_FRAME_COUNT))
    width = int(cap.get(cv2.CAP_PROP_FRAME_WIDTH))
    height = int(cap.get(cv2.CAP_PROP_FRAME_HEIGHT))

    print(f"Video: {video_path}")
    print(f"  Resolution: {width}x{height}")
    print(f"  Source FPS: {source_fps:.2f}")
    print(f"  Total frames: {total_frames}")

    # Calculate frame interval
    if fps is None:
        fps = source_fps
        frame_interval = 1
    else:
        frame_interval = max(1, round(source_fps / fps))

    print(f"  Target FPS: {fps}")
    print(f"  Frame interval: {frame_interval} (extracting every {frame_interval} frame)")
    print(f"  Threshold: {threshold}")
    print()

    # Create output directory
    output_path = Path(output_dir)
    output_path.mkdir(parents=True, exist_ok=True)

    # Extract and convert frames
    frame_count = 0
    output_count = 0
    total_original = 0
    total_compressed = 0

    # Skip to start frame
    if start_frame > 0:
        cap.set(cv2.CAP_PROP_POS_FRAMES, start_frame)
        frame_count = start_frame

    while True:
        # Check max frames limit
        if max_frames is not None and output_count >= max_frames:
            break

        # Read frame
        ret, frame = cap.read()
        if not ret:
            break

        # Process frame if it matches the interval
        if frame_count % frame_interval == 0:
            # Convert frame to 1-bit packed format
            w, h, packed_bytes = frame_to_1bit_raw(frame, threshold)

            # Save as compressed raw file
            output_file = output_path / f"frame_{output_count:06d}.raw"
            stats = save_compressed_raw(str(output_file), w, h, packed_bytes)

            total_original += stats['original_size']
            total_compressed += stats['compressed_size']

            # Progress indicator
            if (output_count + 1) % 100 == 0:
                print(f"Processed {output_count + 1} frames... "
                      f"({stats['comp_name']}, {stats['compressed_size']} bytes)")

            output_count += 1

        frame_count += 1

    cap.release()

    # Summary
    print()
    print(f"Extraction complete!")
    print(f"  Frames extracted: {output_count}")
    print(f"  Total original size: {total_original / (1024*1024):.2f} MB")
    print(f"  Total compressed size: {total_compressed / (1024*1024):.2f} MB")
    print(f"  Compression ratio: {total_compressed / total_original * 100:.1f}%")
    print(f"  Output directory: {output_dir}")

    return 0


def main():
    parser = argparse.ArgumentParser(
        description="Extract frames from MP4 video and convert to compressed 1-bit raw format",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # Extract all frames at source FPS
  %(prog)s source.mp4 -o frames_raw

  # Extract at 24 FPS
  %(prog)s source.mp4 -o frames_raw -f 24

  # Extract with custom threshold
  %(prog)s source.mp4 -o frames_raw -f 24 -t 140

  # Extract only first 100 frames
  %(prog)s source.mp4 -o frames_raw -f 24 --max-frames 100

  # Extract starting from frame 500
  %(prog)s source.mp4 -o frames_raw -f 24 --start-frame 500
        """
    )

    parser.add_argument('video', help='Input video file (MP4)')
    parser.add_argument('-o', '--output', required=True,
                       help='Output directory for .raw files')
    parser.add_argument('-f', '--fps', type=float, default=None,
                       help='Target frames per second (default: source FPS)')
    parser.add_argument('-t', '--threshold', type=int, default=128,
                       help='Binarization threshold (0-255, default: 128)')
    parser.add_argument('--start-frame', type=int, default=0,
                       help='Frame number to start from (default: 0)')
    parser.add_argument('--max-frames', type=int, default=None,
                       help='Maximum number of frames to extract (default: all)')

    args = parser.parse_args()

    # Validate threshold
    if not 0 <= args.threshold <= 255:
        print("Error: Threshold must be between 0 and 255")
        return 1

    # Check if video file exists
    if not Path(args.video).exists():
        print(f"Error: Video file not found: {args.video}")
        return 1

    return extract_and_convert(
        args.video,
        args.output,
        fps=args.fps,
        threshold=args.threshold,
        start_frame=args.start_frame,
        max_frames=args.max_frames
    )


if __name__ == '__main__':
    sys.exit(main())
