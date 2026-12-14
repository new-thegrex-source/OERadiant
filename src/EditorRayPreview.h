#pragma once
#include "EditorViewport.h"
#include <memory>

namespace oeedit {
class RayPreview {
public:
    RayPreview();
    ~RayPreview();
    void SetMaterial(const std::array<Image,MaterialChannels.size()>& maps);
    void SetModel(const Scene& scene);
    const Image& Draw(int width,int height,Vec3 eye,Vec3 forward,Vec3 right,Vec3 up);
private:
    struct Device;
    std::unique_ptr<Device> gpu;
};
}
