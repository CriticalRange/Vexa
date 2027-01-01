// Mali's command pools remember the format of a render target by the VkImageView handle, and only
// vkResetCommandPool with VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT makes them forget. A view that
// gets the handle of a destroyed one of another format is then drawn in the old format. Each view
// remembered costs the pool some 45 KB, so never using a handle again is no way out either.
//
// The handle is the address of the driver's view object. Giving the driver the memory for it, and using
// that memory again only for views of the same format, keeps what the pools remember true, whichever
// way their command buffers are reset, and without work for any command.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <new>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

namespace vexa {

class ViewHandles {
public:
    // For vkCreateImageView. Valid for the life of the process.
    const VkAllocationCallbacks *For(VkFormat format) {
        std::lock_guard lock(mutex_);
        auto [found, added] = formats_.try_emplace(format);
        if (added) {
            found->second.owner = this;
            found->second.callbacks = {&found->second, Allocate, Reallocate, Free, nullptr, nullptr};
        }
        return &found->second.callbacks;
    }
    // For vkDestroyImageView: each block knows its format.
    const VkAllocationCallbacks *Any() { return For(VK_FORMAT_UNDEFINED); }

private:
    struct Format {
        ViewHandles *owner = nullptr;
        VkAllocationCallbacks callbacks{};
        std::map<size_t, std::vector<void *>> unused; // by size
    };
    struct alignas(64) Header {
        Format *format;
        size_t size;
    };

    static void *VKAPI_CALL Allocate(void *data, size_t size, size_t alignment, VkSystemAllocationScope) {
        auto &format = *static_cast<Format *>(data);
        if (!size || alignment > alignof(Header)) return nullptr;
        size = (size + alignof(Header) - 1) & ~(alignof(Header) - 1);
        {
            std::lock_guard lock(format.owner->mutex_);
            auto &unused = format.unused[size];
            if (!unused.empty()) {
                void *memory = unused.back();
                unused.pop_back();
                return memory;
            }
        }
        void *memory = nullptr;
        if (posix_memalign(&memory, alignof(Header), sizeof(Header) + size)) return nullptr;
        return new (memory) Header{&format, size} + 1;
    }
    static void VKAPI_CALL Free(void *, void *memory) {
        if (!memory) return;
        const Header &header = static_cast<Header *>(memory)[-1];
        std::lock_guard lock(header.format->owner->mutex_);
        header.format->unused[header.size].push_back(memory);
    }
    static void *VKAPI_CALL Reallocate(void *data, void *old, size_t size, size_t alignment, VkSystemAllocationScope scope) {
        void *memory = size ? Allocate(data, size, alignment, scope) : nullptr;
        if (old && memory) std::memcpy(memory, old, std::min(size, static_cast<Header *>(old)[-1].size));
        if (memory || !size) Free(data, old);
        return memory;
    }

    std::mutex mutex_;
    std::unordered_map<uint32_t, Format> formats_; // its elements never move
};

} // namespace vexa
