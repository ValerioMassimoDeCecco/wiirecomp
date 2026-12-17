#pragma once
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <vector>
#include <string>
#include <fstream>
#include <iostream>
#include "gx_fifo.hpp"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace WiiPort {

// Shader HLSL che replica la combinazione TEV (Texture Environment) della GPU Hollywood
// Equazione TEV: Result = clamp(D + ((1 - C) * A + C * B) * Scale)
static const char* g_TevShaderHLSL = R"(
struct VS_INPUT {
    float3 pos   : POSITION;
    float4 color : COLOR;
    float2 uv    : TEXCOORD;
};

struct PS_INPUT {
    float4 pos   : SV_POSITION;
    float4 color : COLOR;
    float2 uv    : TEXCOORD;
};

cbuffer ScreenConstants : register(b0) {
    float4x4 u_Transform;
};

PS_INPUT VSMain(VS_INPUT input) {
    PS_INPUT output;
    output.pos   = mul(u_Transform, float4(input.pos, 1.0f));
    output.color = input.color;
    output.uv    = input.uv;
    return output;
}

Texture2D    g_Texture : register(t0);
SamplerState g_Sampler : register(s0);

float4 PSMain(PS_INPUT input) : SV_Target {
    float4 texColor = g_Texture.Sample(g_Sampler, input.uv);
    // TEV Stage 0: Modulazione tra colore vertice e texture
    float3 A = texColor.rgb;
    float3 B = input.color.rgb;
    float3 C = float3(1.0f, 1.0f, 1.0f);
    float3 D = float3(0.0f, 0.0f, 0.0f);

    float3 finalColor = saturate(D + ((1.0f - C) * A + C * B * texColor.rgb));
    float finalAlpha = texColor.a * input.color.a;

    return float4(finalColor, finalAlpha);
}
)";

class D3D12Renderer {
public:
    HWND hwnd = nullptr;
    uint32_t width = 1280;
    uint32_t height = 720;
    float displayAspect = 4.0f / 3.0f;
    bool interlaced = false;
    uint32_t fieldParity = 0;
    void SetDisplayAspect(float a) {
        if (a >= 0.5f && a <= 3.5f) displayAspect = a;
    }
    void SetInterlaced(bool v) { interlaced = v; }

    // Presentazione di un XFB interlacciato a campo singolo (TFBL == BFBL, il caso
    // normale): Weave mostra il frame intero, Bob duplica le righe del campo corrente.
    XfbDeinterlace deinterlace = XfbDeinterlace::Weave;
    void SetDeinterlace(XfbDeinterlace mode) { deinterlace = mode; }
    // Dump BMP del frame *presentato* (post conversione YUYV->RGBA, quindi cio' che
    // l'utente vede a meno del solo rescale D3D12): serve a confrontare il presenter
    // con uno screenshot di Dolphin senza salvarsi il solo XFB grezzo.
    // Upscale al centro del texel: e' il default perche' con il filtro lineare ogni riga di
    // glifo (1 pixel nel font 8x16) viene sfumata su 2-3 righe e la riga di base del testo
    // risulta dimezzata, cioe' le scritte sembrano tagliate in basso.
    // WII_PRESENT_FILTER=linear riporta al filtro bilineare (3D piu' morbido, testo sfumato).
    bool presentSharp = true;
    void SetPresentSharp(bool enabled) { presentSharp = enabled; }

    bool dumpPresentedFrame = false;
    bool dumpPresentedOnce = false; // una sola scrittura: cattura deterministica per frame
    std::string dumpPresentedPath = "native_present.bmp";
    uint64_t lastDumpTick = 0; // il dump periodico e' throttled: non si riscrive il BMP a ogni frame
    void SetPresentedFrameDump(bool enabled, const std::string& path = std::string()) {
        dumpPresentedFrame = enabled;
        if (!path.empty()) dumpPresentedPath = path;
    }
    // Scrive il prossimo frame presentato e poi smette (WII_DUMP_FRAME=<N>).
    void DumpNextPresentedFrame(const std::string& path) {
        dumpPresentedFrame = true;
        dumpPresentedOnce = true;
        if (!path.empty()) dumpPresentedPath = path;
    }

    IDXGIFactory4* factory = nullptr;
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* commandQueue = nullptr;
    IDXGISwapChain3* swapChain = nullptr;
    ID3D12DescriptorHeap* rtvHeap = nullptr;
    ID3D12Resource* renderTargets[2] = { nullptr, nullptr };
    ID3D12CommandAllocator* commandAllocator = nullptr;
    ID3D12GraphicsCommandList* commandList = nullptr;
    ID3D12RootSignature* rootSignature = nullptr;
    ID3D12PipelineState* pipelineState = nullptr;

    ID3D12Resource* vertexBuffer = nullptr;
    D3D12_VERTEX_BUFFER_VIEW vertexBufferView;

    // Risorse per visualizzazione del framebuffer nativo Wii (XFB / YUYV422)
    ID3D12Resource* xfbTexture = nullptr;
    ID3D12Resource* xfbUpload = nullptr;
    std::vector<uint8_t> xfbSnapshot; // copia locale del frame guest prima della conversione RGBA
    ID3D12DescriptorHeap* srvHeap = nullptr;

    UINT frameIndex = 0;
    bool resizeDirty = false; // Resize() avvenuto: il presenter UI deve ripresentare una volta
    HANDLE fenceEvent = nullptr;
    ID3D12Fence* fence = nullptr;
    UINT64 fenceValue = 0;

    bool CreateXfbPipeline() {
        Log("[D3D12] Pipeline XFB: creazione root signature...");
        // 1. Root Signature con 1 SRV (t0), 1 Root Constant (b0, 4 float) e 1 Static Sampler (s0)
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;
        range.RegisterSpace = 0;
        range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_ROOT_PARAMETER rootParams[2] = {};
        rootParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        rootParams[0].DescriptorTable.NumDescriptorRanges = 1;
        rootParams[0].DescriptorTable.pDescriptorRanges = &range;
        rootParams[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        rootParams[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        rootParams[1].Constants.ShaderRegister = 0;
        rootParams[1].Constants.RegisterSpace = 0;
        rootParams[1].Constants.Num32BitValues = 4;
        rootParams[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC sampler = {};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.ShaderRegister = 0;
        sampler.RegisterSpace = 0;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc = {};
        rsDesc.NumParameters = 2;
        rsDesc.pParameters = rootParams;
        rsDesc.NumStaticSamplers = 1;
        rsDesc.pStaticSamplers = &sampler;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ID3DBlob* signatureBlob = nullptr;
        ID3DBlob* errorBlob = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signatureBlob, &errorBlob))) {
            if (errorBlob) {
                std::cerr << "[D3D12] Errore serializzazione Root Signature: " << (char*)errorBlob->GetBufferPointer() << "\n";
                Log(std::string("[D3D12] Errore serializzazione Root Signature: ") + (char*)errorBlob->GetBufferPointer());
                errorBlob->Release();
            } else {
                Log("[D3D12] Errore serializzazione Root Signature");
            }
            return false;
        }
        if (FAILED(device->CreateRootSignature(0, signatureBlob->GetBufferPointer(), signatureBlob->GetBufferSize(), IID_PPV_ARGS(&rootSignature)))) {
            signatureBlob->Release();
            Log("[D3D12] CreateRootSignature fallita");
            return false;
        }
        signatureBlob->Release();
        Log("[D3D12] Root signature creata");

        // 2. Compilazione Shaders HLSL per Fullscreen Quad
        Log("[D3D12] Compilazione shader XFB (VS/PS)...");
        const char* xfbShaderCode = R"(
            cbuffer XfbScale : register(b0) {
                float2 u_UvScale;
                float  u_Snap;   // 1 = campiona al centro del texel (upscale nitido)
                float  u_Pad;
            };
            struct PS_INPUT {
                float4 pos : SV_POSITION;
                float2 uv  : TEXCOORD0;
            };
            PS_INPUT VSMain(uint vid : SV_VertexID) {
                PS_INPUT o;
                o.uv = float2((vid << 1) & 2, vid & 2);
                o.pos = float4(o.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
                return o;
            }
            Texture2D    g_Texture : register(t0);
            SamplerState g_Sampler : register(s0);
            float4 PSMain(PS_INPUT i) : SV_Target {
                float2 uv = i.uv * u_UvScale;
                if (u_Snap > 0.5f) {
                    // Centro del texel: con il sampler lineare il risultato coincide con il
                    // pixel piu' vicino, quindi il testo della console resta leggibile
                    // invece di essere sfumato dall'ingrandimento. Vale solo se stiamo
                    // ingrandendo: in riduzione (finestra piu' piccola dell'XFB) il nearest
                    // salterebbe intere colonne/righe e spezzerebbe i tratti dei glifi.
                    uint tw, th;
                    g_Texture.GetDimensions(tw, th);
                    float2 size = float2(max(tw, 1u), max(th, 1u));
                    float2 texel = uv * size;
                    float2 step = float2(length(ddx(texel)), length(ddy(texel)));
                    if (step.x <= 1.02f && step.y <= 1.02f) {
                        uv = (floor(texel) + 0.5f) / size;
                    }
                }
                return g_Texture.Sample(g_Sampler, uv);
            }
        )";

        ID3DBlob* vsBlob = nullptr;
        ID3DBlob* psBlob = nullptr;
        HRESULT hr = D3DCompile(xfbShaderCode, strlen(xfbShaderCode), nullptr, nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &vsBlob, &errorBlob);
        if (FAILED(hr)) {
            if (errorBlob) { std::cerr << "[D3D12] VS Compile error: " << (char*)errorBlob->GetBufferPointer() << "\n"; Log(std::string("[D3D12] VS Compile error: ") + (char*)errorBlob->GetBufferPointer()); errorBlob->Release(); }
            else Log("[D3D12] VS Compile error");
            return false;
        }
        hr = D3DCompile(xfbShaderCode, strlen(xfbShaderCode), nullptr, nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &psBlob, &errorBlob);
        if (FAILED(hr)) {
            if (errorBlob) { std::cerr << "[D3D12] PS Compile error: " << (char*)errorBlob->GetBufferPointer() << "\n"; Log(std::string("[D3D12] PS Compile error: ") + (char*)errorBlob->GetBufferPointer()); errorBlob->Release(); }
            else Log("[D3D12] PS Compile error");
            vsBlob->Release();
            return false;
        }
        Log("[D3D12] Shader XFB compilati");

        // 3. Pipeline State Object (PSO)
        Log("[D3D12] Creazione PSO XFB...");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
        psoDesc.pRootSignature = rootSignature;
        psoDesc.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
        psoDesc.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
        psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        psoDesc.SampleMask = UINT_MAX;
        psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        psoDesc.NumRenderTargets = 1;
        psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        psoDesc.SampleDesc.Count = 1;

        hr = device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pipelineState));
        vsBlob->Release();
        psBlob->Release();
        if (FAILED(hr)) { Log("[D3D12] CreateGraphicsPipelineState fallita"); return false; }
        Log("[D3D12] PSO XFB creato");

        // 4. Descriptor Heap per SRV (Shader-Visible)
        D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc = {};
        srvHeapDesc.NumDescriptors = 1;
        srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&srvHeap)))) { Log("[D3D12] Creazione SRV heap fallita"); return false; }
        Log("[D3D12] SRV heap creato");

        // 5. Creazione XFB 2D Texture (fino a 720x576 RGBA8 per NTSC/PAL)
        static constexpr uint32_t MAX_XFB_TEX_W = 720;
        static constexpr uint32_t MAX_XFB_TEX_H = 576;
        static constexpr uint32_t MAX_XFB_ROW_PITCH = ((MAX_XFB_TEX_W * 4 + 255) & ~255u); // 3072

        D3D12_HEAP_PROPERTIES defaultHeapProps = {};
        defaultHeapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC texDesc = {};
        texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        texDesc.Width = MAX_XFB_TEX_W;
        texDesc.Height = MAX_XFB_TEX_H;
        texDesc.DepthOrArraySize = 1;
        texDesc.MipLevels = 1;
        texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        texDesc.SampleDesc.Count = 1;
        texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        texDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

        if (FAILED(device->CreateCommittedResource(
            &defaultHeapProps, D3D12_HEAP_FLAG_NONE,
            &texDesc, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
            nullptr, IID_PPV_ARGS(&xfbTexture)))) { Log("[D3D12] Creazione texture XFB fallita"); return false; }
        Log("[D3D12] Texture XFB 720x576 creata");

        // SRV per la texture
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
        srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(xfbTexture, &srvDesc, srvHeap->GetCPUDescriptorHandleForHeapStart());
        Log("[D3D12] SRV texture XFB creata");

        // 6. Creazione Upload Buffer per la texture
        Log("[D3D12] Creazione upload buffer XFB...");
        D3D12_HEAP_PROPERTIES uploadHeapProps = {};
        uploadHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

        D3D12_RESOURCE_DESC uploadDesc = {};
        uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        uploadDesc.Width = (UINT64)MAX_XFB_ROW_PITCH * MAX_XFB_TEX_H;
        uploadDesc.Height = 1;
        uploadDesc.DepthOrArraySize = 1;
        uploadDesc.MipLevels = 1;
        uploadDesc.Format = DXGI_FORMAT_UNKNOWN;
        uploadDesc.SampleDesc.Count = 1;
        uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        if (FAILED(device->CreateCommittedResource(
            &uploadHeapProps, D3D12_HEAP_FLAG_NONE,
            &uploadDesc, D3D12_RESOURCE_STATE_GENERIC_READ,
            nullptr, IID_PPV_ARGS(&xfbUpload)))) { Log("[D3D12] Creazione upload buffer XFB fallita"); return false; }
        Log("[D3D12] Upload buffer XFB creato");
        return true;
    }

    bool Initialize(HWND windowHandle, uint32_t w, uint32_t h) {
        hwnd = windowHandle;
        width = w;
        height = h;
        Log("[D3D12] Inizializzazione renderer " + std::to_string(w) + "x" + std::to_string(h) + "...");

        // 1. Creazione Factory DXGI & Device D3D12
        Log("[D3D12] Creazione DXGI factory...");
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) { Log("[D3D12] CreateDXGIFactory1 fallita"); return false; }
        Log("[D3D12] Creazione device D3D12 hardware (feature level 11_0)...");
        HRESULT hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
        if (FAILED(hr)) {
            std::cout << "[D3D12] Hardware device non disponibile, fallback su software WARP adapter...\n";
            Log("[D3D12] Hardware device non disponibile, fallback WARP...");
            IDXGIAdapter* warpAdapter = nullptr;
            if (SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warpAdapter)))) {
                hr = D3D12CreateDevice(warpAdapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
                warpAdapter->Release();
            }
        }
        if (FAILED(hr) || !device) {
            std::cerr << "[D3D12] Creazione D3D12 device fallita (HRESULT: 0x" << std::hex << hr << std::dec << ")\n";
            {
                char ebuf[96];
                snprintf(ebuf, sizeof(ebuf), "[D3D12] Creazione D3D12 device fallita (HRESULT: 0x%08lX)", (unsigned long)hr);
                Log(ebuf);
            }
            return false;
        }
        Log("[D3D12] Device D3D12 creato");

        // 2. Creazione Command Queue
        Log("[D3D12] Creazione command queue...");
        D3D12_COMMAND_QUEUE_DESC queueDesc = {};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&commandQueue)))) { Log("[D3D12] CreateCommandQueue fallita"); return false; }
        Log("[D3D12] Command queue creata");

        // 3. Creazione Swap Chain a doppio buffer
        Log("[D3D12] Creazione swap chain " + std::to_string(w) + "x" + std::to_string(h) + "...");
        DXGI_SWAP_CHAIN_DESC1 scDesc = {};
        scDesc.BufferCount = 2;
        scDesc.Width = width;
        scDesc.Height = height;
        scDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scDesc.SampleDesc.Count = 1;

        IDXGISwapChain1* tempSwapChain = nullptr;
        if (FAILED(factory->CreateSwapChainForHwnd(commandQueue, hwnd, &scDesc, nullptr, nullptr, &tempSwapChain))) {
            Log("[D3D12] CreateSwapChainForHwnd fallita");
            return false;
        }
        swapChain = static_cast<IDXGISwapChain3*>(tempSwapChain);
        frameIndex = swapChain->GetCurrentBackBufferIndex();
        Log("[D3D12] Swap chain creata");

        // 4. Creazione RTV Heap
        Log("[D3D12] Creazione RTV heap...");
        D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {};
        rtvHeapDesc.NumDescriptors = 2;
        rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (FAILED(device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&rtvHeap)))) { Log("[D3D12] Creazione RTV heap fallita"); return false; }

        UINT rtvDescriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle(rtvHeap->GetCPUDescriptorHandleForHeapStart());

        for (UINT n = 0; n < 2; n++) {
            if (FAILED(swapChain->GetBuffer(n, IID_PPV_ARGS(&renderTargets[n])))) { Log("[D3D12] GetBuffer fallita"); return false; }
            device->CreateRenderTargetView(renderTargets[n], nullptr, rtvHandle);
            rtvHandle.ptr += rtvDescriptorSize;
        }
        Log("[D3D12] RTV heap e render target pronti");

        // 5. Command Allocator & List
        Log("[D3D12] Creazione command allocator/list...");
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&commandAllocator)))) { Log("[D3D12] CreateCommandAllocator fallita"); return false; }
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, commandAllocator, nullptr, IID_PPV_ARGS(&commandList)))) { Log("[D3D12] CreateCommandList fallita"); return false; }
        commandList->Close();
        Log("[D3D12] Command allocator/list pronti");

        // 6. Fence per la sincronizzazione CPU-GPU
        Log("[D3D12] Creazione fence...");
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) { Log("[D3D12] CreateFence fallita"); return false; }
        fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        Log("[D3D12] Fence pronta");

        // 7. Pipeline grafica per XFB (External Framebuffer / libogc video)
        if (!CreateXfbPipeline()) {
            std::cout << "[D3D12] Avviso: pipeline XFB texture non inizializzata, rendering solo clear.\n";
            Log("[D3D12] Avviso: pipeline XFB texture non inizializzata, rendering solo clear.");
        }

        std::string d3dMsg = "[D3D12] Pipeline DirectX 12 inizializzata con successo (" + std::to_string(width) + "x" + std::to_string(height) + ")";
        std::cout << d3dMsg << "\n";
        Log(d3dMsg);
        return true;
    }

    // Resize del backbuffer (finestra trascinata): come Dolphin, il backbuffer segue il client.
    bool Resize(uint32_t w, uint32_t h) {
        if (!device || !swapChain || !rtvHeap || w == 0 || h == 0) return false;
        if (w == width && h == height) return true;
        Log("[D3D12] Resize backbuffer: " + std::to_string(width) + "x" + std::to_string(height) + " -> " + std::to_string(w) + "x" + std::to_string(h));
        // Attendi il completamento dei comandi in volo prima di ridimensionare.
        if (fence && fenceEvent) {
            const UINT64 cur = fenceValue;
            commandQueue->Signal(fence, cur);
            fenceValue++;
            fence->SetEventOnCompletion(cur, fenceEvent);
            WaitForSingleObject(fenceEvent, INFINITE);
        }
        for (auto* rt : renderTargets) {
            if (rt) { rt->Release(); rt = nullptr; }
        }
        HRESULT hr = swapChain->ResizeBuffers(2, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, 0);
        if (FAILED(hr)) return false;
        width = w;
        height = h;
        UINT rtvDescriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle(rtvHeap->GetCPUDescriptorHandleForHeapStart());
        for (UINT n = 0; n < 2; n++) {
            if (FAILED(swapChain->GetBuffer(n, IID_PPV_ARGS(&renderTargets[n])))) return false;
            device->CreateRenderTargetView(renderTargets[n], nullptr, rtvHandle);
            rtvHandle.ptr += rtvDescriptorSize;
        }
        frameIndex = swapChain->GetCurrentBackBufferIndex();
        resizeDirty = true;
        return true;
    }

    // Salva un buffer RGBA8 (R nel byte basso, come l'upload D3D12) in un BMP 32 bit
    // top-down BGRA: e' il frame effettivamente presentato, utile per confrontarlo
    // pixel per pixel con uno screenshot di Dolphin o della console.
    static bool SaveRgbaBmp(const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t rowPitch,
                            const std::string& path) {
        if (!rgba || w == 0 || h == 0) return false;
        std::ofstream out(path, std::ios::binary);
        if (!out.is_open()) return false;
        const uint32_t imageSize = w * h * 4u;
        #pragma pack(push, 1)
        struct BmpHeader {
            uint16_t bfType{0x4D42};
            uint32_t bfSize{0};
            uint16_t bfReserved1{0};
            uint16_t bfReserved2{0};
            uint32_t bfOffBits{54};
            uint32_t biSize{40};
            int32_t  biWidth{0};
            int32_t  biHeight{0};
            uint16_t biPlanes{1};
            uint16_t biBitCount{32};
            uint32_t biCompression{0};
            uint32_t biSizeImage{0};
            int32_t  biXPelsPerMeter{2835};
            int32_t  biYPelsPerMeter{2835};
            uint32_t biClrUsed{0};
            uint32_t biClrImportant{0};
        } hdr;
        #pragma pack(pop)
        hdr.bfSize = 54u + imageSize;
        hdr.biWidth = (int32_t)w;
        hdr.biHeight = -(int32_t)h;
        hdr.biSizeImage = imageSize;
        out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        std::vector<uint8_t> row((size_t)w * 4u);
        for (uint32_t y = 0; y < h; ++y) {
            const uint8_t* s = rgba + (size_t)y * rowPitch;
            for (uint32_t x = 0; x < w; ++x) {
                row[(size_t)x * 4u + 0] = s[(size_t)x * 4u + 2];
                row[(size_t)x * 4u + 1] = s[(size_t)x * 4u + 1];
                row[(size_t)x * 4u + 2] = s[(size_t)x * 4u + 0];
                row[(size_t)x * 4u + 3] = 0xFF;
            }
            out.write(reinterpret_cast<const char*>(row.data()), (std::streamsize)row.size());
        }
        return out.good();
    }

    // Renderizza il framebuffer nativo Wii (XFB) con VSync.
    void RenderFrame(const std::vector<UniversalVertex>& vertices, const uint8_t* xfb = nullptr,
                     uint32_t fbWidth = 640, uint32_t fbHeight = 480, uint64_t xfbSeq = 0,
                     bool fieldMode = false, bool fieldIsTop = true) {
        (void)vertices;
        (void)xfbSeq;
        if (!device || !swapChain || !commandAllocator || !commandList) return;
        resizeDirty = false;

        if (fbWidth < 16 || fbWidth > 720) fbWidth = 640;
        if (fbHeight < 16 || fbHeight > 576) fbHeight = 480;
        static constexpr uint32_t MAX_XFB_TEX_W = 720;
        static constexpr uint32_t MAX_XFB_TEX_H = 576;
        static constexpr uint32_t MAX_XFB_ROW_PITCH = ((MAX_XFB_TEX_W * 4 + 255) & ~255u);
        // Righe effettivamente presentate: il frame intero, oppure il solo campo corrente
        // quando i campi hanno buffer separati (fieldMode).
        uint32_t rowsToCopy = fbHeight;

        commandAllocator->Reset();
        commandList->Reset(commandAllocator, pipelineState);

        bool xfbUploaded = false;
        if (xfb != nullptr && xfbUpload && xfbTexture) {
            // XFB memory can be modified directly by the guest CPU without a VI
            // register write or GX copy. The sequence only tracks those events,
            // so it cannot be used to cache the framebuffer contents.
            {
                uint8_t* pUpload = nullptr;
                D3D12_RANGE readRange = { 0, 0 };
                if (SUCCEEDED(xfbUpload->Map(0, &readRange, reinterpret_cast<void**>(&pUpload)))) {
                    const uint32_t dstStrideWords = MAX_XFB_ROW_PITCH / 4;
                    uint32_t* pDstBase = reinterpret_cast<uint32_t*>(pUpload);

                    // Snapshot immediato del frame guest: il guest puo' riusare il buffer
                    // XFB mentre convertiamo (a regime il guest puo' produrre frame piu'
                    // in fretta del presenter) e la conversione leggerebbe meta' di un
                    // frame e meta' del successivo = tearing. Copia locale veloce prima
                    // della conversione: la finestra di race resta una sola memcpy.
                    const size_t snapBytes = (size_t)fbWidth * fbHeight * 2u;
                    if (xfbSnapshot.size() < snapBytes) xfbSnapshot.resize(snapBytes);
                    std::memcpy(xfbSnapshot.data(), xfb, snapBytes);

                    // Il frame interlacciato a campo singolo (TFBL == BFBL) e' gia' completo
                    // in memoria: va presentato intero (weave, come Dolphin). La vecchia
                    // scansione "una riga si', una no" dimezzava la risoluzione verticale e
                    // sfarfallava a 30 Hz: sul testo (glifi spessi 1 pixel) si vedeva come
                    // righe mancanti. WII_DEINTERLACE=bob attiva il raddoppio delle righe
                    // del campo corrente, senza mai spegnere righe.
                    rowsToCopy = ConvertXfbToRgba(
                        xfbSnapshot.data(), fbWidth, fbHeight, pDstBase, dstStrideWords,
                        fieldMode, fieldIsTop,
                        interlaced ? deinterlace : XfbDeinterlace::Weave,
                        fieldParity == 0u);
                    if (dumpPresentedFrame) {
                        const uint64_t nowMs = GetTickCount64();
                        if (dumpPresentedOnce || nowMs - lastDumpTick >= 500u) {
                            lastDumpTick = nowMs;
                            SaveRgbaBmp(reinterpret_cast<const uint8_t*>(pUpload), fbWidth, rowsToCopy,
                                        MAX_XFB_ROW_PITCH, dumpPresentedPath);
                            if (dumpPresentedOnce) { dumpPresentedOnce = false; dumpPresentedFrame = false; }
                        }
                    }
                    xfbUpload->Unmap(0, nullptr);

                    D3D12_RESOURCE_BARRIER bCopy = {};
                    bCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    bCopy.Transition.pResource = xfbTexture;
                    bCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                    bCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
                    bCopy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    commandList->ResourceBarrier(1, &bCopy);

                    D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
                    dstLoc.pResource = xfbTexture;
                    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    dstLoc.SubresourceIndex = 0;

                    D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
                    srcLoc.pResource = xfbUpload;
                    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    srcLoc.PlacedFootprint.Offset = 0;
                    srcLoc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                    srcLoc.PlacedFootprint.Footprint.Width = MAX_XFB_TEX_W;
                    srcLoc.PlacedFootprint.Footprint.Height = MAX_XFB_TEX_H;
                    srcLoc.PlacedFootprint.Footprint.Depth = 1;
                    srcLoc.PlacedFootprint.Footprint.RowPitch = MAX_XFB_ROW_PITCH;

                    D3D12_BOX srcBox = { 0, 0, 0, fbWidth, rowsToCopy, 1 };
                    commandList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, &srcBox);

                    bCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
                    bCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                    commandList->ResourceBarrier(1, &bCopy);
                    xfbUploaded = true;
                }
            }
        }

        // Imposta la transizione da Present a Render Target
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = renderTargets[frameIndex];
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        commandList->ResourceBarrier(1, &barrier);

        UINT rtvDescriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle(rtvHeap->GetCPUDescriptorHandleForHeapStart());
        rtvHandle.ptr += frameIndex * rtvDescriptorSize;

        commandList->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
        const float clearColor[] = { 0.0f, 0.0f, 0.0f, 1.0f }; // barre nere pure, come Dolphin
        commandList->ClearRenderTargetView(rtvHandle, clearColor, 0, nullptr);

        if (xfbUploaded && srvHeap && pipelineState && rootSignature) {
            commandList->SetGraphicsRootSignature(rootSignature);
            ID3D12DescriptorHeap* ppHeaps[] = { srvHeap };
            commandList->SetDescriptorHeaps(1, ppHeaps);
            commandList->SetGraphicsRootDescriptorTable(0, srvHeap->GetGPUDescriptorHandleForHeapStart());
            float uvConsts[4] = { (float)fbWidth / (float)MAX_XFB_TEX_W,
                                  (float)rowsToCopy / (float)MAX_XFB_TEX_H,
                                  presentSharp ? 1.0f : 0.0f, 0.0f };
            commandList->SetGraphicsRoot32BitConstants(1, 4, uvConsts, 0);

            float lbX = 0, lbY = 0, lbW = (float)width, lbH = (float)height;
            ComputeLetterbox(width, height, displayAspect, lbX, lbY, lbW, lbH);
            D3D12_VIEWPORT vp = { lbX, lbY, lbW, lbH, 0.0f, 1.0f };
            D3D12_RECT sr = { (LONG)lbX, (LONG)lbY, (LONG)(lbX + lbW), (LONG)(lbY + lbH) };
            commandList->RSSetViewports(1, &vp);
            commandList->RSSetScissorRects(1, &sr);

            commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commandList->DrawInstanced(3, 1, 0, 0);
        }

        if (interlaced && !fieldMode) fieldParity ^= 1u;

        // Transizione di ritorno a Present
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        commandList->ResourceBarrier(1, &barrier);

        commandList->Close();

        ID3D12CommandList* ppCommandLists[] = { commandList };
        commandQueue->ExecuteCommandLists(1, ppCommandLists);

        // Swap Buffer con VSync abilitato (1)
        swapChain->Present(1, 0);

        // Avanza indice e sincronizza fence
        const UINT64 currentFenceValue = fenceValue;
        commandQueue->Signal(fence, currentFenceValue);
        fenceValue++;

        if (fence->GetCompletedValue() < currentFenceValue) {
            fence->SetEventOnCompletion(currentFenceValue, fenceEvent);
            WaitForSingleObject(fenceEvent, INFINITE);
        }

        frameIndex = swapChain->GetCurrentBackBufferIndex();
    }
};

} // namespace WiiPort
