// [mk9] ReXGlue's ImGui overlays drawn by ReGPU's Present (see overlay.h).
#include "overlay.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <rex/logging.h>

using Microsoft::WRL::ComPtr;

namespace glue2gpu
{
namespace
{
constexpr uint32_t kFrames = 3;            // command allocators / upload buffers in flight
constexpr uint32_t kDescriptorSlots = 512; // SRVs: one per live overlay texture

// Pixels on the CPU; the GPU copy is made at the first replay (Present's thread).
struct TextureData
{
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
    bool linear = true;
    // Present's thread only:
    ComPtr<ID3D12Resource> resource;
    uint32_t slot = UINT32_MAX;
    ~TextureData();
};

class OverlayTexture final : public rex::ui::ImmediateTexture
{
public:
    OverlayTexture(std::shared_ptr<TextureData> data) : ImmediateTexture(data->width, data->height), data_(std::move(data)) {}
    const std::shared_ptr<TextureData>& data() const { return data_; }

private:
    std::shared_ptr<TextureData> data_;
};

struct CapturedDraw
{
    uint32_t count, index_offset;
    int32_t base_vertex;
    std::shared_ptr<TextureData> texture; // null: white
    uint32_t left, top, width, height;    // scissor, render target pixels
};
struct CapturedBatch
{
    std::vector<rex::ui::ImmediateVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<CapturedDraw> draws;
};
struct Recording
{
    uint32_t rt_w = 0, rt_h = 0;
    float coord_w = 0, coord_h = 0;
    std::vector<CapturedBatch> batches;
};

// ---- Present-side state (one overlay per process) --------------------------------------------
struct Gpu
{
    std::mutex mutex; // Present may be called from more than one ReGPU thread
    bool failed = false;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    DXGI_FORMAT pso_format = DXGI_FORMAT_UNKNOWN;
    ComPtr<ID3D12DescriptorHeap> srv_heap, rtv_heap;
    UINT srv_stride = 0;
    std::vector<uint32_t> free_slots;
    ComPtr<ID3D12CommandAllocator> allocators[kFrames];
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    HANDLE fence_event = nullptr;
    uint64_t frame_fence[kFrames] = {};
    std::atomic<uint64_t> next_fence{ 1 };
    uint32_t frame = 0;
    ComPtr<ID3D12Resource> upload[kFrames];
    uint64_t upload_size[kFrames] = {};
    // Textures released by the UI: their resource / slot, freed once the GPU is past them.
    struct Retired
    {
        ComPtr<ID3D12Resource> resource;
        uint32_t slot;
        uint64_t fence;
    };
    std::mutex retired_mutex;
    std::vector<Retired> retired;
    std::shared_ptr<TextureData> white;
};
Gpu g_gpu;

std::mutex g_recording_mutex;
std::shared_ptr<const Recording> g_latest;
std::atomic<bool> g_capturing_thread{ false };

std::atomic<bool (*)(void*, uint32_t, uint32_t)> g_callback{ nullptr };
std::atomic<void*> g_callback_user{ nullptr };

TextureData::~TextureData()
{
    if (!resource && slot == UINT32_MAX)
        return;
    std::lock_guard lock(g_gpu.retired_mutex);
    g_gpu.retired.push_back({ std::move(resource), slot, g_gpu.next_fence.load() });
}

class OverlayDrawer final : public rex::ui::ImmediateDrawer
{
public:
    std::unique_ptr<rex::ui::ImmediateTexture> CreateTexture(uint32_t width, uint32_t height,
                                                             rex::ui::ImmediateTextureFilter filter, bool,
                                                             const uint8_t* data) override
    {
        if (!width || !height)
            return nullptr;
        auto t = std::make_shared<TextureData>();
        t->width = width;
        t->height = height;
        t->linear = filter == rex::ui::ImmediateTextureFilter::kLinear;
        t->rgba.assign(data ? data : nullptr, data ? data + size_t(width) * height * 4 : nullptr);
        if (!data)
            t->rgba.assign(size_t(width) * height * 4, 0xFF);
        return std::make_unique<OverlayTexture>(std::move(t));
    }

    void Begin(rex::ui::UIDrawContext& ctx, float coord_w, float coord_h) override
    {
        rex::ui::ImmediateDrawer::Begin(ctx, coord_w, coord_h);
        capturing_ = g_capturing_thread.load(std::memory_order_relaxed);
        batch_open_ = false;
        if (!capturing_)
            return; // only recordings are drawn (by Present)
        building_ = Recording{};
        building_.rt_w = ctx.render_target_width();
        building_.rt_h = ctx.render_target_height();
        building_.coord_w = coordinate_space_width();
        building_.coord_h = coordinate_space_height();
    }

    void BeginDrawBatch(const rex::ui::ImmediateDrawBatch& b) override
    {
        batch_open_ = false;
        if (!capturing_ || b.vertex_count <= 0)
            return;
        CapturedBatch& batch = building_.batches.emplace_back();
        batch.vertices.assign(b.vertices, b.vertices + b.vertex_count);
        if (b.indices && b.index_count > 0)
            batch.indices.assign(b.indices, b.indices + b.index_count);
        else
        {
            batch.indices.resize(size_t(b.vertex_count));
            for (int i = 0; i < b.vertex_count; ++i)
                batch.indices[size_t(i)] = uint16_t(i);
        }
        batch_open_ = true;
    }

    void Draw(const rex::ui::ImmediateDraw& draw) override
    {
        if (!capturing_ || !batch_open_ || draw.count <= 0 ||
            draw.primitive_type != rex::ui::ImmediatePrimitiveType::kTriangles)
            return;
        uint32_t l, t, w, h;
        if (!ScissorToRenderTarget(draw, l, t, w, h))
            return;
        std::shared_ptr<TextureData> tex;
        if (draw.texture)
            tex = static_cast<OverlayTexture*>(draw.texture)->data();
        building_.batches.back().draws.push_back(
            { uint32_t(draw.count), uint32_t(draw.index_offset), draw.base_vertex, std::move(tex), l, t, w, h });
    }

    void EndDrawBatch() override { batch_open_ = false; }

    void End() override
    {
        if (capturing_)
        {
            auto done = std::make_shared<const Recording>(std::move(building_));
            building_ = Recording{};
            std::lock_guard lock(g_recording_mutex);
            g_latest = std::move(done);
        }
        capturing_ = false;
        rex::ui::ImmediateDrawer::End();
    }

private:
    bool capturing_ = false;
    bool batch_open_ = false;
    Recording building_;
};

constexpr char kShaderHlsl[] = R"(
cbuffer Ortho : register(b0) { float2 scale; float2 translate; };
Texture2D tex : register(t0);
SamplerState samp : register(s0);
struct VsIn { float2 pos : POSITION; float2 uv : TEXCOORD; float4 color : COLOR; };
struct VsOut { float4 pos : SV_Position; float2 uv : TEXCOORD; float4 color : COLOR; };
VsOut vs_main(VsIn i) {
  VsOut o;
  o.pos = float4(i.pos * scale + translate, 0.0, 1.0);
  o.uv = i.uv;
  o.color = i.color;
  return o;
}
float4 ps_main(VsOut i) : SV_Target { return i.color * tex.Sample(samp, i.uv); }
)";

bool Compile(const char* entry, const char* target, ComPtr<ID3DBlob>& out)
{
    ComPtr<ID3DBlob> errors;
    if (FAILED(D3DCompile(kShaderHlsl, sizeof(kShaderHlsl) - 1, "mk9_overlay", nullptr, nullptr, entry, target,
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &errors)))
    {
        REXLOG_ERROR("overlay: {} failed to compile: {}", entry,
                     errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
        return false;
    }
    return true;
}

bool InitGpu(ID3D12Resource* back_buffer)
{
    Gpu& g = g_gpu;
    if (g.device)
        return true;
    if (g.failed)
        return false;
    g.failed = true; // until everything below succeeded
    if (FAILED(back_buffer->GetDevice(IID_PPV_ARGS(&g.device))))
        return false;
    ID3D12Device* d = g.device.Get();

    D3D12_DESCRIPTOR_RANGE range{ D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 };
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = { 0, 0, 4 };
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = { 1, &range };
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rs{ 2, params, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT };
    ComPtr<ID3DBlob> blob, errors;
    if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
        FAILED(d->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&g.root))))
    {
        REXLOG_ERROR("overlay: root signature failed");
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC srv{ D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kDescriptorSlots,
                                    D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
    D3D12_DESCRIPTOR_HEAP_DESC rtv{ D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0 };
    if (FAILED(d->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&g.srv_heap))) ||
        FAILED(d->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&g.rtv_heap))))
        return false;
    g.srv_stride = d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (uint32_t i = kDescriptorSlots; i-- > 0;)
        g.free_slots.push_back(i);

    for (auto& a : g.allocators)
        if (FAILED(d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a))))
            return false;
    if (FAILED(d->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocators[0].Get(), nullptr,
                                    IID_PPV_ARGS(&g.list))))
        return false;
    g.list->Close();
    if (FAILED(d->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence))))
        return false;
    g.fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    auto white = std::make_shared<TextureData>();
    white->width = white->height = 1;
    white->rgba.assign(4, 0xFF);
    g.white = std::move(white);
    g.failed = false;
    REXLOG_INFO("overlay: ReGPU UI overlay ready");
    return true;
}

bool EnsurePso(DXGI_FORMAT format)
{
    Gpu& g = g_gpu;
    if (g.pso && g.pso_format == format)
        return true;
    ComPtr<ID3DBlob> vs, ps;
    if (!Compile("vs_main", "vs_5_0", vs) || !Compile("ps_main", "ps_5_0", ps))
        return false;
    const D3D12_INPUT_ELEMENT_DESC layout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = g.root.Get();
    p.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    p.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    auto& rt = p.BlendState.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D12_BLEND_SRC_ALPHA;
    rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = D3D12_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D12_BLEND_ONE;
    rt.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    rt.LogicOp = D3D12_LOGIC_OP_NOOP;
    rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    p.SampleMask = UINT_MAX;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.InputLayout = { layout, 3 };
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.NumRenderTargets = 1;
    p.RTVFormats[0] = format;
    p.SampleDesc.Count = 1;
    g.pso.Reset();
    if (FAILED(g.device->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&g.pso))))
    {
        REXLOG_ERROR("overlay: pipeline for format {} failed", uint32_t(format));
        return false;
    }
    g.pso_format = format;
    return true;
}

// Frees retired textures the GPU is past (Present's thread).
void FreeRetired()
{
    Gpu& g = g_gpu;
    const uint64_t done = g.fence->GetCompletedValue();
    std::lock_guard lock(g.retired_mutex);
    std::erase_if(g.retired, [&](Gpu::Retired& r) {
        if (r.fence > done)
            return false;
        if (r.slot != UINT32_MAX)
            g.free_slots.push_back(r.slot);
        return true;
    });
}

// Creates and uploads a texture's GPU copy, recording the copy into the open list.
bool EnsureTexture(TextureData& t, uint64_t& upload_cursor, uint8_t* upload_map, ID3D12Resource* upload_buffer,
                   uint64_t upload_capacity)
{
    Gpu& g = g_gpu;
    if (t.resource)
        return true;
    if (g.free_slots.empty())
        return false;
    const uint32_t row = t.width * 4;
    const uint32_t pitch = (row + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
    upload_cursor = (upload_cursor + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1) & ~uint64_t(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
    const uint64_t bytes = uint64_t(pitch) * t.height;
    if (upload_cursor + bytes > upload_capacity)
        return false; // next frame
    D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = t.width;
    desc.Height = t.height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    ComPtr<ID3D12Resource> resource;
    if (FAILED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&resource))))
        return false;
    for (uint32_t y = 0; y < t.height; ++y)
        std::memcpy(upload_map + upload_cursor + uint64_t(y) * pitch, t.rgba.data() + size_t(y) * row, row);
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = resource.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = upload_buffer;
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Offset = upload_cursor;
    src.PlacedFootprint.Footprint = { DXGI_FORMAT_R8G8B8A8_UNORM, t.width, t.height, 1, pitch };
    g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    g.list->ResourceBarrier(1, &b);
    upload_cursor += bytes;

    t.slot = g.free_slots.back();
    g.free_slots.pop_back();
    D3D12_CPU_DESCRIPTOR_HANDLE h = g.srv_heap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += SIZE_T(t.slot) * g.srv_stride;
    g.device->CreateShaderResourceView(resource.Get(), nullptr, h);
    t.resource = std::move(resource);
    t.rgba.clear();
    t.rgba.shrink_to_fit();
    return true;
}

uint64_t UploadBytesNeeded(const Recording& rec)
{
    uint64_t bytes = 0;
    for (const CapturedBatch& b : rec.batches)
    {
        bytes += b.vertices.size() * sizeof(rex::ui::ImmediateVertex) + 256;
        bytes += b.indices.size() * sizeof(uint16_t) + 256;
        for (const CapturedDraw& d : b.draws)
            if (d.texture && !d.texture->resource)
                bytes += uint64_t((d.texture->width * 4 + 255) & ~255u) * d.texture->height + 512;
    }
    return bytes + 4096;
}
} // namespace

void OverlayPresent(void* queue_ptr, void* back_buffer_ptr)
{
    auto* queue = static_cast<ID3D12CommandQueue*>(queue_ptr);
    auto* back_buffer = static_cast<ID3D12Resource*>(back_buffer_ptr);
    if (!queue || !back_buffer)
        return;
    const D3D12_RESOURCE_DESC bd = back_buffer->GetDesc();
    const uint32_t w = uint32_t(bd.Width), h = bd.Height;

    // The game decides whether anything is shown, and records the next frame on its UI thread.
    auto callback = g_callback.load();
    if (!callback || !callback(g_callback_user.load(), w, h))
    {
        std::lock_guard lock(g_recording_mutex);
        g_latest.reset();
        return;
    }
    std::shared_ptr<const Recording> rec;
    {
        std::lock_guard lock(g_recording_mutex);
        rec = g_latest;
    }
    if (!rec || rec->batches.empty() || !rec->rt_w || !rec->rt_h)
        return;

    Gpu& g = g_gpu;
    std::lock_guard lock(g.mutex);
    if (!InitGpu(back_buffer) || !EnsurePso(bd.Format))
        return;
    FreeRetired();

    // This frame's allocator and upload buffer, once the GPU is done with their last use.
    const uint32_t f = g.frame++ % kFrames;
    if (g.fence->GetCompletedValue() < g.frame_fence[f])
    {
        g.fence->SetEventOnCompletion(g.frame_fence[f], g.fence_event);
        WaitForSingleObject(g.fence_event, 1000);
    }
    const uint64_t need = UploadBytesNeeded(*rec);
    if (g.upload_size[f] < need)
    {
        const uint64_t size = std::max<uint64_t>(need * 2, 1 << 20);
        D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_UPLOAD };
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        g.upload[f].Reset();
        if (FAILED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                     D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                     IID_PPV_ARGS(&g.upload[f]))))
        {
            g.upload_size[f] = 0;
            return;
        }
        g.upload_size[f] = size;
    }
    uint8_t* map = nullptr;
    const D3D12_RANGE none{ 0, 0 };
    if (FAILED(g.upload[f]->Map(0, &none, reinterpret_cast<void**>(&map))))
        return;
    uint64_t cursor = 0;

    g.allocators[f]->Reset();
    g.list->Reset(g.allocators[f].Get(), nullptr);

    // Textures first (copies outside the render pass).
    if (!g.white->resource)
        EnsureTexture(*g.white, cursor, map, g.upload[f].Get(), g.upload_size[f]);
    for (const CapturedBatch& b : rec->batches)
        for (const CapturedDraw& d : b.draws)
            if (d.texture)
                EnsureTexture(*d.texture, cursor, map, g.upload[f].Get(), g.upload_size[f]);

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = back_buffer;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    g.list->ResourceBarrier(1, &barrier);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = g.rtv_heap->GetCPUDescriptorHandleForHeapStart();
    g.device->CreateRenderTargetView(back_buffer, nullptr, rtv);
    g.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    // The recording was made for rec->rt_w x rec->rt_h; scale it to this back buffer.
    const float sx = float(w) / float(rec->rt_w), sy = float(h) / float(rec->rt_h);
    const D3D12_VIEWPORT vp{ 0, 0, float(w), float(h), 0, 1 };
    g.list->RSSetViewports(1, &vp);
    g.list->SetGraphicsRootSignature(g.root.Get());
    ID3D12DescriptorHeap* heaps[] = { g.srv_heap.Get() };
    g.list->SetDescriptorHeaps(1, heaps);
    g.list->SetPipelineState(g.pso.Get());
    g.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const float ortho[4] = { 2.0f / rec->coord_w, -2.0f / rec->coord_h, -1.0f, 1.0f };
    g.list->SetGraphicsRoot32BitConstants(0, 4, ortho, 0);
    const D3D12_GPU_DESCRIPTOR_HANDLE srv_base = g.srv_heap->GetGPUDescriptorHandleForHeapStart();

    for (const CapturedBatch& b : rec->batches)
    {
        if (b.vertices.empty() || b.draws.empty())
            continue;
        const uint64_t vbytes = b.vertices.size() * sizeof(rex::ui::ImmediateVertex);
        const uint64_t ibytes = b.indices.size() * sizeof(uint16_t);
        cursor = (cursor + 255) & ~uint64_t(255);
        if (cursor + vbytes + 256 + ibytes > g.upload_size[f])
            break;
        std::memcpy(map + cursor, b.vertices.data(), vbytes);
        const D3D12_VERTEX_BUFFER_VIEW vbv{ g.upload[f]->GetGPUVirtualAddress() + cursor, UINT(vbytes),
                                            UINT(sizeof(rex::ui::ImmediateVertex)) };
        cursor = (cursor + vbytes + 255) & ~uint64_t(255);
        std::memcpy(map + cursor, b.indices.data(), ibytes);
        const D3D12_INDEX_BUFFER_VIEW ibv{ g.upload[f]->GetGPUVirtualAddress() + cursor, UINT(ibytes),
                                           DXGI_FORMAT_R16_UINT };
        cursor += ibytes;
        g.list->IASetVertexBuffers(0, 1, &vbv);
        g.list->IASetIndexBuffer(&ibv);
        for (const CapturedDraw& d : b.draws)
        {
            const TextureData& t = d.texture && d.texture->resource ? *d.texture : *g.white;
            if (!t.resource)
                continue;
            const D3D12_RECT rc{ LONG(d.left * sx), LONG(d.top * sy), LONG((d.left + d.width) * sx + 0.5f),
                                 LONG((d.top + d.height) * sy + 0.5f) };
            g.list->RSSetScissorRects(1, &rc);
            D3D12_GPU_DESCRIPTOR_HANDLE srv = srv_base;
            srv.ptr += UINT64(t.slot) * g.srv_stride;
            g.list->SetGraphicsRootDescriptorTable(1, srv);
            g.list->DrawIndexedInstanced(d.count, 1, d.index_offset, d.base_vertex, 0);
        }
    }
    g.upload[f]->Unmap(0, nullptr);

    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    g.list->ResourceBarrier(1, &barrier);
    if (FAILED(g.list->Close()))
        return;
    ID3D12CommandList* lists[] = { g.list.Get() };
    queue->ExecuteCommandLists(1, lists);
    const uint64_t value = g.next_fence.fetch_add(1);
    g.frame_fence[f] = value;
    queue->Signal(g.fence.Get(), value);
}
} // namespace glue2gpu

extern "C" rex::ui::ImmediateDrawer* mk9_regpu_create_overlay_drawer()
{
    return new glue2gpu::OverlayDrawer();
}

extern "C" void mk9_regpu_set_overlay_callback(bool (*callback)(void*, uint32_t, uint32_t), void* user)
{
    glue2gpu::g_callback_user.store(user);
    glue2gpu::g_callback.store(callback);
}

extern "C" void mk9_regpu_overlay_capture(rex::ui::ImmediateDrawer* drawer, uint32_t width, uint32_t height,
                                         void (*draw)(void*, rex::ui::UIDrawContext&), void* user)
{
    if (!drawer || !draw || !width || !height)
        return;
    rex::ui::AppUIDrawContext ctx(width, height);
    glue2gpu::g_capturing_thread.store(true, std::memory_order_relaxed);
    draw(user, ctx);
    glue2gpu::g_capturing_thread.store(false, std::memory_order_relaxed);
}
