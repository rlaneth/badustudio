# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with
code in this repository.

## Project Overview

**BadUStudio** is a Bad Apple!! player for the Ulanzi D200 stream controller.
It's a high-performance framebuffer video player optimized for 1-bit monochrome
images with compression and 2x upscaling. The Ulanzi D200 is a Chinese Stream
Deck knockoff featuring 13-14 customizable LCD keys with 196×196 pixel displays.
The device ships with an open ADB root shell, which Lucas Teske (@racerxdl)
mentioned on October 11, 2025
(https://x.com/lucasteske/status/1977145424881561907), enabling custom
applications like this.

The player targets embedded Linux systems with severe memory and CPU constraints
(e.g., 40 MB budget, quad-core ARM @ ~1 GHz). It renders frames directly to the
Linux framebuffer device in the **top-right corner** of the display.

**Critical Performance Characteristic:** The application is single-threaded. On
quad-core systems, expect ~22-25% CPU usage (one core maxed out). All
optimizations focus on reducing work on that single core.

## Build Commands

### Cross-Compiling for Ulanzi D200 (ARMv7)

The D200 uses ARMv7 architecture. Cross-compile from development machine:

```bash
# Install ARM cross-compiler (Ubuntu/Debian)
sudo apt-get install gcc-arm-linux-gnueabihf g++-arm-linux-gnueabihf

# toolchain-armv7.cmake is provided in the repository

# Build for D200
mkdir build && cd build
cmake -DCMAKE_TOOLCHAIN_FILE=../toolchain-armv7.cmake ..
make

# Rebuild after changes
cd build && make

# Clean build
rm -rf build && mkdir build && cd build
cmake -DCMAKE_TOOLCHAIN_FILE=../toolchain-armv7.cmake ..
make
```

### Native Build (x86_64 Linux)

For testing on local machine:

```bash
mkdir build && cd build
cmake ..
make
```

The executable will be at `build/BadUStudio`.

### Testing Locally

**Best: Switch to TTY for visual testing:**

```bash
# Ctrl+Alt+F3 to switch to TTY3, login, then:
sudo ./build/BadUStudio --path frames --fps 30
```

**Alternative: Capture screenshots without leaving X11:**

```bash
sudo apt-get install fbcat  # or fbgrab
sudo ./build/BadUStudio --path frames --fps 30 &
sudo fbcat > screenshot.ppm
display screenshot.ppm
```

## BadUStudio Command-Line Options

```
Usage: ./build/BadUStudio [options]

Options:
  -f, --fb <device>      Framebuffer device (default: /dev/fb0)
  -p, --path <path>      Path to frames directory (default: ./frames)
  -r, --fps <fps>        Frame rate (default: 30)
  -c, --cache <size>     Cache size in frames (default: 50)
  --2x                   Enable 2x upscaling for raw frames
  --loop                 Loop video playback (default: exit after one play)
  -h, --help             Show this help message
```

**Playback Behavior:**

- By default, BadUStudio plays through all frames once and exits with code 0
- Use `--loop` to enable continuous playback (repeats from beginning)
- Press Ctrl+C to stop playback at any time

## Key Architecture Decisions

### 1. Performance-First Design

The entire codebase is optimized around a single principle:

**Avoid bit-by-bit processing and division/modulo operations in hot loops.**

On ARM embedded processors:

- Division/Modulo: 10-20 cycles
- Table lookup: 1-2 cycles
- Uncached framebuffer writes: Very slow (write-combining latency)

Therefore: Use lookup tables and byte-wise processing everywhere.

### 2. Three Critical Optimizations

**Optimization 1: Framebuffer Rendering (112ms → 2ms)**

Location: `src/framebuffer.cpp:112-173` (`convert1BitToFramebuffer`)

Old approach (WRONG):

```cpp
for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
        int byteIndex = x / 8;        // DIVISION PER PIXEL
        int bitIndex = 7 - (x % 8);   // MODULO PER PIXEL
        uint8_t bit = (srcLine[byteIndex] >> bitIndex) & 1;
        // ... individual byte writes
    }
}
```

New approach (CORRECT):

```cpp
// Pre-computed lookup table (256 entries)
uint8_t m_lut32[256][32];  // 1 byte → 32 bytes (8 pixels × 4 bytes RGBA)

// In hot loop:
for (int b = 0; b < fullBytes; ++b) {
    uint8_t byteVal = srcLine[b];
    memcpy(dstLine + (b * 32), m_lut32[byteVal], 32);  // 8 pixels at once
}
```

Result: 56x speedup (921,600 iterations → 115,200 iterations)

**Optimization 2: PNG to 1-bit Conversion**

Location: `src/image_scaler.cpp:111-169` (`loadPngImage`)

Process 8 pixels at a time into packed bytes instead of bit-by-bit:

```cpp
int fullBytes = width / 8;
for (int y = 0; y < height; ++y) {
    for (int b = 0; b < fullBytes; ++b) {
        uint8_t packedByte = 0;
        for (int bit = 0; bit < 8; ++bit) {
            if (srcLine[b * 8 + bit] > 127) {
                packedByte |= (1 << (7 - bit));
            }
        }
        dstLine[b] = packedByte;
    }
}
```

Result: 10x speedup vs pixel-by-pixel

**Optimization 3: 2x Upscaling (155ms → 2-5ms)**

Location: `src/image_scaler.cpp:172-234` (`upscale2x`)

Old approach (WRONG):

```cpp
// For each pixel: read 1 source pixel, write 4 destination pixels
for (int srcY = 0; srcY < srcHeight; ++srcY) {
    for (int srcX = 0; srcX < srcWidth; ++srcX) {
        int srcByteIdx = srcY * srcBytesPerRow + (srcX / 8);  // DIVISION
        int srcBitIdx = 7 - (srcX % 8);                       // MODULO
        // ... write to 2×2 block with more divisions/modulos
    }
}
```

New approach (CORRECT):

```cpp
// Lookup table: 1 source byte → 2 dest bytes (8 pixels → 16 pixels)
uint8_t lut[256][2];

// Pre-compute table (done once)
for (int val = 0; val < 256; ++val) {
    for (int bit = 0; bit < 8; ++bit) {
        if (val & (1 << bit)) {
            // Each source bit becomes 2 consecutive destination bits
            // ...
        }
    }
}

// In hot loop:
for (int srcY = 0; srcY < srcHeight; ++srcY) {
    for (size_t b = 0; b < srcBytesPerRow; ++b) {
        uint8_t srcByte = srcRow[b];
        dstRow0[b * 2] = lut[srcByte][0];
        dstRow0[b * 2 + 1] = lut[srcByte][1];
        dstRow1[b * 2] = lut[srcByte][0];      // Duplicate row
        dstRow1[b * 2 + 1] = lut[srcByte][1];
    }
}
```

Result: 30-50x speedup (230,400 iterations → ~28,800 iterations)

### 3. Supported Formats

**PNG Files (.png):**

- Loaded via stb_image (header-only library)
- Converted to 1-bit on-the-fly (threshold: 128)
- Performance: ~14 FPS (PNG decompression overhead)
- Storage: ~10 KB per frame

**Compressed 1-bit Raw (.raw):**

- Custom format with 9-byte header + compressed data
- Performance: 24-60+ FPS depending on resolution
- Storage: ~1-15 KB per frame (excellent compression)

Format structure:

```
[4 bytes: width (uint32_t, little-endian)]
[4 bytes: height (uint32_t, little-endian)]
[1 byte: compression type (0-3)]
[variable: compressed/uncompressed data]
```

Compression types:

- Type 0: Full black (9 bytes total)
- Type 1: Full white (9 bytes total)
- Type 2: RLE compressed (count+value pairs)
- Type 3: Uncompressed packed bits

Pixels are packed 8 per byte, MSB first, row-major order.

### 4. 2x Upscaling Feature

**Usage:** `./BadUStudio --path frames_half --fps 30 --2x`

**When to use:**

- Source frames are at half target resolution (e.g., 360×640)
- Need maximum performance (60+ FPS)
- Want 75% storage savings

**Implementation:** Nearest-neighbor upscaling using lookup table. Each source
pixel becomes a 2×2 block. Optimized to process bytes (8 source pixels → 16
destination pixels) instead of individual pixels.

**Performance:** ~2-5ms to upscale 360×640 → 720×1280

### 5. Code Flow

**Loading pipeline:**

1. `ImageScaler::getFrame()` checks cache
2. If miss: `loadImage()` detects file type (.png or .raw)
3. For PNG: `loadPngImage()` → stb_image → byte-wise 1-bit packing
4. For RAW: `loadRawImage()` → decompress based on type
5. If `--2x` enabled: `upscale2x()` using lookup table
6. Return pointer to uncompressed 1-bit packed data
7. Cache stores result for fast re-access

**Rendering pipeline:**

1. `Framebuffer::writeFrame()` receives 1-bit packed data
2. Calculates top-right position: `offsetX = m_width - width; offsetY = 0`
3. `convert1BitToFramebuffer()` expands using lookup table
4. Supports RGB565, RGB888, RGBA8888 framebuffer formats

**Cache management:**

- Window strategy: keeps [current - cache_size/4, current + 3*cache_size/4]
- Provides lookahead for smooth playback
- Evicts frames outside window when cache exceeds size limit
- Default: 60 frames (2 seconds at 30 FPS, ~2-7 MB depending on resolution)

## Complete Workflows

### Workflow 1: Direct MP4 to RAW (Recommended)

```bash
python3 utils/mp4_to_raw.py data/badapple.mp4 -o frames_raw -f 30
./build/BadUStudio --path frames_raw --fps 30

# To loop continuously, add --loop flag:
./build/BadUStudio --path frames_raw --fps 30 --loop
```

Performance: 30-40 FPS | Storage: ~15-20 MB

Note: By default, the player exits with code 0 after playing through all frames
once. Use --loop to repeat playback continuously.

### Workflow 2: Half-Res + 2x (Optimal)

```bash
# Extract at half resolution and convert directly
python3 utils/mp4_to_raw.py data/badapple.mp4 -o frames_half_raw -f 30 --scale 0.5
# Then use --2x flag for hardware upscaling
./build/BadUStudio --path frames_half_raw --fps 30 --2x
```

Performance: 60+ FPS | Storage: ~4-6 MB (75% savings!)

### Workflow 3: PNG Intermediate (For Manual Editing)

```bash
# Extract to PNG first if you need to manually edit frames
python3 utils/mp4_to_raw.py data/badapple.mp4 -o frames_png -f 30 --png-output
# Edit PNG files as needed...
# Then convert to compressed raw
python3 utils/convert_to_1bit_raw.py batch frames_png frames_compressed
./build/BadUStudio --path frames_compressed --fps 30
```

Performance: 30-40 FPS after conversion

## Python Conversion Scripts

### mp4_to_raw.py

Extracts frames from MP4 video and converts directly to compressed 1-bit raw
format. This is the primary tool for preparing Bad Apple!! video content for the
D200.

**Usage:**

```bash
python3 utils/mp4_to_raw.py video.mp4 -o frames_raw -f 30
```

**Options:**

- `-f, --fps`: Target frame rate (default: source FPS)
- `-t, --threshold`: Binarization threshold 0-255 (default: 128)
- `--start-frame`: Skip to specific frame number
- `--max-frames`: Limit number of frames extracted

**Processing pipeline:**

1. Extract frames from video using OpenCV
2. Convert to grayscale
3. Binarize using threshold
4. Pack into bytes (8 pixels/byte, MSB first)
5. Apply compression (full black/white, RLE, or uncompressed)
6. Save as .raw files

### convert_to_1bit_raw.py

Converts existing PNG images to compressed 1-bit raw format. Use this if you
already have PNG frames or need to re-process with different threshold settings.

**Compression logic:**

1. Load PNG, convert to grayscale
2. Binarize using threshold (default 128)
3. Pack into bytes (8 pixels/byte, MSB first)
4. Check if all 0x00 → type 0 (full black)
5. Check if all 0xFF → type 1 (full white)
6. Try RLE compression → type 2 if smaller
7. Otherwise → type 3 (uncompressed)

**Threshold parameter:** Higher = more white pixels (0-255)

## Important Implementation Details

### Top-Right Corner Positioning

**Location:** `src/framebuffer.cpp:98-99`

```cpp
int offsetX = m_width - width;  // Right-aligned
int offsetY = 0;                // Top-aligned
```

This is a core requirement. Do not change unless explicitly requested.

### Lookup Table Initialization

**Framebuffer LUT:** `src/framebuffer.cpp:94-116` (`initializeLookupTables`)

Pre-computes 256 entries:

- `m_lut32[256][32]`: For RGBA8888 (each byte → 32 bytes)
- `m_lut16[256][8]`: For RGB565 (each byte → 16 bytes)

Each source bit becomes a pixel in the framebuffer format.

### Cache Size Calculations

For memory budgets:

- 1-bit uncompressed: (width \* height) / 8 bytes per frame
- Compressed: typically 10-80% of uncompressed
- Half-resolution: 4x smaller than full resolution

Examples at 720×1280:

- Full resolution: 115,200 bytes uncompressed, ~15 KB compressed
- Half resolution (360×640): 28,800 bytes uncompressed, ~3-6 KB compressed

Memory budget for 60 frame cache (default):

- Full resolution: ~7 MB
- Half resolution: ~2 MB

## Modifying the Codebase

### Adding New Image Formats

1. Add loader function in `src/image_scaler.cpp`
2. Update `loadImage()` to detect new file extension
3. Return `FrameData` with 1-bit packed data
4. Update `getImageFiles()` to include new extension

### Adding New Compression Types

1. Update `convert_to_1bit_raw.py`: Add new type number
2. Update `image_scaler.cpp`: Add case in `loadRawImage()` switch
3. Update header format documentation

### Changing Image Position

Modify `src/framebuffer.cpp` in `writeFrame()`:

- `offsetX = m_width - width` for right-aligned
- `offsetX = 0` for left-aligned
- `offsetX = (m_width - width) / 2` for centered

Same for offsetY (0 = top, m_height - height = bottom)

### Performance Tuning

Key parameters in `src/image_scaler.h`:

- `DEFAULT_CACHE_SIZE`: Default 60 frames (2 seconds at 30 FPS)
- Increase for more memory, smoother playback
- Decrease for memory-constrained systems (minimum recommended: 30 frames)

Cache eviction window in `src/image_scaler.cpp`:

- Current: [current - cache_size/4, current + 3*cache_size/4]
- Adjust ratios for different lookahead strategies

## Critical Performance Rules

When modifying this codebase, ALWAYS follow these rules:

1. **Never process pixels one-by-one** in hot loops

   - Process 8 pixels (1 byte) at a time minimum
   - Use lookup tables for complex per-pixel operations

2. **Avoid division and modulo in loops**

   - Pre-compute values outside loops
   - Use bit shifts when possible (x / 8 → x >> 3, x % 8 → x & 7)
   - Use lookup tables for complex calculations

3. **Batch framebuffer writes**

   - Use `memcpy()` for bulk operations
   - Framebuffer memory is uncached (write-combining)
   - Small writes incur heavy latency penalties

4. **Profile before optimizing**

   - Use render time output to measure impact
   - Target: <5ms for 30 FPS, <2ms for 60 FPS
   - On quad-core: ~22-25% CPU = one core maxed out

5. **Test on actual hardware**
   - Embedded ARM has different characteristics than x86
   - What works on desktop may not work on device
   - Always verify FPS on target hardware

## Common Issues

### "No image files found"

- Player reads both `.raw` and `.png` files
- Check path with: `ls frames_dir/*.{raw,png}`
- Verify file extensions match

### Low FPS despite optimizations

- Check CPU usage: should be ~22-25% on quad-core
- If higher: multiple cores being used (check for threading bugs)
- If lower: I/O bound (files on slow storage)
- Solution: Use --2x with half-resolution for 60+ FPS

### Memory budget exceeded

- Use `--cache 20` to reduce cache size
- Use half-resolution frames with --2x
- Use `drop_frames.py` to reduce total frame count
- Check actual size: `du -sh frames_dir`

### Images displaying incorrectly

- Verify 1-bit packing is MSB-first
- Check framebuffer format detection
- Ensure top-right positioning is correct
- Test threshold adjustment in conversion

### Upscaling produces artifacts

- Nearest-neighbor will show pixelation (expected)
- Not suitable for smooth gradients
- Works well for line art, text, high-contrast content

## Testing & Validation

### Performance Testing

```bash
# Test full resolution
./build/BadUStudio --path frames_full --fps 30 --cache 20

# Test half-resolution with 2x
./build/BadUStudio --path frames_half --fps 30 --2x --cache 20

# Test PNG vs RAW
./build/BadUStudio --path frames_png --fps 30 --cache 20
./build/BadUStudio --path frames_raw --fps 30 --cache 20
```

Expected results:

- Full res RAW: 30-40 FPS, render time ~5-10ms
- Half res + 2x: 60+ FPS, render time ~3-7ms
- PNG: ~14 FPS, render time ~70ms

### Memory Testing

```bash
# Monitor memory usage while playing
watch -n 1 'ps aux | grep BadUStudio'

# Expected RSS (60 frame cache):
# - Full res: ~12-17 MB
# - Half res: ~6-11 MB
```

### Compression Testing

```bash
./convert_to_1bit_raw.py batch input_dir output_dir

# Check output:
# - Compression type distribution
# - Average compressed size
# - Total compression ratio
```

Expected compression ratios:

- Simple content: 5-20% of uncompressed
- Complex content: 40-80% of uncompressed
- Overall average: ~20-40%

## File Organization

```
src/
  main.cpp           - Argument parsing, playback loop, frame timing
  framebuffer.cpp/h  - Optimized framebuffer with lookup tables
  image_scaler.cpp/h - PNG/raw loading, 2x upscaling, cache management
  stb_image.h        - PNG decoder (header-only, third-party)

utils/
  mp4_to_raw.py          - MP4 to compressed 1-bit raw converter (primary tool)
  convert_to_1bit_raw.py - PNG to compressed 1-bit converter
```

## Dependencies

**C++ (build time):**

- CMake 3.16+
- C++17 compiler
- Linux headers (linux/fb.h)

**Python (conversion only):**

- Python 3.7+
- PIL/Pillow (for convert_to_1bit_raw.py)
- OpenCV (cv2) (for mp4_to_raw.py)

**Runtime:**

- Linux framebuffer device (/dev/fb0)
- No external libraries (stb_image is header-only, included)
