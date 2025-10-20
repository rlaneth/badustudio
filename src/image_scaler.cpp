#include "image_scaler.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace fs = std::filesystem;

ImageScaler::ImageScaler(size_t cacheSize, bool enable2x)
    : m_cacheSize(cacheSize)
    , m_enable2x(enable2x)
    , m_preloadRunning(false)
    , m_currentFrame(0)
{
}

ImageScaler::~ImageScaler()
{
    stopPreloading();
}

void ImageScaler::setFileList(const std::vector<std::string> &filenames)
{
    m_filenames = filenames;
    m_cache.clear();

    std::cout << "Initialized with " << m_filenames.size() << " frames" << std::endl;
    std::cout << "Cache size: " << m_cacheSize << " frames (rolling buffer)" << std::endl;

    // Pre-calculate memory usage for 1-bit images
    // Assuming typical size of 720x1280 = 115,200 bytes per frame
    size_t bytesPerFrame = (720 * 1280) / 8;
    size_t cacheMemoryMB = (bytesPerFrame * m_cacheSize) / (1024 * 1024);
    std::cout << "Max cache memory: ~" << cacheMemoryMB << " MB (1-bit format)" << std::endl;
}

std::shared_ptr<uint8_t[]> ImageScaler::getFrame(size_t index, int& width, int& height)
{
    if (index >= m_filenames.size()) {
        return nullptr;
    }

    // Update current playback position for preloader
    m_currentFrame.store(index, std::memory_order_relaxed);

    // CACHE ONLY - main thread never loads frames
    // If cache miss, wait briefly for preloader to catch up (handles loop wraparound)
    for (int attempts = 0; attempts < 10; ++attempts) {
        {
            std::lock_guard<std::mutex> lock(m_cacheMutex);
            auto it = m_cache.find(index);
            if (it != m_cache.end()) {
                width = it->second.width;
                height = it->second.height;
                // Return shared_ptr - keeps data alive even if evicted from cache
                return it->second.data;
            }
        }

        // Cache miss - wait 10ms for preloader to load it
        if (attempts == 0) {
            std::cerr << "Warning: Frame " << index << " not in cache, waiting for preloader..." << std::endl;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Still not loaded after 100ms - critical error
    std::cerr << "CRITICAL: Frame " << index << " still not in cache after 100ms" << std::endl;
    return nullptr;
}

void ImageScaler::preloadInitialBuffer()
{
    std::cout << "Pre-loading initial buffer..." << std::endl;

    // Load frames [0, min(cacheSize, frameCount))
    size_t framesToLoad = std::min(m_cacheSize, m_filenames.size());
    size_t failedFrames = 0;

    for (size_t i = 0; i < framesToLoad; ++i) {
        FrameData frameData = loadImage(m_filenames[i]);

        if (frameData.data) {
            // Successfully loaded
            std::lock_guard<std::mutex> lock(m_cacheMutex);
            m_cache[i] = std::move(frameData);
        } else {
            // Failed to load - insert black placeholder
            std::cerr << "Error: Failed to load frame " << i
                      << " during initial buffer fill, using black placeholder" << std::endl;
            failedFrames++;

            // Create all-black placeholder
            int placeholderWidth = m_enable2x ? 360 : 720;
            int placeholderHeight = m_enable2x ? 640 : 1280;
            size_t placeholderSize = (placeholderWidth * placeholderHeight) / 8;

            FrameData placeholder;
            placeholder.data = std::shared_ptr<uint8_t[]>(new uint8_t[placeholderSize]);
            std::memset(placeholder.data.get(), 0x00, placeholderSize);
            placeholder.width = placeholderWidth;
            placeholder.height = placeholderHeight;
            placeholder.dataSize = placeholderSize;

            std::lock_guard<std::mutex> lock(m_cacheMutex);
            m_cache[i] = std::move(placeholder);
        }

        // Print progress every 10 frames
        if ((i + 1) % 10 == 0 || i == framesToLoad - 1) {
            std::cout << "  Loaded " << (i + 1) << "/" << framesToLoad << " frames";
            if (failedFrames > 0) {
                std::cout << " (" << failedFrames << " failed)";
            }
            std::cout << std::endl;
        }
    }

    std::cout << "Initial buffer ready (" << framesToLoad << " frames cached";
    if (failedFrames > 0) {
        std::cout << ", " << failedFrames << " replaced with black placeholders";
    }
    std::cout << ")" << std::endl;
}

void ImageScaler::evictOldFrames(size_t currentIndex)
{
    if (m_cache.size() <= m_cacheSize) {
        return;
    }

    // Remove frames that are furthest from current index
    std::vector<size_t> keysToRemove;

    for (const auto& pair : m_cache) {
        size_t frameIndex = pair.first;

        // CRITICAL: Never evict the current frame being displayed
        if (frameIndex == currentIndex) {
            continue;
        }

        // Keep frames in window: [currentIndex - cacheSize/4, currentIndex + 3*cacheSize/4]
        // This gives us some lookahead
        size_t windowStart = currentIndex > m_cacheSize / 4 ? currentIndex - m_cacheSize / 4 : 0;
        size_t windowEnd = currentIndex + (3 * m_cacheSize / 4);

        if (frameIndex < windowStart || frameIndex > windowEnd) {
            keysToRemove.push_back(frameIndex);
        }
    }

    // Remove old frames
    for (size_t key : keysToRemove) {
        m_cache.erase(key);
    }
}

FrameData ImageScaler::loadImage(const std::string &filename)
{
    // Detect file type by extension
    std::string ext = fs::path(filename).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    if (ext == ".png") {
        return loadPngImage(filename);
    } else if (ext == ".raw") {
        return loadRawImage(filename);
    } else {
        std::cerr << "Error: Unknown file type: " << ext << " for file: " << filename << std::endl;
        return FrameData{nullptr, 0, 0, 0};
    }
}

FrameData ImageScaler::loadPngImage(const std::string &filename)
{
    int width, height, channels;

    // Load PNG using stb_image (force grayscale)
    unsigned char* imgData = stbi_load(filename.c_str(), &width, &height, &channels, 1);

    if (!imgData) {
        std::cerr << "Error: Failed to load PNG: " << filename << std::endl;
        return FrameData{nullptr, 0, 0, 0};
    }

    // Convert grayscale to 1-bit packed format
    size_t bytesPerRow = (width + 7) / 8;
    size_t dataSize = bytesPerRow * height;
    auto packedData = std::shared_ptr<uint8_t[]>(new uint8_t[dataSize]);
    std::memset(packedData.get(), 0, dataSize);

    int fullBytes = width / 8;
    int remainingBits = width % 8;

    for (int y = 0; y < height; ++y) {
        const unsigned char* srcLine = imgData + (y * width);
        uint8_t* dstLine = packedData.get() + (y * bytesPerRow);

        // Process 8 pixels at a time (pack into one byte)
        for (int b = 0; b < fullBytes; ++b) {
            uint8_t packedByte = 0;
            for (int bit = 0; bit < 8; ++bit) {
                if (srcLine[b * 8 + bit] > 127) {
                    packedByte |= (1 << (7 - bit));
                }
            }
            dstLine[b] = packedByte;
        }

        // Handle remaining bits
        if (remainingBits > 0) {
            uint8_t packedByte = 0;
            for (int bit = 0; bit < remainingBits; ++bit) {
                if (srcLine[fullBytes * 8 + bit] > 127) {
                    packedByte |= (1 << (7 - bit));
                }
            }
            dstLine[fullBytes] = packedByte;
        }
    }

    // Free stb_image data
    stbi_image_free(imgData);

    FrameData result;
    result.data = std::move(packedData);
    result.width = width;
    result.height = height;
    result.dataSize = dataSize;

    return result;
}

FrameData ImageScaler::upscale2x(const uint8_t* srcData, int srcWidth, int srcHeight)
{
    int dstWidth = srcWidth * 2;
    int dstHeight = srcHeight * 2;

    size_t srcBytesPerRow = (srcWidth + 7) / 8;
    size_t dstBytesPerRow = (dstWidth + 7) / 8;
    size_t dstDataSize = dstBytesPerRow * dstHeight;

    auto dstData = std::shared_ptr<uint8_t[]>(new uint8_t[dstDataSize]);

    // Build lookup table: each source byte → 2 destination bytes (double each bit)
    // Source: b7 b6 b5 b4 b3 b2 b1 b0
    // Dst[0]: b7 b7 b6 b6 b5 b5 b4 b4
    // Dst[1]: b3 b3 b2 b2 b1 b1 b0 b0
    uint8_t lut[256][2];
    for (int val = 0; val < 256; ++val) {
        lut[val][0] = 0;
        lut[val][1] = 0;

        for (int bit = 0; bit < 8; ++bit) {
            if (val & (1 << bit)) {
                if (bit >= 4) {
                    // High nibble → first dst byte
                    int dstBit = (bit - 4) * 2;
                    lut[val][0] |= (3 << dstBit);  // Set 2 consecutive bits
                } else {
                    // Low nibble → second dst byte
                    int dstBit = bit * 2;
                    lut[val][1] |= (3 << dstBit);  // Set 2 consecutive bits
                }
            }
        }
    }

    // Process each source row
    for (int srcY = 0; srcY < srcHeight; ++srcY) {
        const uint8_t* srcRow = srcData + (srcY * srcBytesPerRow);
        uint8_t* dstRow0 = dstData.get() + (srcY * 2 * dstBytesPerRow);
        uint8_t* dstRow1 = dstRow0 + dstBytesPerRow;

        // Process each byte in the source row
        for (size_t b = 0; b < srcBytesPerRow; ++b) {
            uint8_t srcByte = srcRow[b];

            // Each source byte expands to 2 destination bytes per row
            dstRow0[b * 2] = lut[srcByte][0];
            dstRow0[b * 2 + 1] = lut[srcByte][1];

            // Duplicate to second row
            dstRow1[b * 2] = lut[srcByte][0];
            dstRow1[b * 2 + 1] = lut[srcByte][1];
        }
    }

    FrameData result;
    result.data = std::move(dstData);
    result.width = dstWidth;
    result.height = dstHeight;
    result.dataSize = dstDataSize;

    return result;
}

FrameData ImageScaler::loadRawImage(const std::string &filename)
{
    std::ifstream file(filename, std::ios::binary);

    if (!file) {
        std::cerr << "Error: Cannot open file: " << filename << std::endl;
        return FrameData{nullptr, 0, 0, 0};
    }

    // Read 9-byte header: width (uint32) + height (uint32) + compression type (uint8)
    uint32_t width, height;
    uint8_t compressionType;

    file.read(reinterpret_cast<char*>(&width), sizeof(uint32_t));
    file.read(reinterpret_cast<char*>(&height), sizeof(uint32_t));
    file.read(reinterpret_cast<char*>(&compressionType), sizeof(uint8_t));

    if (!file) {
        std::cerr << "Error: Failed to read header from: " << filename << std::endl;
        return FrameData{nullptr, 0, 0, 0};
    }

    // Calculate uncompressed data size
    size_t bytesPerRow = (width + 7) / 8;
    size_t dataSize = bytesPerRow * height;

    // Allocate buffer for uncompressed data
    auto data = std::shared_ptr<uint8_t[]>(new uint8_t[dataSize]);

    // Handle different compression types
    switch (compressionType) {
        case 0: // Full black
            std::memset(data.get(), 0x00, dataSize);
            break;

        case 1: // Full white
            std::memset(data.get(), 0xFF, dataSize);
            break;

        case 2: { // RLE compressed
            size_t outPos = 0;

            while (file && outPos < dataSize) {
                uint8_t count, value;
                file.read(reinterpret_cast<char*>(&count), 1);
                file.read(reinterpret_cast<char*>(&value), 1);

                if (!file) break;

                // Decompress run
                for (uint8_t i = 0; i < count && outPos < dataSize; ++i) {
                    data[outPos++] = value;
                }
            }

            if (outPos != dataSize) {
                std::cerr << "Warning: RLE decompression size mismatch in: " << filename << std::endl;
            }
            break;
        }

        case 3: // Uncompressed
            file.read(reinterpret_cast<char*>(data.get()), dataSize);

            if (!file) {
                std::cerr << "Error: Failed to read uncompressed data from: " << filename << std::endl;
                return FrameData{nullptr, 0, 0, 0};
            }
            break;

        default:
            std::cerr << "Error: Unknown compression type " << static_cast<int>(compressionType)
                      << " in: " << filename << std::endl;
            return FrameData{nullptr, 0, 0, 0};
    }

    // Apply 2x upscaling if enabled
    if (m_enable2x) {
        return upscale2x(data.get(), static_cast<int>(width), static_cast<int>(height));
    }

    // Return as-is
    FrameData result;
    result.data = std::move(data);
    result.width = static_cast<int>(width);
    result.height = static_cast<int>(height);
    result.dataSize = dataSize;

    return result;
}

size_t ImageScaler::getCachedFrameCount() const
{
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    return m_cache.size();
}

void ImageScaler::startPreloading()
{
    if (m_preloadRunning.load()) {
        return; // Already running
    }

    m_preloadRunning.store(true);
    m_preloadThread = std::thread(&ImageScaler::preloadThreadFunc, this);

    std::cout << "Background preloader thread started" << std::endl;
}

void ImageScaler::stopPreloading()
{
    if (!m_preloadRunning.load()) {
        return; // Not running
    }

    m_preloadRunning.store(false);
    m_preloadCV.notify_all(); // Wake up preloader to exit

    if (m_preloadThread.joinable()) {
        m_preloadThread.join();
    }

    std::cout << "Background preloader thread stopped" << std::endl;
}

void ImageScaler::preloadThreadFunc()
{
    while (m_preloadRunning.load()) {
        // Get current playback position
        size_t currentFrame = m_currentFrame.load(std::memory_order_relaxed);

        // Calculate lookahead window
        // Ensure frames [currentFrame, currentFrame + cacheSize) are loaded
        // Main thread only reads from cache, so no race condition possible
        size_t lookAheadStart = currentFrame;
        size_t lookAheadEnd = std::min(currentFrame + m_cacheSize, m_filenames.size());

        bool didWork = false;

        // Preload frames in the lookahead window
        for (size_t frameIndex = lookAheadStart; frameIndex < lookAheadEnd; ++frameIndex) {
            if (!m_preloadRunning.load()) {
                break; // Exit if stop requested
            }

            // Check if frame is already cached
            bool needsLoading = false;
            {
                std::lock_guard<std::mutex> lock(m_cacheMutex);
                needsLoading = (m_cache.find(frameIndex) == m_cache.end());
            }

            if (needsLoading) {
                // Load frame (without holding lock during I/O)
                FrameData frameData = loadImage(m_filenames[frameIndex]);

                if (frameData.data) {
                    // Successfully loaded - store in cache
                    {
                        std::lock_guard<std::mutex> lock(m_cacheMutex);
                        m_cache[frameIndex] = std::move(frameData);

                        // Evict old frames if cache is too large
                        evictOldFrames(currentFrame);
                    }

                    didWork = true;
                } else {
                    // Failed to load - create a black placeholder frame to prevent infinite retries
                    std::cerr << "Preloader: Failed to load frame " << frameIndex
                              << ", inserting black placeholder" << std::endl;

                    // Create all-black frame (placeholder for corrupted/missing frames)
                    // Use dimensions that match upscaling mode
                    int placeholderWidth = m_enable2x ? 360 : 720;
                    int placeholderHeight = m_enable2x ? 640 : 1280;
                    size_t placeholderSize = (placeholderWidth * placeholderHeight) / 8;

                    FrameData placeholder;
                    placeholder.data = std::shared_ptr<uint8_t[]>(new uint8_t[placeholderSize]);
                    std::memset(placeholder.data.get(), 0x00, placeholderSize);  // All black
                    placeholder.width = placeholderWidth;
                    placeholder.height = placeholderHeight;
                    placeholder.dataSize = placeholderSize;

                    {
                        std::lock_guard<std::mutex> lock(m_cacheMutex);
                        m_cache[frameIndex] = std::move(placeholder);
                    }
                }
            }
        }

        // If we didn't load anything, sleep a bit to avoid busy-waiting
        if (!didWork) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    std::cout << "Preloader thread exiting" << std::endl;
}

std::vector<std::string> ImageScaler::getImageFiles(const std::string &directory)
{
    std::vector<std::string> files;

    try {
        if (!fs::exists(directory) || !fs::is_directory(directory)) {
            std::cerr << "Error: Directory does not exist: " << directory << std::endl;
            return files;
        }

        // Collect all .raw and .png image files
        for (const auto &entry : fs::directory_iterator(directory)) {
            if (!entry.is_regular_file()) {
                continue;
            }

            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

            if (ext == ".raw" || ext == ".png") {
                files.push_back(entry.path().string());
            }
        }

        // Sort files alphabetically
        std::sort(files.begin(), files.end());

    } catch (const std::exception &e) {
        std::cerr << "Error reading directory: " << e.what() << std::endl;
    }

    return files;
}
