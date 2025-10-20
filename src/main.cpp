#include "framebuffer.h"
#include "image_scaler.h"

#include <iostream>
#include <iomanip>
#include <chrono>
#include <thread>
#include <csignal>
#include <atomic>
#include <cstring>

// Global flag for signal handling
std::atomic<bool> g_running(true);

void signalHandler(int signal)
{
    if (signal == SIGINT || signal == SIGTERM) {
        std::cout << "\nReceived signal, stopping playback..." << std::endl;
        g_running = false;
    }
}

void printUsage(const char *programName)
{
    std::cout << "Usage: " << programName << " [options]\n"
              << "\nOptions:\n"
              << "  -f, --fb <device>         Framebuffer device (default: /dev/fb0)\n"
              << "  -p, --path <path>         Path to frames directory (default: ./frames)\n"
              << "  -r, --fps <fps>           Frame rate (default: 30)\n"
              << "  -c, --cache <size>        Cache size in frames (default: 150)\n"
              << "  -s, --status-interval <n> Print status every N frames (default: 100)\n"
              << "  --2x                      Enable 2x upscaling for raw frames\n"
              << "  --loop                    Loop video playback (default: exit after one play)\n"
              << "  -h, --help                Show this help message\n"
              << "\nExample:\n"
              << "  " << programName << " --fb /dev/fb0 --path ./frames --fps 30 --2x --loop\n"
              << std::endl;
}

int main(int argc, char *argv[])
{
    // Default parameters
    std::string fbDevice = "/dev/fb0";
    std::string framesPath = "./frames";
    int fps = 30;
    size_t cacheSize = ImageScaler::DEFAULT_CACHE_SIZE;
    size_t statusInterval = 100;
    bool enable2x = false;
    bool loop = false;

    // Parse command line arguments
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];

        if ((arg == "-f" || arg == "--fb") && i + 1 < argc) {
            fbDevice = argv[++i];
        } else if ((arg == "-p" || arg == "--path") && i + 1 < argc) {
            framesPath = argv[++i];
        } else if ((arg == "-r" || arg == "--fps") && i + 1 < argc) {
            fps = std::atoi(argv[++i]);
        } else if ((arg == "-c" || arg == "--cache") && i + 1 < argc) {
            cacheSize = std::atoi(argv[++i]);
        } else if ((arg == "-s" || arg == "--status-interval") && i + 1 < argc) {
            statusInterval = std::atoi(argv[++i]);
        } else if (arg == "--2x") {
            enable2x = true;
        } else if (arg == "--loop") {
            loop = true;
        } else if (arg == "-h" || arg == "--help") {
            printUsage(argv[0]);
            return 0;
        } else {
            std::cerr << "Unknown argument: " << arg << std::endl;
            printUsage(argv[0]);
            return 1;
        }
    }

    // Validate parameters
    if (fps <= 0 || fps > 240) {
        std::cerr << "Invalid fps value: " << fps << " (using default: 30)" << std::endl;
        fps = 30;
    }

    if (cacheSize < 5) {
        std::cerr << "Cache size too small: " << cacheSize << " (using minimum: 5)" << std::endl;
        cacheSize = 5;
    }

    if (statusInterval < 1) {
        std::cerr << "Invalid status interval: " << statusInterval << " (using default: 100)" << std::endl;
        statusInterval = 100;
    }

    // Setup signal handlers
    std::signal(SIGINT, signalHandler);
    std::signal(SIGTERM, signalHandler);

    std::cout << "BadUStudio - Bad Apple!! for Ulanzi D200" << std::endl;
    std::cout << "Display resolution: " << Framebuffer::TARGET_WIDTH
              << "x" << Framebuffer::TARGET_HEIGHT << std::endl;
    std::cout << "Framebuffer device: " << fbDevice << std::endl;
    std::cout << "Frames path: " << framesPath << std::endl;
    std::cout << "Frame rate: " << fps << " fps" << std::endl;
    std::cout << "Cache size: " << cacheSize << " frames" << std::endl;
    std::cout << "Status interval: " << statusInterval << " frames" << std::endl;
    std::cout << "2x upscaling: " << (enable2x ? "enabled" : "disabled") << std::endl;
    std::cout << "Loop playback: " << (loop ? "enabled" : "disabled") << std::endl;
    std::cout << "Position: Top-right corner" << std::endl;

    // Initialize framebuffer
    Framebuffer fb(fbDevice);
    if (!fb.isOpen()) {
        std::cerr << "Error: Failed to open framebuffer" << std::endl;
        return 1;
    }

    // Clear framebuffer
    fb.clear();

    // Get list of image files
    auto imageFiles = ImageScaler::getImageFiles(framesPath);

    if (imageFiles.empty()) {
        std::cerr << "Error: No image files found in " << framesPath << std::endl;
        return 1;
    }

    std::cout << "Found " << imageFiles.size() << " frames" << std::endl;

    // Initialize scaler with rolling buffer
    ImageScaler scaler(cacheSize, enable2x);
    scaler.setFileList(imageFiles);

    // Calculate expected video duration
    const double totalDuration = static_cast<double>(imageFiles.size()) / fps;
    std::cout << "Expected video duration: " << static_cast<int>(totalDuration)
              << "s (" << imageFiles.size() << " frames at " << fps << " fps)" << std::endl;

    // Pre-fill cache with initial frames BEFORE starting playback
    // This ensures smooth startup with no cache misses
    scaler.preloadInitialBuffer();

    // Start background preloader thread to keep buffer filled during playback
    scaler.startPreloading();

    std::cout << "\nStarting playback (Press Ctrl+C to stop)..." << std::endl;

    // Timing variables
    const double frameTimeSeconds = 1.0 / fps;
    size_t currentFrame = 0;
    auto playbackStartTime = std::chrono::steady_clock::now();
    auto lastProgressTime = playbackStartTime;

    // Statistics tracking
    size_t framesSinceLastProgress = 0;
    size_t totalFramesRendered = 0;
    size_t totalFramesSkipped = 0;
    size_t frameSkipsSinceLastStatus = 0;
    size_t totalFramesSkippedInLastInterval = 0;
    size_t consecutiveCacheMisses = 0;
    constexpr size_t MAX_CONSECUTIVE_MISSES = 30;  // Abort after 1 second of consecutive misses

    while (g_running) {
        auto frameStartTime = std::chrono::steady_clock::now();

        // Calculate elapsed time since playback started
        auto elapsed = std::chrono::duration_cast<std::chrono::duration<double>>(
            frameStartTime - playbackStartTime
        ).count();

        // Calculate which frame we SHOULD be at based on elapsed time
        size_t targetFrame = static_cast<size_t>(elapsed / frameTimeSeconds);

        // Frame skipping logic: if we're behind schedule, skip frames
        if (targetFrame > currentFrame) {
            size_t skippedFrames = targetFrame - currentFrame;
            totalFramesSkipped += skippedFrames;
            totalFramesSkippedInLastInterval += skippedFrames;
            frameSkipsSinceLastStatus++;

            // Buffer the skip event - will be printed at next status update
            currentFrame = targetFrame;
        }

        // Check if we've reached the end
        if (currentFrame >= scaler.getFrameCount()) {
            if (loop) {
                // Loop back to beginning - reset timing
                std::cout << "\nLooping playback (Total: " << totalFramesRendered
                          << " rendered, " << totalFramesSkipped << " skipped)" << std::endl;

                // Reset to frame 0 - preloader will catch up
                currentFrame = 0;
                playbackStartTime = std::chrono::steady_clock::now();
                lastProgressTime = playbackStartTime;
                totalFramesRendered = 0;
                totalFramesSkipped = 0;
                frameSkipsSinceLastStatus = 0;
                totalFramesSkippedInLastInterval = 0;
                consecutiveCacheMisses = 0;  // Reset for new loop iteration
            } else {
                // Exit playback
                std::cout << "\nPlayback complete" << std::endl;
                break;
            }
        }

        // Get frame data (from cache or load on-demand)
        // Returns shared_ptr to prevent use-after-free if frame is evicted during rendering
        int frameWidth, frameHeight;
        auto frameData = scaler.getFrame(currentFrame, frameWidth, frameHeight);

        if (frameData != nullptr) {
            // Write to framebuffer with actual frame dimensions
            // frameData stays alive for the duration of writeFrame() even if evicted from cache
            fb.writeFrame(frameData.get(), frameWidth, frameHeight);
            totalFramesRendered++;
            consecutiveCacheMisses = 0;  // Reset on success
        } else {
            std::cerr << "Error: Failed to get frame: " << currentFrame << std::endl;
            consecutiveCacheMisses++;

            // Abort if preloader is consistently unable to keep up
            if (consecutiveCacheMisses >= MAX_CONSECUTIVE_MISSES) {
                std::cerr << "\nFATAL: " << MAX_CONSECUTIVE_MISSES << " consecutive cache misses." << std::endl;
                std::cerr << "Preloader cannot keep up with playback speed." << std::endl;
                std::cerr << "Possible causes:" << std::endl;
                std::cerr << "  - Disk I/O too slow for " << fps << " FPS" << std::endl;
                std::cerr << "  - Corrupted/missing frame files" << std::endl;
                std::cerr << "  - System overloaded" << std::endl;
                std::cerr << "Aborting playback." << std::endl;

                // Stop preloader and exit with error code
                scaler.stopPreloading();
                fb.clear();
                return 1;
            }
        }

        // Move to next frame
        currentFrame++;
        framesSinceLastProgress++;

        // Calculate when next frame should be displayed
        auto nextFrameTime = playbackStartTime +
            std::chrono::duration<double>(currentFrame * frameTimeSeconds);

        // Sleep until next frame time
        auto now = std::chrono::steady_clock::now();
        if (nextFrameTime > now) {
            std::this_thread::sleep_until(nextFrameTime);
        }
        // Note: If we're behind, we don't sleep and continue immediately to catch up

        // Print detailed progress at configured interval
        if (currentFrame % statusInterval == 0) {
            // Print buffered frame skip warnings first
            if (frameSkipsSinceLastStatus > 0) {
                std::cout << "WARNING: Skipped " << totalFramesSkippedInLastInterval
                          << " frame(s) in " << frameSkipsSinceLastStatus
                          << " skip event(s) since last status" << std::endl;
                frameSkipsSinceLastStatus = 0;
                totalFramesSkippedInLastInterval = 0;
            }

            auto frameTime = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - frameStartTime
            ).count();

            // Calculate actual FPS (rendered frames only)
            auto timeSinceLastProgress = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - lastProgressTime
            ).count();
            double actualFPS = (framesSinceLastProgress * 1000.0) / timeSinceLastProgress;

            // Calculate time drift (recalculate elapsed time for accurate drift measurement)
            auto currentElapsed = std::chrono::duration_cast<std::chrono::duration<double>>(
                std::chrono::steady_clock::now() - playbackStartTime
            ).count();
            double expectedTime = currentFrame * frameTimeSeconds;
            int driftMs = static_cast<int>((currentElapsed - expectedTime) * 1000);

            // Calculate progress percentage
            double progress = (static_cast<double>(currentFrame) / scaler.getFrameCount()) * 100.0;

            // Calculate current video position in seconds
            int currentTimeSec = static_cast<int>(currentFrame * frameTimeSeconds);
            int totalTimeSec = static_cast<int>(totalDuration);

            // Get current cache statistics
            size_t cachedFrames = scaler.getCachedFrameCount();

            // Format with padding for alignment (assumes: 3-digit seconds, 4-digit frames, 2-digit render/fps/drift, 1-digit skipped)
            std::cout << "[" << std::setw(3) << currentTimeSec << "s / " << std::setw(3) << totalTimeSec << "s] "
                      << "Frame " << std::setw(4) << currentFrame << "/" << std::setw(4) << scaler.getFrameCount()
                      << " (" << std::setw(3) << static_cast<int>(progress) << "%)"
                      << " | Render: " << std::setw(2) << frameTime << "ms"
                      << " | FPS: " << std::setw(2) << static_cast<int>(actualFPS)
                      << " | Drift: " << (driftMs >= 0 ? "+" : "") << std::setw(3) << driftMs << "ms"
                      << " | Buffered: " << std::setw(3) << cachedFrames
                      << " | Skipped: " << totalFramesSkipped << std::endl;

            lastProgressTime = std::chrono::steady_clock::now();
            framesSinceLastProgress = 0;
        }
    }

    // Stop background preloader
    scaler.stopPreloading();

    // Final statistics
    auto totalElapsed = std::chrono::duration_cast<std::chrono::duration<double>>(
        std::chrono::steady_clock::now() - playbackStartTime
    ).count();

    std::cout << "\n━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━" << std::endl;
    std::cout << "Playback Statistics:" << std::endl;
    std::cout << "  Total frames rendered: " << totalFramesRendered << std::endl;
    std::cout << "  Total frames skipped:  " << totalFramesSkipped << std::endl;
    std::cout << "  Playback time:         " << static_cast<int>(totalElapsed) << "s" << std::endl;
    std::cout << "  Expected time:         " << static_cast<int>(totalDuration) << "s" << std::endl;
    if (!loop) {
        int timeDrift = static_cast<int>((totalElapsed - totalDuration) * 1000);
        std::cout << "  Time drift:            " << (timeDrift >= 0 ? "+" : "") << timeDrift << "ms" << std::endl;
    }
    std::cout << "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━" << std::endl;

    // Clear framebuffer on exit
    fb.clear();

    return 0;
}
