#ifndef FRAMEBUFFER_H
#define FRAMEBUFFER_H

#include <cstdint>
#include <string>

class Framebuffer {
public:
    static constexpr int TARGET_WIDTH = 720;
    static constexpr int TARGET_HEIGHT = 1280;

    explicit Framebuffer(const std::string &device = "/dev/fb0");
    ~Framebuffer();

    // Delete copy constructor and assignment
    Framebuffer(const Framebuffer&) = delete;
    Framebuffer& operator=(const Framebuffer&) = delete;

    bool isOpen() const { return m_fd >= 0; }
    int getWidth() const { return m_width; }
    int getHeight() const { return m_height; }
    int getBitsPerPixel() const { return m_bitsPerPixel; }

    // Write 1-bit packed data to framebuffer (positioned at top-right corner)
    // Data should be packed bits: 1 bit per pixel, MSB first
    bool writeFrame(const uint8_t *packedData, int width, int height);

    // Clear framebuffer to black
    void clear();

private:
    void convert1BitToFramebuffer(
        const uint8_t *packed,
        uint8_t *fb,
        int width,
        int height,
        int offsetX,
        int offsetY
    );

    void initializeLookupTables();

    int m_fd;
    uint8_t *m_fbMem;
    size_t m_fbSize;
    int m_width;
    int m_height;
    int m_bitsPerPixel;
    int m_bytesPerPixel;
    int m_lineLength;

    // Lookup tables for fast 1-bit to framebuffer conversion
    // Each byte (0-255) maps to 8 expanded pixels
    uint8_t m_lut32[256][32];  // For 32-bit (RGBA8888): 8 pixels × 4 bytes
    uint16_t m_lut16[256][8];   // For 16-bit (RGB565): 8 pixels × 2 bytes
};

#endif // FRAMEBUFFER_H
