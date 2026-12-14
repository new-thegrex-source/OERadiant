#include "WolfAssets.h"
#include "j2me_host.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <stdexcept>
#include <utility>

namespace oeedit {
namespace {

constexpr unsigned MediaCount=512;
constexpr unsigned FrameCount=1024;
constexpr unsigned Missing=0xffff;
constexpr unsigned AliasBit=0x8000;
constexpr unsigned ValueMask=0x3fff;
constexpr unsigned BankBoundary=32768;
constexpr unsigned SkyMedia=301;
constexpr unsigned SkySide=128;
constexpr unsigned PaletteOffset=6144;
constexpr unsigned TexelOffset=8192;
constexpr std::string_view WallPrefix="textures/wolf/wall_";
constexpr std::string_view FlatPrefix="textures/wolf/flat_";
constexpr std::string_view SpritePrefix="textures/wolf/sprite_";

unsigned Byte(std::string_view bytes,size_t offset) {
    return static_cast<unsigned char>(bytes[offset]);
}

unsigned Word(std::string_view bytes,size_t offset) {
    return Byte(bytes,offset)|(Byte(bytes,offset+1)<<8);
}

std::string BankName(unsigned index) {
    return "tex"+std::string(index<10 ? "0" : "")+std::to_string(index)+".bin";
}

std::string Material(std::string_view prefix,unsigned media) {
    return std::string(prefix)+std::to_string(media);
}

uint32_t LongWord(std::string_view bytes,size_t offset) {
    return Word(bytes,offset)|(uint32_t(Word(bytes,offset+2))<<16);
}

struct ResourceRange {
    unsigned bank{};
    size_t start{},size{};
};

using Color=std::array<unsigned char,3>;

struct Frame {
    unsigned texelIndex{},paletteIndex{};
    unsigned width{},height{},left{},right{};
    bool transparent{};
};

struct SkyTable {
    size_t texels;
    std::vector<Color> palette;
};

SkyTable ReadSkyTable(std::string_view bytes) {
    constexpr size_t header=17*4;
    if (bytes.size()<header) throw std::runtime_error("Invalid Wolf RPG sky table.");
    const size_t palette=LongWord(bytes,14*4),texels=LongWord(bytes,15*4),end=LongWord(bytes,16*4);
    if (palette>texels || texels-palette<4 || (texels-palette-4)%4 ||
        texels>end || end-texels!=4+SkySide*SkySide || end>bytes.size()-header)
        throw std::runtime_error("Invalid Wolf RPG sky image spans.");
    const auto count=LongWord(bytes,header+palette);
    if (!count || count!=(texels-palette-4)/4 || count>256 ||
        LongWord(bytes,header+texels)!=SkySide*SkySide)
        throw std::runtime_error("Invalid Wolf RPG sky palette.");

    SkyTable sky{header+texels+4,{}};
    // Keep indices below 128 because sky polygons may also use the signed byte span renderer.
    for (unsigned index=0;index<std::min(count,128u);++index) {
        const auto color=LongWord(bytes,header+palette+4+4*index);
        sky.palette.push_back({static_cast<unsigned char>(color>>16),
                               static_cast<unsigned char>(color>>8),
                               static_cast<unsigned char>(color)});
    }
    return sky;
}

constexpr Frame SkyFrame{0,0,SkySide,SkySide,0,SkySide,false};

class TextureTables {
public:
    TextureTables(std::string mappingData,std::string paletteData)
        : mappings(std::move(mappingData)),paletteBytes(std::move(paletteData)) {
        if (mappings.size()!=10240) throw std::runtime_error("Unexpected Wolf RPG texture mapping size.");
        size_t colorOffset=0,bankOffset=0;
        unsigned bank=0;
        for (unsigned frame=0;frame<FrameCount;++frame) {
            const auto colors=Word(mappings,PaletteOffset+2*frame);
            const auto texels=Word(mappings,TexelOffset+2*frame);
            if (!(colors&AliasBit)) {
                const size_t size=2*(colors&ValueMask);
                if (size>paletteBytes.size()-colorOffset)
                    throw std::runtime_error("Truncated Wolf RPG palette data.");
                paletteRanges[frame]={0,colorOffset,size};
                colorOffset+=size;
            }
            if (!(texels&AliasBit)) {
                const size_t size=(texels&ValueMask)+1;
                texelRanges[frame]={bank,bankOffset,size};
                bankOffset+=size;
            }
            // The resource writer switches banks after completing the page that crosses 32 KiB.
            if (bankOffset>BankBoundary) {
                bankOffset=0;
                ++bank;
            }
        }
    }

    std::optional<Frame> Lookup(unsigned media) const {
        if (media>=MediaCount) return {};
        const auto frame=Word(mappings,2*media);
        if (frame==Missing || frame>=FrameCount) return {};
        const auto texel=ConcreteFrame(frame,TexelOffset);
        const auto palette=ConcreteFrame(frame,PaletteOffset);
        const auto dimensions=Byte(mappings,1024+frame);
        const auto width=1u<<(dimensions>>4),height=1u<<(dimensions&15);
        if (!texel || !palette || width>256 || height>256) return {};
        const auto left=Byte(mappings,2048+4*frame),right=Byte(mappings,2049+4*frame);
        // The renderer uses color zero as transparent for the dense decal/sprite materials.
        const bool transparent=media<257 && media!=175 && media!=197 && media!=162 && media!=158;
        return Frame{*texel,*palette,width,height,left,right,transparent};
    }

    const ResourceRange& Texels(const Frame& frame) const { return texelRanges[frame.texelIndex]; }

    std::vector<Color> Palette(const Frame& frame) const {
        const auto& range=paletteRanges[frame.paletteIndex];
        std::vector<Color> result;
        for (size_t offset=range.start;offset<range.start+range.size;offset+=2) {
            const auto color=Word(paletteBytes,offset);
            result.push_back({static_cast<unsigned char>(((color>>10)&31)<<3),
                              static_cast<unsigned char>(((color>>5)&31)<<3),
                              static_cast<unsigned char>((color&31)<<3)});
        }
        return result;
    }

private:
    std::optional<unsigned> ConcreteFrame(unsigned frame,unsigned table) const {
        const auto value=Word(mappings,table+2*frame);
        if (!(value&AliasBit)) return frame;
        const auto source=value&1023;
        if (Word(mappings,table+2*source)&AliasBit) return {};
        return source;
    }

    std::string mappings,paletteBytes;
    std::array<ResourceRange,FrameCount> texelRanges{},paletteRanges{};
};

std::string_view TexelData(std::string_view bank,const ResourceRange& range) {
    if (range.start>bank.size() || range.size>bank.size()-range.start)
        throw std::runtime_error("Truncated Wolf RPG texture bank.");
    return bank.substr(range.start,range.size);
}

template<class Apply>
void VisitPixels(const Frame& frame,std::string_view texels,Apply apply) {
    if (texels.size()==size_t(frame.width)*frame.height) {
        for (unsigned y=0;y<frame.height;++y)
            for (unsigned x=0;x<frame.width;++x)
                apply(x,y,size_t(y)*frame.width+x,frame.transparent);
        return;
    }
    if (texels.size()<3 || frame.left>=frame.right || frame.right>frame.width)
        throw std::runtime_error("Invalid Wolf RPG sprite bounds.");
    const size_t footer=texels.size()-2;
    const auto metadata=Word(texels,footer);
    if (metadata>footer) throw std::runtime_error("Invalid Wolf RPG sprite span table.");
    const auto counts=footer-metadata;
    const auto columns=frame.right-frame.left;
    size_t span=counts+(columns+1)/2;
    size_t pixel=0;
    for (unsigned column=0;column<columns;++column) {
        const auto countOffset=counts+column/2;
        if (countOffset>=footer) throw std::runtime_error("Truncated Wolf RPG sprite columns.");
        const auto spans=(Byte(texels,countOffset)>>((column&1)*4))&15;
        for (unsigned run=0;run<spans;++run) {
            if (span>footer || footer-span<2) throw std::runtime_error("Truncated Wolf RPG sprite span.");
            const auto y=Byte(texels,span++);
            const auto size=Byte(texels,span++);
            if (y+size>frame.height || pixel>counts || size>counts-pixel)
                throw std::runtime_error("Invalid Wolf RPG sprite run.");
            for (unsigned i=0;i<size;++i) apply(frame.left+column,y+i,pixel++,false);
        }
    }
    if (span!=footer || pixel!=counts) throw std::runtime_error("Invalid Wolf RPG sprite payload.");
}

Image Decode(const Frame& frame,std::string_view texels,const std::vector<Color>& palette) {
    Image image{int(frame.width),int(frame.height),std::vector<unsigned char>(4*frame.width*frame.height)};
    VisitPixels(frame,texels,[&](unsigned x,unsigned y,size_t index,bool transparent) {
        const auto color=Byte(texels,index);
        if (transparent && !color) return;
        if (color>=palette.size()) throw std::runtime_error("Wolf RPG texture uses an invalid palette color.");
        auto pixel=image.rgba.begin()+4*(size_t(y)*frame.width+x);
        std::copy(palette[color].begin(),palette[color].end(),pixel);
        pixel[3]=255;
    });
    return image;
}

std::string ReadArchiveEntry(const std::string& name) {
    std::vector<uint8_t> bytes;
    if (!J2meReadRawEntry(name.c_str(),bytes,256*1024))
        throw std::runtime_error("Could not read Wolf RPG resource "+name+".");
    return {bytes.begin(),bytes.end()};
}

unsigned ParseMediaId(std::string_view material) {
    for (const auto prefix:{WallPrefix,FlatPrefix,SpritePrefix}) {
        if (material.substr(0,prefix.size())!=prefix) continue;
        const auto suffix=material.substr(prefix.size());
        unsigned id=0;
        const auto last=suffix.data()+suffix.size();
        const auto parsed=std::from_chars(suffix.data(),last,id);
        if (parsed.ec==std::errc{} && parsed.ptr==last && id<MediaCount) return id;
    }
    throw std::runtime_error("Select a Wolf RPG texture or sprite from the current JAR.");
}

unsigned NearestColor(const unsigned char* sample,const std::vector<Color>& palette,bool transparent) {
    if (transparent && sample[3]<128) return 0;
    const unsigned first=transparent ? 1 : 0;
    if (first>=palette.size()) throw std::runtime_error("The Wolf RPG texture palette is empty.");
    unsigned nearest=first;
    int closest=3*255*255+1;
    for (unsigned index=first;index<palette.size();++index) {
        const auto& color=palette[index];
        const int r=int(sample[0])-color[0],g=int(sample[1])-color[1],b=int(sample[2])-color[2];
        const int distance=r*r+g*g+b*b;
        if (distance<closest) {
            nearest=index;
            closest=distance;
        }
    }
    return nearest;
}

void EncodePixels(const Frame& frame,std::string_view texels,const std::vector<Color>& palette,
                  const Image& source,std::vector<uint8_t>& output,size_t offset) {
    VisitPixels(frame,texels,[&](unsigned x,unsigned y,size_t index,bool transparent) {
        const auto sourceX=uint64_t(x)*source.width/frame.width;
        const auto sourceY=uint64_t(y)*source.height/frame.height;
        const auto* color=source.rgba.data()+4*(sourceY*source.width+sourceX);
        output[offset+index]=static_cast<uint8_t>(NearestColor(color,palette,transparent));
    });
}

}

std::map<std::string,Image> ReadWolfTextures(const oeToolsHost_t& host) {
    std::map<std::string,Image> result;
    try {
        const TextureTables tables(ReadAsset(host,"newMappings.bin"),ReadAsset(host,"newPalettes.bin"));
        std::map<unsigned,std::string> banks;
        for (unsigned media=0;media<MediaCount;++media) {
            if (media==SkyMedia) continue;
            const auto frame=tables.Lookup(media);
            if (!frame) continue;
            const auto& range=tables.Texels(*frame);
            auto [bank,inserted]=banks.try_emplace(range.bank);
            if (inserted) bank->second=ReadAsset(host,BankName(range.bank));
            try {
                const auto texels=TexelData(bank->second,range);
                auto image=Decode(*frame,texels,tables.Palette(*frame));
                if (texels.size()==size_t(frame->width)*frame->height) {
                    result.emplace(Material(WallPrefix,media),image);
                    result.emplace(Material(FlatPrefix,media),image);
                }
                result.emplace(Material(SpritePrefix,media),std::move(image));
            } catch (const std::runtime_error&) {
                // An unused or missing frame does not prevent previewing the rest of the atlas.
            }
        }
        try {
            const auto bytes=ReadAsset(host,"tables.bin");
            const auto sky=ReadSkyTable(bytes);
            auto image=Decode(SkyFrame,std::string_view(bytes).substr(sky.texels,SkySide*SkySide),sky.palette);
            result.emplace(Material(WallPrefix,SkyMedia),image);
            result.emplace(Material(FlatPrefix,SkyMedia),std::move(image));
        } catch (const std::runtime_error&) {}
    } catch (const std::runtime_error&) {
        return {};
    }
    return result;
}

J2meTextureEdit EncodeWolfTexture(std::string_view material,const Image& source) {
    if (source.width<=0 || source.height<=0 ||
        source.rgba.size()!=size_t(source.width)*source.height*4)
        throw std::runtime_error("Could not read the replacement image.");
    const auto media=ParseMediaId(material);
    if (media==SkyMedia) {
        const auto bytes=ReadArchiveEntry("tables.bin");
        const auto sky=ReadSkyTable(bytes);
        std::vector<uint8_t> result(bytes.begin(),bytes.end());
        EncodePixels(SkyFrame,std::string_view(bytes).substr(sky.texels,SkySide*SkySide),
                     sky.palette,source,result,sky.texels);
        J2meTextureEdit edit;
        edit.entries.emplace("tables.bin",std::move(result));
        edit.width=edit.height=SkySide;
        return edit;
    }
    const TextureTables tables(ReadArchiveEntry("newMappings.bin"),ReadArchiveEntry("newPalettes.bin"));
    const auto frame=tables.Lookup(media);
    if (!frame) throw std::runtime_error("This Wolf RPG material has no native image frame.");
    const auto& range=tables.Texels(*frame);
    const auto name=BankName(range.bank);
    const auto bank=ReadArchiveEntry(name);
    const auto texels=TexelData(bank,range);
    const auto palette=tables.Palette(*frame);
    std::vector<uint8_t> result(bank.begin(),bank.end());
    EncodePixels(*frame,texels,palette,source,result,range.start);

    J2meTextureEdit edit;
    edit.entries.emplace(name,std::move(result));
    edit.width=int(frame->width);
    edit.height=int(frame->height);
    for (unsigned id=0;id<MediaCount;++id) {
        if (id==media || id==SkyMedia) continue;
        const auto other=tables.Lookup(id);
        if (other && other->texelIndex==frame->texelIndex)
            edit.affectedMaterials.push_back(Material(id>=257 ? WallPrefix : SpritePrefix,id));
    }
    return edit;
}

}
