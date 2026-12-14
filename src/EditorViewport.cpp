#include "EditorViewport.h"
#include "WolfAssets.h"
#include "EditorGrid.h"
#include "EditorModel.h"
#include "EditorRayPreview.h"
#include "J2meBsp.h"
#include "J2meSprites.h"
#include <windowsx.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <GL/gl.h>
#include <algorithm>
#include <cmath>
#include <charconv>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace oeedit {
namespace {
using Microsoft::WRL::ComPtr;
constexpr wchar_t ClassName[] = L"OEEditorCamera";
constexpr float Rad = 0.017453292519943f;
constexpr Vec3 Axes[]={{1,0,0},{0,1,0},{0,0,1}};
constexpr int MaskEdge=64;
void AxisColor(int axis) {
    glColor3f(axis==0 ? 1.f : 0.12f,axis==1 ? 0.9f : 0.15f,axis==2 ? 1.f : 0.16f);
}
Vec3 SpriteAcross(const PlacedObject& object,Vec3 right) {
    const auto theta=object.angle*Rad;
    return (object.door ? Vec3{std::cos(theta),std::sin(theta),0} : right)*object.width;
}
float SpriteHeight(const PlacedObject& object) { return object.height>0 ? object.height : 64.f; }
bool SpriteFacesCamera(const PlacedObject& object,Vec3 normal,Vec3 toCamera) {
    if (!object.packedSprite || !object.door || (object.flags&J2meSpriteTwoSided)) return true;
    // The retail renderer reverses the oriented sprite's endpoints when mirrored.
    const auto facing=Dot(toCamera,normal);
    return object.mirrored ? facing<0 : facing>0;
}

template<class Fn> Fn GL(const char* name) {
    auto ptr = wglGetProcAddress(name);
    auto value = reinterpret_cast<INT_PTR>(ptr);
    return value == -1 || (value >= 0 && value <= 3) ? nullptr : reinterpret_cast<Fn>(ptr);
}
using CreateShader = unsigned (APIENTRY*)(unsigned);
using ShaderSource = void (APIENTRY*)(unsigned,int,const char* const*,const int*);
using ShaderOperation = void (APIENTRY*)(unsigned);
using GetStatus = void (APIENTRY*)(unsigned,unsigned,int*);
using CreateProgram = unsigned (APIENTRY*)();
using AttachShader = void (APIENTRY*)(unsigned,unsigned);
using GetUniform = int (APIENTRY*)(unsigned,const char*);
using Uniform1i = void (APIENTRY*)(int,int);
using Uniform3fv = void (APIENTRY*)(int,int,const float*);

class ContextScope {
public:
    ContextScope(HDC dc,HGLRC context)
        : oldDC(wglGetCurrentDC()), oldContext(wglGetCurrentContext()), active(wglMakeCurrent(dc,context) != FALSE) {}
    ~ContextScope() { if (active) wglMakeCurrent(oldDC,oldContext); }
    explicit operator bool() const { return active; }
private:
    HDC oldDC;
    HGLRC oldContext;
    bool active;
};

unsigned MakeProgram() {
    const auto createShader = GL<CreateShader>("glCreateShader");
    const auto shaderSource = GL<ShaderSource>("glShaderSource");
    const auto compile = GL<ShaderOperation>("glCompileShader");
    const auto shaderStatus = GL<GetStatus>("glGetShaderiv");
    const auto deleteShader = GL<ShaderOperation>("glDeleteShader");
    const auto createProgram = GL<CreateProgram>("glCreateProgram");
    const auto attach = GL<AttachShader>("glAttachShader");
    const auto link = GL<ShaderOperation>("glLinkProgram");
    const auto programStatus = GL<GetStatus>("glGetProgramiv");
    const auto deleteProgram = GL<ShaderOperation>("glDeleteProgram");
    if (!createShader || !shaderSource || !compile || !shaderStatus || !deleteShader || !createProgram ||
        !attach || !link || !programStatus || !deleteProgram || !GL<ShaderOperation>("glUseProgram") ||
        !GL<GetUniform>("glGetUniformLocation") || !GL<Uniform1i>("glUniform1i") ||
        !GL<Uniform3fv>("glUniform3fv")) return 0;
    const char* vertex = R"glsl(#version 120
varying vec3 worldPos, worldNormal;
varying vec2 uv;
void main() {
    worldPos = gl_Vertex.xyz;
    worldNormal = gl_Normal;
    uv = gl_MultiTexCoord0.xy;
    gl_Position = ftransform();
}
)glsl";
    const char* fragment = R"glsl(#version 120
varying vec3 worldPos, worldNormal;
varying vec2 uv;
uniform sampler2D albedo;
uniform int usedLights;
uniform vec3 eyePos;
uniform vec3 lightPos[24], lightRadius[24], lightColor[24];
void main() {
    vec4 color = texture2D(albedo, uv);
    if (color.a < 0.5) discard;
    vec3 normal = normalize(worldNormal);
    if (dot(normal, eyePos-worldPos) < 0.0) normal = -normal;
    vec3 lighting = vec3(0.11);
    for (int i=0; i<24; ++i) {
        if (i >= usedLights) break;
        vec3 toward = lightPos[i]-worldPos;
        float distanceFraction = length(toward/lightRadius[i]);
        float diffuse = max(dot(normal, normalize(toward+vec3(0.0001))), 0.0);
        float falloff = max(0.0, 1.0-distanceFraction);
        lighting += lightColor[i]*diffuse*falloff*falloff*2.0;
    }
    gl_FragColor = vec4(color.rgb * sqrt(lighting), 1.0);
}
)glsl";
    const unsigned vs = createShader(0x8b31), fs = createShader(0x8b30);
    unsigned program = 0;
    if (vs && fs) {
        shaderSource(vs,1,&vertex,nullptr);
        shaderSource(fs,1,&fragment,nullptr);
        compile(vs);
        compile(fs);
        int a=0,b=0;
        shaderStatus(vs,0x8b81,&a);
        shaderStatus(fs,0x8b81,&b);
        if (a && b && (program=createProgram())) {
            attach(program,vs);
            attach(program,fs);
            link(program);
            int linked=0;
            programStatus(program,0x8b82,&linked);
            if (!linked) { deleteProgram(program); program=0; }
        }
    }
    if (vs) deleteShader(vs);
    if (fs) deleteShader(fs);
    return program;
}
GLuint Upload(const Image& image) {
    GLuint id=0;
    glGenTextures(1,&id);
    glBindTexture(GL_TEXTURE_2D,id);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,image.width,image.height,0,GL_RGBA,GL_UNSIGNED_BYTE,image.rgba.data());
    return id;
}
Image DecodeWic(std::string& bytes, unsigned maxEdge) {
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))) return {};
    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(
        reinterpret_cast<BYTE*>(bytes.data()),static_cast<DWORD>(bytes.size())))) return {};
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder))) return {};
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0,&frame))) return {};
    UINT width=0,height=0;
    if (FAILED(frame->GetSize(&width,&height)) || !width || !height || width > 8192 || height > 8192) return {};
    ComPtr<IWICBitmapSource> source;
    if (std::max(width,height)>maxEdge) {
        const auto scale = float(maxEdge)/std::max(width,height);
        width=std::max(1u,unsigned(width*scale));
        height=std::max(1u,unsigned(height*scale));
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(frame.Get(),width,height,WICBitmapInterpolationModeFant))) return {};
        source=scaler;
    } else source=frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(source.Get(),GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return {};
    Image image{int(width),int(height),std::vector<unsigned char>(size_t(width)*height*4)};
    if (FAILED(converter->CopyPixels(nullptr,width*4,static_cast<UINT>(image.rgba.size()),image.rgba.data()))) return {};
    return image;
}

Image DecodeTga(std::string_view data,unsigned maxEdge) {
    if (data.size()<18 || !maxEdge) return {};
    const auto* bytes=reinterpret_cast<const unsigned char*>(data.data());
    const unsigned type=bytes[2], width=bytes[12]+256u*bytes[13], height=bytes[14]+256u*bytes[15];
    const bool gray=type==3 || type==11, rle=type==10 || type==11;
    const unsigned stride=bytes[16]/8, desc=bytes[17];
    if (bytes[1] || (type!=2 && type!=10 && !gray) || !width || !height ||
        width>8192 || height>8192 || (desc&0xc0) ||
        (gray ? bytes[16]!=8 : bytes[16]!=24 && bytes[16]!=32)) return {};
    const auto largest=std::max(width,height);
    const unsigned w=largest>maxEdge ? std::max(1u,width*maxEdge/largest) : width;
    const unsigned h=largest>maxEdge ? std::max(1u,height*maxEdge/largest) : height;
    Image image{int(w),int(h),std::vector<unsigned char>(size_t(w)*h*4)};
    size_t pos=18+bytes[0], pixel=0;
    const size_t count=size_t(width)*height;
    while (pixel<count) {
        unsigned run=1;
        bool repeated=false;
        if (rle) {
            if (pos>=data.size()) return {};
            const auto packet=bytes[pos++];
            run=1+(packet&127);
            repeated=(packet&128)!=0;
        }
        const size_t length=stride*(repeated ? 1u : run);
        if (run>count-pixel || pos>data.size() || length>data.size()-pos) return {};
        for (unsigned i=0;i<run;++i,++pixel) {
            unsigned x=unsigned(pixel%width),y=unsigned(pixel/width);
            if (desc&16) x=width-1-x;
            if (!(desc&32)) y=height-1-y;
            const unsigned dx=(x*w+width-1)/width,dy=(y*h+height-1)/height;
            if (dx>=w || dy>=h || dx*width/w!=x || dy*height/h!=y) continue;
            const auto* color=bytes+pos+stride*(repeated ? 0u : i);
            auto* dst=image.rgba.data()+4*(size_t(dy)*w+dx);
            dst[0]=gray ? color[0] : color[2];
            dst[1]=gray ? color[0] : color[1];
            dst[2]=color[0];
            dst[3]=stride==4 && (desc&15) ? color[3] : 255;
        }
        pos+=length;
    }
    return image;
}
}
std::string ReadAsset(const oeToolsHost_t& host, const std::string& path) {
    const int length=host.readFile(path.c_str(),nullptr);
    if (length <= 0 || length > 64*1024*1024) return {};
    void* raw=nullptr;
    const int read=host.readFile(path.c_str(),&raw);
    if (!raw) return {};
    struct Buffer { const oeToolsHost_t& host; void* ptr; ~Buffer() { host.freeFile(ptr); } } buffer{host,raw};
    return read == length ? std::string(static_cast<const char*>(raw),length) : std::string{};
}
std::string ResolveTexture(const std::map<std::string,std::string>& diffuse, const std::string& material) {
    if (auto it=diffuse.find(material); it!=diffuse.end()) return it->second;
    if (auto it=diffuse.find("textures/"+material); it!=diffuse.end()) return it->second;
    if (material.rfind("models/",0)==0 || !_strnicmp(material.c_str(),"textures/",9)) return material;
    return "textures/"+material;
}
Image ReadImage(const oeToolsHost_t& host, const std::string& path, unsigned maxEdge) {
    const auto slash=path.find_last_of('/');
    const auto dot=path.find_last_of('.');
    const auto stem=dot!=path.npos && (slash==path.npos || dot>slash) ? path.substr(0,dot) : path;
    for (const auto& candidate : {path,stem+".png",stem+".tga",stem+".jpg",stem+".bmp",stem+".dds"}) {
        auto bytes=ReadAsset(host,candidate);
        if (!bytes.empty()) {
            const bool tga=candidate.size()>=4 && !_stricmp(candidate.c_str()+candidate.size()-4,".tga");
            auto image=tga ? DecodeTga(bytes,maxEdge) : DecodeWic(bytes,maxEdge);
            if (!image.rgba.empty()) return image;
        }
    }
    return {};
}

Image ReadImageFile(const std::wstring& path, unsigned maxEdge) {
    std::ifstream file(std::filesystem::path(path),std::ios::binary|std::ios::ate);
    const auto size=file.tellg();
    if (size<=0 || size>64ll*1024*1024) return {};
    std::string bytes(static_cast<size_t>(size),'\0');
    file.seekg(0);
    if (!file.read(bytes.data(),static_cast<std::streamsize>(size))) return {};
    const auto extension=std::filesystem::path(path).extension().wstring();
    return _wcsicmp(extension.c_str(),L".tga")==0 ? DecodeTga(bytes,maxEdge) : DecodeWic(bytes,maxEdge);
}

namespace {
constexpr const char* BarDirs[]={"wtexels","ftexels","stexels"};
constexpr const char* BarNames[]={"wall","flat","sprite"};
constexpr std::string_view J2meFlatColorPrefix="textures/oe2/flat_rgb_";
constexpr size_t J2meFlatLevelSize=2048;
std::string J2meWallPath(unsigned logical) {
    return "textures/oe2/wall_"+std::to_string(logical);
}
std::string J2meFlatPath(unsigned logical) {
    return "textures/oe2/flat_"+std::to_string(logical);
}
void SetRgb565(unsigned color,unsigned char* pixel) {
    pixel[0]=((color>>11)&31)*255/31;
    pixel[1]=((color>>5)&63)*255/63;
    pixel[2]=(color&31)*255/31;
    pixel[3]=255;
}
std::string BarPath(int kind,int number) {
    return std::string("textures/")+BarDirs[kind]+"/"+BarNames[kind]+std::to_string(number);
}
unsigned BarWord(std::string_view bytes,size_t offset,size_t count) {
    if (offset>bytes.size() || count>bytes.size()-offset) throw std::out_of_range("Truncated BAR texture data.");
    unsigned value=0;
    for (size_t i=0;i<count;++i) value|=unsigned(uint8_t(bytes[offset+i]))<<(i*8);
    return value;
}
std::string BarResource(const oeToolsHost_t& host,int id) {
    const int size=host.readResource(id,nullptr,0);
    if (size<=0 || size>16*1024*1024) return {};
    std::string bytes(size,'\0');
    return host.readResource(id,bytes.data(),size)==size ? std::move(bytes) : std::string{};
}
std::string BarKey(std::string path) {
    std::transform(path.begin(),path.end(),path.begin(),[](unsigned char c) { return char(std::tolower(c)); });
    std::replace(path.begin(),path.end(),'\\','/');
    const auto slash=path.find_last_of('/');
    if (slash==path.npos) return {};
    const auto parent=path.find_last_of('/',slash-1);
    const auto dir=path.substr(parent==path.npos ? 0 : parent+1,slash-(parent==path.npos ? 0 : parent+1));
    const auto file=std::string_view(path).substr(slash+1);
    for (int kind=0;kind<3;++kind) {
        if ((dir!=BarDirs[kind] && dir!=std::string(BarDirs[kind])+"_hd") ||
            file.rfind(BarNames[kind],0)!=0) continue;
        const auto number=file.substr(std::strlen(BarNames[kind]),file.find('.')-std::strlen(BarNames[kind]));
        int index=0;
        const auto result=std::from_chars(number.data(),number.data()+number.size(),index);
        if (result.ec==std::errc{} && result.ptr==number.data()+number.size() && index>=0)
            return BarPath(kind,index);
    }
    return {};
}

struct J2meFlatAssets {
    std::map<std::string,Image> images;
    std::string tileIds;
};

J2meFlatAssets ReadJ2meFlats(std::string_view data) {
    if (data.size()<8 || data.substr(0,4)!="OEF1") return {};
    const auto side=BarWord(data,4,1),textures=BarWord(data,5,1),levels=BarWord(data,6,1);
    if ((side!=32 && side!=64) || !textures || textures>64 || !levels || levels>14 || data[7]) return {};
    const size_t pixels=side*side, record=1+2*pixels;
    const size_t firstLevel=8+textures*record;
    if (data.size()!=firstLevel+levels*J2meFlatLevelSize) return {};
    J2meFlatAssets assets;
    std::array<bool,256> loaded{};
    for (size_t offset=8;offset<firstLevel;offset+=record) {
        const auto id=BarWord(data,offset,1);
        if (loaded[id]) return {};
        loaded[id]=true;
        Image image{int(side),int(side),std::vector<unsigned char>(4*pixels)};
        for (size_t i=0;i<pixels;++i) SetRgb565(BarWord(data,offset+1+2*i,2),image.rgba.data()+4*i);
        assets.images.emplace(J2meFlatPath(id),std::move(image));
    }
    const auto tiles=data.substr(firstLevel);
    if (std::any_of(tiles.begin(),tiles.end(),[&](unsigned char id){return !loaded[id];})) return {};
    assets.tileIds=tiles;
    return assets;
}

std::map<std::string,Image> RetailJ2meWalls(const oeToolsHost_t& host,std::string_view index,
                                            std::string_view mappings,std::string_view palettes,bool oe2) {
    const auto pages=BarWord(index,0,2);
    const size_t fieldSize=oe2 ? 2 : 4;
    const size_t headerSize=4*fieldSize,recordSize=2*fieldSize;
    const auto walls=BarWord(mappings,0,fieldSize),sprites=BarWord(mappings,fieldSize,fieldSize);
    const auto remaps=BarWord(mappings,2*fieldSize,fieldSize);
    const auto colors=BarWord(palettes,0,2);
    if (mappings.size()<headerSize || pages>256 || walls>256 || remaps>256 ||
        colors>(palettes.size()-2)/32) throw std::out_of_range("Invalid J2ME texture tables.");
    const size_t available=(mappings.size()-headerSize)/recordSize;
    if (walls>available || sprites>available-walls) throw std::out_of_range("Invalid J2ME texture records.");
    const size_t remapBase=headerSize+recordSize*(size_t(walls)+sprites);
    if (remaps>(mappings.size()-remapBase)/2) throw std::out_of_range("Invalid J2ME wall texture remap.");

    std::vector<std::pair<unsigned,unsigned>> locations;
    for (size_t offset=2;offset+3<=index.size();offset+=3) {
        const auto bank=BarWord(index,offset,1);
        if (bank!=255) locations.emplace_back(bank,BarWord(index,offset+1,2));
    }
    if (locations.size()!=pages) throw std::out_of_range("Invalid J2ME wall texture index.");

    std::map<unsigned,std::string> banks;
    std::map<std::string,Image> result;
    constexpr int edge=64;
    for (unsigned id=0;id<remaps;++id) {
        const auto record=BarWord(mappings,remapBase+id*2,2);
        if (record>=walls) continue;
        const auto start=headerSize+record*recordSize;
        const auto page=BarWord(mappings,start,fieldSize),palette=BarWord(mappings,start+fieldSize,fieldSize);
        if (page>=pages || palette>=colors) continue;
        const auto [bank,offset]=locations[page];
        auto [archivePage,inserted]=banks.try_emplace(bank);
        if (inserted) archivePage->second=ReadAsset(host,"wtexels"+std::to_string(bank)+".bin");
        const auto& data=archivePage->second;
        if (offset+1+edge*edge/2>data.size() || uint8_t(data[offset])!=4) continue;
        Image image{edge,edge,std::vector<unsigned char>(edge*edge*4)};
        for (int y=0;y<edge;++y) for (int x=0;x<edge;++x) {
            const int pixel=x*edge+y;
            const auto packed=uint8_t(data[offset+1+pixel/2]);
            const auto entry=(packed>>(4*(pixel%2)))&15;
            const auto color=BarWord(palettes,2+palette*32+entry*2,2);
            auto* rgba=image.rgba.data()+4*(y*edge+x);
            SetRgb565(color,rgba);
        }
        result.emplace(J2meWallPath(id),std::move(image));
    }
    return result;
}
}

void BarTextures::Load(const oeToolsHost_t& fileHost) {
    if (host) return;
    host=&fileHost;
    const std::string_view game=host->game ? host->game : "";
    oe2=game=="oe2";
    if (game=="wolf") {
        j2meWalls=ReadWolfTextures(fileHost);
        return;
    }
    if (oe2 || game=="oe") {
        const auto index=ReadAsset(*host,"wtexels.idx");
        if (!index.empty()) {
            auto planes=ReadJ2meFlats(ReadAsset(*host,"oe-flats.bin"));
            j2meFlats=std::move(planes.images);
            j2meFlatLevels=std::move(planes.tileIds);
            const auto maps=ReadAsset(*host,"mappings.bin"),colors=ReadAsset(*host,"palettes.bin");
            try { j2meWalls=RetailJ2meWalls(*host,index,maps,colors,oe2); }
            catch (const std::out_of_range&) { return; }
            return;
        }
    }
    const auto maps=BarResource(*host,oe2 ? 1004 : 5007);
    const auto colors=BarResource(*host,oe2 ? 1003 : 5005);
    shapes=BarResource(*host,oe2 ? 1005 : 5006);
    try {
        const auto count=BarWord(colors,0,2);
        size_t offset=2;
        for (unsigned p=0;p<count;++p) {
            const auto num=BarWord(colors,offset,2);
            offset+=2;
            auto& palette=palettes.emplace_back(256,0);
            for (unsigned c=0;c<num;++c,offset+=2) {
                const auto color=BarWord(colors,offset,2);
                if (c<palette.size()) palette[c]=static_cast<unsigned short>(color);
            }
        }
        offset=24;
        constexpr int resource[]={1007,1008,1006};
        for (int kind=0;kind<3;++kind) {
            if (oe2) bins[kind]=BarResource(*host,resource[kind]);
            const auto records=BarWord(maps,kind*4,4);
            for (unsigned i=0;i<records;++i,offset+=8) {
                const auto value=BarWord(maps,offset,4);
                const size_t shape=kind==2 ? size_t(value)+4 : 0;
                const auto number=kind==2 ? BarWord(shapes,shape,4) : value;
                const auto palette=BarWord(maps,offset+4,4);
                if (number<65536 && palette<palettes.size())
                    entries.try_emplace(BarPath(kind,number),Entry{kind,int(number),palette,shape});
            }
        }
        if (oe2) {
            const auto walls=BarWord(maps,0,4);
            for (int kind=0;kind<2;++kind) {
                const auto remaps=BarWord(maps,12+kind*4,4), records=BarWord(maps,kind*4,4);
                if (offset>maps.size() || remaps>256 || remaps*2>maps.size()-offset) break;
                for (unsigned id=0;id<remaps;++id) {
                    const auto record=BarWord(maps,offset+id*2,2);
                    if (record>=records) continue;
                    const size_t at=24+8*(size_t(record)+(kind==0 ? 0 : walls));
                    const auto page=BarWord(maps,at,4),palette=BarWord(maps,at+4,4);
                    if (page>=65536 || palette>=palettes.size()) continue;
                    auto path=kind==0 ? J2meWallPath(id) : J2meFlatPath(id);
                    j2meMaterials.emplace(std::move(path),Entry{kind,int(page),palette,0});
                }
                offset+=remaps*2;
            }
        }
    } catch (const std::out_of_range&) {
        entries.clear();
        j2meMaterials.clear();
    }
}

std::string_view BarTextures::J2meFlatIds(int slot) const {
    if (slot<1 || size_t(slot)>j2meFlatLevels.size()/J2meFlatLevelSize) return {};
    return std::string_view(j2meFlatLevels).substr((slot-1)*J2meFlatLevelSize,J2meFlatLevelSize);
}

std::vector<std::string> BarTextures::Names() const {
    std::vector<std::string> names;
    for (const auto& [path,entry]:entries) if (entry.kind!=2) names.push_back(path);
    for (const auto& [path,entry]:j2meMaterials) names.push_back(path);
    for (const auto& [path,image]:j2meWalls)
        if (path.rfind("textures/wolf/sprite_",0)!=0) names.push_back(path);
    for (const auto& [path,image]:j2meFlats) names.push_back(path);
    return names;
}

Image BarTextures::Read(const std::string& path) const {
    if (const auto image=j2meWalls.find(path);image!=j2meWalls.end()) return image->second;
    if (const auto image=j2meFlats.find(path);image!=j2meFlats.end()) return image->second;
    if (path.compare(0,J2meFlatColorPrefix.size(),J2meFlatColorPrefix)==0 &&
        path.size()==J2meFlatColorPrefix.size()+6) {
        unsigned color{};
        const char* end=path.data()+path.size();
        const auto parsed=std::from_chars(end-6,end,color,16);
        if (parsed.ec==std::errc{} && parsed.ptr==end)
            return {1,1,{static_cast<unsigned char>(color>>16),static_cast<unsigned char>(color>>8),
                static_cast<unsigned char>(color),255}};
    }
    const auto nativeMaterial=j2meMaterials.find(path);
    const auto found=entries.find(BarKey(path));
    if (nativeMaterial==j2meMaterials.end() && found==entries.end()) return {};
    const auto& e=nativeMaterial!=j2meMaterials.end() ? nativeMaterial->second : found->second;
    try {
        constexpr int bases[]={7512,7000,9000}, size[]={117,64,88};
        std::string blob;
        std::string_view texels;
        if (oe2) {
            const std::string_view bin=bins[e.kind];
            if (unsigned(e.number)>=BarWord(bin,0,4)) return {};
            texels=bin.substr(size_t(BarWord(bin,4+4*e.number,4))+4);
        } else {
            blob=BarResource(*host,bases[e.kind]+e.number);
            texels=blob;
        }
        if (texels.size()<2) return {};
        const int edge=size[e.kind];
        Image image{edge,edge,std::vector<unsigned char>(edge*edge*4)};
        const auto& palette=palettes[e.palette];
        auto pixel=[&](int x,int y,int index) {
            const bool packed=texels[0]==4;
            const auto value=BarWord(texels,1+(packed ? index/2 : index),1);
            const auto color=palette[packed ? (value>>(4*(index&1)))&15 : value];
            auto* p=image.rgba.data()+4*(y*edge+x);
            SetRgb565(color,p);
        };
        if (e.kind!=2) {
            for (int y=0;y<edge;++y) for (int x=0;x<edge;++x)
                pixel(x,y,e.kind==0 || nativeMaterial!=j2meMaterials.end() ? x*edge+y : y*edge+x);
        } else {
            const int x0=BarWord(shapes,e.shape+8,1),x1=BarWord(shapes,e.shape+9,1);
            const int y0=BarWord(shapes,e.shape+10,1),y1=BarWord(shapes,e.shape+11,1);
            if (x1>=edge || y1>=edge || x0>x1 || y0>y1) return {};
            int index=0;
            const int stride=(y1-y0+8)/8;
            for (int x=x0;x<=x1;++x) for (int y=y0;y<=y1;++y) {
                const int bit=y-y0;
                if (BarWord(shapes,e.shape+12+(x-x0)*stride+bit/8,1)&(1u<<(bit%8))) pixel(x,y,index++);
            }
        }
        return image;
    } catch (const std::out_of_range&) { return {}; }
}

Image ExternalTextureImage() {
    constexpr int width=128,height=64;
    Image image{width,height,std::vector<unsigned char>(width*height*4)};
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),width,-height,1,32,BI_RGB};
    void* pixels=nullptr;
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    if (dc && bitmap) {
        const auto old=SelectObject(dc,bitmap);
        const auto font=SelectObject(dc,GetStockObject(DEFAULT_GUI_FONT));
        RECT area{0,0,width,height};
        FillRect(dc,&area,static_cast<HBRUSH>(GetStockObject(DKGRAY_BRUSH)));
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,RGB(242,218,162));
        DrawTextW(dc,L"External Texture",-1,&area,DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        GdiFlush();
        const auto* bgra=static_cast<const unsigned char*>(pixels);
        for (size_t i=0;i<image.rgba.size();i+=4) {
            image.rgba[i]=bgra[i+2];
            image.rgba[i+1]=bgra[i+1];
            image.rgba[i+2]=bgra[i];
            image.rgba[i+3]=255;
        }
        SelectObject(dc,font);
        SelectObject(dc,old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    return image;
}
bool Viewport::Create(HINSTANCE instance, HWND parent) {
    WNDCLASSW wc{};
    wc.style=CS_OWNDC;
    wc.lpfnWndProc=Proc;
    wc.hInstance=instance;
    wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    wc.lpszClassName=ClassName;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    const DWORD style=WS_CHILD | WS_VISIBLE | (use==Use::StudioFixed ? 0 : WS_TABSTOP);
    window=CreateWindowExW(WS_EX_CLIENTEDGE,ClassName,L"",style,
        0,0,1,1,parent,nullptr,instance,this);
    if (!window) { UnregisterClassW(ClassName,instance); return false; }
    dc=GetDC(window);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize=sizeof(pfd);
    pfd.nVersion=1;
    pfd.dwFlags=PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType=PFD_TYPE_RGBA;
    pfd.cColorBits=24;
    pfd.cDepthBits=24;
    const int format=ChoosePixelFormat(dc,&pfd);
    if (format && SetPixelFormat(dc,format,&pfd)) context=wglCreateContext(dc);
    if (!context) { Destroy(); return false; }
    ContextScope current(dc,context);
    if (current) program=MakeProgram();
    return true;
}
void Viewport::Destroy() {
    if (!window) return;
    auto instance=reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window,GWLP_HINSTANCE));
    if (DestroyWindow(window)) UnregisterClassW(ClassName,instance);
}
void Viewport::InvalidateAssetTextures() {
    if (!window) return;
    ContextScope current(dc,context);
    if (current) for (const auto& [key,texture]:textures)
        if (key!="__studio_preview") glDeleteTextures(1,&texture);
    for (auto it=textures.begin();it!=textures.end();) {
        if (it->first=="__studio_preview") ++it;
        else it=textures.erase(it);
    }
    alphaMasks.clear();
    InvalidateRect(window,nullptr,FALSE);
}
void Viewport::SetScene(const Scene& value, bool reset, float minimumExtent) {
    scene=&value;
    if (reset) {
        roll=0;
        if (scene->hasSpawn) {
            position=scene->spawn+Vec3{0,0,scene->eyeHeight};
            yaw=scene->yaw;
            pitch=0;
        } else {
            Vec3 lo{1e8f,1e8f,1e8f},hi{-1e8f,-1e8f,-1e8f};
            for (const auto& [name,vertices] : scene->surfaces) for (const auto& v : vertices) {
                lo={std::min(lo.x,v.p.x),std::min(lo.y,v.p.y),std::min(lo.z,v.p.z)};
                hi={std::max(hi.x,v.p.x),std::max(hi.y,v.p.y),std::max(hi.z,v.p.z)};
            }
            const Vec3 center=(lo+hi)*0.5f;
            const float size=std::max({hi.x-lo.x,hi.y-lo.y,hi.z-lo.z,minimumExtent});
            position=center+Vec3{0,-size,size*0.45f};
            yaw=90;
            pitch=-24;
        }
    }
    if (reset) ReportCamera();
    else InvalidateRect(window,nullptr,FALSE);
}
void Viewport::SetSelection(const ShapeSelection& selected,const ObjectSelection& chosenObjects,const VertexSelection& points,
                            const VertexSelection& selectedEdges,EditMode tool) {
    selection=selected;
    objects=chosenObjects;
    vertices=points;
    edges=selectedEdges;
    mode=tool;
    InvalidateRect(window,nullptr,FALSE);
}
void Viewport::SetDragPreview(const DragPreview* preview) {
    std::map<size_t,Scene> geometry;
    if (scene && preview && (!preview->vertices || !vertices.empty() || !edges.empty())) {
        try {
            auto shapes=selection;
            if (preview->faces)
                for (const auto& [shape,indices]:*preview->faces) shapes.insert(shape);
            if (!preview->vertices && !preview->faces && !objects.empty())
                for (size_t i=0;i<scene->shapes.size();++i) if (objects.count({false,scene->shapes[i].entity})) {
                    if (scene->id4) shapes.erase(i);
                    else shapes.insert(i);
                }
            geometry=PreviewShapes(*scene,shapes,preview->vertices ? SelectedCorners(*scene,vertices,edges,mode)
                : VertexSelection{},preview->faces ? *preview->faces : FaceSelection{},preview->offset);
        } catch (const std::runtime_error&) { return; }
    }
    movePreview=preview ? preview->offset : Vec3{};
    vertexDrag=preview && preview->vertices;
    faceDragPreview=preview && preview->faces;
    meshPreview=std::move(geometry);
    InvalidateRect(window,nullptr,FALSE);
}
void Viewport::ReportCamera() {
    if (!window) return;
    if (use==Use::MapEditor) {
        const CameraPose camera{position,{std::cos(yaw*Rad)*std::cos(pitch*Rad),
            std::sin(yaw*Rad)*std::cos(pitch*Rad),std::sin(pitch*Rad)}};
        SendMessageW(GetParent(window),CameraChanged,0,reinterpret_cast<LPARAM>(&camera));
    }
    InvalidateRect(window,nullptr,FALSE);
}
void Viewport::SetCamera(Vec3 origin,float heading) {
    position=origin;
    yaw=heading;
    pitch=0;
    ReportCamera();
}
void Viewport::SetCameraPose(CameraPose pose) {
    position=pose.origin;
    roll=pose.roll;
    const float horizontal=std::hypot(pose.forward.x,pose.forward.y);
    if (horizontal>1e-7f) yaw=std::atan2(pose.forward.y,pose.forward.x)/Rad;
    if (horizontal>1e-7f || std::abs(pose.forward.z)>1e-7f)
        pitch=std::clamp(std::atan2(pose.forward.z,horizontal)/Rad,-89.99f,89.99f);
    ReportCamera();
}
void Viewport::SetStudioMode(bool fixedCamera) {
    const auto next=fixedCamera ? Use::StudioFixed : Use::StudioFree;
    if (use==next) return;
    if (window) {
        CancelGesture();
        const auto style=GetWindowLongPtrW(window,GWL_STYLE);
        SetWindowLongPtrW(window,GWL_STYLE,fixedCamera ? style & ~WS_TABSTOP : style | WS_TABSTOP);
    }
    use=next;
    if (window) InvalidateRect(window,nullptr,FALSE);
}
void Viewport::SetStudioCamera(const std::optional<CameraPose>& pose) {
    if (studioDragOrigin && pose && studioCamera) studioCamera->forward=pose->forward;
    else {
        if (!pose && studioDragOrigin) CancelGesture();
        studioCamera=pose;
    }
    if (window) InvalidateRect(window,nullptr,FALSE);
}
void Viewport::SetRayPreview(RayPreview* preview) {
    rayPreview=preview;
    InvalidateRect(window,nullptr,FALSE);
}
bool Viewport::CancelGesture() {
    if (!window || GetCapture()!=window) return false;
    ReleaseCapture();
    return true;
}
Vec3 Viewport::Shown(Vec3 p) const {
    if (gameCeiling && scene && scene->hasCeilingOverride) p.z=std::min(p.z,scene->gameCeiling);
    return p;
}
bool Viewport::Project(Vec3 world,POINT& pixel) const {
    RECT r{};
    GetClientRect(window,&r);
    const Vec3 f={std::cos(yaw*Rad)*std::cos(pitch*Rad),std::sin(yaw*Rad)*std::cos(pitch*Rad),std::sin(pitch*Rad)};
    const Vec3 s=Unit(Cross(f,{0,0,1})),up=Cross(s,f),delta=world-position;
    const float depth=Dot(delta,f);
    if (depth<2.f || !r.bottom) return false;
    const auto scale=r.right*0.5f/depth;
    pixel={LONG(std::clamp(r.right*0.5f+Dot(delta,s)*scale,-1e7f,1e7f)),
           LONG(std::clamp(r.bottom*0.5f-Dot(delta,up)*scale,-1e7f,1e7f))};
    return true;
}
float Viewport::GizmoLength(Vec3 pivot) const {
    return std::max(12.f,std::sqrt(Dot(pivot-position,pivot-position))*0.145f);
}
bool Viewport::PickAxis(Vec3 pivot,POINT cursor) {
    POINT center{};
    if (!Project(pivot,center)) return false;
    const auto length=GizmoLength(pivot);
    float closest=64.f;
    axis=-1;
    for (int i=0;i<3;++i) {
        if (use==Use::StudioFree && studioCamera && !studioCamera->movable[i]) continue;
        POINT end{};
        if (!Project(pivot+Axes[i]*length,end)) continue;
        const POINT segment{end.x-center.x,end.y-center.y};
        const float x=float(segment.x),y=float(segment.y),span=x*x+y*y;
        if (span<64) continue;
        const float t=((cursor.x-center.x)*x+(cursor.y-center.y)*y)/span;
        if (t<0.25f || t>1.18f) continue;
        const float dx=cursor.x-center.x-x*t,dy=cursor.y-center.y-y*t,d=dx*dx+dy*dy;
        if (d>=closest) continue;
        closest=d;
        axis=i;
        direction=Axes[i];
        moveAxis=segment;
        moveUnits=length/span;
    }
    return axis>=0;
}
void Viewport::DrawStudioCamera() const {
    const auto& pose=*studioCamera;
    const auto scale=GizmoLength(pose.origin);
    auto forward=Unit(pose.forward);
    if (Dot(forward,forward)==0) forward={1,0,0};
    const auto levelRight=Unit(Cross(forward,std::abs(forward.z)>0.99f ? Vec3{0,1,0} : Vec3{0,0,1}));
    const auto levelUp=Cross(levelRight,forward);
    const auto right=levelRight*std::cos(pose.roll*Rad)+levelUp*std::sin(pose.roll*Rad);
    const auto up=Cross(right,forward);
    const auto corners=[&](float depth,float width,float height) {
        const auto center=pose.origin+forward*(depth*scale);
        const auto x=right*(width*scale),y=up*(height*scale);
        return std::array{center-x-y,center+x-y,center+x+y,center-x+y};
    };
    const auto bodyFront=corners(0.06f,0.16f,0.11f);
    const auto bodyBack=corners(-0.29f,0.16f,0.11f);
    const auto imagePlane=corners(0.82f,0.48f,0.30f);
    const auto vertex=[](Vec3 p) { glVertex3f(p.x,p.y,p.z); };

    glDisable(GL_TEXTURE_2D);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_DEPTH_TEST);
    glLineWidth(1);
    glColor3f(1.f,0.77f,0.44f);
    glBegin(GL_LINE_LOOP);
    for (const auto p:imagePlane) vertex(p);
    glEnd();
    glBegin(GL_LINES);
    for (size_t i=0;i<imagePlane.size();++i) {
        vertex(bodyFront[i]); vertex(imagePlane[i]);
    }
    glEnd();
    glLineWidth(2);
    glColor3f(1.f,0.91f,0.66f);
    for (const auto& outline:{bodyFront,bodyBack}) {
        glBegin(GL_LINE_LOOP);
        for (const auto p:outline) vertex(p);
        glEnd();
    }
    glBegin(GL_LINES);
    for (size_t i=0;i<bodyFront.size();++i) {
        vertex(bodyFront[i]); vertex(bodyBack[i]);
    }
    glEnd();

    glLineWidth(3);
    glBegin(GL_LINES);
    for (int i=0;i<3;++i) {
        if (!pose.movable[i]) continue;
        if (studioDragOrigin && axis==i) glColor3f(1.f,0.95f,0.75f);
        else AxisColor(i);
        const auto end=pose.origin+Axes[i]*scale;
        const auto left=Unit(Cross(Axes[i],end-position))*(scale*0.065f);
        const auto base=end-Axes[i]*(scale*0.17f);
        vertex(pose.origin); vertex(end);
        vertex(base+left); vertex(end);
        vertex(base-left); vertex(end);
    }
    glEnd();
    glLineWidth(1);
    glColor3f(1,1,1);
}
void Viewport::SetLit(bool value) { lit=value && program; InvalidateRect(window,nullptr,FALSE); }
void Viewport::SetRotation(Projection plane,const std::optional<Rotation>& preview,bool wall) {
    rotatePlane=plane;
    rotation=preview;
    rotateWall=wall;
    InvalidateRect(window,nullptr,FALSE);
}
GLuint Viewport::Texture(const std::string& material) {
    const bool native=bar && material.rfind("models/",0)!=0 && material!="__studio_preview";
    const auto key=native ? "*bar/"+material : material;
    auto [entry,added]=textures.try_emplace(key,0);
    if (!added) return entry->second;
    Image image;
    if (material.rfind("*j2me-editor/",0)==0 && j2meSprites) {
        image=j2meSprites->Read(host,material);
    } else if (material.rfind("*ds-editor/",0)==0 && host.readDsImage) {
        image=ReadDsSpriteImage(host,material);
    } else {
        const auto path=diffuse ? ResolveTexture(*diffuse,material) : material;
        image=native ? bar->Read(path) : ReadImage(host,path,512);
        if (native && image.rgba.empty()) {
            auto& external=textures["*bar/external"];
            if (!external) external=Upload(ExternalTextureImage());
            entry->second=external;
            return entry->second;
        }
    }
    if (image.rgba.empty()) {
        auto& missing=textures[""];
        if (!missing) {
            missing=Upload({2,2,{125,112,140,255,76,65,90,255,76,65,90,255,125,112,140,255}});
        }
        entry->second=missing;
    } else {
        entry->second=Upload(image);
        if (!material.empty()) {
            std::vector<unsigned char> mask(MaskEdge*MaskEdge);
            for (int y=0;y<MaskEdge;++y) for (int x=0;x<MaskEdge;++x)
                mask[y*MaskEdge+x]=image.rgba[((y*image.height/MaskEdge)*image.width+x*image.width/MaskEdge)*4+3];
            alphaMasks.emplace(key,std::move(mask));
        }
    }
    return entry->second;
}
void Viewport::Draw() {
    if (!context) return;
    ContextScope current(dc,context);
    if (!current) return;
    RECT r{};
    GetClientRect(window,&r);
    if (!r.right || !r.bottom) return;
    glViewport(0,0,r.right,r.bottom);
    glClearColor(0.10f,0.12f,0.16f,1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GEQUAL,0.5f);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    const double aspect=double(r.right)/r.bottom;
    glFrustum(-2,2,-2/aspect,2/aspect,2,65536);
    glMatrixMode(GL_MODELVIEW);
    const Vec3 forward={std::cos(yaw*Rad)*std::cos(pitch*Rad),std::sin(yaw*Rad)*std::cos(pitch*Rad),std::sin(pitch*Rad)};
    const auto levelRight=Unit(Cross(forward,{0,0,1}));
    const Vec3 right=levelRight*std::cos(roll*Rad)+Cross(levelRight,forward)*std::sin(roll*Rad);
    const Vec3 up=Cross(right,forward);
    if (rayPreview && use!=Use::StudioFree) {
        try {
            const auto& image=rayPreview->Draw(r.right,r.bottom,position,forward,right,up);
            if (!image.rgba.empty()) {
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_ALPHA_TEST);
                glDisable(GL_TEXTURE_2D);
                glMatrixMode(GL_PROJECTION);
                glLoadIdentity();
                glMatrixMode(GL_MODELVIEW);
                glLoadIdentity();
                glRasterPos2f(-1,1);
                glPixelZoom(float(r.right)/image.width,-float(r.bottom)/image.height);
                glDrawPixels(image.width,image.height,GL_RGBA,GL_UNSIGNED_BYTE,image.rgba.data());
                glPixelZoom(1,1);
                SwapBuffers(dc);
                return;
            }
        } catch (const std::exception&) {
            rayPreview=nullptr;
            PostMessageW(GetParent(window),RayPreviewFailed,0,0);
        }
    }
    const float matrix[]={right.x,up.x,-forward.x,0,right.y,up.y,-forward.y,0,right.z,up.z,-forward.z,0,
                          -Dot(right,position),-Dot(up,position),Dot(forward,position),1};
    glLoadMatrixf(matrix);
    const auto useProgram=program ? GL<ShaderOperation>("glUseProgram") : nullptr;
    if (scene && lit && useProgram) {
        useProgram(program);
        std::vector<Light> lights=scene->lights;
        if (lights.empty()) lights.push_back({position,{1,0.95f,0.85f},{600,600,600}});
        const auto score=[&](const Light& l) {
            const Vec3 d=(l.origin-position);
            return Dot(d,d)/std::max(1.f,Dot(l.radius,l.radius));
        };
        const auto count=std::min<size_t>(24,lights.size());
        std::partial_sort(lights.begin(),lights.begin()+count,lights.end(),[&](const Light& a,const Light& b){ return score(a)<score(b); });
        float origins[72]{},radii[72]{},colors[72]{},eye[]={position.x,position.y,position.z};
        for (size_t i=0;i<count;++i) {
            const auto& l=lights[i];
            origins[i*3]=l.origin.x; origins[i*3+1]=l.origin.y; origins[i*3+2]=l.origin.z;
            radii[i*3]=l.radius.x; radii[i*3+1]=l.radius.y; radii[i*3+2]=l.radius.z;
            colors[i*3]=l.color.x; colors[i*3+1]=l.color.y; colors[i*3+2]=l.color.z;
        }
        const auto location=GL<GetUniform>("glGetUniformLocation");
        const auto uniform3=GL<Uniform3fv>("glUniform3fv");
        const auto uniform1=GL<Uniform1i>("glUniform1i");
        uniform1(location(program,"usedLights"),static_cast<int>(count));
        uniform1(location(program,"albedo"),0);
        uniform3(location(program,"eyePos"),1,eye);
        uniform3(location(program,"lightPos[0]"),static_cast<int>(count),origins);
        uniform3(location(program,"lightRadius[0]"),static_cast<int>(count),radii);
        uniform3(location(program,"lightColor[0]"),static_cast<int>(count),colors);
    }
    const auto drawVertices=[&](const std::vector<Vertex>& geometry,size_t first,size_t end,Vec3 offset,bool rotate=false) {
        for (size_t i=first;i<end;++i) {
            const auto& v=geometry[i];
            glTexCoord2f(v.s,v.t);
            const auto normal=rotate ? rotation->Vector(v.n) : v.n;
            glNormal3f(normal.x,normal.y,normal.z);
            const auto point=v.p+offset;
            const auto p=Shown(rotate ? rotation->Point(point) : point);
            glVertex3f(p.x,p.y,p.z);
        }
    };
    const bool translate=Dot(movePreview,movePreview)>0 && !vertexDrag && !faceDragPreview;
    auto movingShapes=selection;
    for (const auto& [index,preview]:meshPreview) movingShapes.insert(index);
    if (scene && translate && !objects.empty())
        for (size_t i=0;i<scene->shapes.size();++i)
            if (objects.count({false,scene->shapes[i].entity})) movingShapes.insert(i);
    if (scene) for (const auto& [material,geometry] : scene->surfaces) {
        if (geometry.empty()) continue;
        struct Span { size_t count; bool rebuilt,rotate; };
        std::map<size_t,Span> spans;
        if (translate || rotation || !meshPreview.empty()) for (const auto index:movingShapes) {
            const auto& ranges=scene->shapes[index].surfaces;
            if (const auto range=ranges.find(material);range!=ranges.end()) {
                const auto [first,count]=range->second;
                const auto& shape=scene->shapes[index];
                spans.emplace(first,Span{count,meshPreview.count(index)!=0,
                    rotation && (shape.brush || shape.nativeWall || shape.nativePolygon)});
            }
        }
        glBindTexture(GL_TEXTURE_2D,Texture(material));
        glBegin(GL_TRIANGLES);
        size_t first=0;
        for (const auto& [start,range]:spans) {
            drawVertices(geometry,first,start,{});
            first=start+range.count;
            if (!range.rebuilt) drawVertices(geometry,start,first,translate ? movePreview : Vec3{},range.rotate);
        }
        drawVertices(geometry,first,geometry.size(),{});
        glEnd();
    }
    for (const auto& [index,preview]:meshPreview) for (const auto& [material,geometry]:preview.surfaces) {
        glBindTexture(GL_TEXTURE_2D,Texture(material));
        glBegin(GL_TRIANGLES);
        drawVertices(geometry,0,geometry.size(),scene->shapes[index].offset);
        glEnd();
    }
    if (scene) for (const bool native:{false,true}) {
      const auto& list=native ? scene->nativeObjects : scene->objects;
      for (size_t i=0;i<list.size();++i) {
        const auto& object=list[i];
        if (object.levelExit) continue;
        const bool picked=objects.count({native,native ? i : object.entity})!=0;
        const auto origin=object.origin+(translate && picked ?
            ObjectMoveDelta(object,movePreview) : Vec3{});
        const auto offset=origin-position;
        const auto padding=std::max({64.f,object.height,object.width});
        const auto depth=Dot(offset,forward);
        if (depth+padding<2 || std::abs(Dot(offset,right))>depth+2*padding ||
            std::abs(Dot(offset,up))>(depth+padding)/aspect+padding) continue;
        const float turn=rotation && picked && object.rawSprite && object.door ? rotation->degrees : 0;
        const auto heading=(object.angle+turn)*Rad;
        const auto& modelPath=dsModels && object.model.empty() ? object.dsModel : object.model;
        if (!modelPath.empty()) {
            auto [model,added]=models.try_emplace(modelPath);
            if (added) {
                try { model->second=ReadPreviewMD3(ReadAsset(host,modelPath),true); }
                catch (const std::runtime_error&) {}
            }
            Vec3 axisX{std::cos(heading),std::sin(heading),0};
            Vec3 modelOrigin=origin;
            float scale=1.f;
            const auto& mesh=model->second;
            if (object.fitDsModel) {
                const auto& rect=object.spriteBounds;
                const auto facing=OE_DsSpriteFacing(modelPath.c_str());
                const bool wall=object.door && facing==OE_DS_FACE_OUT;
                const float visibleHeight=SpriteHeight(object)*(rect.bottom-rect.top);
                scale=OE_DsSpriteFitScale(mesh.modelMins.data(),mesh.modelMaxs.data(),
                    object.width*(rect.right-rect.left),visibleHeight,facing);
                if (facing!=OE_DS_PROP) {
                    const auto across=wall ? axisX : right;
                    axisX={across.y,-across.x,0};
                    if (Dot(axisX,forward)>0) axisX=axisX*(-1);
                }
                if (object.door) {
                    const float u=0.5f*(rect.left+rect.right)-0.5f;
                    modelOrigin=modelOrigin+SpriteAcross(object,right)*(object.mirrored ? -u : u);
                }
                modelOrigin.z+=SpriteHeight(object)*(1.f-rect.bottom)-mesh.modelMins[2]*scale;
                if (wall) {
                    const float depth=(mesh.modelMaxs[0]-mesh.modelMins[0])*scale;
                    modelOrigin=modelOrigin+axisX*(0.5f*depth+0.125f);
                    modelOrigin.z+=0.5f*(visibleHeight-(mesh.modelMaxs[2]-mesh.modelMins[2])*scale);
                }
                modelOrigin=modelOrigin-axisX*(0.5f*(mesh.modelMins[0]+mesh.modelMaxs[0])*scale)
                    -Vec3{-axisX.y,axisX.x,0}*(0.5f*(mesh.modelMins[1]+mesh.modelMaxs[1])*scale);
            }
            if (scale>0 && !mesh.surfaces.empty()) {
                const Vec3 axisY{-axisX.y,axisX.x,0};
                for (const auto& [material,vertices]:mesh.surfaces) {
                    glBindTexture(GL_TEXTURE_2D,Texture(material));
                    glBegin(GL_TRIANGLES);
                    for (const auto& v:vertices) {
                        const auto p=modelOrigin+(axisX*v.p.x+axisY*v.p.y+Vec3{0,0,v.p.z})*scale;
                        const auto n=axisX*v.n.x+axisY*v.n.y+Vec3{0,0,v.n.z};
                        glTexCoord2f(v.s,v.t);
                        glNormal3f(n.x,n.y,n.z);
                        glVertex3f(p.x,p.y,p.z);
                    }
                    glEnd();
                }
                continue;
            }
        }
        const Vec3 across=object.door ? Vec3{std::cos(heading),std::sin(heading),0}*(object.width*0.5f)
                                     : SpriteAcross(object,right)*0.5f;
        const Vec3 a=origin-across,b=origin+across;
        const Vec3 height{0,0,SpriteHeight(object)};
        const Vec3 normal=Unit(Cross(across,height));
        if (!SpriteFacesCamera(object,normal,position-origin)) continue;
        glBindTexture(GL_TEXTURE_2D,Texture(object.image));
        glBegin(GL_QUADS);
        glNormal3f(normal.x,normal.y,normal.z);
        const float left=object.mirrored ? 1.f : 0.f,right=1.f-left;
        glTexCoord2f(left,1); glVertex3f(a.x,a.y,a.z);
        glTexCoord2f(right,1); glVertex3f(b.x,b.y,b.z);
        glTexCoord2f(right,0); glVertex3f(b.x,b.y,b.z+height.z);
        glTexCoord2f(left,0); glVertex3f(a.x,a.y,a.z+height.z);
        glEnd();
      }
    }
    if (useProgram) useProgram(0);
    if (scene && !objects.empty()) {
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);
        glDepthFunc(GL_LEQUAL);
        glColor3f(1,0.54f,0.2f);
        glLineWidth(2);
        for (const bool native:{false,true}) {
            const auto& list=native ? scene->nativeObjects : scene->objects;
            for (size_t i=0;i<list.size();++i) {
                const auto& object=list[i];
                if (object.levelExit || !objects.count({native,native ? i : object.entity})) continue;
                auto across=SpriteAcross(object,right)*0.5f;
                if (rotation && object.rawSprite && object.door) across=rotation->Vector(across);
                const auto origin=object.origin+(translate ? ObjectMoveDelta(object,movePreview) : Vec3{});
                const auto a=origin-across,b=origin+across;
                const Vec3 height{0,0,SpriteHeight(object)};
                glBegin(GL_LINE_LOOP);
                for (const auto p:{a,b,b+height,a+height}) glVertex3f(p.x,p.y,p.z);
                glEnd();
            }
        }
        glLineWidth(1);
        glColor3f(1,1,1);
        glDepthFunc(GL_LESS);
    }
    if (scene && use==Use::MapEditor) {
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);
        glLineWidth(2);
        glBegin(GL_LINES);
        for (const auto& object:scene->objects) if (object.levelExit) {
            const bool selected=objects.count({false,object.entity})!=0;
            const auto p=object.origin+(translate && selected ? ObjectMoveDelta(object,movePreview) : Vec3{});
            const Vec3 corners[]{p+Vec3{-12,-12,2},p+Vec3{12,-12,2},p+Vec3{12,12,2},p+Vec3{-12,12,2}};
            const Vec3 top{0,0,26};
            const auto vertex=[](Vec3 v){ glVertex3f(v.x,v.y,v.z); };
            if (selected) glColor3f(1,0.54f,0.2f);
            else glColor3f(0.32f,0.73f,1.f);
            for (int i=0;i<4;++i) {
                const auto x=corners[i],y=corners[(i+1)%4];
                vertex(x); vertex(y);
                vertex(x+top); vertex(y+top);
                vertex(x); vertex(x+top);
            }
        }
        for (const auto& marker:scene->markers) {
            const auto center=marker.position;
            if (marker.label=="Player start") glColor3f(0.3f,1.f,0.55f);
            else if (marker.label=="Cutscene" || marker.label=="Camera") glColor3f(0.95f,0.5f,1.f);
            else glColor3f(1.f,0.78f,0.26f);
            const Vec3 corners[]={center+Vec3{0,0,15},center+Vec3{10,0,5},center+Vec3{0,10,5},
                center+Vec3{-10,0,5},center+Vec3{0,-10,5},center+Vec3{0,0,-5}};
            const auto vertex=[&](int i) { const auto p=corners[i]; glVertex3f(p.x,p.y,p.z); };
            for (int i=1;i<=4;++i) {
                vertex(0); vertex(i);
                vertex(i); vertex(i==4 ? 1 : i+1);
                vertex(i); vertex(5);
            }
        }
        glEnd();
        glLineWidth(1);
        glColor3f(1,1,1);
    }
    if (scene && !faces.empty()) {
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_DEPTH_TEST);
        glLineWidth(3);
        glColor3f(1,0.65f,0.18f);
        for (const auto& [index,sides]:faces) {
            const auto& shape=scene->shapes[index];
            for (const auto side:sides) {
                glBegin(GL_LINE_LOOP);
                for (auto vertex:shape.faces[side].winding) {
                    const auto p=Shown(vertex+shape.offset);
                    glVertex3f(p.x,p.y,p.z);
                }
                glEnd();
            }
        }
        glLineWidth(1);
        glColor3f(1,1,1);
    }
    if (scene && (!selection.empty() || !objects.empty())) {
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);
        glDepthFunc(GL_LEQUAL);
        if (faceDragPreview || Dot(movePreview,movePreview)>0) glDisable(GL_DEPTH_TEST);
        glColor3f(1,0.44f,0.18f);
        for (auto index:selection) if (index<scene->shapes.size()) {
            const auto& original=scene->shapes[index];
            const auto previewMesh=meshPreview.find(index);
            const bool rebuilt=previewMesh!=meshPreview.end();
            const auto& shape=rebuilt ? previewMesh->second.shapes.front() : original;
            const auto wire=[&](Vec3 point) {
                if (rotation && (original.brush || original.nativeWall || original.nativePolygon)) point=rotation->Point(point);
                point=Shown(point+(translate && !rebuilt ? movePreview : Vec3{}));
                glVertex3f(point.x,point.y,point.z);
            };
            if (!shape.faces.empty()) {
                for (size_t i=0;i<shape.faces.size();++i) {
                    const auto& face=shape.faces[i];
                    glBegin(GL_LINE_LOOP);
                    for (auto p:face.winding) wire(p+original.offset+face.normal*0.02f);
                    glEnd();
                }
            } else for (size_t i=0;i+2<shape.points.size();i+=3) {
                glBegin(GL_LINE_LOOP);
                const auto offset=rebuilt ? original.offset : Vec3{};
                wire(shape.points[i]+offset); wire(shape.points[i+1]+offset); wire(shape.points[i+2]+offset);
                glEnd();
            }
        }
        glColor3f(1,1,1);
        glDepthFunc(GL_LESS);
        glDisable(GL_DEPTH_TEST);
        if (ComponentMode(mode)) {
            const bool edgeMode=mode==EditMode::Edges;
            const auto& chosen=edgeMode ? edges : vertices;
            glPointSize(7);
            glBegin(GL_POINTS);
            for (auto index:selection) if (index<scene->shapes.size()) {
                const auto& shape=scene->shapes[index];
                const auto count=edgeMode ? shape.edges.size() : shape.handles.size();
                for (size_t i=0;i<count;++i) {
                    bool picked=chosen.count({index,i})!=0;
                    glColor3f(picked ? 1.f : 0.14f,picked ? 0.76f : 0.9f,0.22f);
                    const auto [a,b]=edgeMode ? shape.edges[i] : std::pair{i,i};
                    auto p=Shown((shape.handles[a]+shape.handles[b])*0.5f+(picked ? movePreview : Vec3{}));
                    glVertex3f(p.x,p.y,p.z);
                }
            }
            glEnd();
        }
        if (mode==EditMode::Move || (mode==EditMode::Vertices && !vertices.empty())) {
            const auto p=Shown(SelectionCenter(*scene,selection,vertices,objects))+movePreview;
            glLineWidth(3);
            glBegin(GL_LINES);
            for (int i=0;i<3;++i) {
                AxisColor(i);
                const auto end=p+Axes[i]*GizmoLength(p);
                glVertex3f(p.x,p.y,p.z);
                glVertex3f(end.x,end.y,end.z);
            }
            glEnd();
            glLineWidth(1);
        }
        if (mode==EditMode::Rotate) {
            const auto p=Shown(SelectionCenter(*scene,selection,{},objects));
            const float radius=Dot(p-position,forward)*2*RotationRingRadius/r.right;
            if (radius>0) {
                glColor3f(1,0.64f,0.22f);
                glLineWidth(2);
                glBegin(GL_LINE_LOOP);
                for (int i=0;i<64;++i) {
                    const float angle=i*(360.f/64)*Rad;
                    const auto v=p+(right*std::cos(angle)+up*std::sin(angle))*radius;
                    glVertex3f(v.x,v.y,v.z);
                }
                glEnd();
                glLineWidth(1);
            }
        }
        glColor3f(1,1,1);
    }
    if (draftGeometry && dragged) {
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_DEPTH_TEST);
        glColor3f(1,0.48f,0.21f);
        glBegin(GL_LINE_LOOP);
        glVertex3f(draftStart.x,draftStart.y,draftStart.z);
        glVertex3f(draftEnd.x,draftStart.y,draftStart.z);
        glVertex3f(draftEnd.x,draftEnd.y,draftStart.z);
        glVertex3f(draftStart.x,draftEnd.y,draftStart.z);
        glEnd();
        glColor3f(1,1,1);
    }
    if (use==Use::StudioFree && studioCamera) DrawStudioCamera();
    SwapBuffers(dc);
}
Vec3 Viewport::Ray(POINT cursor) const {
    RECT r{};
    GetClientRect(window,&r);
    const Vec3 forward={std::cos(yaw*Rad)*std::cos(pitch*Rad),std::sin(yaw*Rad)*std::cos(pitch*Rad),std::sin(pitch*Rad)};
    if (!r.right) return forward;
    const Vec3 right=Unit(Cross(forward,{0,0,1})),up=Cross(right,forward);
    return forward+right*((2.f*cursor.x-r.right)/r.right)
        +up*((r.bottom-2.f*cursor.y)/r.right);
}
Viewport::Hit Viewport::Pick(POINT cursor) const {
    if (!scene) return {};
    const auto ray=Ray(cursor);
    float best=std::numeric_limits<float>::infinity();
    Hit picked;
    for (size_t i=0;i<scene->shapes.size();++i) {
        const auto& shape=scene->shapes[i];
        if (shape.nativeFlat) continue;
        const auto& points=shape.points;
        for (size_t j=0;j+2<points.size();j+=3) {
            const Vec3 a=Shown(points[j]),ab=Shown(points[j+1])-a,ac=Shown(points[j+2])-a;
            const Vec3 b=Cross(ray,ac);
            const float determinant=Dot(ab,b);
            if (std::abs(determinant)<1e-7f) continue;
            const Vec3 offset=position-a,c=Cross(offset,ab);
            const float u=Dot(offset,b)/determinant,v=Dot(ray,c)/determinant,t=Dot(ac,c)/determinant;
            if (u>=0 && v>=0 && u+v<=1 && t>=1 && t<best) { best=t; picked.shape=i; }
        }
    }
    const Vec3 right{std::sin(yaw*Rad),-std::cos(yaw*Rad),0};
    for (const bool native:{false,true}) {
        const auto& list=native ? scene->nativeObjects : scene->objects;
        for (size_t i=0;i<list.size();++i) {
            const auto& object=list[i];
            const auto across=SpriteAcross(object,right),normal=Cross(across,{0,0,1});
            if (!SpriteFacesCamera(object,normal,position-object.origin)) continue;
            const float n=Dot(ray,normal);
            if (std::abs(n)<0.00001f) continue;
            const float t=Dot(object.origin-position,normal)/n;
            if (t<1 || t>best+0.02f) continue;
            const auto at=position+ray*t;
            float u=0.5f+Dot(at-object.origin,across)/Dot(across,across);
            const float v=1.f-(at.z-object.origin.z)/SpriteHeight(object);
            if (u<0 || u>1 || v<0 || v>1) continue;
            if (object.mirrored) u=1.f-u;
            if (const auto alpha=alphaMasks.find(bar ? "*bar/"+object.image : object.image);
                alpha!=alphaMasks.end() && object.model.empty()) {
                const auto x=std::min(int(u*MaskEdge),MaskEdge-1),y=std::min(int(v*MaskEdge),MaskEdge-1);
                if (alpha->second[y*MaskEdge+x]<128) continue;
            }
            best=t;
            picked.shape=size_t(-1);
            picked.position=at;
            picked.object={{native,native ? i : object.entity}};
        }
    }
    if (picked.shape==size_t(-1)) return picked;
    picked.position=position+ray*best;
    const auto& shape=scene->shapes[picked.shape];
    float cost=std::numeric_limits<float>::infinity();
    for (size_t i=0;i<shape.faces.size();++i) {
        const auto& face=shape.faces[i];
        if (face.winding.empty()) continue;
        const auto d=std::abs(Dot(face.normal,picked.position-shape.offset)+face.constant);
        if (d<cost && d<0.25f) { cost=d; picked.face=i; }
    }
    return picked;
}
void Viewport::Select(const Hit& hit,bool add) {
    if (hit.object) SendMessageW(GetParent(window),ObjectPicked,add,reinterpret_cast<LPARAM>(&*hit.object));
    else SendMessageW(GetParent(window),ShapeSelected,hit.shape,add);
}
FaceSelection Viewport::PickResize(POINT cursor,const Hit& hit) const {
    FaceSelection result;
    const auto selectedFace=faces.find(hit.shape);
    if (hit.face!=size_t(-1) && ((mode==EditMode::Faces && selection.count(hit.shape)) ||
        (selectedFace!=faces.end() && selectedFace->second.count(hit.face)))) {
        result[hit.shape].insert(hit.face);
    } else if (!selection.count(hit.shape)) {
        float best=13.f*13.f;
        size_t shapeIndex=size_t(-1),faceIndex=size_t(-1);
        for (auto index:selection) {
            const auto& shape=scene->shapes[index];
            if (!shape.brush) continue;
            for (size_t i=0;i<shape.faces.size();++i) {
                const auto& face=shape.faces[i];
                if (face.winding.empty()) continue;
                if (Dot(face.normal,position-shape.offset)+face.constant<-0.02f) continue;
                for (size_t j=0;j<face.winding.size();++j) {
                    POINT a,b;
                    if (!Project(Shown(face.winding[j]+shape.offset),a) ||
                        !Project(Shown(face.winding[(j+1)%face.winding.size()]+shape.offset),b)) continue;
                    const float dx=float(b.x-a.x),dy=float(b.y-a.y),len=dx*dx+dy*dy;
                    if (len<1.f) continue;
                    const float fraction=std::clamp(((cursor.x-a.x)*dx+(cursor.y-a.y)*dy)/len,0.f,1.f);
                    const float ex=cursor.x-a.x-dx*fraction,ey=cursor.y-a.y-dy*fraction;
                    const float distance=ex*ex+ey*ey;
                    if (distance<best) { best=distance; shapeIndex=index; faceIndex=i; }
                }
            }
        }
        if (shapeIndex!=size_t(-1)) result[shapeIndex].insert(faceIndex);
    }
    return result;
}
Vec3 Viewport::DragDelta(POINT cursor) const {
    const float x=float(cursor.x-moveStart.x),y=float(cursor.y-moveStart.y);
    const auto snapped=[&](float v) { return std::round(v/snap)*snap; };
    if (axis>=0) return direction*snapped((x*moveAxis.x+y*moveAxis.y)*moveUnits);
    const auto move=rightMove*x+upMove*y;
    return {snapped(move.x),snapped(move.y),snapped(move.z)};
}
void Viewport::ReportStudioCamera(bool finished) {
    const auto parent=GetParent(window);
    const auto id=static_cast<UINT_PTR>(GetDlgCtrlID(window));
    const StudioCameraNotice notice{{window,id,StudioCameraMoved},studioCamera->origin,finished};
    InvalidateRect(window,nullptr,FALSE);
    SendMessageW(parent,WM_NOTIFY,id,reinterpret_cast<LPARAM>(&notice));
}
void Viewport::UpdateStudioCamera(POINT cursor,bool finished) {
    const auto start=*studioDragOrigin;
    const float x=float(cursor.x-moveStart.x),y=float(cursor.y-moveStart.y);
    const auto offset=direction*((x*moveAxis.x+y*moveAxis.y)*moveUnits);
    const auto next=start+offset;
    const auto change=next-studioCamera->origin;
    studioCamera->origin=next;
    if (finished) {
        studioDragOrigin.reset();
        ReleaseCapture();
    }
    if (finished && Dot(offset,offset)>0) ReportStudioCamera(true);
    else if (Dot(change,change)>0) ReportStudioCamera(false);
}
void Viewport::UpdateGeometry(POINT cursor) {
    if (std::abs(cursor.x-moveStart.x)+std::abs(cursor.y-moveStart.y)<4 && !dragged) return;
    dragged=true;
    const auto delta=DragDelta(cursor);
    auto resize=dragFaces.empty() ? BrushResize{delta,{}} : PreviewResize(*scene,dragFaces,delta,snap);
    const auto change=resize.delta-movePreview;
    if (Dot(change,change)==0) return;
    const DragPreview preview{resize.delta,vertexDrag,dragFaces.empty() ? nullptr : &dragFaces};
    SendMessageW(GetParent(window),GeometryPreview,0,reinterpret_cast<LPARAM>(&preview));
}
LRESULT CALLBACK Viewport::Proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCCREATE) {
        auto self=static_cast<Viewport*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->window=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    auto self=reinterpret_cast<Viewport*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd,msg,w,l);
    const auto result=self->Handle(msg,w,l);
    if (msg==WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
        self->window=nullptr;
    }
    return result;
}
LRESULT Viewport::Handle(UINT msg,WPARAM w,LPARAM l) {
    const auto draftAt=[&](POINT mouse) {
        if (std::abs(mouse.x-moveStart.x)+std::abs(mouse.y-moveStart.y)<4 && !dragged) return;
        dragged=true;
        const auto ray=Ray(mouse);
        const float depth=std::abs(ray.z)>0.001f ? (draftStart.z-position.z)/ray.z : 0.f;
        const auto point=depth>2 && depth<=4096 ? position+ray*depth : draftStart+DragDelta(mouse);
        const auto round=[&](float v) { return std::round(v/snap)*snap; };
        auto dx=round(point.x)-draftStart.x,dy=round(point.y)-draftStart.y;
        if (w&(MK_SHIFT|MK_CONTROL)) {
            const auto side=std::max(std::abs(dx),std::abs(dy));
            dx=std::copysign(side,dx);
            dy=std::copysign(side,dy);
        }
        draftEnd=draftStart+Vec3{dx,dy,0};
        InvalidateRect(window,nullptr,FALSE);
    };
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(window,&paint);
        try { Draw(); } catch (...) { SetWindowTextW(GetParent(window),L"OE SDK - 3D preview error"); }
        EndPaint(window,&paint);
        return 0;
    }
    case WM_SIZE: InvalidateRect(window,nullptr,FALSE); return 0;
    case WM_DESTROY:
        if (context) {
            if (wglGetCurrentContext()==context) wglMakeCurrent(nullptr,nullptr);
            wglDeleteContext(context);
            context=nullptr;
        }
        if (dc) ReleaseDC(window,dc);
        dc=nullptr;
        program=0;
        textures.clear();
        alphaMasks.clear();
        return 0;
    case WM_LBUTTONDOWN:
        if (use==Use::StudioFixed) return 0;
        SetFocus(window);
        if (use==Use::StudioFree) {
            const POINT mouse{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            if (studioCamera && !drag && !studioDragOrigin && PickAxis(studioCamera->origin,mouse)) {
                studioDragOrigin=studioCamera->origin;
                moveStart=mouse;
                SetCapture(window);
                InvalidateRect(window,nullptr,FALSE);
            }
            return 0;
        }
        if (scene && !drag && !geometryDrag && !clickSelect && !draftGeometry && mode!=EditMode::Clip) {
            const POINT mouse{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            if ((w & (MK_CONTROL|MK_SHIFT))==(MK_CONTROL|MK_SHIFT)) {
                const auto hit=Pick(mouse);
                if (!hit.object && hit.face!=size_t(-1)) {
                    const std::pair face{hit.shape,hit.face};
                    SendMessageW(GetParent(window),FacePicked,w & MK_SHIFT,reinterpret_cast<LPARAM>(&face));
                    return 0;
                }
            }
            if (w & MK_CONTROL || ((w & MK_SHIFT) && !ComponentMode(mode))) {
                Select(Pick(mouse),true);
                return 0;
            }
            if (mode==EditMode::Rotate) {
                const auto pivot=SelectionCenter(*scene,selection,{},objects);
                POINT center{};
                if (Project(Shown(pivot),center) && RingDrag::Hit(center,mouse)) {
                    ring=RingDrag{center,mouse,{rotatePlane,pivot,0},rotateWall ? 90.f : 15.f};
                    SetCapture(window);
                } else Select(Pick(mouse),false);
                return 0;
            }
            moveStart=mouse;
            dragged=false;
            vertexDrag=ComponentMode(mode);
            if ((mode==EditMode::Move && (!selection.empty() || !objects.empty())) ||
                (mode==EditMode::Vertices && !vertices.empty())) {
                const auto pivot=Shown(SelectionCenter(*scene,selection,vertices,objects));
                if (PickAxis(pivot,mouse)) { geometryDrag=true; SetCapture(window); return 0; }
            }
            const auto freeMove=[&](Vec3 pivot,bool vertex) {
                RECT r{};
                GetClientRect(window,&r);
                const auto ground=Vec3{std::cos(yaw*Rad),std::sin(yaw*Rad),0};
                const auto depth=std::max(12.f,Dot(pivot-position,Ray({r.right/2,r.bottom/2})));
                const float units=2*depth/std::max(1L,r.right);
                rightMove=Vec3{ground.y,-ground.x,0}*units;
                upMove=(vertex || GetKeyState(VK_MENU)<0 ? Vec3{0,0,-1} : ground*(-1))*units;
                geometryDrag=true;
                SetCapture(window);
            };
            if (ComponentMode(mode)) {
                const bool edgeMode=mode==EditMode::Edges;
                const auto& chosen=edgeMode ? edges : vertices;
                std::pair<size_t,size_t> hit{size_t(-1),size_t(-1)};
                Vec3 pivot;
                float best=81;
                for (auto index:selection) if (index<scene->shapes.size()) {
                    const auto& shape=scene->shapes[index];
                    const auto count=edgeMode ? shape.edges.size() : shape.handles.size();
                    for (size_t i=0;i<count;++i) {
                        const auto [a,b]=edgeMode ? shape.edges[i] : std::pair{i,i};
                        POINT p{},q{};
                        if (!Project(Shown(shape.handles[a]),p) || !Project(Shown(shape.handles[b]),q)) continue;
                        const float dx=float(q.x-p.x),dy=float(q.y-p.y),length=dx*dx+dy*dy;
                        const float t=length>0 ? std::clamp(((mouse.x-p.x)*dx+(mouse.y-p.y)*dy)/length,0.f,1.f) : 0;
                        const float x=mouse.x-p.x-dx*t,y=mouse.y-p.y-dy*t;
                        const float d=x*x+y*y;
                        if (d<best || (d==best && chosen.count({index,i}))) {
                            best=d;
                            hit={index,i};
                            pivot=(shape.handles[a]+shape.handles[b])*0.5f;
                        }
                    }
                }
                if (w & MK_SHIFT || !chosen.count(hit))
                    SendMessageW(GetParent(window),edgeMode ? EdgePicked : VertexPicked,w & MK_SHIFT,reinterpret_cast<LPARAM>(&hit));
                if (!(w & MK_SHIFT) && hit.first!=size_t(-1)) freeMove(pivot,true);
                return 0;
            }
            const auto hit=Pick(mouse);
            dragFaces=PickResize(mouse,hit);
            if (!dragFaces.empty()) {
                const auto [index,indices]=*dragFaces.begin();
                const auto& shape=scene->shapes[index];
                const auto& face=shape.faces[*indices.begin()];
                direction=face.normal;
                const Vec3 pivot=hit.shape==index ? hit.position : face.winding.front()+shape.offset;
                const auto length=GizmoLength(pivot);
                POINT a{},b{};
                if (Project(Shown(pivot),a) && Project(Shown(pivot)+direction*length,b)) {
                    moveAxis={b.x-a.x,b.y-a.y};
                    const float span=float(moveAxis.x)*moveAxis.x+float(moveAxis.y)*moveAxis.y;
                    if (span>=36) moveUnits=length/span;
                    else { moveAxis={0,-32}; moveUnits=length/1024; }
                } else { moveAxis={0,-32}; moveUnits=length/1024; }
                ExpandCoincidentFaces(*scene,selection,dragFaces);
                axis=0;
                geometryDrag=true;
                SetCapture(window);
            } else if ((selection.count(hit.shape) && mode!=EditMode::Faces) ||
                       (mode==EditMode::Move && hit.object && objects.count(*hit.object))) {
                freeMove(hit.position,false);
            } else if (selection.empty() && objects.empty() && !hit.object && scene->worldEnd &&
                       mode==EditMode::Draw && !gridDrawingOnly) {
                const auto origin=hit.shape!=size_t(-1) ? hit.position : position+Ray(mouse)*128;
                const auto round=[&](float v) { return std::round(v/snap)*snap; };
                draftStart=draftEnd={round(origin.x),round(origin.y),round(origin.z)};
                freeMove(origin,false);
                geometryDrag=false;
                draftGeometry=true;
            } else {
                clickSelect=true;
                SetCapture(window);
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (use!=Use::MapEditor) {
            if (studioDragOrigin) UpdateStudioCamera({GET_X_LPARAM(l),GET_Y_LPARAM(l)},true);
            return 0;
        }
        if (ring) {
            auto result=ring->rotation;
            result.degrees=ring->Angle({GET_X_LPARAM(l),GET_Y_LPARAM(l)});
            ReleaseCapture();
            if (result.degrees!=0)
                SendMessageW(GetParent(window),RotateSelection,0,reinterpret_cast<LPARAM>(&result));
            return 0;
        }
        if (draftGeometry) {
            const POINT mouse{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            draftAt(mouse);
            const bool moved=dragged;
            const DraftBrush brush{draftStart,draftEnd,Projection::XY,(w&MK_CONTROL)!=0,true};
            ReleaseCapture();
            if (moved && brush.start.x!=brush.end.x && brush.start.y!=brush.end.y)
                SendMessageW(GetParent(window),BrushDrawn,0,reinterpret_cast<LPARAM>(&brush));
            else if (!moved) Select(Pick(mouse),false);
            return 0;
        }
        if (geometryDrag || clickSelect) {
            const POINT mouse{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            if (geometryDrag) UpdateGeometry(mouse);
            const ResizeDrag resized{std::move(dragFaces),movePreview};
            const Manipulation drag{movePreview};
            const bool wasClick=!dragged && axis<0 && !vertexDrag &&
                std::abs(mouse.x-moveStart.x)+std::abs(mouse.y-moveStart.y)<4;
            ReleaseCapture();
            if (!resized.faces.empty() && Dot(resized.delta,resized.delta)>0)
                SendMessageW(GetParent(window),FacesResized,0,reinterpret_cast<LPARAM>(&resized));
            else if (Dot(drag.delta,drag.delta)>0)
                SendMessageW(GetParent(window),GeometryMoved,0,reinterpret_cast<LPARAM>(&drag));
            else if (wasClick) Select(Pick(mouse),false);
        }
        return 0;
    case WM_RBUTTONDOWN:
        if (use==Use::StudioFixed || studioDragOrigin || geometryDrag || clickSelect || draftGeometry || ring) return 0;
        SetFocus(window);
        drag=true;
        last={GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        SetCapture(window);
        return 0;
    case WM_RBUTTONUP: if (drag) ReleaseCapture(); return 0;
    case WM_KILLFOCUS:
    case WM_CANCELMODE: CancelGesture(); return 0;
    case WM_CAPTURECHANGED:
        if (use!=Use::MapEditor) {
            drag=false;
            axis=-1;
            if (studioDragOrigin) {
                const auto change=studioCamera->origin-*studioDragOrigin;
                studioCamera->origin=*studioDragOrigin;
                studioDragOrigin.reset();
                if (Dot(change,change)>0) ReportStudioCamera(false);
            }
            InvalidateRect(window,nullptr,FALSE);
            return 0;
        }
        if (ring) {
            ring.reset();
            SendMessageW(GetParent(window),RotatePreview,0,0);
        }
        drag=geometryDrag=clickSelect=vertexDrag=draftGeometry=false;
        axis=-1;
        movePreview={};
        dragFaces.clear();
        SendMessageW(GetParent(window),GeometryPreview,0,0);
        InvalidateRect(window,nullptr,FALSE);
        return 0;
    case WM_MOUSEMOVE:
        if (studioDragOrigin) UpdateStudioCamera({GET_X_LPARAM(l),GET_Y_LPARAM(l)},false);
        else if (ring) {
            ring->rotation.degrees=ring->Angle({GET_X_LPARAM(l),GET_Y_LPARAM(l)});
            SendMessageW(GetParent(window),RotatePreview,0,reinterpret_cast<LPARAM>(&ring->rotation));
        } else if (draftGeometry) draftAt({GET_X_LPARAM(l),GET_Y_LPARAM(l)});
        else if (geometryDrag) UpdateGeometry({GET_X_LPARAM(l),GET_Y_LPARAM(l)});
        else if (drag) {
            const POINT now{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            yaw=std::remainder(yaw-0.27f*(now.x-last.x),360.f);
            pitch=std::clamp(pitch-0.27f*(now.y-last.y),-89.f,89.f);
            last=now;
            ReportCamera();
        }
        return 0;
    case WM_GETDLGCODE:
        if (use==Use::StudioFixed) return 0;
        if (l && (w==VK_ESCAPE || (w==VK_TAB && GetKeyState(VK_CONTROL)<0) || (w==VK_RETURN && mode==EditMode::Clip)))
            return DLGC_WANTMESSAGE;
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_MOUSEWHEEL:
    case WM_KEYDOWN: {
        if (use==Use::StudioFixed) return 0;
        if (use==Use::StudioFree) {
            if (msg==WM_KEYDOWN && w==VK_ESCAPE && CancelGesture()) return 0;
            if (studioDragOrigin) return 0;
        }
        const bool flightKey=w=='W' || w=='A' || w=='S' || w=='D' || w=='Q' || w=='E' ||
            w==VK_UP || w==VK_DOWN || w==VK_LEFT || w==VK_RIGHT;
        if (msg==WM_KEYDOWN && !(drag && flightKey)) {
            if (use==Use::MapEditor && SendMessageW(GetParent(window),EditorShortcut,w,1)) return 0;
            return DefWindowProcW(window,msg,w,l);
        }
        Vec3 f{std::cos(yaw*Rad),std::sin(yaw*Rad),0};
        Vec3 side{f.y,-f.x,0};
        float step=GetKeyState(VK_SHIFT)<0 ? 48.f : 12.f;
        if (msg==WM_MOUSEWHEEL) {
            f={f.x*std::cos(pitch*Rad),f.y*std::cos(pitch*Rad),std::sin(pitch*Rad)};
            position=position+f*(step*GET_WHEEL_DELTA_WPARAM(w)/WHEEL_DELTA);
        } else switch (w) {
        case 'W': case VK_UP: position=position+f*step; break;
        case 'S': case VK_DOWN: position=position-f*step; break;
        case 'A': case VK_LEFT: position=position-side*step; break;
        case 'D': case VK_RIGHT: position=position+side*step; break;
        case 'E': position.z+=step; break;
        case 'Q': position.z-=step; break;
        default: return DefWindowProcW(window,msg,w,l);
        }
        ReportCamera();
        return 0;
    }
    }
    return DefWindowProcW(window,msg,w,l);
}
}
