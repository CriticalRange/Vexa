// Mali crashes creating a pipeline whose geometry shader declares the position input as an array of
// vectors, which DXC and several translators do. This declares it the way GLSL does, as an array of
// blocks (gl_in[]), and adjusts its uses. A module with any use not known here stays as it is.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <utility>
#include <vector>

namespace vexa {

// Returns whether "fixed" was filled with a changed module.
inline bool FixGeometryPosition(const uint32_t *words, size_t count, std::vector<uint32_t> &fixed) {
    enum : uint32_t {
        EntryPoint = 15, Capability = 17, TypeInt = 21, TypeVector = 23, TypeArray = 28, TypeStruct = 30, TypePointer = 32, Constant = 43,
        FunctionCall = 57, Variable = 59, ImageTexelPointer = 60, Load = 61, Store = 62, CopyMemory = 63, CopyMemorySized = 64,
        AccessChain = 65, InBoundsAccessChain = 66, PtrAccessChain = 67, ArrayLength = 68, InBoundsPtrAccessChain = 70, Decorate = 71,
        MemberDecorate = 72, GroupDecorate = 74, CompositeConstruct = 80, CopyObject = 83, Select = 169, Phi = 245, ReturnValue = 254,
        DecorateId = 332, PtrEqual = 401, PtrNotEqual = 402, PtrDiff = 403,
    };
    enum : uint32_t { Geometry = 3, Input = 1, Block = 2, BuiltIn = 11, Position = 0 };

    if (!words || count < 5 || words[0] != 0x07230203) return false;
    const uint32_t bound = words[3];
    const auto length = [&](size_t i) { return words[i] >> 16; };
    const auto op = [&](size_t i) { return words[i] & 0xffff; };
    const auto whole = [&](size_t i) { return length(i) && length(i) <= count - i; };

    // Entry points come right after the capabilities, so other shaders leave here.
    bool geometry = false;
    size_t start = 5;
    for (; start < count; start += length(start)) {
        if (!whole(start)) return false;
        if (op(start) > EntryPoint && op(start) != Capability) break;
        if (op(start) != EntryPoint) continue;
        if (length(start) < 4 || words[start + 1] != Geometry) return false;
        geometry = true;
    }
    if (!geometry || bound > 1u << 22) return false;

    // Where the types, constants and variables are defined.
    std::vector<size_t> made(bound);
    std::vector<size_t> positions;
    for (size_t i = start; i < count; i += length(i)) {
        if (!whole(i)) return false;
        switch (op(i)) {
        case Decorate:
            if (length(i) == 4 && words[i + 2] == BuiltIn && words[i + 3] == Position) positions.push_back(i);
            break;
        case TypeInt: case TypeVector: case TypeArray: case TypePointer:
            if (length(i) >= 4 && words[i + 1] < bound) made[words[i + 1]] = i;
            break;
        case Constant: case Variable:
            if (length(i) >= 4 && words[i + 2] < bound) made[words[i + 2]] = i;
            break;
        }
    }
    const auto find = [&](uint32_t id, uint32_t wanted) -> const uint32_t * {
        return id < bound && made[id] && op(made[id]) == wanted ? words + made[id] : nullptr;
    };

    uint32_t variable = 0, vector = 0, size = 0;
    for (const size_t i : positions) {
        const uint32_t *candidate = find(words[i + 1], Variable);
        if (!candidate || candidate[3] != Input) continue;
        const uint32_t *pointer = find(candidate[1], TypePointer);
        const uint32_t *array = pointer ? find(pointer[3], TypeArray) : nullptr;
        if (!array) continue;
        if (variable || (candidate[0] >> 16) != 4) return false;
        variable = words[i + 1];
        vector = array[2];
        size = array[3];
    }
    if (!variable) return false;
    const uint32_t *amount = find(size, Constant);
    const uint32_t *integer = amount ? find(amount[1], TypeInt) : nullptr;
    if (!integer || integer[2] != 32 || !find(vector, TypeVector) || !amount[3] || amount[3] > 6) return false;
    const uint32_t vertices = amount[3];

    bool loaded = false;
    uint32_t vectorPointer = 0;
    for (size_t i = start; i < count; i += length(i)) {
        const uint32_t size = length(i);
        switch (op(i)) {
        case TypePointer:
            if (size == 4 && words[i + 2] == Input && words[i + 3] == vector) vectorPointer = words[i + 1];
            break;
        case Decorate:
            if (size >= 3 && words[i + 1] == variable && words[i + 2] != BuiltIn) return false;
            break;
        case Load:
            if (size >= 4 && words[i + 3] == variable) loaded = true;
            break;
        case AccessChain: case InBoundsAccessChain:
            if (size == 4 && words[i + 3] == variable) return false;
            break;
        case GroupDecorate: case DecorateId: case FunctionCall: case ImageTexelPointer: case Store: case CopyMemory: case CopyMemorySized:
        case PtrAccessChain: case InBoundsPtrAccessChain: case ArrayLength: case CopyObject: case Select: case Phi: case ReturnValue:
        case PtrEqual: case PtrNotEqual: case PtrDiff:
            for (uint32_t k = 1; k < size; ++k)
                if (words[i + k] == variable) return false;
            break;
        }
    }

    uint32_t next = bound;
    const uint32_t block = next++, blocks = next++, pointer = next++, zero = next++;
    const bool makePointer = loaded && !vectorPointer;
    if (makePointer) vectorPointer = next++;
    std::vector<uint32_t> index(loaded ? vertices : 0);
    for (auto &id : index) id = next++;

    std::vector<uint32_t> out;
    out.reserve(count + 256);
    out.assign(words, words + start);
    const auto add = [&](uint32_t code, std::initializer_list<uint32_t> operands) {
        out.push_back(static_cast<uint32_t>(operands.size() + 1) << 16 | code);
        out.insert(out.end(), operands);
    };
    for (size_t i = start; i < count; i += length(i)) {
        const uint32_t *word = words + i;
        const uint32_t code = op(i), total = length(i);
        if (code == Decorate && word[1] == variable) {
            add(Decorate, {block, Block});
            add(MemberDecorate, {block, 0, BuiltIn, Position});
        } else if (code == Variable && word[2] == variable) {
            add(TypeStruct, {block, vector});
            add(TypeArray, {blocks, block, size});
            add(TypePointer, {pointer, Input, blocks});
            add(Constant, {integer[1], zero, 0});
            if (makePointer) add(TypePointer, {vectorPointer, Input, vector});
            for (uint32_t k = 0; k < index.size(); ++k) add(Constant, {integer[1], index[k], k});
            add(Variable, {pointer, variable, Input});
        } else if ((code == AccessChain || code == InBoundsAccessChain) && total > 4 && word[3] == variable) {
            out.push_back((total + 1) << 16 | code);
            out.insert(out.end(), word + 1, word + 5);
            out.push_back(zero);
            out.insert(out.end(), word + 5, word + total);
        } else if (code == Load && total >= 4 && word[3] == variable) {
            std::vector<uint32_t> parts;
            for (const uint32_t vertex : index) {
                const uint32_t place = next++, value = next++;
                add(AccessChain, {vectorPointer, place, variable, vertex, zero});
                add(Load, {vector, value, place});
                parts.push_back(value);
            }
            out.push_back((3 + vertices) << 16 | CompositeConstruct);
            out.insert(out.end(), {word[1], word[2]});
            out.insert(out.end(), parts.begin(), parts.end());
        } else {
            out.insert(out.end(), word, word + total);
        }
    }
    out[3] = next;
    fixed = std::move(out);
    return true;
}

} // namespace vexa
