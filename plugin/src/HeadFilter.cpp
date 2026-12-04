#include "HeadFilter.h"

#include <Windows.h>
#include <d3d9.h>
#include <d3dcommon.h>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "common/IDebugLog.h"

#include "Config.h"
#include "Detour.h"
#include "TalkingHead.h"

namespace fnviso::headfilter
{
    namespace
    {
        Detour g_present;
        Detour g_reset;
        bool g_ok = false;
        bool g_failed = false;
        bool g_suspended = false;   // shader or resources could not be made: stay out of the way

        IDirect3DDevice9* g_dev = nullptr;
        IDirect3DTexture9* g_copy = nullptr;   // the head rectangle, copied out of the back buffer
        UINT g_copyW = 0, g_copyH = 0;
        D3DFORMAT g_copyFmt = D3DFMT_UNKNOWN;
        IDirect3DPixelShader9* g_ps = nullptr;
        IDirect3DStateBlock9* g_state = nullptr;
        DWORD g_lastLog = 0;

        // Chunky pixels (cells averaged from four taps), a warm, slightly desaturated grade
        // with more contrast, darker edges, then each channel cut to a few levels with a 4x4
        // ordered dither (the stippled look of 8-bit palettes). c0: levels, dither, cell, grade.
        // c1: rectangle x, y, w, h in pixels. c2: 1/w, 1/h of the copy.
        // Matched to Jeremy's reference heads (2026-12-04): each head about 400 pixels wide, an
        // adaptive 256-colour look with fine noise dither (error-diffusion style, not a grid),
        // strong local contrast (sharpened skin detail), warm skin, deep shadows, darker edges.
        // c0: levels, dither, cell size (px), grade amount. c1: window x, y, w, h in pixels.
        // c2: 1/w, 1/h of the copy. c3: sharpen, contrast, saturation, shadow crush.
        const char* const kShader = R"(
sampler2D src : register(s0);
float4 p : register(c0);
float4 r : register(c1);
float4 t : register(c2);
float4 k : register(c3);
float3 tap(float2 px) { return tex2D(src, px * t.xy).rgb; }
float4 main(float2 px : TEXCOORD0) : COLOR
{
    float2 cell = floor(px / p.z);
    float2 ctr = (cell + 0.5) * p.z;
    float o = p.z * 0.25;
    float3 c = (tap(ctr + float2(-o, -o)) + tap(ctr + float2(o, -o)) + tap(ctr + float2(-o, o)) + tap(ctr + float2(o, o))) * 0.25;
    float b = p.z * 2.0;
    float3 blur = (tap(ctr + float2(-b, 0)) + tap(ctr + float2(b, 0)) + tap(ctr + float2(0, -b)) + tap(ctr + float2(0, b))) * 0.25;
    float3 g = c + (c - blur) * k.x;
    float l = dot(g, float3(0.299, 0.587, 0.114));
    g = lerp(float3(l, l, l), g, k.z);
    g = saturate((g - 0.5) * k.y + 0.5);
    g = saturate((g - k.w) / (1.0 - k.w));
    g = pow(g, float3(0.95, 1.0, 1.08)) * float3(1.05, 1.0, 0.9);
    float2 q = (ctr / r.zw) * 2.0 - 1.0;
    g *= 1.0 - 0.5 * saturate(dot(q, q) - 0.3);
    c = lerp(c, g, p.w);
    float d = frac(sin(dot(cell, float2(12.9898, 78.233))) * 43758.5453) - 0.5;
    float L = p.x - 1.0;
    c = floor(saturate(c) * L + d * p.y + 0.5) / L;
    return float4(saturate(c), 1.0);
}
)";

        void Release()
        {
            if (g_copy) { g_copy->Release(); g_copy = nullptr; }
            if (g_state) { g_state->Release(); g_state = nullptr; }
            g_copyW = g_copyH = 0;
        }

        bool MakeShader(IDirect3DDevice9* dev)
        {
            using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR, UINT, UINT,
                                               ID3DBlob**, ID3DBlob**);
            HMODULE dll = LoadLibraryA("d3dcompiler_47.dll");
            if (!dll)
                dll = LoadLibraryA("d3dcompiler_43.dll");
            auto compile = dll ? reinterpret_cast<CompileFn>(GetProcAddress(dll, "D3DCompile")) : nullptr;
            if (!compile)
            {
                _MESSAGE("HeadFilter: no shader compiler (d3dcompiler_47.dll), filter off");
                return false;
            }
            for (const char* profile : { "ps_2_a", "ps_2_b", "ps_3_0" })
            {
                ID3DBlob* code = nullptr;
                ID3DBlob* errors = nullptr;
                const HRESULT hr = compile(kShader, std::strlen(kShader), "headfilter", nullptr, nullptr, "main", profile,
                                           0, 0, &code, &errors);
                if (SUCCEEDED(hr) && code)
                {
                    const HRESULT made =
                        dev->CreatePixelShader(static_cast<const DWORD*>(code->GetBufferPointer()), &g_ps);
                    code->Release();
                    if (errors) errors->Release();
                    if (SUCCEEDED(made))
                    {
                        _MESSAGE("HeadFilter: shader ready (%s)", profile);
                        return true;
                    }
                    continue;
                }
                if (errors)
                {
                    _MESSAGE("HeadFilter: %s: %s", profile, static_cast<const char*>(errors->GetBufferPointer()));
                    errors->Release();
                }
            }
            return false;
        }

        bool Wanted()
        {
            const Config& c = GetConfig();
            if (!c.headFilter || g_suspended || !talkinghead::IsFramed())
                return false;
            auto* menu = *reinterpret_cast<std::uint8_t* const*>(0x011D9510);
            return menu && *reinterpret_cast<const int*>(menu + 0x28) != 4;   // not while zooming back out
        }

        void Apply(IDirect3DDevice9* dev)
        {
            const Config& cfg = GetConfig();
            IDirect3DSurface9* back = nullptr;
            if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back)
                return;
            D3DSURFACE_DESC bd = {};
            back->GetDesc(&bd);
            RECT rc;
            rc.left = static_cast<LONG>(cfg.headRect[0] * bd.Width);
            rc.top = static_cast<LONG>(cfg.headRect[1] * bd.Height);
            rc.right = static_cast<LONG>(cfg.headRect[2] * bd.Width);
            rc.bottom = static_cast<LONG>(cfg.headRect[3] * bd.Height);
            const UINT w = static_cast<UINT>(rc.right - rc.left), h = static_cast<UINT>(rc.bottom - rc.top);
            if (rc.left < 0 || rc.top < 0 || rc.right > static_cast<LONG>(bd.Width) ||
                rc.bottom > static_cast<LONG>(bd.Height) || w < 16 || h < 16)
            {
                back->Release();
                return;
            }
            if (dev != g_dev || !g_ps)
            {
                Release();
                if (g_ps) { g_ps->Release(); g_ps = nullptr; }
                g_dev = dev;
                if (!MakeShader(dev))
                {
                    g_failed = true;
                    back->Release();
                    return;
                }
            }
            if (!g_copy || g_copyW != w || g_copyH != h || g_copyFmt != bd.Format)
            {
                if (g_copy) { g_copy->Release(); g_copy = nullptr; }
                if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, bd.Format, D3DPOOL_DEFAULT, &g_copy, nullptr)))
                {
                    _MESSAGE("HeadFilter: could not make a %ux%u copy texture (format %d), filter off", w, h, bd.Format);
                    g_failed = true;
                    back->Release();
                    return;
                }
                g_copyW = w;
                g_copyH = h;
                g_copyFmt = bd.Format;
                _MESSAGE("HeadFilter: head window %ux%u at (%ld, %ld) of %ux%u", w, h, rc.left, rc.top, bd.Width, bd.Height);
            }
            if (!g_state && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
            {
                back->Release();
                return;
            }

            IDirect3DSurface9* copy = nullptr;
            g_copy->GetSurfaceLevel(0, &copy);
            if (!copy || FAILED(dev->StretchRect(back, &rc, copy, nullptr, D3DTEXF_NONE)))
            {
                if (copy) copy->Release();
                back->Release();
                return;
            }
            copy->Release();

            g_state->Capture();
            // Presets: 1 = subtle (head ~640 px wide, 32 levels), 2 = Fallout 2 (head ~400 px wide,
            // 20 levels with noise dither, like the references; fewer banded the skin).
            const int preset = cfg.headFilterPreset == 1 ? 1 : 2;
            float cellPx = cfg.headFilterPixel > 0 ? static_cast<float>(cfg.headFilterPixel)
                                                   : w / (preset == 1 ? 640.0f : 400.0f);
            if (cellPx < 1.0f) cellPx = 1.0f;
            const float levels = cfg.headFilterLevels > 1 ? static_cast<float>(cfg.headFilterLevels) : (preset == 1 ? 32.0f : 20.0f);
            const float dither = cfg.headFilterDither >= 0.0f ? cfg.headFilterDither : 1.0f;
            const float grade = preset == 1 ? 0.6f : 1.0f;
            const float c0[4] = { levels, dither, cellPx, grade };
            const float c3[4] = { preset == 1 ? 0.5f : 0.9f, 1.2f, 0.85f, 0.04f };
            const float c1[4] = { static_cast<float>(rc.left), static_cast<float>(rc.top), static_cast<float>(w),
                                  static_cast<float>(h) };
            const float c2[4] = { 1.0f / w, 1.0f / h, 0.0f, 0.0f };

            dev->SetRenderTarget(0, back);
            D3DVIEWPORT9 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
            dev->SetViewport(&vp);
            dev->SetVertexShader(nullptr);
            dev->SetPixelShader(g_ps);
            dev->SetPixelShaderConstantF(0, c0, 1);
            dev->SetPixelShaderConstantF(1, c1, 1);
            dev->SetPixelShaderConstantF(2, c2, 1);
            dev->SetPixelShaderConstantF(3, c3, 1);
            dev->SetTexture(0, g_copy);
            dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
            dev->SetRenderState(D3DRS_ZENABLE, FALSE);
            dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
            dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
            dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
            dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
            dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0F);
            dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
            dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
            struct V { float x, y, z, rhw, u, v; };
            // TEXCOORD0 carries the pixel position inside the window (the shader works in pixels).
            const float x0 = rc.left - 0.5f, y0 = rc.top - 0.5f, x1 = rc.right - 0.5f, y1 = rc.bottom - 0.5f;
            const V quad[4] = {
                { x0, y0, 0.0f, 1.0f, 0.0f, 0.0f },
                { x1, y0, 0.0f, 1.0f, static_cast<float>(w), 0.0f },
                { x0, y1, 0.0f, 1.0f, 0.0f, static_cast<float>(h) },
                { x1, y1, 0.0f, 1.0f, static_cast<float>(w), static_cast<float>(h) },
            };
            if (SUCCEEDED(dev->BeginScene()))
            {
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));
                dev->EndScene();
            }
            g_state->Apply();
            back->Release();

            const DWORD now = GetTickCount();
            if (now - g_lastLog > 10000)
            {
                g_lastLog = now;
                _MESSAGE("HeadFilter: drawing (preset %d, %.2f px cells, %.0f levels, dither %.2f)", preset, cellPx, levels,
                         dither);
            }
        }

        HRESULT WINAPI Hook_Present(IDirect3DDevice9* dev, const RECT* a, const RECT* b, HWND w, const RGNDATA* r)
        {
            if (!g_failed && Wanted())
            {
                __try
                {
                    Apply(dev);
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    _MESSAGE("HeadFilter: exception while drawing, filter off");
                    g_failed = true;
                }
            }
            using Fn = HRESULT(WINAPI*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
            return reinterpret_cast<Fn>(g_present.trampoline)(dev, a, b, w, r);
        }

        HRESULT WINAPI Hook_Reset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
        {
            // Default-pool resources must go before a reset (alt-tab, resolution change).
            if (dev == g_dev)
                Release();
            using Fn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
            return reinterpret_cast<Fn>(g_reset.trampoline)(dev, pp);
        }
    }

    bool Install()
    {
        if (g_ok)
            return true;
        if (!GetConfig().headFilter)
            return false;
        // The Present and Reset code lives in d3d9.dll (or a proxy such as ENB's in the game
        // folder) and is shared by every device: make a throwaway device to find it.
        HMODULE d3d9 = GetModuleHandleA("d3d9.dll");
        if (!d3d9)
            d3d9 = LoadLibraryA("d3d9.dll");
        using CreateFn = IDirect3D9*(WINAPI*)(UINT);
        auto create = d3d9 ? reinterpret_cast<CreateFn>(GetProcAddress(d3d9, "Direct3DCreate9")) : nullptr;
        IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
        if (!d3d)
        {
            _MESSAGE("HeadFilter: Direct3DCreate9 unavailable, filter off");
            return false;
        }
        WNDCLASSA wc = {};
        wc.lpfnWndProc = DefWindowProcA;
        wc.hInstance = GetModuleHandleA(nullptr);
        wc.lpszClassName = "FNVIsoHeadFilterProbe";
        RegisterClassA(&wc);
        HWND wnd = CreateWindowA(wc.lpszClassName, "", WS_OVERLAPPED, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance, nullptr);
        D3DPRESENT_PARAMETERS pp = {};
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferFormat = D3DFMT_UNKNOWN;
        pp.hDeviceWindow = wnd;
        IDirect3DDevice9* probe = nullptr;
        HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, wnd,
                                       D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_DISABLE_DRIVER_MANAGEMENT, &pp, &probe);
        if (FAILED(hr) || !probe)
        {
            _MESSAGE("HeadFilter: probe device failed (%08lX), filter off", static_cast<unsigned long>(hr));
            d3d->Release();
            DestroyWindow(wnd);
            return false;
        }
        void** vtbl = *reinterpret_cast<void***>(probe);
        const auto present = reinterpret_cast<std::uintptr_t>(vtbl[17]);
        const auto reset = reinterpret_cast<std::uintptr_t>(vtbl[16]);
        probe->Release();
        d3d->Release();
        DestroyWindow(wnd);
        LogBytes("IDirect3DDevice9::Present", present, 16);
        const bool okReset = InstallDetour(g_reset, reset, reinterpret_cast<void*>(&Hook_Reset), "IDirect3DDevice9::Reset");
        if (!okReset)
        {
            _MESSAGE("HeadFilter: could not hook Reset, filter off");
            return false;   // without Reset we'd hold default-pool textures across a reset: stay off
        }
        g_ok = InstallDetour(g_present, present, reinterpret_cast<void*>(&Hook_Present), "IDirect3DDevice9::Present");
        _MESSAGE("HeadFilter: hooks %s", g_ok ? "installed" : "FAILED");
        return g_ok;
    }

    bool Available() { return g_ok && !g_failed; }
    void Suspend(bool on) { g_suspended = on; }
}
