#include "EditorRayPreview.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <dxcapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace oeedit {
namespace {
using Microsoft::WRL::ComPtr;
constexpr unsigned TextureEdge=512;
constexpr unsigned TexturePixels=TextureEdge*TextureEdge;
static_assert(sizeof(Vertex)==32);

const char shaderSource[]=R"hlsl(
RaytracingAccelerationStructure geometry : register(t0);
struct Vertex { float3 p; float3 n; float2 uv; };
StructuredBuffer<Vertex> vertices : register(t1);
StructuredBuffer<uint> texels : register(t2);
RWByteAddressBuffer outputPixels : register(u0);
cbuffer View : register(b0) {
    float3 eye; uint width;
    float3 forward; uint height;
    float3 right; uint maps;
    float3 up; uint edge;
};

float4 ReadPixel(uint map, int2 p) {
    p = (p + int(edge)) % int(edge);
    uint color=texels[map*edge*edge+p.y*edge+p.x];
    return float4(color&255,(color>>8)&255,(color>>16)&255,color>>24)/255.0;
}
float4 Material(uint map,float2 uv,float4 missing) {
    if (!(maps & (1u<<map))) return missing;
    float2 at=frac(uv)*edge-0.5;
    int2 p=(int2)floor(at);
    float2 f=frac(at);
    return lerp(lerp(ReadPixel(map,p),ReadPixel(map,p+int2(1,0)),f.x),
                lerp(ReadPixel(map,p+int2(0,1)),ReadPixel(map,p+1),f.x),f.y);
}
float2 UV(uint primitive,float2 bary) {
    uint first=primitive*3;
    return vertices[first].uv*(1-bary.x-bary.y)+vertices[first+1].uv*bary.x+vertices[first+2].uv*bary.y;
}
bool Trace(float3 o,float3 dir,out uint primitive,out float2 bary,out float distance) {
    RayDesc ray;
    ray.Origin=o; ray.Direction=dir; ray.TMin=0.001; ray.TMax=65536;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(geometry,RAY_FLAG_NONE,255,ray);
    while (q.Proceed()) {
        if (q.CandidateType()==CANDIDATE_NON_OPAQUE_TRIANGLE &&
            Material(0,UV(q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()),1).a>=0.5)
            q.CommitNonOpaqueTriangleHit();
    }
    primitive=0; bary=0; distance=0;
    if (q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT) return false;
    primitive=q.CommittedPrimitiveIndex();
    bary=q.CommittedTriangleBarycentrics();
    distance=q.CommittedRayT();
    return true;
}
float3 StudioEnvironment(float3 dir) {
    float key=pow(saturate(dot(dir,normalize(float3(-0.52,-0.58,0.65)))),10);
    float fill=pow(saturate(dot(dir,normalize(float3(0.75,0.35,0.55)))),8);
    return 0.08+float3(0.34,0.30,0.27)*key+float3(0.18,0.24,0.31)*fill;
}
float3 Shaded(float3 p,float3 dir,uint primitive,float2 bary) {
    Vertex a=vertices[primitive*3], b=vertices[primitive*3+1], c=vertices[primitive*3+2];
    float3 gn=normalize(cross(b.p-a.p,c.p-a.p));
    if (dot(gn,dir)>0) gn=-gn;
    float3 n=normalize(a.n*(1-bary.x-bary.y)+b.n*bary.x+c.n*bary.y);
    if (dot(n,gn)<0) n=-n;
    float2 ab=b.uv-a.uv,ac=c.uv-a.uv;
    float det=ab.x*ac.y-ab.y*ac.x;
    float3 tangent=abs(det)>0.000001 ? ((b.p-a.p)*ac.y-(c.p-a.p)*ab.y)/det :
        cross(abs(n.z)<0.9 ? float3(0,0,1) : float3(0,1,0),n);
    tangent=normalize(tangent-n*dot(n,tangent));
    float3 bitangent=normalize(cross(n,tangent))*(det<0 ? -1 : 1);
    float2 uv=UV(primitive,bary);
    if (maps & 4) {
        float h=Material(2,uv,0.5).r-0.5;
        uv-=float2(dot(dir,tangent),dot(dir,bitangent))*h*0.035/max(0.2,dot(-dir,n));
    }
    float3 materialNormal=Material(1,uv,float4(0.5,0.5,1,1)).rgb*2-1;
    n=normalize(tangent*materialNormal.x+bitangent*materialNormal.y+n*materialNormal.z);
    const float3 base=pow(Material(0,uv,float4(0.65,0.65,0.65,1)).rgb,2.2);
    const float ao=Material(3,uv,1).r;
    const float roughness=clamp(Material(4,uv,0.55).r,0.045,1.0);
    const float metal=Material(5,uv,0).r;
    const float specular=Material(6,uv,0.5).r;
    const float3 f0=lerp(0.08*specular,base,metal);
    const float3 view=-dir;
    const float3 directions[2]={normalize(float3(-0.52,-0.58,0.65)),normalize(float3(0.75,0.35,0.55))};
    const float3 colors[2]={float3(1.8,1.54,1.29),float3(0.45,0.57,0.76)};
    const float3 diffuse=base*(1-metal);
    float3 color=diffuse*ao*0.27;
    uint ignored; float2 uvIgnored; float t;
    [unroll] for (uint i=0;i<2;++i) {
        const float3 light=directions[i];
        const float nl=saturate(dot(n,light)),nv=max(0.01,dot(n,view));
        if (nl<=0 || dot(gn,light)<=0 || Trace(p+gn*0.045,light,ignored,uvIgnored,t)) continue;
        const float3 halfVector=normalize(light+view);
        const float nh=saturate(dot(n,halfVector));
        const float a2=roughness*roughness*roughness*roughness;
        const float denominator=max(0.0001,nh*nh*(a2-1)+1);
        const float distribution=a2/(3.14159*denominator*denominator);
        const float k=(roughness+1)*(roughness+1)/8;
        const float visibility=(nl/(nl*(1-k)+k))*(nv/(nv*(1-k)+k));
        const float3 fresnel=f0+(1-f0)*pow(1-saturate(dot(view,halfVector)),5);
        color+=colors[i]*nl*(diffuse/3.14159+(distribution*visibility*fresnel)/max(0.01,4*nl*nv));
    }
    const float3 reflected=normalize(lerp(reflect(dir,n),n,roughness*roughness));
    float3 incoming=StudioEnvironment(reflected);
    if (dot(gn,reflected)>0 && Trace(p+gn*0.055,reflected,ignored,uvIgnored,t))
        incoming=pow(Material(0,UV(ignored,uvIgnored),0.6).rgb,2.2)*0.15;
    return color + incoming*f0*ao;
}
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID) {
    if (id.x>=width || id.y>=height) return;
    const float2 at=(2*(float2(id.xy)+0.5)-float2(width,height))/width;
    const float3 dir=normalize(forward+right*at.x-up*at.y);
    uint primitive; float2 bary; float distance;
    float3 color=float3(0.034,0.042,0.054)+0.015*saturate(dir.z+0.3);
    if (Trace(eye,dir,primitive,bary,distance)) color=Shaded(eye+dir*distance,dir,primitive,bary);
    uint3 pixel=(uint3)(pow(saturate(color/(1+color*0.45)),1/2.2)*255+0.5);
    outputPixels.Store(4*(id.y*width+id.x),pixel.r|(pixel.g<<8)|(pixel.b<<16)|0xff000000);
}
)hlsl";

void Check(HRESULT hr,const char* message) {
    if (FAILED(hr)) throw std::runtime_error(message);
}
D3D12_HEAP_PROPERTIES Heap(D3D12_HEAP_TYPE type) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type=type;
    heap.CreationNodeMask=heap.VisibleNodeMask=1;
    return heap;
}
ComPtr<ID3DBlob> RootSignature() {
    D3D12_ROOT_PARAMETER params[5]{};
    params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues=16;
    for (UINT i=0;i<3;++i) {
        params[i+1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[i+1].Descriptor.ShaderRegister=i;
    }
    params[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters=5;
    desc.pParameters=params;
    ComPtr<ID3DBlob> blob;
    Check(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),
          "Could not define the RTX preview resources.");
    return blob;
}
struct CompilerLibrary {
    HMODULE module{};
    ~CompilerLibrary() { if (module) FreeLibrary(module); }
};
}

struct RayPreview::Device {
    CompilerLibrary dxcompiler;
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList4> commands;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12Resource> mesh, texture, blas, tlas, output, readback;
    UINT64 submitted{};
    UINT mapFlags{};
    Image pixels;

    Device();
    ComPtr<ID3D12Resource> Buffer(UINT64 size,D3D12_HEAP_TYPE heap,D3D12_RESOURCE_STATES state,
                                 D3D12_RESOURCE_FLAGS flags=D3D12_RESOURCE_FLAG_NONE) const;
    ComPtr<ID3D12Resource> Upload(const void* data,size_t bytes) const;
    void Begin();
    void Finish();
    void BuildScene(const std::vector<Vertex>& vertices);
};

RayPreview::Device::Device() {
    ComPtr<IDXGIFactory6> factory;
    Check(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory)),"Could not enumerate DX12 preview adapters.");
    for (UINT i=0;;++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapterByGpuPreference(i,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(&adapter)))) break;
        DXGI_ADAPTER_DESC1 adapterInfo{};
        if (FAILED(adapter->GetDesc1(&adapterInfo)) || adapterInfo.Flags&DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        ComPtr<ID3D12Device5> candidate;
        if (FAILED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&candidate)))) continue;
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        if (SUCCEEDED(candidate->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5,&options,sizeof(options))) &&
            options.RaytracingTier>=D3D12_RAYTRACING_TIER_1_1) { device=std::move(candidate); break; }
    }
    if (!device) throw std::runtime_error("RTX material preview requires a graphics adapter with DXR 1.1.");
    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    Check(device->CreateCommandQueue(&queueDesc,IID_PPV_ARGS(&queue)),"Could not start the RTX preview queue.");
    Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)),
          "Could not allocate RTX preview commands.");
    Check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)),
          "Could not create the RTX preview command list.");
    Check(commands->Close(),"Could not close the RTX preview command list.");
    Check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"Could not create the RTX preview fence.");

    wchar_t executable[32768]{};
    const auto length=GetModuleFileNameW(nullptr,executable,ARRAYSIZE(executable));
    if (!length || length==ARRAYSIZE(executable)) throw std::runtime_error("Could not locate the DX12 shader compiler.");
    const auto dxc=std::filesystem::path(executable).parent_path()/L"dxcompiler.dll";
    dxcompiler.module=LoadLibraryExW(dxc.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dxcompiler.module) throw std::runtime_error("Could not load dxcompiler.dll for the RTX material preview.");
    const auto create=reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(dxcompiler.module,"DxcCreateInstance"));
    if (!create) throw std::runtime_error("The installed DX12 shader compiler could not be opened.");
    ComPtr<IDxcCompiler3> compiler;
    Check(create(CLSID_DxcCompiler,IID_PPV_ARGS(&compiler)),"Could not start the RTX preview shader compiler.");
    const DxcBuffer source{shaderSource,sizeof(shaderSource)-1,DXC_CP_UTF8};
    const wchar_t* args[]={L"-T",L"cs_6_5",L"-E",L"main",L"-O3"};
    ComPtr<IDxcResult> compiled;
    Check(compiler->Compile(&source,args,ARRAYSIZE(args),nullptr,IID_PPV_ARGS(&compiled)),
          "Could not compile the RTX preview shader.");
    HRESULT status{};
    Check(compiled->GetStatus(&status),"Could not read the RTX preview shader status.");
    if (FAILED(status)) {
        ComPtr<IDxcBlobUtf8> error;
        compiled->GetOutput(DXC_OUT_ERRORS,IID_PPV_ARGS(&error),nullptr);
        throw std::runtime_error(error ? error->GetStringPointer() : "Could not compile the RTX preview shader.");
    }
    ComPtr<IDxcBlob> shader;
    Check(compiled->GetOutput(DXC_OUT_OBJECT,IID_PPV_ARGS(&shader),nullptr),"Could not read the RTX preview shader.");
    const auto signature=RootSignature();
    Check(device->CreateRootSignature(0,signature->GetBufferPointer(),signature->GetBufferSize(),IID_PPV_ARGS(&root)),
          "Could not bind the RTX preview shader inputs.");
    D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
    compute.pRootSignature=root.Get();
    compute.CS={shader->GetBufferPointer(),shader->GetBufferSize()};
    Check(device->CreateComputePipelineState(&compute,IID_PPV_ARGS(&pipeline)),
          "Could not create the RTX preview pipeline.");
}

ComPtr<ID3D12Resource> RayPreview::Device::Buffer(UINT64 size,D3D12_HEAP_TYPE type,D3D12_RESOURCE_STATES state,
                                               D3D12_RESOURCE_FLAGS flags) const {
    const auto heap=Heap(type);
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width=size;
    desc.Height=1;
    desc.DepthOrArraySize=1;
    desc.MipLevels=1;
    desc.SampleDesc.Count=1;
    desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags=flags;
    ComPtr<ID3D12Resource> buffer;
    Check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,IID_PPV_ARGS(&buffer)),
          "Could not allocate a buffer for the RTX material preview.");
    return buffer;
}
ComPtr<ID3D12Resource> RayPreview::Device::Upload(const void* data,size_t bytes) const {
    auto buffer=Buffer(bytes,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped=nullptr;
    D3D12_RANGE empty{};
    Check(buffer->Map(0,&empty,&mapped),"Could not upload RTX preview data.");
    std::memcpy(mapped,data,bytes);
    buffer->Unmap(0,nullptr);
    return buffer;
}
void RayPreview::Device::Begin() {
    Check(allocator->Reset(),"Could not reset RTX preview commands.");
    Check(commands->Reset(allocator.Get(),pipeline.Get()),"Could not record RTX preview commands.");
}
void RayPreview::Device::Finish() {
    Check(commands->Close(),"Could not finish RTX preview commands.");
    ID3D12CommandList* lists[]={commands.Get()};
    queue->ExecuteCommandLists(1,lists);
    Check(queue->Signal(fence.Get(),++submitted),"Could not submit RTX preview commands.");
    Check(fence->SetEventOnCompletion(submitted,nullptr),"Could not wait for the RTX preview.");
    Check(device->GetDeviceRemovedReason(),"The RTX preview device stopped responding.");
}
void RayPreview::Device::BuildScene(const std::vector<Vertex>& vertices) {
    mesh=Upload(vertices.data(),vertices.size()*sizeof(Vertex));
    D3D12_RAYTRACING_GEOMETRY_DESC geometry{};
    geometry.Type=D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geometry.Triangles.VertexBuffer={mesh->GetGPUVirtualAddress(),sizeof(Vertex)};
    geometry.Triangles.VertexCount=static_cast<UINT>(vertices.size());
    geometry.Triangles.VertexFormat=DXGI_FORMAT_R32G32B32_FLOAT;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bottom{},top{};
    bottom.Inputs.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    bottom.Inputs.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
    bottom.Inputs.NumDescs=1;
    bottom.Inputs.pGeometryDescs=&geometry;
    top.Inputs.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    top.Inputs.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
    top.Inputs.NumDescs=1;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO b{},t{};
    device->GetRaytracingAccelerationStructurePrebuildInfo(&bottom.Inputs,&b);
    device->GetRaytracingAccelerationStructurePrebuildInfo(&top.Inputs,&t);
    if (!b.ResultDataMaxSizeInBytes || !t.ResultDataMaxSizeInBytes)
        throw std::runtime_error("Could not build RTX geometry for this MD3.");
    blas=Buffer(b.ResultDataMaxSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    tlas=Buffer(t.ResultDataMaxSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    const auto bottomScratch=Buffer(std::max<UINT64>(256,b.ScratchDataSizeInBytes),D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    const auto topScratch=Buffer(std::max<UINT64>(256,t.ScratchDataSizeInBytes),D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    D3D12_RAYTRACING_INSTANCE_DESC instance{};
    instance.Transform[0][0]=instance.Transform[1][1]=instance.Transform[2][2]=1;
    instance.InstanceMask=255;
    instance.AccelerationStructure=blas->GetGPUVirtualAddress();
    const auto instances=Upload(&instance,sizeof(instance));
    bottom.DestAccelerationStructureData=blas->GetGPUVirtualAddress();
    bottom.ScratchAccelerationStructureData=bottomScratch->GetGPUVirtualAddress();
    top.DestAccelerationStructureData=tlas->GetGPUVirtualAddress();
    top.ScratchAccelerationStructureData=topScratch->GetGPUVirtualAddress();
    top.Inputs.InstanceDescs=instances->GetGPUVirtualAddress();
    Begin();
    commands->BuildRaytracingAccelerationStructure(&bottom,0,nullptr);
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource=blas.Get();
    commands->ResourceBarrier(1,&barrier);
    commands->BuildRaytracingAccelerationStructure(&top,0,nullptr);
    barrier.UAV.pResource=tlas.Get();
    commands->ResourceBarrier(1,&barrier);
    Finish();
}

RayPreview::RayPreview() : gpu(std::make_unique<Device>()) {}
RayPreview::~RayPreview()=default;
void RayPreview::SetMaterial(const std::array<Image,MaterialChannels.size()>& maps) {
    std::vector<uint32_t> texels(TexturePixels*maps.size());
    gpu->mapFlags=0;
    for (size_t map=0;map<maps.size();++map) {
        const auto& image=maps[map];
        if (image.rgba.empty()) continue;
        gpu->mapFlags|=1u<<map;
        for (unsigned y=0;y<TextureEdge;++y) for (unsigned x=0;x<TextureEdge;++x) {
            const size_t offset=(size_t(y)*image.height/TextureEdge*image.width+x*image.width/TextureEdge)*4;
            std::memcpy(&texels[map*TexturePixels+y*TextureEdge+x],&image.rgba[offset],4);
        }
    }
    gpu->texture=gpu->Upload(texels.data(),texels.size()*sizeof(uint32_t));
}
void RayPreview::SetModel(const Scene& scene) {
    std::vector<Vertex> vertices;
    for (const auto& [material,surface]:scene.surfaces) vertices.insert(vertices.end(),surface.begin(),surface.end());
    if (vertices.empty() || vertices.size()>2000000) throw std::runtime_error("The model has no usable RTX geometry.");
    gpu->BuildScene(vertices);
}
const Image& RayPreview::Draw(int width,int height,Vec3 eye,Vec3 forward,Vec3 right,Vec3 up) {
    if (!gpu->mesh || !gpu->texture || width<=0 || height<=0) return gpu->pixels;
    const float scale=std::min(1.f,640.f/std::max(width,height));
    width=std::max(1,int(width*scale));
    height=std::max(1,int(height*scale));
    const size_t bytes=size_t(width)*height*4;
    if (!gpu->output || gpu->pixels.width!=width || gpu->pixels.height!=height) {
        gpu->output=gpu->Buffer(bytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        gpu->readback=gpu->Buffer(bytes,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        gpu->pixels={width,height,std::vector<unsigned char>(bytes)};
    }
    struct Constants { Vec3 eye; UINT width; Vec3 forward; UINT height; Vec3 right; UINT maps; Vec3 up; UINT edge; };
    static_assert(sizeof(Constants)==64);
    const Constants constants{eye,UINT(width),forward,UINT(height),right,gpu->mapFlags,up,TextureEdge};
    gpu->Begin();
    auto& cmd=gpu->commands;
    cmd->SetComputeRootSignature(gpu->root.Get());
    cmd->SetComputeRoot32BitConstants(0,16,&constants,0);
    cmd->SetComputeRootShaderResourceView(1,gpu->tlas->GetGPUVirtualAddress());
    cmd->SetComputeRootShaderResourceView(2,gpu->mesh->GetGPUVirtualAddress());
    cmd->SetComputeRootShaderResourceView(3,gpu->texture->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(4,gpu->output->GetGPUVirtualAddress());
    cmd->Dispatch((width+7)/8,(height+7)/8,1);
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition={gpu->output.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE};
    cmd->ResourceBarrier(1,&barrier);
    cmd->CopyResource(gpu->readback.Get(),gpu->output.Get());
    std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);
    cmd->ResourceBarrier(1,&barrier);
    gpu->Finish();
    void* mapped=nullptr;
    const D3D12_RANGE read{0,bytes},empty{};
    Check(gpu->readback->Map(0,&read,&mapped),"Could not read back the RTX material preview.");
    std::memcpy(gpu->pixels.rgba.data(),mapped,bytes);
    gpu->readback->Unmap(0,&empty);
    return gpu->pixels;
}
}
