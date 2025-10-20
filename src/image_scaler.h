#ifndef IMAGE_SCALER_H
#define IMAGE_SCALER_H

#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <map>
#include <thread>
#include <mutex>
#include <atomic>
#include <condition_variable>

// Structure to hold 1-bit frame data with dimensions
struct FrameData {
    std::shared_ptr<uint8_t[]> data;  // Packed 1-bit data (shared to prevent use-after-free)
    int width;
    int height;
    size_t dataSize;  // Size in bytes of packed data
};

class ImageScaler {
public:
    static constexpr size_t DEFAULT_CACHE_SIZE = 60;  // 2 seconds at 30 FPS
    static constexpr int TARGET_WIDTH = 720;
    static constexpr int TARGET_HEIGHT = 1280;

    ImageScaler(size_t cacheSize = DEFAULT_CACHE_SIZE, bool enable2x = false);
    ~ImageScaler();

    // Initialize with file list (does not pre-load, uses rolling buffer)
    void setFileList(const std::vector<std::string> &filenames);

    // Get frame data for specific index (CACHE ONLY - does not load)
    // Returns shared_ptr to 1-bit packed frame data, and sets width/height via out parameters
    // Returns nullptr if frame is not in cache (preloader fell behind)
    // Thread-safe: can be called from playback thread while preloader runs
    // Uses shared_ptr to prevent use-after-free if frame is evicted during rendering
    std::shared_ptr<uint8_t[]> getFrame(size_t index, int& width, int& height);

    // Pre-fill cache with initial frames before playback starts
    // Loads frames [0, min(cacheSize, frameCount))
    // Should be called BEFORE starting playback
    void preloadInitialBuffer();

    // Start background preloading thread
    void startPreloading();

    // Stop background preloading thread
    void stopPreloading();

    // Get total number of frames
    size_t getFrameCount() const { return m_filenames.size(); }

    // Get current number of frames in cache (thread-safe)
    size_t getCachedFrameCount() const;

    // Get list of .raw and .png image files from directory
    static std::vector<std::string> getImageFiles(const std::string &directory);

private:
    // Load image file (detects .raw vs .png automatically)
    FrameData loadImage(const std::string &filename);

    // Load a single 1-bit raw image file
    FrameData loadRawImage(const std::string &filename);

    // Load PNG and convert to 1-bit packed format
    FrameData loadPngImage(const std::string &filename);

    // Upscale 1-bit packed data by 2x (nearest-neighbor)
    FrameData upscale2x(const uint8_t* srcData, int srcWidth, int srcHeight);

    // Rolling cache management (must be called with m_cacheMutex held)
    void evictOldFrames(size_t currentIndex);

    // Background preloading thread function
    void preloadThreadFunc();

    // File list
    std::vector<std::string> m_filenames;

    // Rolling cache: maps frame index -> frame data with dimensions
    std::map<size_t, FrameData> m_cache;

    // Cache configuration
    size_t m_cacheSize;
    bool m_enable2x;

    // Thread synchronization
    mutable std::mutex m_cacheMutex;   // Protects m_cache (mutable for const methods)
    std::thread m_preloadThread;       // Background preloader thread
    std::atomic<bool> m_preloadRunning; // Control flag for preloader
    std::atomic<size_t> m_currentFrame; // Current playback position
    std::condition_variable m_preloadCV; // For signaling preloader
};

#endif // IMAGE_SCALER_H
