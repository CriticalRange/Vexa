// The guest half of FEX's GL translator, compiled for ARM64: desktop OpenGL for native Wine. Without
// an emulator in between it calls the host half (libGL-host.so) directly.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>

namespace {
struct ExportEntry {
    const uint8_t *sha256;
    void (*function)(void *);
};
const ExportEntry *Exports() {
    static const ExportEntry *const table = [] {
        const char *path = std::getenv("VEXA_GL_HOST");
        void *library = path ? dlopen(path, RTLD_NOW | RTLD_LOCAL) : nullptr;
        const auto exports = library ? reinterpret_cast<const ExportEntry *(*)()>(dlsym(library, "fexthunks_exports_libGL")) : nullptr;
        const ExportEntry *found = exports ? exports() : nullptr;
        if (!found) std::fprintf(stderr, "[VEXA][GL] no translator at %s: %s\n", path ? path : "(VEXA_GL_HOST is not set)", dlerror());
        return found;
    }();
    return table;
}
void Missing(void *) {}
} // namespace

/// `hash` lists 32 numbers, as in "0x1e, 0xd5, ...".
extern "C" void (*VexaNativeThunk(const char *hash))(void *) {
    uint8_t key[32]{};
    for (auto &byte : key) {
        char *end;
        byte = static_cast<uint8_t>(std::strtoul(hash, &end, 16));
        hash = *end == ',' ? end + 1 : end;
    }
    for (const auto *entry = Exports(); entry && entry->sha256; ++entry)
        if (!std::memcmp(entry->sha256, key, sizeof key)) return entry->function;
    std::fprintf(stderr, "[VEXA][GL] both halves of the translator come from different builds\n");
    return Missing;
}

#include "libGL_Guest.cpp"
