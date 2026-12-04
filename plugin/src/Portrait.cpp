#include "Portrait.h"

#include <Windows.h>
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "common/IDebugLog.h"
#include "nvse/GameAPI.h"
#include "nvse/GameForms.h"
#include "nvse/GameObjects.h"
#include "nvse/GameTypes.h"

#include "Config.h"
#include "TalkingHead.h"

namespace fnviso::portrait
{
    namespace
    {
        constexpr std::uintptr_t kDialogMenuSingleton = 0x011D9510;
        // BSFaceGenAnimationData::GetPhonemeWeight(phoneme) (fnv decomp @0x00649AA0), thiscall.
        constexpr std::uintptr_t kGetPhonemeWeight = 0x00649AA0;
        constexpr std::size_t kProcessOffset = 0x68;        // MobileObject::baseProcess
        constexpr std::size_t kProcessLevel = 0x28;         // 0 high, 1 middle-high, 2/3 low
        constexpr std::size_t kFaceGenAnimData = 0x178;     // MiddleHighProcess::m_pFaceGenAnimationData
        constexpr std::size_t kAVFlags = 0x30;              // NiAVObject flags, bit 0 app culled
        constexpr int kFrames = 6;

        enum Phoneme { Aah, BigAah, BMP, ChJSh, DST, Eee, Eh, FV, I, K, N, Oh, OohQ, R, Th, W, kPhonemes };

        // ---- state shared with Draw (same thread: the game presents from its main loop)
        TESObjectREFR* g_speaker = nullptr;
        void* g_hiddenNode = nullptr;
        bool g_hiddenWasCulled = false;
        int g_speakerOffset = -1;
        std::string g_set;               // folder of the current speaker's set, "" = none
        std::string g_loadedSet;
        bool g_setMissing = false;
        int g_frame = 0;
        DWORD g_frameSince = 0;
        bool g_blink = false;
        DWORD g_nextBlink = 0, g_blinkEnd = 0;
        DWORD g_lastLog = 0;
        float g_peak = 0.0f;

        IDirect3DDevice9* g_dev = nullptr;
        IDirect3DTexture9* g_tex[kFrames] = {};
        IDirect3DTexture9* g_eyes = nullptr;
        UINT g_w = 0, g_h = 0;
        IDirect3DStateBlock9* g_state = nullptr;
        bool g_drawn = false;

        void ReleaseTextures()
        {
            for (auto*& t : g_tex)
                if (t) { t->Release(); t = nullptr; }
            if (g_eyes) { g_eyes->Release(); g_eyes = nullptr; }
            g_loadedSet.clear();
        }

        // Uncompressed 32-bit DDS (what tools/portraits writes): header, then BGRA rows.
        IDirect3DTexture9* LoadDds(IDirect3DDevice9* dev, const std::string& path, UINT* w, UINT* h)
        {
            FILE* f = std::fopen(path.c_str(), "rb");
            if (!f)
                return nullptr;
            unsigned char hdr[128];
            IDirect3DTexture9* tex = nullptr;
            if (std::fread(hdr, 1, 128, f) == 128 && !std::memcmp(hdr, "DDS ", 4))
            {
                const UINT height = *reinterpret_cast<UINT*>(hdr + 12);
                const UINT width = *reinterpret_cast<UINT*>(hdr + 16);
                const UINT bits = *reinterpret_cast<UINT*>(hdr + 88);
                const UINT pfFlags = *reinterpret_cast<UINT*>(hdr + 80);
                if (bits == 32 && (pfFlags & 0x40) && width && height && width <= 4096 && height <= 4096)
                {
                    std::vector<unsigned char> px(static_cast<size_t>(width) * height * 4);
                    if (std::fread(px.data(), 1, px.size(), f) == px.size() &&
                        SUCCEEDED(dev->CreateTexture(width, height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)))
                    {
                        D3DLOCKED_RECT lr;
                        if (SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)))
                        {
                            for (UINT y = 0; y < height; ++y)
                                std::memcpy(static_cast<unsigned char*>(lr.pBits) + y * lr.Pitch,
                                            px.data() + static_cast<size_t>(y) * width * 4, width * 4);
                            tex->UnlockRect(0);
                            *w = width;
                            *h = height;
                        }
                        else
                        {
                            tex->Release();
                            tex = nullptr;
                        }
                    }
                }
            }
            std::fclose(f);
            return tex;
        }

        bool LoadSet(IDirect3DDevice9* dev)
        {
            ReleaseTextures();
            for (int i = 0; i < kFrames; ++i)
            {
                char name[32];
                std::snprintf(name, sizeof(name), "\\mouth%d.dds", i);
                g_tex[i] = LoadDds(dev, g_set + name, &g_w, &g_h);
                if (!g_tex[i])
                {
                    _MESSAGE("Portrait: could not load %s%s", g_set.c_str(), name);
                    ReleaseTextures();
                    return false;
                }
            }
            UINT ew = 0, eh = 0;
            g_eyes = LoadDds(dev, g_set + "\\eyes.dds", &ew, &eh);
            g_loadedSet = g_set;
            _MESSAGE("Portrait: loaded %s (%ux%u, blink %s)", g_set.c_str(), g_w, g_h, g_eyes ? "yes" : "no");
            return true;
        }

        bool IsActorRef(void* p)
        {
            __try
            {
                if (!p || (reinterpret_cast<std::uintptr_t>(p) & 3))
                    return false;
                auto* r = static_cast<TESObjectREFR*>(p);
                const UInt8 type = *reinterpret_cast<UInt8*>(static_cast<char*>(p) + 4);
                if (type != 0x3B && type != 0x3C)
                    return false;
                return LookupFormByID(r->refID) == r && r != *g_thePlayer;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        // The NPC the open conversation is with: DialogMenu keeps a pointer to the speaker's ref.
        TESObjectREFR* FindSpeaker(std::uint8_t* menu)
        {
            if (g_speakerOffset >= 0 && IsActorRef(*reinterpret_cast<void**>(menu + g_speakerOffset)))
                return *reinterpret_cast<TESObjectREFR**>(menu + g_speakerOffset);
            for (int off = 0x28; off < 0x180; off += 4)
                if (IsActorRef(*reinterpret_cast<void**>(menu + off)))
                {
                    if (off != g_speakerOffset)
                        _MESSAGE("Portrait: speaker pointer at DialogMenu+0x%X", off);
                    g_speakerOffset = off;
                    return *reinterpret_cast<TESObjectREFR**>(menu + off);
                }
            return nullptr;
        }

        std::string SetFor(TESObjectREFR* r)
        {
            const char* name = r && r->baseForm ? GetFullName(r->baseForm) : nullptr;
            if (!name || !*name)
                return std::string();
            std::string folder = "Data\\Textures\\FNVIsometric\\Portraits\\";
            for (const char* c = name; *c; ++c)
                folder += (*c == ' ') ? '_' : *c;
            const DWORD attr = GetFileAttributesA((folder + "\\mouth0.dds").c_str());
            return attr == INVALID_FILE_ATTRIBUTES ? std::string() : folder;
        }

        void Hide(TESObjectREFR* r)
        {
            if (!GetConfig().portraitHideSpeaker)
                return;
            __try
            {
                void* node = r ? r->GetNiNode() : nullptr;
                if (!node)
                    return;
                auto& flags = *reinterpret_cast<UInt32*>(static_cast<char*>(node) + kAVFlags);
                g_hiddenNode = node;
                g_hiddenWasCulled = flags & 1;
                flags |= 1;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                g_hiddenNode = nullptr;
            }
        }

        void Unhide()
        {
            if (!g_hiddenNode)
                return;
            __try
            {
                // Only touch the node if it is still the speaker's (the 3D may have been rebuilt).
                if (g_speaker && g_speaker->GetNiNode() == g_hiddenNode && !g_hiddenWasCulled)
                    *reinterpret_cast<UInt32*>(static_cast<char*>(g_hiddenNode) + kAVFlags) &= ~1u;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            g_hiddenNode = nullptr;
        }

        bool Phonemes(TESObjectREFR* r, float out[kPhonemes])
        {
            __try
            {
                auto* proc = *reinterpret_cast<std::uint8_t**>(reinterpret_cast<std::uint8_t*>(r) + kProcessOffset);
                if (!proc || *reinterpret_cast<UInt32*>(proc + kProcessLevel) > 1)
                    return false;
                void* face = *reinterpret_cast<void**>(proc + kFaceGenAnimData);
                if (!face)
                    return false;
                using Fn = float(__thiscall*)(void*, int);
                for (int i = 0; i < kPhonemes; ++i)
                    out[i] = reinterpret_cast<Fn>(kGetPhonemeWeight)(face, i);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        // Six mouth frames: 0 rest/closed, 1 slightly open, 2 open, 3 wide open, 4 wide (ee), 5 round (oo).
        int Pick(const float p[kPhonemes])
        {
            const float open = p[Aah] * 0.8f + p[BigAah] + p[Eh] * 0.6f + p[I] * 0.45f + p[Oh] * 0.8f + p[OohQ] * 0.5f +
                               p[W] * 0.4f + p[R] * 0.45f + p[K] * 0.45f + p[N] * 0.25f + p[DST] * 0.35f +
                               p[ChJSh] * 0.45f + p[Th] * 0.35f + p[Eee] * 0.35f;
            const float closed = p[BMP] + p[FV] * 0.8f;
            const float wide = p[Eee] + p[I] * 0.7f + p[DST] * 0.5f + p[ChJSh] * 0.4f;
            const float round = p[OohQ] + p[W] + p[Oh] * 0.5f;
            if (closed > 0.45f && closed > open)
                return 0;
            if (open < 0.12f && wide < 0.2f && round < 0.2f)
                return 0;
            if (round > 0.35f && round >= wide)
                return open > 0.7f ? 3 : 5;
            if (wide > 0.4f && open < 0.65f)
                return 4;
            if (open < 0.3f)
                return 1;
            if (open < 0.6f)
                return 2;
            return 3;
        }
    }

    bool Showing() { return g_drawn; }

    void Update()
    {
        const Config& c = GetConfig();
        auto* menu = *reinterpret_cast<std::uint8_t**>(kDialogMenuSingleton);
        if (!c.portraits || !menu || !talkinghead::IsFramed())
        {
            if (g_speaker)
            {
                Unhide();
                g_speaker = nullptr;
                g_set.clear();
                g_setMissing = false;
            }
            return;
        }
        TESObjectREFR* s = FindSpeaker(menu);
        if (s != g_speaker)
        {
            Unhide();
            g_speaker = s;
            g_set = SetFor(s);
            g_setMissing = false;
            g_frame = 0;
            g_peak = 0.0f;
            if (s)
                _MESSAGE("Portrait: speaker %08X \"%s\" -> %s", s->refID, s->baseForm ? GetFullName(s->baseForm) : "?",
                         g_set.empty() ? "no portrait set (3D head)" : g_set.c_str());
            if (!g_set.empty())
                Hide(s);
        }
        if (g_set.empty() || g_setMissing)
            return;

        const DWORD now = GetTickCount();
        float p[kPhonemes] = {};
        const bool have = Phonemes(s, p);
        float sum = 0.0f;
        for (float v : p)
            sum += v;
        if (sum > g_peak)
            g_peak = sum;
        const int want = have ? Pick(p) : 0;
        // hold a mouth shape at least 60 ms so it reads (and doesn't flicker)
        if (want != g_frame && now - g_frameSince >= 60)
        {
            g_frame = want;
            g_frameSince = now;
        }
        // blinks every 2.5 - 6 s, 130 ms long
        if (!g_nextBlink)
            g_nextBlink = now + 2500;
        if (!g_blink && now >= g_nextBlink)
        {
            g_blink = true;
            g_blinkEnd = now + 130;
        }
        if (g_blink && now >= g_blinkEnd)
        {
            g_blink = false;
            g_nextBlink = now + 2500 + (now * 7919u) % 3500u;
        }
        if (now - g_lastLog > 3000)
        {
            g_lastLog = now;
            _MESSAGE("Portrait: phonemes %s, sum %.2f (peak %.2f), frame %d", have ? "read" : "UNAVAILABLE", sum, g_peak,
                     g_frame);
        }
    }

    void OnReset()
    {
        if (g_state)
        {
            g_state->Release();
            g_state = nullptr;
        }
    }

    void Draw(IDirect3DDevice9* dev)
    {
        g_drawn = false;
        if (g_set.empty() || g_setMissing || !talkinghead::IsFramed())
            return;
        auto* menu = *reinterpret_cast<std::uint8_t**>(kDialogMenuSingleton);
        if (!menu || *reinterpret_cast<int*>(menu + 0x28) == 4)   // zooming back out
            return;
        if (dev != g_dev)
        {
            ReleaseTextures();
            OnReset();
            g_dev = dev;
        }
        if (g_loadedSet != g_set && !LoadSet(dev))
        {
            g_setMissing = true;
            Unhide();
            return;
        }
        if (!g_state && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
            return;

        IDirect3DSurface9* back = nullptr;
        if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back)
            return;
        D3DSURFACE_DESC bd = {};
        back->GetDesc(&bd);
        const Config& cfg = GetConfig();
        const float rl = cfg.headRect[0] * bd.Width, rt = cfg.headRect[1] * bd.Height;
        const float rr = cfg.headRect[2] * bd.Width, rb = cfg.headRect[3] * bd.Height;
        // Cover the window (crop the sides if needed), centred, feet on the bottom edge, with a
        // slow breathing sway.
        const float t = GetTickCount() * 0.001f;
        const float breathe = 1.0f + 0.004f * std::sin(t * 1.7f);
        float scale = (std::max)((rr - rl) / g_w, (rb - rt) / g_h) * cfg.portraitScale * breathe;
        const float w = g_w * scale, h = g_h * scale;
        const float x0 = (rl + rr) * 0.5f - w * 0.5f;
        const float y0 = rb - h + (rb - rt) * cfg.portraitOffsetY;

        g_state->Capture();
        RECT clip = { static_cast<LONG>(rl), static_cast<LONG>(rt), static_cast<LONG>(rr), static_cast<LONG>(rb) };
        dev->SetRenderTarget(0, back);
        D3DVIEWPORT9 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
        dev->SetViewport(&vp);
        dev->SetScissorRect(&clip);
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        dev->SetVertexShader(nullptr);
        dev->SetPixelShader(nullptr);
        dev->SetRenderState(D3DRS_ZENABLE, FALSE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0F);
        dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        struct V { float x, y, z, rhw, u, v; };
        const float ax = x0 - 0.5f, ay = y0 - 0.5f, bx = x0 + w - 0.5f, by = y0 + h - 0.5f;
        const V quad[4] = {
            { ax, ay, 0.0f, 1.0f, 0.0f, 0.0f }, { bx, ay, 0.0f, 1.0f, 1.0f, 0.0f },
            { ax, by, 0.0f, 1.0f, 0.0f, 1.0f }, { bx, by, 0.0f, 1.0f, 1.0f, 1.0f },
        };
        if (SUCCEEDED(dev->BeginScene()))
        {
            const int frame = (g_frame >= 0 && g_frame < kFrames) ? g_frame : 0;
            dev->SetTexture(0, g_tex[frame]);
            dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));
            if (g_blink && g_eyes)
            {
                dev->SetTexture(0, g_eyes);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));
            }
            dev->EndScene();
            g_drawn = true;
        }
        dev->SetTexture(0, nullptr);
        g_state->Apply();
        back->Release();
    }
}
