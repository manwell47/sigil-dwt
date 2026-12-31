#pragma once

#include <vector>
#include <atomic>
#include <array>

namespace steganography
{

/**
 * @class LockFreeBridge
 * @brief Lock-free triple buffer that hands the mask over to the audio thread.
 *
 * One writer at a time and a SINGLE reader, the audio thread. Each side owns one buffer; the
 * third one is in transit. Its index and whether it holds unread data live in the same atomic,
 * so that the reader can never take back a buffer it has already returned.
 */
class LockFreeBridge
{
public:
    /** Allocates the buffers. Must be called BEFORE audio starts. */
    void allocate(size_t bufferSize)
    {
        for (auto& buf : buffers)
            buf.assign(bufferSize, 0.0f);
    }

    /** Buffer to fill before calling swapWriteBuffer(). (Writer) */
    std::vector<float>& getWriteBuffer()
    {
        return buffers[(size_t)writeIndex];
    }

    /** Publishes the write buffer, replacing the previous one if it was still unread. (Writer) */
    void swapWriteBuffer()
    {
        writeIndex = transit.exchange(writeIndex | unread, std::memory_order_acq_rel) & indexMask;
    }

    /** Latest published buffer. Valid until the next call. (Audio thread) */
    const std::vector<float>& getReadBuffer()
    {
        // Only the reader clears the flag: if it is set here, it still is in the exchange.
        if ((transit.load(std::memory_order_relaxed) & unread) != 0)
            readIndex = transit.exchange(readIndex, std::memory_order_acq_rel) & indexMask;

        return buffers[(size_t)readIndex];
    }

private:
    static constexpr int indexMask = 3, unread = 4;

    std::array<std::vector<float>, 3> buffers;
    int readIndex = 0;  // Reader only
    int writeIndex = 1; // Writer only
    std::atomic<int> transit { 2 }; // Index (bits 0-1) and unread flag (bit 2)
};

} // namespace steganography
