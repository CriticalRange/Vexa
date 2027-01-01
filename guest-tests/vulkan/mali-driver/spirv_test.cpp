// For spirv_test.py: rewrites a module as the library does. Exit code 1: left as it is.
#include <cstdio>
#include "../../../app/src/main/cpp/protonvexa/spirv_geometry.h"

int main(int argc, char **argv) {
    std::vector<uint32_t> in(1 << 16), out;
    FILE *file = argc == 3 ? std::fopen(argv[1], "rb") : nullptr;
    if (!file) return 2;
    in.resize(std::fread(in.data(), 4, in.size(), file));
    std::fclose(file);
    if (!vexa::FixGeometryPosition(in.data(), in.size(), out)) return 1;
    // Modules cut off anywhere must not be read past their end.
    for (size_t size = 0; size < in.size(); ++size) {
        const std::vector<uint32_t> cut(in.begin(), in.begin() + size);
        std::vector<uint32_t> ignored;
        vexa::FixGeometryPosition(cut.data(), cut.size(), ignored);
    }
    file = std::fopen(argv[2], "wb");
    std::fwrite(out.data(), 4, out.size(), file);
    std::fclose(file);
    return 0;
}
