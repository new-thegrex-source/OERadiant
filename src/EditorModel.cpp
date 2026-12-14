#include "EditorModel.h"
#include <cmath>
#include <cstring>
#include <cstdint>
#include <stdexcept>

namespace oeedit {
namespace {
template<class T>
T Read(std::string_view bytes,size_t offset) {
    if (offset>bytes.size() || sizeof(T)>bytes.size()-offset)
        throw std::runtime_error("Truncated MD3 record.");
    T result;
    std::memcpy(&result,bytes.data()+offset,sizeof(T));
    return result;
}
size_t Offset(std::string_view bytes,size_t at,size_t length) {
    const auto offset=Read<int32_t>(bytes,at);
    if (offset<0 || size_t(offset)>bytes.size() || length>bytes.size()-offset)
        throw std::runtime_error("MD3 data offset is invalid.");
    return size_t(offset);
}
}
Scene ReadPreviewMD3(std::string_view bytes,bool useModelMaterials) {
    if (bytes.size()<108 || bytes.substr(0,4)!="IDP3" || Read<int32_t>(bytes,4)!=15)
        throw std::runtime_error("The preview model must be an MD3 version 15 file.");
    const int surfaces=Read<int32_t>(bytes,84);
    if (surfaces<1 || surfaces>64) throw std::runtime_error("Invalid number of MD3 surfaces.");
    size_t at=Offset(bytes,100,108);
    Scene scene;
    if (useModelMaterials) {
        const auto bounds=Offset(bytes,92,56);
        for (size_t i=0;i<3;++i) {
            scene.modelMins[i]=Read<float>(bytes,bounds+i*4);
            scene.modelMaxs[i]=Read<float>(bytes,bounds+(i+3)*4);
        }
    }
    for (int i=0;i<surfaces;++i) {
        auto surf=bytes.substr(at);
        if (surf.substr(0,4)!="IDP3") throw std::runtime_error("Invalid MD3 surface.");
        const auto end=Offset(surf,104,0);
        if (end<108) throw std::runtime_error("Invalid MD3 surface size.");
        surf=surf.substr(0,end);
        const auto count=Read<int32_t>(surf,80),triangles=Read<int32_t>(surf,84);
        if (count<=0 || count>4096 || triangles<0 || triangles>8192) throw std::runtime_error("Invalid MD3 mesh size.");
        const auto indexes=Offset(surf,88,size_t(triangles)*12);
        const auto st=Offset(surf,96,size_t(count)*8);
        const auto xyz=Offset(surf,100,size_t(count)*8);
        std::string material="__studio_preview";
        if (useModelMaterials && Read<int32_t>(surf,76)>0) {
            const auto shader=Offset(surf,92,68);
            const auto name=surf.substr(shader,64);
            material=name.substr(0,name.find('\0'));
        }
        auto& vertices=scene.surfaces[material];
        constexpr float normalAngleScale=6.28318530718f/255.f;
        for (int t=0;t<triangles;++t) {
            Vertex tri[3];
            for (int j=0;j<3;++j) {
                const auto index=Read<int32_t>(surf,indexes+size_t(t)*12+j*4);
                if (index<0 || index>=count) throw std::runtime_error("Invalid MD3 triangle index.");
                const auto point=xyz+index*8;
                tri[j].p={Read<int16_t>(surf,point)/64.f,Read<int16_t>(surf,point+2)/64.f,
                    Read<int16_t>(surf,point+4)/64.f};
                const auto packed=Read<uint16_t>(surf,point+6);
                const float latitude=(packed>>8)*normalAngleScale;
                const float longitude=(packed&255)*normalAngleScale;
                const float sinLongitude=std::sin(longitude);
                tri[j].n={std::cos(latitude)*sinLongitude,std::sin(latitude)*sinLongitude,std::cos(longitude)};
                tri[j].s=Read<float>(surf,st+index*8);
                tri[j].t=Read<float>(surf,st+index*8+4);
                if (!std::isfinite(tri[j].s) || !std::isfinite(tri[j].t))
                    throw std::runtime_error("Invalid MD3 texture coordinates.");
            }
            vertices.insert(vertices.end(),std::begin(tri),std::end(tri));
        }
        at+=end;
    }
    if (scene.surfaces.empty()) throw std::runtime_error("The MD3 has no visible geometry.");
    return scene;
}
}
