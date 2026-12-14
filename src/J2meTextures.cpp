#include "J2meTextures.h"
#include "EditorViewport.h"
#include "j2me_host.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>

namespace oeedit {
namespace {

using Bytes = std::vector<uint8_t>;
constexpr std::size_t ResourceLimit = 16 * 1024 * 1024;
constexpr std::string_view WallPrefix = "textures/oe2/wall_";
constexpr std::string_view FlatPrefix = "textures/oe2/flat_";
constexpr char ModFlats[] = "oe-flats.bin";

struct TextureId {
    std::string_view prefix;
    unsigned logical;
};

struct ArchiveMember {
    std::string name;
    Bytes data;
};

struct PageRange {
    std::size_t begin;
    std::size_t end;
};

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

uint32_t Word(const Bytes& bytes, std::size_t offset, std::size_t count) {
    Require(offset <= bytes.size() && count <= bytes.size() - offset, "Truncated J2ME texture data.");
    uint32_t value = 0;
    for (std::size_t i = 0; i < count; ++i) value |= uint32_t(bytes[offset + i]) << (8 * i);
    return value;
}

void PutWord(Bytes& bytes, std::size_t offset, unsigned value, unsigned width) {
    Require(offset <= bytes.size() && width <= bytes.size() - offset, "Truncated J2ME texture data.");
    for (unsigned i = 0; i < width; ++i) bytes[offset + i] = uint8_t(value >> (8 * i));
}

void AppendWord(Bytes& bytes, unsigned value, unsigned width) {
    const auto offset = bytes.size();
    bytes.resize(offset + width);
    PutWord(bytes, offset, value, width);
}

void ValidateImage(const Image& source) {
    Require(source.width > 0 && source.height > 0 && source.rgba.size() % 4 == 0 &&
            source.rgba.size() / 4 / source.height == std::size_t(source.width) &&
            source.rgba.size() / 4 % source.height == 0, "Invalid RGBA texture image.");
}

TextureId ParseMaterial(std::string_view material) {
    for (auto prefix : {WallPrefix, FlatPrefix}) {
        if (material.substr(0, prefix.size()) != prefix) continue;
        const auto suffix = material.substr(prefix.size());
        unsigned logical = 0;
        const auto last = suffix.data() + suffix.size();
        const auto parsed = std::from_chars(suffix.data(), last, logical);
        if (parsed.ec == std::errc{} && parsed.ptr == last && logical < 256) return {prefix, logical};
    }
    throw std::runtime_error("Select a wall or a textured floor or ceiling from the JAR.");
}

Bytes ReadEntry(const std::string& name) {
    Bytes bytes;
    if (!J2meReadRawEntry(name.c_str(), bytes, ResourceLimit)) {
        const auto* error = J2meGetLastError();
        throw std::runtime_error(error ? error : "Cannot read the J2ME texture resource.");
    }
    return bytes;
}

ArchiveMember BrewMember(const std::string& name, unsigned id) {
    const auto numeric = std::to_string(id);
    for (const auto& candidate : {name, numeric + "_" + name, numeric + ".bin"}) {
        Bytes bytes;
        if (!J2meReadRawEntry(candidate.c_str(), bytes, ResourceLimit)) continue;
        if (bytes.size() >= 2 && Word(bytes, 0, 2) == 0x8b1f) {
            Require(bytes.size() >= 18, "Truncated gzip texture resource.");
            const auto decodedSize = Word(bytes, bytes.size() - 4, 4);
            Require(decodedSize && decodedSize <= ResourceLimit, "Invalid gzip texture resource size.");
            void* buffer = nullptr;
            const int decoded = J2meReadFile(candidate.c_str(), &buffer);
            const std::unique_ptr<uint8_t[]> data(static_cast<uint8_t*>(buffer));
            Require(decoded > 0 && static_cast<unsigned>(decoded) == decodedSize && data,
                    "Cannot unpack the gzip texture resource.");
            bytes.assign(data.get(), data.get() + decodedSize);
        }
        return {candidate, std::move(bytes)};
    }
    throw std::runtime_error("The JAR is missing the texture resource " + name + ".");
}

const uint8_t* Sample(const Image& source, int x, int y, int edge) {
    const auto sx = (std::size_t(2 * x + 1) * source.width) / (2 * edge);
    const auto sy = (std::size_t(2 * y + 1) * source.height) / (2 * edge);
    return source.rgba.data() + 4 * (sy * source.width + sx);
}

uint16_t ToRgb565(const uint8_t* rgb) {
    const unsigned r = (rgb[0] * 31u + 127u) / 255u;
    const unsigned g = (rgb[1] * 63u + 127u) / 255u;
    const unsigned b = (rgb[2] * 31u + 127u) / 255u;
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

using Rgb = std::array<int, 3>;

Rgb FromRgb565(uint16_t color) {
    return {((color >> 11) & 31) * 255 / 31, ((color >> 5) & 63) * 255 / 63, (color & 31) * 255 / 31};
}

uint8_t NearestIndex(const uint8_t* rgb, const std::vector<Rgb>& palette) {
    unsigned best = 0;
    int distance = 3 * 256 * 256;
    for (unsigned i = 0; i < palette.size(); ++i) {
        const auto& color = palette[i];
        const int dr = int(rgb[0]) - color[0], dg = int(rgb[1]) - color[1], db = int(rgb[2]) - color[2];
        const int error = dr * dr + dg * dg + db * db;
        if (error < distance) {
            distance = error;
            best = i;
            if (!error) break;
        }
    }
    return static_cast<uint8_t>(best);
}

struct MappingLayout {
    std::size_t records;
    unsigned recordCount;
    std::size_t wordSize;
    std::size_t remaps;
    unsigned remapCount;
};

struct TextureBinding {
    unsigned page;
    unsigned palette;
    std::vector<std::string> aliases;
};

TextureBinding FindBinding(const TextureId& texture, const Bytes& mappings, MappingLayout table) {
    Require(table.records <= mappings.size() &&
            table.recordCount <= (mappings.size() - table.records) / (2 * table.wordSize) &&
            table.remaps <= mappings.size() && table.remapCount <= 256 &&
            table.remapCount <= (mappings.size() - table.remaps) / 2,
            "Invalid J2ME texture mappings.");
    Require(texture.logical < table.remapCount, "The selected texture has no J2ME material mapping.");
    const auto record = Word(mappings, table.remaps + texture.logical * 2, 2);
    Require(record < table.recordCount, "The selected texture has no J2ME material mapping.");
    const auto offset = table.records + record * 2 * table.wordSize;
    TextureBinding binding{Word(mappings, offset, table.wordSize),
                           Word(mappings, offset + table.wordSize, table.wordSize), {}};
    for (unsigned id = 0; id < table.remapCount; ++id) {
        if (id == texture.logical) continue;
        const auto item = Word(mappings, table.remaps + id * 2, 2);
        if (item >= table.recordCount) continue;
        const auto page = Word(mappings, table.records + item * 2 * table.wordSize, table.wordSize);
        if (page == binding.page) binding.aliases.push_back(std::string(texture.prefix) + std::to_string(id));
    }
    return binding;
}

J2meTextureEdit EncodeIndexed(ArchiveMember asset, PageRange page, int edge, bool packed,
                             const Image& source, const std::vector<Rgb>& palette,
                             std::vector<std::string> aliases) {
    const auto pixels = std::size_t(edge) * edge;
    const auto encodedSize = packed ? (pixels + 1) / 2 : pixels;
    Require(page.begin < page.end && page.end <= asset.data.size() &&
            encodedSize < page.end - page.begin, "The selected J2ME texture page is truncated.");

    auto* texels = asset.data.data() + page.begin + 1;
    for (int x = 0; x < edge; ++x) for (int y = 0; y < edge; ++y) {
        const auto index = NearestIndex(Sample(source, x, y, edge), palette);
        const auto pixel = x * edge + y;
        if (packed) {
            const auto shift = 4 * (pixel & 1);
            auto& pair = texels[pixel / 2];
            pair = static_cast<uint8_t>((pair & ~(15 << shift)) | (index << shift));
        } else {
            texels[pixel] = index;
        }
    }
    J2meTextureEdit result;
    result.entries.emplace(std::move(asset.name), std::move(asset.data));
    result.affectedMaterials = std::move(aliases);
    result.width = result.height = edge;
    return result;
}

J2meTextureEdit RetailWall(const TextureId& texture, const Image& source, const Bytes& index) {
    const auto mappings = ReadEntry("mappings.bin");
    const auto palettes = ReadEntry("palettes.bin");
    const unsigned wordSize = J2meIsOe1Archive() ? 4 : 2;
    const auto walls = Word(mappings, 0, wordSize), sprites = Word(mappings, wordSize, wordSize);
    const auto remaps = Word(mappings, 2 * wordSize, wordSize);
    Require(walls <= 256 && sprites <= 4096, "Invalid retail J2ME mapping counts.");
    const unsigned headerSize = 4 * wordSize;
    auto binding = FindBinding(texture, mappings,
        {headerSize, walls, wordSize, headerSize + 2 * wordSize * (walls + sprites), remaps});

    const auto paletteCount = Word(palettes, 0, 2);
    Require(binding.palette < paletteCount && 2 + 32 * std::size_t(paletteCount) <= palettes.size(),
            "Invalid retail J2ME wall palette.");
    std::vector<Rgb> colors;
    colors.reserve(16);
    for (unsigned i = 0; i < 16; ++i)
        colors.push_back(FromRgb565(static_cast<uint16_t>(Word(palettes, 2 + 32 * binding.palette + 2 * i, 2))));

    const auto pageCount = Word(index, 0, 2);
    Require(pageCount <= 256 && binding.page < pageCount && (index.size() - 2) % 3 == 0,
            "Invalid retail J2ME wall texture index.");
    unsigned targetBank = 255;
    PageRange page{};
    unsigned number = 0;
    for (std::size_t at = 2; at < index.size(); at += 3) {
        const auto bank = index[at];
        if (bank == 255) continue;
        Require(bank < 128 && at + 5 < index.size() && (index[at + 3] == bank || index[at + 3] == 255),
                "Invalid retail J2ME wall bank boundary.");
        if (number == binding.page) {
            targetBank = bank;
            page = {Word(index, at + 1, 2), Word(index, at + 4, 2)};
        }
        ++number;
    }
    Require(number == pageCount && targetBank != 255, "Invalid retail J2ME wall texture index.");
    auto name = "wtexels" + std::to_string(targetBank) + ".bin";
    ArchiveMember file{name, ReadEntry(name)};
    Require(page.begin < file.data.size() && file.data[page.begin] == 4,
            "The retail J2ME wall does not use the expected 4-bit texture format.");
    return EncodeIndexed(std::move(file), page, 64, true, source, colors, std::move(binding.aliases));
}

J2meTextureEdit BrewTexture(const TextureId& texture, const Image& source) {
    const bool flat = texture.prefix == FlatPrefix;
    const auto mappings = BrewMember("mappings.bin", 1004);
    const auto walls = Word(mappings.data, 0, 4), flats = Word(mappings.data, 4, 4);
    const auto sprites = Word(mappings.data, 8, 4), wallRemaps = Word(mappings.data, 12, 4);
    const auto flatRemaps = Word(mappings.data, 16, 4);
    Require(walls <= 4096 && flats <= 4096 && sprites <= 4096 && wallRemaps <= 256,
            "Invalid OE2 texture mapping counts.");
    const std::size_t remapBase = 24 + 8 * (walls + flats + sprites);
    const MappingLayout table{24 + (flat ? 8 * walls : 0), flat ? flats : walls, 4,
                              remapBase + (flat ? 2 * wallRemaps : 0), flat ? flatRemaps : wallRemaps};
    auto binding = FindBinding(texture, mappings.data, table);

    auto sheet = BrewMember(flat ? "ftexels.bin" : "wtexels.bin", flat ? 1008 : 1007);
    const auto count = Word(sheet.data, 0, 4);
    Require(count && count <= 512 && binding.page < count && 4 + count * 4 <= sheet.data.size(),
            "Invalid OE2 texture sheet table.");
    const unsigned slot = binding.page;
    const PageRange page{std::size_t(Word(sheet.data, 4 + 4 * slot, 4)) + 4,
                        slot + 1 < count ? std::size_t(Word(sheet.data, 8 + 4 * slot, 4)) + 4 : sheet.data.size()};
    Require(4 + count * 4 <= page.begin && page.begin < page.end && page.end <= sheet.data.size(),
            "Invalid OE2 texture sheet bounds.");
    const auto mode = sheet.data[page.begin];
    Require(mode == 4 || mode == 8, "Unknown OE2 texture index format.");

    const auto palettes = BrewMember("palettes.bin", 1003);
    const auto paletteCount = Word(palettes.data, 0, 2);
    Require(binding.palette < paletteCount && paletteCount <= 512, "Invalid OE2 texture palette index.");
    std::size_t position = 2;
    for (unsigned number = 0; number < binding.palette; ++number)
        position += 2 + 2 * Word(palettes.data, position, 2);
    const auto colorCount = Word(palettes.data, position, 2);
    Require(colorCount && colorCount <= 256, "Invalid OE2 texture palette size.");
    const auto capacity = mode == 4 ? 16u : 256u;
    std::vector<Rgb> colors;
    colors.reserve(capacity);
    for (unsigned i = 0; i < (std::min)(colorCount, capacity); ++i)
        colors.push_back(FromRgb565(static_cast<uint16_t>(Word(palettes.data, position + 2 + 2 * i, 2))));
    return EncodeIndexed(std::move(sheet), page, flat ? 64 : 117, mode == 4,
                         source, colors, std::move(binding.aliases));
}

J2meTextureEdit OverlayFlat(const TextureId& texture, const Image& source, Bytes atlas) {
    Require(atlas.size() >= 8 && Word(atlas, 0, 4) == 0x3146454f, "Invalid J2ME flat texture atlas.");
    const int edge = atlas[4];
    const unsigned textures = atlas[5], levels = atlas[6];
    Require((edge == 32 || edge == 64) && textures && textures <= 64 && levels && levels <= 14 && !atlas[7],
            "Invalid J2ME flat texture atlas header.");
    const auto stride = 1 + 2 * std::size_t(edge) * edge;
    const auto tiles = 8 + stride * textures;
    Require(atlas.size() == tiles + std::size_t(levels) * 2048, "Invalid J2ME flat texture atlas size.");

    std::array<bool, 256> loaded{};
    std::size_t start = 0;
    for (std::size_t at = 8; at < tiles; at += stride) {
        const auto id = atlas[at];
        Require(!loaded[id], "Duplicate J2ME flat texture.");
        loaded[id] = true;
        if (id == texture.logical) start = at + 1;
    }
    Require(start != 0, "The selected flat texture is missing from the J2ME atlas.");
    for (std::size_t at = tiles; at < atlas.size(); ++at)
        Require(loaded[atlas[at]], "Invalid J2ME flat atlas tile mapping.");

    for (int y = 0; y < edge; ++y) for (int x = 0; x < edge; ++x) {
        const auto color = ToRgb565(Sample(source, x, y, edge));
        atlas[start++] = static_cast<uint8_t>(color);
        atlas[start++] = static_cast<uint8_t>(color >> 8);
    }
    J2meTextureEdit result;
    result.entries.emplace(ModFlats, std::move(atlas));
    result.width = result.height = edge;
    return result;
}

constexpr unsigned ExpandedWallCount = 63; // The largest count with a same-width bipush for both array dimensions.

unsigned ClassWord(const Bytes& bytes, size_t at, unsigned length = 2) {
    Require(at <= bytes.size() && length <= bytes.size() - at, "Truncated Java renderer class.");
    unsigned result = 0;
    for (unsigned i = 0; i < length; ++i) result = (result << 8) | bytes[at + i];
    return result;
}

void ClassPut(Bytes& bytes, size_t at, unsigned value) {
    bytes.at(at) = uint8_t(value >> 8);
    bytes.at(at + 1) = uint8_t(value);
}

struct JavaCode {
    std::string_view name;
    size_t begin, end;
    size_t declaration;
};

struct JavaClass {
    const Bytes& bytes;
    std::vector<size_t> constants;
    std::vector<size_t> fields;
    std::vector<JavaCode> methods;
    size_t poolEnd;

    explicit JavaClass(const Bytes& data) : bytes(data), constants(ClassWord(data, 8)) {
        Require(ClassWord(data, 0, 4) == 0xcafebabe, "Invalid Java renderer class.");
        size_t at = 10;
        for (size_t index = 1; index < constants.size(); ++index) {
            constants[index] = at;
            const auto tag = ClassWord(data, at++, 1);
            switch (tag) {
            case 1: at += 2 + ClassWord(data, at); break;
            case 3: case 4: case 9: case 10: case 11: case 12: at += 4; break;
            case 5: case 6: at += 8; ++index; break;
            case 7: case 8: at += 2; break;
            default: throw std::runtime_error("Unsupported Java renderer constant pool.");
            }
        }
        poolEnd = at;
        at += 8 + 2 * ClassWord(data, at + 6);
        for (const bool method : {false, true}) {
            const auto count = ClassWord(data, at);
            at += 2;
            for (unsigned member = 0; member < count; ++member) {
                if (!method) fields.push_back(at);
                const auto declaration = at;
                const auto name = Text(ClassWord(data, at + 2));
                const auto attributes = ClassWord(data, at + 6);
                at += 8;
                for (unsigned index = 0; index < attributes; ++index) {
                    const auto attribute = Text(ClassWord(data, at));
                    const auto end = at + 6 + ClassWord(data, at + 2, 4);
                    Require(end <= data.size(), "Truncated Java renderer attribute.");
                    if (method && attribute == "Code") {
                        const auto start = at + 14;
                        const auto finish = start + ClassWord(data, at + 10, 4);
                        Require(finish <= end, "Truncated Java renderer bytecode.");
                        methods.push_back({name, start, finish, declaration});
                    }
                    at = end;
                }
            }
        }
    }

    size_t Offset(unsigned index, unsigned tag) const {
        if (!index || index >= constants.size() || !constants[index]) return 0;
        const auto at = constants[index];
        return ClassWord(bytes, at, 1) == tag ? at : 0;
    }
    std::string_view Text(unsigned index) const {
        const auto at = Offset(index, 1);
        if (!at) return {};
        const auto length = ClassWord(bytes, at + 1);
        Require(length <= bytes.size() - at - 3, "Truncated Java renderer constant.");
        return {reinterpret_cast<const char*>(bytes.data() + at + 3), length};
    }
};

// Visit real instructions so an opcode-shaped byte in a branch or operand cannot
// be mistaken for a field access. These CLDC renderers use the Java 1.1 format.
std::vector<size_t> JavaInstructions(const Bytes& bytes, const JavaCode& code) {
    std::vector<size_t> positions;
    for (auto at = code.begin; at < code.end;) {
        positions.push_back(at);
        const auto op = bytes[at];
        size_t length = 1;
        if (op == 0xaa || op == 0xab) {
            const auto aligned = code.begin + ((at - code.begin + 4) & ~size_t(3));
            const auto header = op == 0xaa ? 12u : 8u;
            const auto count = op == 0xaa ? ClassWord(bytes, aligned + 8, 4) - ClassWord(bytes, aligned + 4, 4) + 1
                                          : ClassWord(bytes, aligned + 4, 4);
            Require(aligned + header <= code.end &&
                    count <= (code.end - aligned - header) / (op == 0xaa ? 4u : 8u),
                    "Invalid switch in Java renderer.");
            length = aligned - at + header + size_t(count) * (op == 0xaa ? 4u : 8u);
        } else if (op == 0xc4) {
            length = ClassWord(bytes, at + 1, 1) == 0x84 ? 6 : 4;
        } else if (op == 0x10 || op == 0x12 || (op >= 0x15 && op <= 0x19) ||
                   (op >= 0x36 && op <= 0x3a) || op == 0xa9 || op == 0xbc) {
            length = 2;
        } else if (op == 0x11 || op == 0x13 || op == 0x14 || op == 0x84 ||
                   (op >= 0x99 && op <= 0xa8) || (op >= 0xb2 && op <= 0xb8) ||
                   op == 0xbb || op == 0xbd || op == 0xc0 || op == 0xc1 || op == 0xc6 || op == 0xc7) {
            length = 3;
        } else if (op == 0xc5) {
            length = 4;
        } else if (op == 0xb9 || op == 0xba || op == 0xc8 || op == 0xc9) {
            length = 5;
        }
        Require(length <= code.end - at, "Truncated Java renderer instruction.");
        at += length;
    }
    return positions;
}

bool HasMappingLiteral(const JavaClass& file, const JavaCode& code) {
    const auto op = file.bytes[code.begin];
    if (op != 0x12 && op != 0x13) return false;
    const auto constant = ClassWord(file.bytes, code.begin + 1, op == 0x12 ? 1 : 2);
    const auto at = file.Offset(constant, 8);
    return at && file.Text(ClassWord(file.bytes, at + 1)) == "/mappings.bin";
}

bool HasBytes(const Bytes& bytes, size_t at, size_t limit, std::initializer_list<uint8_t> sequence) {
    return at <= limit && sequence.size() <= limit - at &&
           std::equal(sequence.begin(), sequence.end(), bytes.begin() + at);
}

// OE2 stores loaded wall texel starts in the even elements of a short array.
// Use ints in the same field to keep offsets for more than eight 64x64 pages.
void WidenWallOffsets(Bytes& bytes, const JavaClass& file, unsigned field, size_t allocation) {
    const auto ownClass = ClassWord(bytes, file.poolEnd + 2);
    const auto reference = file.Offset(field, 9);
    Require(reference && ClassWord(bytes, reference + 1) == ownClass, "Unknown Java wall record field.");
    const auto nameAndType = file.Offset(ClassWord(bytes, reference + 3), 12);
    Require(nameAndType && file.Text(ClassWord(bytes, nameAndType + 3)) == "[S", "Unexpected Java wall record field type.");
    const auto fieldName = ClassWord(bytes, nameAndType + 1);
    unsigned intArray = 0;
    for (unsigned i = 1; i < file.constants.size(); ++i)
        if (file.Text(i) == "[I") { intArray = i; break; }
    constexpr std::string_view widenedName = "oeWallRecords";
    Require(intArray && file.constants.size() <= 65533, "Cannot add the Java wall record descriptor.");
    Require(std::none_of(file.fields.begin(), file.fields.end(), [&](size_t at) {
        return file.Text(ClassWord(bytes, at + 2)) == widenedName;
    }), "The Java renderer already uses the expanded wall record name.");
    const auto declaration = std::find_if(file.fields.begin(), file.fields.end(), [&](size_t at) {
        return file.Text(ClassWord(bytes, at + 2)) == file.Text(fieldName) &&
               file.Text(ClassWord(bytes, at + 4)) == "[S";
    });
    Require(declaration != file.fields.end(), "Cannot locate the Java wall record declaration.");

    unsigned loads = 0, stores = 0, guards = 0;
    for (const auto& code : file.methods) {
        const auto instructions = JavaInstructions(bytes, code);
        for (size_t i = 0; i < instructions.size(); ++i) {
            const auto at = instructions[i];
            if (HasBytes(bytes, at, code.end, {0x1a, 0x11, 0x7f, 0xff, 0xa4, 0, 8, 0x10, 101, 0xb8})) {
                // Compare the offset with itself instead of the former signed-short limit.
                bytes[at + 1] = 0x1a;
                bytes[at + 2] = bytes[at + 3] = 0;
                ++guards;
            }
            if (bytes[at] != 0xb2 || ClassWord(bytes, at + 1) != field) continue;
            const auto last = (std::min)(i + 15, instructions.size());
            size_t use = i + 1;
            for (; use < last; ++use) {
                const auto op = bytes[instructions[use]];
                if (op == 0x35 || op == 0x56) break;
                Require(op < 0x99 || op > 0xb1, "Unexpected Java wall record control flow.");
            }
            Require(use < last, "Cannot locate a Java wall record access.");
            const auto operand = instructions[use];
            if (bytes[operand] == 0x35) {
                bytes[operand] = 0x2e;
                ++loads;
            } else {
                if (bytes[instructions[use - 1]] == 0x93) bytes[instructions[use - 1]] = 0;
                bytes[operand] = 0x4f;
                ++stores;
            }
        }
    }
    Require(loads && stores && guards == 1, "Cannot verify the renderer's physical wall page limit.");
    bytes[allocation + 3] = 10; // newarray int
    const auto newName = unsigned(file.constants.size());
    ClassPut(bytes, *declaration + 2, newName);
    ClassPut(bytes, *declaration + 4, intArray);
    ClassPut(bytes, reference + 3, newName + 1);
    ClassPut(bytes, 8, newName + 2);
    // The renderer can have the same obfuscated field name for both [S and [I.
    // Give the widened field its own name as well as its own descriptor.
    Bytes descriptor{1, 0, uint8_t(widenedName.size())};
    descriptor.insert(descriptor.end(), widenedName.begin(), widenedName.end());
    descriptor.insert(descriptor.end(), {12, uint8_t(newName >> 8), uint8_t(newName),
                                         uint8_t(intArray >> 8), uint8_t(intArray)});
    bytes.insert(bytes.begin() + file.poolEnd, descriptor.begin(), descriptor.end());
}

unsigned JavaMemberRef(const JavaClass& file,unsigned tag,std::string_view owner,
                       std::string_view name,std::string_view descriptor) {
    for (unsigned index=1;index<file.constants.size();++index) {
        const auto reference=file.Offset(index,tag);
        if (!reference) continue;
        const auto type=file.Offset(ClassWord(file.bytes,reference+1),7);
        const auto pair=file.Offset(ClassWord(file.bytes,reference+3),12);
        if (type && pair && file.Text(ClassWord(file.bytes,type+1))==owner &&
            file.Text(ClassWord(file.bytes,pair+1))==name && file.Text(ClassWord(file.bytes,pair+3))==descriptor)
            return index;
    }
    return 0;
}

const JavaCode* JavaMethod(const JavaClass& file,std::string_view name,std::string_view descriptor) {
    const auto code=std::find_if(file.methods.begin(),file.methods.end(),[&](const JavaCode& method) {
        return method.name==name && file.Text(ClassWord(file.bytes,method.declaration+4))==descriptor;
    });
    return code==file.methods.end() ? nullptr : &*code;
}

struct ExtendedWallHooks {
    size_t preload{},front{},back{},levelField{},loadWallMethod{};
    uint8_t loadLine{},loadPacked{},drawLine{};
    unsigned packedField{};
    bool installed{};
};

std::optional<ExtendedWallHooks> FindExtendedWallHooks(const JavaClass& file) {
    const auto& bytes=file.bytes;
    const auto* map=JavaMethod(file,"a","()I");
    const auto* draw=JavaMethod(file,"a","(S)V");
    const auto preloadMethod=JavaMemberRef(file,10,"OEWallTextures","preload","(II)V");
    const auto frontMethod=JavaMemberRef(file,10,"OEWallTextures","front","(II)I");
    const auto backMethod=JavaMemberRef(file,10,"OEWallTextures","back","(II)I");
    if (!map || !draw) return std::nullopt;
    const auto palette=JavaMemberRef(file,9,"k","c","[S");
    const auto packed=JavaMemberRef(file,9,"k","a","[B");
    const auto loadWall=JavaMemberRef(file,10,"k","e","(I)V");
    const auto* loader=JavaMethod(file,"e","(I)V");
    const auto levelField=std::find_if(file.fields.begin(),file.fields.end(),[&](size_t at) {
        return file.Text(ClassWord(bytes,at+2))=="aw" && file.Text(ClassWord(bytes,at+4))=="I";
    });
    if (!palette || !packed || !loadWall || !loader || levelField==file.fields.end()) return std::nullopt;
    ExtendedWallHooks result{};
    result.packedField=packed;
    result.levelField=*levelField;
    result.loadWallMethod=loader->declaration;
    const auto high=[](unsigned value) {return uint8_t(value>>8);};
    const auto low=[](unsigned value) {return uint8_t(value);};
    const auto calls=[&](const JavaCode& code,unsigned method) {
        const auto instructions=JavaInstructions(bytes,code);
        return std::count_if(instructions.begin(),instructions.end(),[&](size_t at) {
            return HasBytes(bytes,at,code.end,{0xb8,high(method),low(method)});
        });
    };
    if (preloadMethod || frontMethod || backMethod) {
        if (!preloadMethod || !frontMethod || !backMethod || calls(*map,preloadMethod)!=1 ||
            calls(*draw,frontMethod)!=1 || calls(*draw,backMethod)!=1) return std::nullopt;
        result.installed=true;
        return result;
    }

    for (const auto at:JavaInstructions(bytes,*map)) {
        if (!HasBytes(bytes,at,map->end,{0xb2,high(palette),low(palette),0x15,12,0x35,
                0xb8,high(loadWall),low(loadWall),0xb2,high(palette),low(palette),0x15,11,0x35,
                0xb8,high(loadWall),low(loadWall),0xb2,high(packed),low(packed),0x15,6,0x15,10,0x91,0x54}))
            continue;
        if (result.preload) return std::nullopt;
        result.preload=at;
        result.loadLine=6;
        result.loadPacked=10;
    }
    for (const auto at:JavaInstructions(bytes,*draw)) {
        if (HasBytes(bytes,at,draw->end,{0xb2,high(palette),low(palette),0xb2,high(packed),low(packed),
                0x15,6,0x33,0x11,0,240,0x7e,0x07,0x7a,0x35,0x35})) {
            if (result.front) return std::nullopt;
            result.front=at;
        }
        if (HasBytes(bytes,at,draw->end,{0xb2,high(palette),low(palette),0xb2,high(packed),low(packed),
                0x15,6,0x33,0x10,15,0x7e,0x35,0x35})) {
            if (result.back) return std::nullopt;
            result.back=at;
        }
    }
    if (!result.preload || !result.front || !result.back) return std::nullopt;
    result.drawLine=6;
    return result;
}

std::optional<bool> ExpandWallCapacity(Bytes& data, bool oe1) {
    const JavaClass file(data);
    const auto loader = std::find_if(file.methods.begin(), file.methods.end(), [&](const JavaCode& code) {
        return code.begin < code.end && HasMappingLiteral(file, code);
    });
    if (loader == file.methods.end()) return std::nullopt;
    const auto initialization = std::find_if(file.methods.begin(), file.methods.end(),
        [](const JavaCode& code) { return code.name == "<clinit>"; });
    Require(initialization != file.methods.end(), "The Java renderer has no static initialization.");
    size_t guard = 0;
    unsigned capacity = 0;
    for (const auto at : JavaInstructions(data, *loader)) {
        const auto old = oe1 ? 40 : 41;
        if (!HasBytes(data, at, loader->end, {0x1b, 0x10})) continue;
        const auto current = data.at(at + 2);
        if (current != old && current != ExpandedWallCount) continue;
        if (!HasBytes(data, at + 3, loader->end, {0xa4, 0, 10, 0x10, 72, 0xb8})) continue;
        Require(!guard, "Multiple Java wall record limits.");
        capacity = current;
        guard = at + 2;
    }
    Require(guard, "This Java renderer's wall record limit is unsupported.");
    size_t allocation = 0;
    for (const auto at : JavaInstructions(data, *initialization)) {
        if (!HasBytes(data, at, initialization->end, {0x10, uint8_t(capacity * 2), 0xbc})) continue;
        if (!HasBytes(data, at + 3, initialization->end, {uint8_t(oe1 ? 10 : 9), 0xb3}) &&
            !(!oe1 && capacity == ExpandedWallCount &&
              HasBytes(data, at + 3, initialization->end, {10, 0xb3}))) continue;
        Require(!allocation, "Multiple Java wall record allocations.");
        allocation = at;
    }
    Require(allocation, "Cannot locate the Java wall record allocation.");
    const bool widen = !oe1 && data[allocation + 3] == 9;
    if (capacity == ExpandedWallCount && !widen) return false;
    data[guard] = ExpandedWallCount;
    data[allocation + 1] = ExpandedWallCount * 2;
    if (widen) WidenWallOffsets(data, file, ClassWord(data, allocation + 5), allocation);
    return true;
}

ArchiveMember ExpandWallRenderer(bool oe1) {
    for (const char* name : {"k.class", "o.class", "q.class", "r.class"}) {
        Bytes data;
        if (!J2meReadRawEntry(name, data, ResourceLimit)) continue;
        const auto changed = ExpandWallCapacity(data, oe1);
        if (changed.has_value()) return *changed ? ArchiveMember{name, std::move(data)} : ArchiveMember{};
    }
    throw std::runtime_error("The JAR's Java wall renderer is unsupported.");
}

std::array<bool, 256> ReservedWallIds(bool oe1) {
    std::array<bool, 256> reserved{};
    for (int slot = 1; slot <= J2mePackedMapCount(); ++slot) {
        std::vector<Bytes> map;
        Require(J2meReadPackedMap(slot, map) && map.size() == 25, "Cannot inspect the JAR's existing wall IDs.");
        if (oe1) {
            for (const auto id : map[13]) reserved[id] = true;
        } else {
            Require(map.front().size() >= 41, "Truncated J2ME map wall palette.");
            for (size_t i = 25; i < 41; ++i) reserved[map.front()[i]] = true;
        }
        Require(map[18].size() == map[17].size() * 2, "Truncated J2ME map sprite records.");
        for (size_t i = 0; i < map[17].size(); ++i)
            if (Word(map[18], i * 2, 2) & 0x40) reserved[map[17][i]] = true;
    }
    return reserved;
}

constexpr int WallEdge = 64;
constexpr unsigned WallTexelBytes = 1 + WallEdge * WallEdge / 2;

struct WallColor {
    Rgb rgb;
    unsigned count;
};

struct ColorRange {
    size_t begin, end;
    unsigned channel{};
    int span{};
};

ColorRange MeasureColors(const std::vector<WallColor>& colors, size_t begin, size_t end) {
    Rgb low{255, 255, 255}, high{};
    for (size_t i = begin; i < end; ++i) for (unsigned channel = 0; channel < 3; ++channel) {
        low[channel] = (std::min)(low[channel], colors[i].rgb[channel]);
        high[channel] = (std::max)(high[channel], colors[i].rgb[channel]);
    }
    ColorRange result{begin, end};
    for (unsigned channel = 0; channel < 3; ++channel)
        if (high[channel] - low[channel] > result.span) {
            result.span = high[channel] - low[channel];
            result.channel = channel;
        }
    return result;
}

std::vector<Rgb> WallPalette(const Image& source) {
    std::map<uint16_t, unsigned> histogram;
    for (int y = 0; y < WallEdge; ++y) for (int x = 0; x < WallEdge; ++x)
        ++histogram[ToRgb565(Sample(source, x, y, WallEdge))];
    std::vector<WallColor> colors;
    colors.reserve(histogram.size());
    for (const auto& [color, count] : histogram) colors.push_back({FromRgb565(color), count});

    std::vector<ColorRange> ranges{MeasureColors(colors, 0, colors.size())};
    while (ranges.size() < 16) {
        const auto split = std::max_element(ranges.begin(), ranges.end(),
            [](const ColorRange& a, const ColorRange& b) { return a.span < b.span; });
        if (!split->span) break;
        const auto range = *split;
        const auto first = colors.begin() + range.begin, last = colors.begin() + range.end;
        std::stable_sort(first, last, [&](const WallColor& a, const WallColor& b) {
            return a.rgb[range.channel] < b.rgb[range.channel];
        });
        const auto total = std::accumulate(first, last, 0u,
            [](unsigned weight, const WallColor& color) { return weight + color.count; });
        auto middle = range.begin;
        unsigned weight = 0;
        while (middle + 1 < range.end && weight * 2 < total) weight += colors[middle++].count;
        *split = MeasureColors(colors, range.begin, middle);
        ranges.push_back(MeasureColors(colors, middle, range.end));
    }

    std::vector<Rgb> palette;
    palette.reserve(16);
    for (const auto& range : ranges) {
        std::array<unsigned, 3> sums{};
        unsigned weight = 0;
        for (size_t i = range.begin; i < range.end; ++i) {
            weight += colors[i].count;
            for (unsigned channel = 0; channel < 3; ++channel) sums[channel] += colors[i].rgb[channel] * colors[i].count;
        }
        std::array<uint8_t, 3> average{};
        for (unsigned channel = 0; channel < 3; ++channel)
            average[channel] = uint8_t((sums[channel] + weight / 2) / weight);
        palette.push_back(FromRgb565(ToRgb565(average.data())));
    }
    return palette;
}

} // namespace

std::vector<uint8_t> PatchJ2meWallPageCapacity(std::vector<uint8_t> renderer) {
    Require(ExpandWallCapacity(renderer, false).has_value(), "The JAR's Java wall renderer is unsupported.");
    return renderer;
}

bool SupportsJ2meExtendedWallRenderer(const std::vector<uint8_t>& renderer) {
    try {
        return FindExtendedWallHooks(JavaClass(renderer)).has_value();
    } catch (const std::runtime_error&) {
        return false;
    }
}

std::vector<uint8_t> PatchJ2meExtendedWallRenderer(std::vector<uint8_t> renderer) {
    const JavaClass file(renderer);
    const auto hooks=FindExtendedWallHooks(file);
    Require(hooks.has_value(),"This OE2 renderer cannot use more than 16 wall textures on one map.");
    if (hooks->installed) return renderer;

    unsigned next=unsigned(file.constants.size());
    Require(next+13<=65535,"No room for the extended wall renderer class references.");
    Bytes pool;
    const auto high=[](unsigned word) {return uint8_t(word>>8);};
    const auto low=[](unsigned word) {return uint8_t(word);};
    const auto text=[&](std::string_view name) {
        pool.insert(pool.end(),{1,high(unsigned(name.size())),low(unsigned(name.size()))});
        pool.insert(pool.end(),name.begin(),name.end());
        return next++;
    };
    const auto bridgeName=text("OEWallTextures");
    const auto bridge=next++;
    pool.insert(pool.end(),{7,high(bridgeName),low(bridgeName)});
    const auto voidSignature=text("(II)V"),intSignature=text("(II)I");
    const auto method=[&](std::string_view name,unsigned signature) {
        const auto methodName=text(name);
        const auto pair=next++;
        pool.insert(pool.end(),{12,high(methodName),low(methodName),high(signature),low(signature)});
        pool.insert(pool.end(),{10,high(bridge),low(bridge),high(pair),low(pair)});
        return next++;
    };
    const auto preload=method("preload",voidSignature);
    const auto front=method("front",intSignature);
    const auto back=method("back",intSignature);
    const auto patch=[&](size_t at,size_t length,std::initializer_list<uint8_t> code) {
        std::copy(code.begin(),code.end(),renderer.begin()+at);
        // Padding preserves branch destinations and CLDC StackMap bytecode offsets.
        std::fill(renderer.begin()+at+code.size(),renderer.begin()+at+length,0);
    };
    patch(hooks->preload,18,{0x15,hooks->loadLine,0x15,hooks->loadPacked,0xb8,high(preload),low(preload)});
    const auto draw=[&](size_t at,size_t length,unsigned target) {
        patch(at,length,{0x15,hooks->drawLine,0xb2,high(hooks->packedField),low(hooks->packedField),
                0x15,hooks->drawLine,0x33,0xb8,high(target),low(target)});
    };
    draw(hooks->front,16,front);
    draw(hooks->back,13,back);
    ClassPut(renderer,hooks->levelField,ClassWord(renderer,hooks->levelField)&~2u);
    ClassPut(renderer,hooks->loadWallMethod,ClassWord(renderer,hooks->loadWallMethod)&~2u);
    ClassPut(renderer,8,next);
    renderer.insert(renderer.begin()+file.poolEnd,pool.begin(),pool.end());
    return renderer;
}

J2meTextureEdit EncodeJ2meTexture(std::string_view material, const Image& source) {
    ValidateImage(source);
    const auto id = ParseMaterial(material);
    Bytes index;
    if (id.prefix == FlatPrefix) {
        if (J2meReadRawEntry(ModFlats, index, ResourceLimit)) return OverlayFlat(id, source, std::move(index));
        Require(!J2meIsPackedArchive(), "This JAR has no editable flat texture atlas.");
    } else {
        if (J2meReadRawEntry("wtexels.idx", index, ResourceLimit)) return RetailWall(id, source, index);
        Require(!J2meIsPackedArchive(), "The retail J2ME wall texture index is missing or unreadable.");
    }
    return BrewTexture(id, source);
}

J2meTextureAddition EncodeNewJ2meWallTexture(const Image& source) {
    ValidateImage(source);
    Require(J2meIsPackedArchive(), "Adding wall textures requires a packed Orcs & Elves J2ME archive.");
    const bool oe1 = J2meIsOe1Archive();
    auto mappings = ReadEntry("mappings.bin"), palettes = ReadEntry("palettes.bin"), index = ReadEntry("wtexels.idx");
    const unsigned width = oe1 ? 4 : 2, header = 4 * width, record = 2 * width;
    const auto walls = Word(mappings, 0, width), sprites = Word(mappings, width, width);
    const auto remaps = Word(mappings, 2 * width, width), spriteRemaps = Word(mappings, 3 * width, width);
    Require(walls < ExpandedWallCount, "The J2ME wall texture table is full (63 records).");
    Require(sprites <= 4096 && remaps <= 256 && spriteRemaps <= 4096 &&
            mappings.size() == header + record * size_t(walls + sprites) + 2 * size_t(remaps + spriteRemaps),
            "Invalid J2ME mapping table.");
    const auto remapStart = header + record * size_t(walls + sprites);
    const auto reserved = ReservedWallIds(oe1);
    unsigned id = 96; // Stock animation/toggle IDs are outside this static 7-bit range.
    for (; id < (std::min)(remaps, 128u); ++id)
        if (!reserved[id] && Word(mappings, remapStart + 2 * id, 2) == 0x7fff) break;
    Require(id < (std::min)(remaps, 128u), "There are no free static J2ME wall IDs in the archive.");

    const auto pageCount = Word(index, 0, 2), paletteCount = Word(palettes, 0, 2);
    Require(index.size() >= 5 && (index.size() - 2) % 3 == 0 && index[index.size() - 3] == 255,
            "Invalid J2ME wall bank index.");
    Require(pageCount < 256 && paletteCount < 2047 && 2 + paletteCount * size_t(32) == palettes.size(),
            "Invalid J2ME wall palette or page counts.");
    unsigned bank = 0, pages = 0;
    for (size_t at = 2; at < index.size(); at += 3) {
        const auto entry = index[at];
        if (entry != 255) {
            Require(entry < 128, "Invalid J2ME wall bank number.");
            bank = (std::max)(bank, unsigned(entry) + 1);
            ++pages;
        }
    }
    Require(pages == pageCount, "Invalid J2ME wall page count.");
    std::string bankName;
    Bytes existing;
    for (; bank < 128; ++bank) {
        bankName = "wtexels" + std::to_string(bank) + ".bin";
        if (!J2meReadRawEntry(bankName.c_str(), existing, ResourceLimit)) break;
    }
    Require(bank < 128, "There are no free J2ME wall texture banks.");

    const auto palette = WallPalette(source);
    for (unsigned i = 0; i < 16; ++i) {
        std::array<uint8_t, 3> color{};
        if (i < palette.size()) for (unsigned channel = 0; channel < 3; ++channel)
            color[channel] = uint8_t(palette[i][channel]);
        AppendWord(palettes, ToRgb565(color.data()), 2);
    }
    PutWord(palettes, 0, paletteCount + 1, 2);
    Bytes texels(WallTexelBytes);
    texels[0] = 4;
    for (int x = 0; x < WallEdge; ++x) for (int y = 0; y < WallEdge; ++y) {
        const auto pixel = x * WallEdge + y;
        texels[1 + pixel / 2] |= NearestIndex(Sample(source, x, y, WallEdge), palette) << (4 * (pixel & 1));
    }

    PutWord(mappings, remapStart + 2 * id, walls, 2);
    const auto wallEntry = header + record * size_t(walls);
    mappings.insert(mappings.begin() + wallEntry, record, 0);
    PutWord(mappings, wallEntry, pageCount, width);
    PutWord(mappings, wallEntry + width, paletteCount, width);
    PutWord(mappings, 0, walls + 1, width);
    PutWord(index, 0, pageCount + 1, 2);
    index.insert(index.end(), {uint8_t(bank), 0, 0, 255, uint8_t(texels.size()), uint8_t(texels.size() >> 8)});

    auto renderer = ExpandWallRenderer(oe1);
    J2meTextureAddition addition;
    addition.material = std::string(WallPrefix) + std::to_string(id);
    addition.width = addition.height = WallEdge;
    addition.entries.emplace("mappings.bin", std::move(mappings));
    addition.entries.emplace("palettes.bin", std::move(palettes));
    addition.entries.emplace("wtexels.idx", std::move(index));
    if (!renderer.name.empty()) addition.entries.emplace(std::move(renderer.name), std::move(renderer.data));
    addition.additions.emplace(std::move(bankName), std::move(texels));
    return addition;
}
}
