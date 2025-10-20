#include "framebuffer.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <cstring>
#include <iostream>

Framebuffer::Framebuffer(const std::string &device)
    : m_fd(-1)
    , m_fbMem(nullptr)
    , m_fbSize(0)
    , m_width(0)
    , m_height(0)
    , m_bitsPerPixel(0)
    , m_bytesPerPixel(0)
    , m_lineLength(0)
{
    // Open framebuffer device
    m_fd = open(device.c_str(), O_RDWR);
    if (m_fd < 0) {
        std::cerr << "Error: Cannot open framebuffer device " << device << std::endl;
        return;
    }

    // Get fixed screen information
    struct fb_fix_screeninfo finfo;
    if (ioctl(m_fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        std::cerr << "Error: Cannot get fixed screen info" << std::endl;
        close(m_fd);
        m_fd = -1;
        return;
    }

    // Get variable screen information
    struct fb_var_screeninfo vinfo;
    if (ioctl(m_fd, FBIOGET_VSCREENINFO, &vinfo) < 0) {
        std::cerr << "Error: Cannot get variable screen info" << std::endl;
        close(m_fd);
        m_fd = -1;
        return;
    }

    m_width = vinfo.xres;
    m_height = vinfo.yres;
    m_bitsPerPixel = vinfo.bits_per_pixel;
    m_bytesPerPixel = m_bitsPerPixel / 8;
    m_lineLength = finfo.line_length;
    m_fbSize = finfo.smem_len;

    std::cout << "Framebuffer info:" << std::endl;
    std::cout << "  Resolution: " << m_width << "x" << m_height << std::endl;
    std::cout << "  Bits per pixel: " << m_bitsPerPixel << std::endl;
    std::cout << "  Line length: " << m_lineLength << std::endl;

    // Map framebuffer to memory
    m_fbMem = static_cast<uint8_t*>(
        mmap(nullptr, m_fbSize, PROT_READ | PROT_WRITE, MAP_SHARED, m_fd, 0)
    );

    if (m_fbMem == MAP_FAILED) {
        std::cerr << "Error: Cannot map framebuffer to memory" << std::endl;
        close(m_fd);
        m_fd = -1;
        m_fbMem = nullptr;
        return;
    }

    // Initialize lookup tables for fast conversion
    initializeLookupTables();

    std::cout << "Framebuffer initialized successfully" << std::endl;
}

Framebuffer::~Framebuffer()
{
    if (m_fbMem != nullptr && m_fbMem != MAP_FAILED) {
        munmap(m_fbMem, m_fbSize);
    }

    if (m_fd >= 0) {
        close(m_fd);
    }
}

void Framebuffer::clear()
{
    if (m_fbMem != nullptr) {
        memset(m_fbMem, 0, m_fbSize);
    }
}

void Framebuffer::initializeLookupTables()
{
    // Build lookup tables: each byte value (0-255) expands to 8 pixels
    for (int byteVal = 0; byteVal < 256; ++byteVal) {
        // Process each of the 8 bits (MSB first)
        for (int bit = 0; bit < 8; ++bit) {
            int bitIndex = 7 - bit;
            uint8_t pixelBit = (byteVal >> bitIndex) & 1;
            uint8_t pixelValue = pixelBit ? 0xFF : 0x00;

            // 32-bit RGBA8888 format (4 bytes per pixel)
            int idx32 = bit * 4;
            m_lut32[byteVal][idx32 + 0] = pixelValue;  // B
            m_lut32[byteVal][idx32 + 1] = pixelValue;  // G
            m_lut32[byteVal][idx32 + 2] = pixelValue;  // R
            m_lut32[byteVal][idx32 + 3] = 0xFF;        // A

            // 16-bit RGB565 format (2 bytes per pixel)
            uint16_t pixel16 = pixelBit ? 0xFFFF : 0x0000;
            m_lut16[byteVal][bit] = pixel16;
        }
    }
}

bool Framebuffer::writeFrame(const uint8_t *packedData, int width, int height)
{
    if (!isOpen() || packedData == nullptr) {
        return false;
    }

    // Calculate top-right corner position
    int offsetX = m_width - width;  // Right-aligned
    int offsetY = 0;                // Top-aligned

    // Ensure we don't go out of bounds
    if (offsetX < 0) offsetX = 0;
    if (width > m_width) width = m_width;
    if (height > m_height) height = m_height;

    // Convert 1-bit packed data to framebuffer format
    convert1BitToFramebuffer(packedData, m_fbMem, width, height, offsetX, offsetY);

    return true;
}

void Framebuffer::convert1BitToFramebuffer(
    const uint8_t *packed,
    uint8_t *fb,
    int width,
    int height,
    int offsetX,
    int offsetY)
{
    // Calculate bytes per row in packed format
    int bytesPerRow = (width + 7) / 8;
    int fullBytes = width / 8;      // Complete bytes (8 pixels each)
    int remainingBits = width % 8;  // Leftover bits in last partial byte

    if (m_bitsPerPixel == 32 || m_bitsPerPixel == 24) {
        // RGB888 or RGBA8888 format - use 32-byte lookup table
        for (int y = 0; y < height; ++y) {
            const uint8_t *srcLine = packed + (y * bytesPerRow);
            uint8_t *dstLine = fb + ((y + offsetY) * m_lineLength) + (offsetX * m_bytesPerPixel);

            // Process complete bytes (8 pixels at a time)
            for (int b = 0; b < fullBytes; ++b) {
                uint8_t byteVal = srcLine[b];
                memcpy(dstLine + (b * 32), m_lut32[byteVal], 32);
            }

            // Handle remaining bits in partial byte
            if (remainingBits > 0) {
                uint8_t byteVal = srcLine[fullBytes];
                uint8_t *partialDst = dstLine + (fullBytes * 32);

                for (int bit = 0; bit < remainingBits; ++bit) {
                    int bitIndex = 7 - bit;
                    uint8_t pixelBit = (byteVal >> bitIndex) & 1;
                    uint8_t pixelValue = pixelBit ? 0xFF : 0x00;

                    int pixelOffset = bit * m_bytesPerPixel;
                    partialDst[pixelOffset + 0] = pixelValue;  // B
                    partialDst[pixelOffset + 1] = pixelValue;  // G
                    partialDst[pixelOffset + 2] = pixelValue;  // R
                    if (m_bytesPerPixel == 4) {
                        partialDst[pixelOffset + 3] = 0xFF;     // A
                    }
                }
            }
        }
    } else if (m_bitsPerPixel == 16) {
        // RGB565 format - use 16-byte lookup table
        for (int y = 0; y < height; ++y) {
            const uint8_t *srcLine = packed + (y * bytesPerRow);
            uint16_t *dstLine = reinterpret_cast<uint16_t*>(
                fb + ((y + offsetY) * m_lineLength) + (offsetX * m_bytesPerPixel)
            );

            // Process complete bytes (8 pixels at a time)
            for (int b = 0; b < fullBytes; ++b) {
                uint8_t byteVal = srcLine[b];
                memcpy(dstLine + (b * 8), m_lut16[byteVal], 16);
            }

            // Handle remaining bits in partial byte
            if (remainingBits > 0) {
                uint8_t byteVal = srcLine[fullBytes];
                uint16_t *partialDst = dstLine + (fullBytes * 8);

                for (int bit = 0; bit < remainingBits; ++bit) {
                    int bitIndex = 7 - bit;
                    uint8_t pixelBit = (byteVal >> bitIndex) & 1;
                    partialDst[bit] = pixelBit ? 0xFFFF : 0x0000;
                }
            }
        }
    }
}
