#include "GuildWindow.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>

#include <d3d9.h>


#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/GuildContext.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/GuildMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include "PluginUtils.h"

namespace {
    enum class SortMode : int { ByRank, ByName, ByOnline };

    struct MemberRow {
        const GW::GuildPlayer* player = nullptr;
        std::string name;
        std::wstring wide_name;
        bool online = false;
        bool invited = false;
        std::string invited_name;
        std::string inviter;
        uint32_t unknown_100 = 0;
        uint32_t member_type = 0;
        uint32_t status = 0;
        uint32_t minutes = 0;
        uint32_t join_date = 0;
    };

    constexpr size_t offset_minutes = 0x104;
    constexpr size_t offset_join_date = 0x108;
    constexpr size_t offset_status = 0x10C;
    constexpr size_t offset_member_type = 0x110;

    uint32_t ReadField(const GW::GuildPlayer* player, const size_t offset)
    {
        uint32_t value = 0;
        std::memcpy(&value, reinterpret_cast<const uint8_t*>(player) + offset, sizeof(value));
        return value;
    }

    bool select_members_tab = true;
    bool was_visible = false;
    bool only_online = false;

    constexpr size_t set_texture_slot = 65;
    using SetTextureFn = HRESULT(__stdcall*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
    SetTextureFn original_set_texture = nullptr;
    void** patched_slot = nullptr;
    std::filesystem::path settings_directory;

    struct CapeSeen {
        uint64_t first_frame;
        uint64_t last_frame;
        uint32_t frames_seen;
        uint64_t last_counted;
    };

    uint64_t frame_counter = 1;
    std::unordered_map<const void*, CapeSeen> cape_seen;

    void TrackCapeTexture(const void* texture)
    {
        const auto found = cape_seen.find(texture);
        if (found == cape_seen.end() || frame_counter - found->second.last_frame > 60) {
            cape_seen[texture] = {frame_counter, frame_counter, 1, frame_counter};
            return;
        }
        auto& entry = found->second;
        if (entry.last_counted != frame_counter) {
            ++entry.frames_seen;
            entry.last_counted = frame_counter;
        }
        entry.last_frame = frame_counter;
    }

    HRESULT __stdcall HookedSetTexture(IDirect3DDevice9* device, const DWORD stage, IDirect3DBaseTexture9* texture)
    {
        if (texture && stage == 0 && texture->GetType() == D3DRTYPE_TEXTURE) {
            D3DSURFACE_DESC desc{};
            if (SUCCEEDED(static_cast<IDirect3DTexture9*>(texture)->GetLevelDesc(0, &desc))) {
                if (desc.Width == 256 && desc.Height == 128 && desc.Format == D3DFMT_DXT5 && desc.Pool == D3DPOOL_MANAGED) {
                    TrackCapeTexture(texture);
                }
            }
        }
        return original_set_texture(device, stage, texture);
    }

    void InstallTextureHook(IDirect3DDevice9* device)
    {
        if (patched_slot || !device) {
            return;
        }
        const auto vtable = *reinterpret_cast<void***>(device);
        const auto slot = &vtable[set_texture_slot];
        DWORD old_protect = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_protect)) {
            return;
        }
        original_set_texture = reinterpret_cast<SetTextureFn>(*slot);
        *slot = reinterpret_cast<void*>(&HookedSetTexture);
        VirtualProtect(slot, sizeof(void*), old_protect, &old_protect);
        patched_slot = slot;
    }

    void RemoveTextureHook()
    {
        if (!patched_slot) {
            return;
        }
        DWORD old_protect = 0;
        if (VirtualProtect(patched_slot, sizeof(void*), PAGE_READWRITE, &old_protect)) {
            *patched_slot = reinterpret_cast<void*>(original_set_texture);
            VirtualProtect(patched_slot, sizeof(void*), old_protect, &old_protect);
        }
        patched_slot = nullptr;
    }


    uint32_t PackColor(const uint32_t a, const uint32_t r, const uint32_t g, const uint32_t b)
    {
        return (a << 24) | (r << 16) | (g << 8) | b;
    }

    void DecodeDxtBlock(const uint8_t* block, const uint32_t format, uint32_t (&out)[16])
    {
        const auto color_block = format == D3DFMT_DXT1 ? block : block + 8;
        const auto c0 = static_cast<uint32_t>(color_block[0]) | (static_cast<uint32_t>(color_block[1]) << 8);
        const auto c1 = static_cast<uint32_t>(color_block[2]) | (static_cast<uint32_t>(color_block[3]) << 8);
        uint32_t r[4], g[4], b[4], a[4] = {255, 255, 255, 255};
        r[0] = ((c0 >> 11) & 31) * 255 / 31;
        g[0] = ((c0 >> 5) & 63) * 255 / 63;
        b[0] = (c0 & 31) * 255 / 31;
        r[1] = ((c1 >> 11) & 31) * 255 / 31;
        g[1] = ((c1 >> 5) & 63) * 255 / 63;
        b[1] = (c1 & 31) * 255 / 31;
        if (c0 > c1 || format != D3DFMT_DXT1) {
            r[2] = (2 * r[0] + r[1]) / 3;
            g[2] = (2 * g[0] + g[1]) / 3;
            b[2] = (2 * b[0] + b[1]) / 3;
            r[3] = (r[0] + 2 * r[1]) / 3;
            g[3] = (g[0] + 2 * g[1]) / 3;
            b[3] = (b[0] + 2 * b[1]) / 3;
        }
        else {
            r[2] = (r[0] + r[1]) / 2;
            g[2] = (g[0] + g[1]) / 2;
            b[2] = (b[0] + b[1]) / 2;
            r[3] = g[3] = b[3] = 0;
            a[3] = 0;
        }
        uint32_t alpha[16];
        for (auto& value : alpha) {
            value = 255;
        }
        if (format == D3DFMT_DXT3) {
            for (int i = 0; i < 16; ++i) {
                const auto byte = block[i / 2];
                alpha[i] = ((i % 2 == 0 ? byte & 0xF : byte >> 4)) * 17;
            }
        }
        else if (format == D3DFMT_DXT5) {
            uint32_t table[8];
            table[0] = block[0];
            table[1] = block[1];
            if (table[0] > table[1]) {
                for (uint32_t i = 1; i < 7; ++i) {
                    table[i + 1] = ((7 - i) * table[0] + i * table[1]) / 7;
                }
            }
            else {
                for (uint32_t i = 1; i < 5; ++i) {
                    table[i + 1] = ((5 - i) * table[0] + i * table[1]) / 5;
                }
                table[6] = 0;
                table[7] = 255;
            }
            uint64_t bits = 0;
            for (int i = 0; i < 6; ++i) {
                bits |= static_cast<uint64_t>(block[2 + i]) << (8 * i);
            }
            for (int i = 0; i < 16; ++i) {
                alpha[i] = table[(bits >> (3 * i)) & 7];
            }
        }
        const auto indices = static_cast<uint32_t>(color_block[4]) | (static_cast<uint32_t>(color_block[5]) << 8) | (static_cast<uint32_t>(color_block[6]) << 16) | (static_cast<uint32_t>(color_block[7]) << 24);
        for (int i = 0; i < 16; ++i) {
            const auto index = (indices >> (2 * i)) & 3;
            out[i] = PackColor(format == D3DFMT_DXT1 ? a[index] : alpha[i], r[index], g[index], b[index]);
        }
    }

    int sort_mode = static_cast<int>(SortMode::ByRank);
    char search_buffer[64] = {};

    const ImVec4 online_color(0.71f, 0.80f, 0.60f, 1.0f);
    const ImVec4 offline_color(0.52f, 0.55f, 0.57f, 1.0f);
    const ImVec4 away_color(0.90f, 0.72f, 0.30f, 1.0f);
    const ImVec4 busy_color(0.85f, 0.40f, 0.38f, 1.0f);

    const char* PresenceText(const MemberRow& row)
    {
        if (!row.online) {
            return "Offline";
        }
        if (row.member_type == 2) {
            return "Nicht st\xC3\xB6ren";
        }
        if (row.member_type == 3) {
            return "Abwesend";
        }
        return "Online";
    }

    ImVec4 PresenceColor(const MemberRow& row)
    {
        if (!row.online) {
            return offline_color;
        }
        if (row.member_type == 2) {
            return busy_color;
        }
        if (row.member_type == 3) {
            return away_color;
        }
        return online_color;
    }
    const ImVec4 chip_neutral_color(0.62f, 0.66f, 0.70f, 1.0f);

    class StyleScope {
    public:
        StyleScope()
        {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 6.0f));
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.10f, 0.11f, 0.12f, 0.96f));
            ImGui::PushStyleColor(ImGuiCol_TitleBg, ImVec4(0.12f, 0.13f, 0.14f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_TitleBgActive, ImVec4(0.14f, 0.15f, 0.16f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.06f, 0.07f, 0.08f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.0f, 1.0f, 1.0f, 0.00f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.71f, 0.80f, 0.60f, 0.18f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.71f, 0.80f, 0.60f, 0.30f));
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(1.0f, 1.0f, 1.0f, 0.04f));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(1.0f, 1.0f, 1.0f, 0.12f));
            ImGui::PushStyleColor(ImGuiCol_Tab, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::PushStyleColor(ImGuiCol_TabHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
            ImGui::PushStyleColor(ImGuiCol_TabSelected, ImVec4(1.0f, 1.0f, 1.0f, 0.06f));
        }
        ~StyleScope()
        {
            ImGui::PopStyleColor(14);
            ImGui::PopStyleVar(4);
        }
        StyleScope(const StyleScope&) = delete;
        StyleScope& operator=(const StyleScope&) = delete;
    };

    void ScaledText(const char* text, const ImVec4& color, const float scale)
    {
        const auto pos = ImGui::GetCursorScreenPos();
        const auto size = ImGui::CalcTextSize(text);
        ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize() * scale, pos, ImGui::ColorConvertFloat4ToU32(color), text);
        ImGui::Dummy(ImVec2(size.x * scale, size.y * scale));
    }

    void Chip(const char* text, const ImVec4& color)
    {
        const auto pos = ImGui::GetCursorScreenPos();
        const auto size = ImGui::CalcTextSize(text);
        const auto total = ImVec2(size.x + 16.0f, size.y + 4.0f);
        const auto draw_list = ImGui::GetWindowDrawList();
        draw_list->AddRectFilled(pos, ImVec2(pos.x + total.x, pos.y + total.y), ImGui::ColorConvertFloat4ToU32(ImVec4(color.x, color.y, color.z, 0.22f)), 10.0f);
        draw_list->AddText(ImVec2(pos.x + 8.0f, pos.y + 2.0f), ImGui::ColorConvertFloat4ToU32(color), text);
        ImGui::Dummy(total);
    }

    std::string FormatPoints(const uint32_t value)
    {
        if (value >= 1000000) {
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), "%.2f Mio", static_cast<double>(value) / 1000000.0);
            std::string text = buffer;
            std::ranges::replace(text, '.', ',');
            return text;
        }
        auto digits = std::to_string(value);
        for (auto i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3) {
            digits.insert(static_cast<size_t>(i), ".");
        }
        return digits;
    }

    void DrawStat(const char* value, const char* label, const ImVec4& color)
    {
        ScaledText(value, color, 1.35f);
        ImGui::TextDisabled("%s", label);
    }

    bool LessByPresence(const MemberRow& a, const MemberRow& b)
    {
        if (a.online != b.online) {
            return a.online;
        }
        if (!a.online && a.unknown_100 != b.unknown_100) {
            return a.unknown_100 < b.unknown_100;
        }
        return a.name < b.name;
    }

    std::string FormatAgo(const uint32_t minutes)
    {
        if (minutes < 60) {
            return "< 1 Stunde";
        }
        if (minutes < 1440) {
            const auto hours = minutes / 60;
            return hours == 1 ? "1 Stunde" : std::to_string(hours) + " Stunden";
        }
        const auto days = minutes / 1440;
        return days == 1 ? "1 Tag" : std::to_string(days) + " Tage";
    }

    GW::HookEntry key_hook_entry;
    ULONGLONG allow_native_until = 0;

    float FooterHeight()
    {
        return ImGui::GetFrameHeightWithSpacing() + 4.0f;
    }

    void HandleGuildKey(GW::HookStatus* status, const uint32_t key, const bool is_down)
    {
        if (key != GW::UI::ControlAction_OpenGuild || GetTickCount64() < allow_native_until) {
            return;
        }
        status->blocked = true;
        if (is_down) {
            const auto visible = static_cast<ToolboxUIPlugin*>(ToolboxPluginInstance())->GetVisiblePtr();
            *visible = !*visible;
        }
    }

    void OnKeyDown(GW::HookStatus* status, const uint32_t key)
    {
        HandleGuildKey(status, key, true);
    }

    void OnKeyUp(GW::HookStatus* status, const uint32_t key)
    {
        HandleGuildKey(status, key, false);
    }

    void OpenNativeGuildWindow()
    {
        allow_native_until = GetTickCount64() + 800;
        GW::GameThread::Enqueue([] { GW::UI::Keypress(GW::UI::ControlAction_OpenGuild); });
    }


    bool auto_load_cape = true;
    std::map<std::string, IDirect3DTexture9*> cape_textures;
    std::set<std::string> cape_missing;
    std::set<std::string> cape_disk_checked;

    enum class CaptureStage { Idle, Waiting, Closing };
    CaptureStage capture_stage = CaptureStage::Idle;
    uint64_t capture_start_frame = 0;
    uint64_t capture_stage_frame = 0;
    std::string capture_key;

    std::string GuildKeyString(const GW::GHKey& key)
    {
        char text[40];
        std::snprintf(text, sizeof(text), "%08x%08x%08x%08x", key.k[0], key.k[1], key.k[2], key.k[3]);
        return text;
    }

    std::filesystem::path CapeCachePath(const std::string& key)
    {
        return settings_directory / "capes_v2" / (key + ".tga");
    }

    bool WriteTgaFile(const std::filesystem::path& path, const std::vector<uint32_t>& pixels, const uint32_t width, const uint32_t height)
    {
        uint8_t header[18] = {};
        header[2] = 2;
        header[12] = static_cast<uint8_t>(width & 0xFF);
        header[13] = static_cast<uint8_t>(width >> 8);
        header[14] = static_cast<uint8_t>(height & 0xFF);
        header[15] = static_cast<uint8_t>(height >> 8);
        header[16] = 32;
        header[17] = 0x28;
        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || !file) {
            return false;
        }
        std::fwrite(header, 1, sizeof(header), file);
        std::fwrite(pixels.data(), sizeof(uint32_t), pixels.size(), file);
        std::fclose(file);
        return true;
    }

    bool ReadTgaFile(const std::filesystem::path& path, std::vector<uint32_t>& pixels, uint32_t& width, uint32_t& height)
    {
        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file) {
            return false;
        }
        uint8_t header[18] = {};
        bool ok = std::fread(header, 1, sizeof(header), file) == sizeof(header) && header[2] == 2 && header[16] == 32;
        if (ok) {
            width = static_cast<uint32_t>(header[12]) | (static_cast<uint32_t>(header[13]) << 8);
            height = static_cast<uint32_t>(header[14]) | (static_cast<uint32_t>(header[15]) << 8);
            ok = width > 0 && height > 0 && width <= 1024 && height <= 1024;
        }
        if (ok) {
            pixels.assign(static_cast<size_t>(width) * height, 0);
            ok = std::fread(pixels.data(), sizeof(uint32_t), pixels.size(), file) == pixels.size();
        }
        std::fclose(file);
        if (ok && (header[17] & 0x20) == 0) {
            for (uint32_t y = 0; y < height / 2; ++y) {
                std::swap_ranges(pixels.begin() + static_cast<ptrdiff_t>(y) * width, pixels.begin() + static_cast<ptrdiff_t>(y + 1) * width, pixels.begin() + static_cast<ptrdiff_t>(height - 1 - y) * width);
            }
        }
        return ok;
    }

    IDirect3DTexture9* CreateOwnTexture(IDirect3DDevice9* device, const std::vector<uint32_t>& pixels, const uint32_t width, const uint32_t height)
    {
        IDirect3DTexture9* texture = nullptr;
        if (!device || FAILED(device->CreateTexture(width, height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr)) || !texture) {
            return nullptr;
        }
        D3DLOCKED_RECT locked{};
        if (FAILED(texture->LockRect(0, &locked, nullptr, 0))) {
            texture->Release();
            return nullptr;
        }
        for (uint32_t y = 0; y < height; ++y) {
            std::memcpy(static_cast<uint8_t*>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch, pixels.data() + static_cast<size_t>(y) * width, static_cast<size_t>(width) * sizeof(uint32_t));
        }
        texture->UnlockRect(0);
        return texture;
    }

    bool ReadGameCapePixels(const void* pointer, std::vector<uint32_t>& pixels)
    {
        const auto texture = const_cast<IDirect3DTexture9*>(static_cast<const IDirect3DTexture9*>(pointer));
        D3DLOCKED_RECT locked{};
        if (FAILED(texture->LockRect(0, &locked, nullptr, D3DLOCK_READONLY))) {
            return false;
        }
        pixels.assign(256 * 128, 0);
        for (uint32_t block_y = 0; block_y < 32; ++block_y) {
            for (uint32_t block_x = 0; block_x < 64; ++block_x) {
                uint32_t decoded[16];
                const auto block = static_cast<const uint8_t*>(locked.pBits) + static_cast<size_t>(block_y) * locked.Pitch + static_cast<size_t>(block_x) * 16;
                DecodeDxtBlock(block, D3DFMT_DXT5, decoded);
                for (uint32_t i = 0; i < 16; ++i) {
                    pixels[static_cast<size_t>(block_y * 4 + i / 4) * 256 + block_x * 4 + i % 4] = decoded[i];
                }
            }
        }
        texture->UnlockRect(0);
        return true;
    }

    void ReleaseCapeTextures()
    {
        for (auto& entry : cape_textures) {
            if (entry.second) {
                entry.second->Release();
            }
        }
        cape_textures.clear();
    }

    struct CapeCandidate {
        const void* pointer;
        uint32_t frames_seen;
        std::vector<uint32_t> pixels;
    };

    std::vector<CapeCandidate> capture_candidates;

    void CollectCapeCandidates()
    {
        capture_candidates.clear();
        for (const auto& [pointer, entry] : cape_seen) {
            if (entry.first_frame < capture_start_frame || entry.last_frame + 3 < frame_counter || entry.frames_seen < 10 || capture_candidates.size() >= 8) {
                continue;
            }
            std::vector<uint32_t> pixels;
            if (ReadGameCapePixels(pointer, pixels)) {
                capture_candidates.push_back({pointer, entry.frames_seen, std::move(pixels)});
            }
        }
    }

    const CapeCandidate* PickCeasedCandidate()
    {
        const CapeCandidate* best = nullptr;
        for (const auto& candidate : capture_candidates) {
            const auto found = cape_seen.find(candidate.pointer);
            const auto ceased = found == cape_seen.end() || found->second.last_frame + 5 < frame_counter;
            if (ceased && (!best || candidate.frames_seen > best->frames_seen)) {
                best = &candidate;
            }
        }
        return best;
    }

    void BeginCapeCapture(const std::string& key)
    {
        std::erase_if(cape_seen, [](const auto& item) { return frame_counter - item.second.last_frame > 600; });
        capture_stage = CaptureStage::Waiting;
        capture_start_frame = frame_counter;
        capture_key = key;
        capture_candidates.clear();
        OpenNativeGuildWindow();
    }

    void ProgressCapeCapture(IDirect3DDevice9* device)
    {
        if (capture_stage == CaptureStage::Waiting && frame_counter - capture_start_frame >= 40) {
            CollectCapeCandidates();
            OpenNativeGuildWindow();
            capture_stage = CaptureStage::Closing;
            capture_stage_frame = frame_counter;
        }
        else if (capture_stage == CaptureStage::Closing && frame_counter - capture_stage_frame >= 25) {
            if (const auto chosen = PickCeasedCandidate()) {
                if (const auto texture = CreateOwnTexture(device, chosen->pixels, 256, 128)) {
                    cape_textures[capture_key] = texture;
                    std::error_code error;
                    std::filesystem::create_directories(CapeCachePath(capture_key).parent_path(), error);
                    WriteTgaFile(CapeCachePath(capture_key), chosen->pixels, 256, 128);
                }
            }
            if (!cape_textures.contains(capture_key)) {
                cape_missing.insert(capture_key);
            }
            capture_candidates.clear();
            capture_stage = CaptureStage::Idle;
        }
    }

    IDirect3DTexture9* GetCapeTexture(IDirect3DDevice9* device, const GW::Guild& guild)
    {
        const auto key = GuildKeyString(guild.key);
        if (const auto found = cape_textures.find(key); found != cape_textures.end()) {
            return found->second;
        }
        if (cape_disk_checked.insert(key).second && !settings_directory.empty()) {
            std::vector<uint32_t> pixels;
            uint32_t width = 0;
            uint32_t height = 0;
            if (ReadTgaFile(CapeCachePath(key), pixels, width, height)) {
                if (const auto texture = CreateOwnTexture(device, pixels, width, height)) {
                    cape_textures[key] = texture;
                    return texture;
                }
            }
        }
        if (auto_load_cape && capture_stage == CaptureStage::Idle && !cape_missing.contains(key) && guild.key) {
            BeginCapeCapture(key);
        }
        return nullptr;
    }

    void ReloadCape(const GW::Guild& guild)
    {
        const auto key = GuildKeyString(guild.key);
        if (const auto found = cape_textures.find(key); found != cape_textures.end()) {
            if (found->second) {
                found->second->Release();
            }
            cape_textures.erase(found);
        }
        std::error_code error;
        std::filesystem::remove(CapeCachePath(key), error);
        cape_missing.erase(key);
        cape_disk_checked.insert(key);
    }

    void DrawCapeTexture(IDirect3DTexture9* texture)
    {
        const auto size = ImVec2(50.0f, 100.0f);
        const auto origin = ImGui::GetCursorScreenPos();
        const ImVec2 corners[4] = {
            ImVec2(origin.x, origin.y),
            ImVec2(origin.x + size.x, origin.y),
            ImVec2(origin.x + size.x, origin.y + size.y),
            ImVec2(origin.x, origin.y + size.y),
        };
        const ImVec2 uvs[4] = {ImVec2(0.0f, 0.0f), ImVec2(1.0f, 0.0f), ImVec2(1.0f, 1.0f), ImVec2(0.0f, 1.0f)};
        const auto id = (ImTextureID)(uintptr_t)texture;
        ImGui::GetWindowDrawList()->AddImageQuad(id, corners[0], corners[1], corners[2], corners[3], uvs[1], uvs[2], uvs[3], uvs[0]);
        ImGui::Dummy(size);
    }

    ImU32 CapeColor(const uint32_t value)
    {
        const auto hue = static_cast<float>((value >> 4) & 0xF);
        const auto brightness = static_cast<float>(value & 0xF);
        float r = 0.0f;
        float g = 0.0f;
        float b = 0.0f;
        const auto level = 0.2f + brightness / 15.0f * 0.8f;
        if (hue < 1.0f) {
            r = g = b = level;
        }
        else {
            ImGui::ColorConvertHSVtoRGB((hue - 1.0f) / 15.0f, 0.65f, level, r, g, b);
        }
        return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, 1.0f));
    }

    void DrawCape(const GW::CapeDesign& cape, const ImVec2 size)
    {
        const auto origin = ImGui::GetCursorScreenPos();
        const auto draw_list = ImGui::GetWindowDrawList();
        const ImVec2 points[5] = {
            ImVec2(origin.x, origin.y),
            ImVec2(origin.x + size.x, origin.y),
            ImVec2(origin.x + size.x, origin.y + size.y * 0.78f),
            ImVec2(origin.x + size.x * 0.5f, origin.y + size.y),
            ImVec2(origin.x, origin.y + size.y * 0.78f),
        };
        draw_list->AddConvexPolyFilled(points, 5, CapeColor(cape.cape_bg_color));
        draw_list->AddRectFilled(ImVec2(origin.x, origin.y + size.y * 0.12f), ImVec2(origin.x + size.x, origin.y + size.y * 0.26f), CapeColor(cape.cape_detail_color));
        draw_list->AddCircleFilled(ImVec2(origin.x + size.x * 0.5f, origin.y + size.y * 0.5f), size.x * 0.24f, CapeColor(cape.cape_emblem_color));
        draw_list->AddPolyline(points, 5, ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 0.25f)), ImDrawFlags_Closed, 1.0f);
        ImGui::Dummy(size);
    }

    void DrawMemberTooltip(const MemberRow& row)
    {
        if (!ImGui::IsItemHovered()) {
            return;
        }
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(row.name.c_str());
        ImGui::Separator();
        if (!row.invited_name.empty() && row.invited_name != row.name) {
            ImGui::TextDisabled("Urspr\xC3\xBCnglicher Einladename");
            ImGui::SameLine();
            ImGui::TextUnformatted(row.invited_name.c_str());
        }
        if (!row.inviter.empty()) {
            ImGui::TextDisabled(row.invited ? "Eingeladen von" : "Aufgenommen von");
            ImGui::SameLine();
            ImGui::TextUnformatted(row.inviter.c_str());
        }
        ImGui::TextDisabled("Status");
        ImGui::SameLine();
        ImGui::TextColored(row.invited ? offline_color : PresenceColor(row), "%s", row.invited ? "Eingeladen" : PresenceText(row));
        if (!row.invited && !row.online) {
            ImGui::TextDisabled("Zuletzt online");
            ImGui::SameLine();
            ImGui::TextUnformatted(FormatAgo(row.unknown_100).c_str());
        }
        ImGui::EndTooltip();
    }

    std::string ToLowerUtf8(const std::string& text)
    {
        return PluginUtils::ToLower(text);
    }

    std::vector<MemberRow> CollectRows(const GW::GuildRoster& roster)
    {
        std::vector<MemberRow> rows;
        rows.reserve(roster.size());
        for (uint32_t i = 0; i < roster.size(); ++i) {
            const auto player = roster[i];
            if (!player) {
                continue;
            }
            const wchar_t* name = player->current_name[0] ? player->current_name : player->invited_name;
            if (!name[0]) {
                continue;
            }
            MemberRow row;
            row.player = player;
            row.wide_name = name;
            row.name = PluginUtils::WStringToString(row.wide_name);
            row.invited_name = PluginUtils::WStringToString(player->invited_name);
            row.inviter = PluginUtils::WStringToString(player->inviter_name);
            row.unknown_100 = ReadField(player, 0x100);
            row.minutes = ReadField(player, offset_minutes);
            row.join_date = ReadField(player, offset_join_date);
            row.status = ReadField(player, offset_status);
            row.member_type = ReadField(player, offset_member_type);
            row.invited = row.status == 1;
            row.online = row.member_type >= 1 && row.member_type <= 3 && !row.invited;
            rows.push_back(std::move(row));
        }
        return rows;
    }

    void WhisperTo(const std::wstring& name)
    {
        GW::GameThread::Enqueue([name] {
            GW::UI::SendUIMessage(GW::UI::UIMessage::kOpenWhisper, const_cast<wchar_t*>(name.c_str()));
        });
    }

    void InviteToParty(const std::wstring& name)
    {
        GW::GameThread::Enqueue([name] {
            GW::PartyMgr::InvitePlayer(name.c_str());
        });
    }

    void DrawMemberRow(const MemberRow& row, const int id)
    {
        constexpr float actions_width = 240.0f;
        ImGui::PushID(id);
        const auto start_x = ImGui::GetCursorPosX();
        const auto width = ImGui::GetContentRegionAvail().x;
        const auto dot_pos = ImGui::GetCursorScreenPos();
        const auto line_height = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(dot_pos.x + 6.0f, dot_pos.y + line_height * 0.5f), 4.0f, ImGui::ColorConvertFloat4ToU32(PresenceColor(row)));
        ImGui::SetCursorPosX(start_x + 18.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, row.online ? ImVec4(0.92f, 0.93f, 0.94f, 1.0f) : offline_color);
        const bool clicked = ImGui::Selectable(row.name.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(width - actions_width - 18.0f, 0.0f));
        ImGui::PopStyleColor();
        if (clicked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            WhisperTo(row.wide_name);
        }
        DrawMemberTooltip(row);
        if (ImGui::BeginPopupContextItem("member_context")) {
            ImGui::TextDisabled("%s", row.name.c_str());
            ImGui::Separator();
            if (ImGui::MenuItem("Fl\xC3\xBCstern")) {
                WhisperTo(row.wide_name);
            }
            if (ImGui::MenuItem("In Gruppe einladen", nullptr, false, row.online)) {
                InviteToParty(row.wide_name);
            }
            if (ImGui::MenuItem("Namen kopieren")) {
                ImGui::SetClipboardText(row.name.c_str());
            }
            ImGui::EndPopup();
        }
        const auto status_text = row.online ? std::string(PresenceText(row)) : FormatAgo(row.unknown_100);
        const auto status_x = start_x + width - actions_width;
        ImGui::SameLine(status_x);
        ImGui::TextColored(PresenceColor(row), "%s", status_text.c_str());
        ImGui::SameLine(start_x + width - 150.0f);
        if (ImGui::SmallButton("Fl\xC3\xBCstern")) {
            WhisperTo(row.wide_name);
        }
        if (row.online) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Gruppe")) {
                InviteToParty(row.wide_name);
            }
        }
        ImGui::PopID();
    }

    std::string RankLabel(const uint32_t status)
    {
        switch (status) {
            case 5: return "Anf\xC3\xBChrer";
            case 4: return "Offiziere";
            case 3: return "Mitglieder";
            default: return "Rang " + std::to_string(status);
        }
    }

    void DrawInvitedTab(const std::vector<MemberRow>& invited)
    {
        ImGui::BeginChild("invited_list", ImVec2(0, -(FooterHeight() + ImGui::GetTextLineHeightWithSpacing())), false);
        if (invited.empty()) {
            ImGui::TextDisabled("Keine offenen Einladungen.");
        }
        int id = 0;
        for (const auto& row : invited) {
            ImGui::PushID(id++);
            const auto dot_pos = ImGui::GetCursorScreenPos();
            const auto start_x = ImGui::GetCursorPosX();
            const auto width = ImGui::GetContentRegionAvail().x;
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(dot_pos.x + 6.0f, dot_pos.y + ImGui::GetTextLineHeight() * 0.5f), 4.0f, ImGui::ColorConvertFloat4ToU32(offline_color));
            ImGui::SetCursorPosX(start_x + 18.0f);
            ImGui::TextColored(offline_color, "%s", row.name.c_str());
            DrawMemberTooltip(row);
            ImGui::SameLine(start_x + width - 240.0f);
            ImGui::TextDisabled("eingeladen");
            ImGui::SameLine(start_x + width - 150.0f);
            if (ImGui::SmallButton("Fl\xC3\xBCstern")) {
                WhisperTo(row.wide_name);
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::TextDisabled("Nur Offiziere und Gildenanf\xC3\xBChrer d\xC3\xBCrfen Gildeneinladungen verschicken.");
    }

    bool members_tab_active = true;

    void DrawHeaderControls(const float top_y, const float right_edge)
    {
        const auto& style = ImGui::GetStyle();
        const auto search_width = 150.0f;
        const auto sort_width = 120.0f;
        const auto checkbox_width = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize("Nur online").x;
        const auto row_one_width = search_width + checkbox_width + sort_width + style.ItemSpacing.x * 2.0f;
        const auto hall_label = "Zur Gildenhalle";
        const auto row_two_width = ImGui::CalcTextSize(hall_label).x + style.FramePadding.x * 2.0f;
        auto y = top_y;
        if (members_tab_active) {
            ImGui::SetCursorPos(ImVec2(right_edge - row_one_width, y));
            ImGui::SetNextItemWidth(search_width);
            ImGui::InputTextWithHint("##search", "Mitglied suchen ...", search_buffer, sizeof(search_buffer));
            ImGui::SameLine();
            ImGui::Checkbox("Nur online", &only_online);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(sort_width);
            ImGui::Combo("##sort", &sort_mode, "Nach Rang\0Name A-Z\0Online zuerst\0");
            y = ImGui::GetCursorPosY();
        }
        ImGui::SetCursorPos(ImVec2(right_edge - row_two_width, y));
        if (ImGui::Button(hall_label)) {
            GW::GameThread::Enqueue([] { GW::GuildMgr::TravelGH(); });
        }
    }

    void DrawMembersTab(const std::vector<MemberRow>& all_rows)
    {
        const auto needle = ToLowerUtf8(search_buffer);
        std::vector<const MemberRow*> rows;
        for (const auto& row : all_rows) {
            if (only_online && !row.online) {
                continue;
            }
            if (!needle.empty() && ToLowerUtf8(row.name).find(needle) == std::string::npos) {
                continue;
            }
            rows.push_back(&row);
        }

        ImGui::BeginChild("member_list", ImVec2(0, -FooterHeight()), false);
        if (rows.empty()) {
            ImGui::TextDisabled("Kein Mitglied gefunden.");
        }
        else if (sort_mode == static_cast<int>(SortMode::ByRank)) {
            std::vector<uint32_t> types;
            for (const auto row : rows) {
                types.push_back(row->status);
            }
            std::ranges::sort(types, std::greater<uint32_t>());
            types.erase(std::ranges::unique(types).begin(), types.end());
            int id = 0;
            for (const auto type : types) {
                size_t total = 0;
                size_t online = 0;
                for (const auto& row : all_rows) {
                    if (row.status == type) {
                        ++total;
                        online += row.online ? 1 : 0;
                    }
                }
                char header[64];
                std::snprintf(header, sizeof(header), "%s  (%zu / %zu online)###type_%u", RankLabel(type).c_str(), online, total, type);
                if (!ImGui::CollapsingHeader(header, ImGuiTreeNodeFlags_DefaultOpen)) {
                    continue;
                }
                std::vector<const MemberRow*> group;
                for (const auto row : rows) {
                    if (row->status == type) {
                        group.push_back(row);
                    }
                }
                std::ranges::sort(group, [](const MemberRow* a, const MemberRow* b) {
                    return LessByPresence(*a, *b);
                });
                for (const auto row : group) {
                    DrawMemberRow(*row, id++);
                }
            }
        }
        else {
            if (sort_mode == static_cast<int>(SortMode::ByName)) {
                std::ranges::sort(rows, [](const MemberRow* a, const MemberRow* b) { return a->name < b->name; });
            }
            else {
                std::ranges::sort(rows, [](const MemberRow* a, const MemberRow* b) {
                    return LessByPresence(*a, *b);
                });
            }
            int id = 0;
            for (const auto row : rows) {
                DrawMemberRow(*row, id++);
            }
        }
        ImGui::EndChild();
    }

    void DrawAllianceTab(const GW::Guild& own_guild, const GW::GuildContext& context)
    {
        ImGui::BeginChild("alliance_list", ImVec2(0, -FooterHeight()), false);
        ImGui::Separator();
        if (!context.guilds.valid() || context.guilds.size() == 0) {
            ImGui::TextDisabled("Keine B\xC3\xBCndnisdaten vorhanden.");
        }
        else if (ImGui::BeginTable("alliance_table", 5, ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("Gilde");
            ImGui::TableSetupColumn("Fraktion");
            ImGui::TableSetupColumn("Wertung");
            ImGui::TableSetupColumn("B\xC3\xBCndnispunkte");
            ImGui::TableSetupColumn("Gildenhalle");
            ImGui::TableHeadersRow();
            const auto own_name = PluginUtils::WStringToString(own_guild.name);
            for (uint32_t i = 0; i < context.guilds.size(); ++i) {
                const auto entry = context.guilds[i];
                if (!entry) {
                    continue;
                }
                const auto name = PluginUtils::WStringToString(entry->name);
                const auto tag = PluginUtils::WStringToString(entry->tag);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored(name == own_name ? online_color : ImVec4(0.92f, 0.93f, 0.94f, 1.0f), "%s [%s]", name.c_str(), tag.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry->faction == 0 ? "Kurzick" : "Luxon");
                ImGui::TableNextColumn();
                ImGui::Text("%u", entry->rating);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(FormatPoints(entry->faction_point).c_str());
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::SmallButton("Reisen")) {
                    const auto key = entry->key;
                    GW::GameThread::Enqueue([key] { GW::GuildMgr::TravelGH(key); });
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
    }

    void DrawInfoTab(const GW::Guild& guild, const GW::GuildContext& context)
    {
        ImGui::BeginChild("info_panel", ImVec2(0, -FooterHeight()), false);
        const auto name = PluginUtils::WStringToString(guild.name);
        const auto tag = PluginUtils::WStringToString(guild.tag);
        ImGui::Text("%s [%s]", name.c_str(), tag.c_str());
        ImGui::Separator();
        const auto draw_line = [](const char* key, const std::string& value) {
            ImGui::TextDisabled("%s", key);
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.55f);
            ImGui::TextUnformatted(value.c_str());
        };
        draw_line("Rang", std::to_string(guild.rank));
        draw_line("Wertung", FormatPoints(guild.rating));
        draw_line("Qualifikationspunkte", FormatPoints(guild.qualifier_point));
        draw_line("B\xC3\xBCndnisbelohnungspunkte", FormatPoints(guild.faction_point) + (guild.faction == 0 ? " (Kurzick)" : " (Luxon)"));
        if (context.announcement[0]) {
            ImGui::Separator();
            const auto announcement = PluginUtils::WStringToString(context.announcement);
            const auto author = PluginUtils::WStringToString(context.announcement_author);
            ImGui::TextWrapped("%s", announcement.c_str());
            ImGui::TextDisabled("- %s", author.c_str());
        }
        ImGui::EndChild();
    }
}

DLLAPI ToolboxPlugin* ToolboxPluginInstance()
{
    static GuildWindow instance;
    return &instance;
}

GuildWindow::GuildWindow()
{
    show_title = false;
    can_close = true;
    can_show_in_main_window = true;
}

void GuildWindow::Initialize(ImGuiContext* ctx, const ImGuiAllocFns allocator_fns, const HMODULE toolbox_dll)
{
    ToolboxUIPlugin::Initialize(ctx, allocator_fns, toolbox_dll);
    GW::UI::RegisterKeydownCallback(&key_hook_entry, OnKeyDown);
    GW::UI::RegisterKeyupCallback(&key_hook_entry, OnKeyUp);
}

void GuildWindow::SignalTerminate()
{
    GW::UI::RemoveKeydownCallback(&key_hook_entry);
    GW::UI::RemoveKeyupCallback(&key_hook_entry);
    RemoveTextureHook();
    ReleaseCapeTextures();
    ToolboxUIPlugin::SignalTerminate();
}

void GuildWindow::LoadSettings(const wchar_t* folder)
{
    ToolboxUIPlugin::LoadSettings(folder);
    settings_directory = folder;
    LoadSetting("only_online", only_online);
    LoadSetting("sort_mode", sort_mode);
    LoadSetting("auto_load_cape", auto_load_cape);
}

void GuildWindow::SaveSettings(const wchar_t* folder)
{
    SaveSetting("only_online", only_online);
    SaveSetting("sort_mode", sort_mode);
    SaveSetting("auto_load_cape", auto_load_cape);
    ToolboxUIPlugin::SaveSettings(folder);
}

void GuildWindow::DrawSettings()
{
    ToolboxUIPlugin::DrawSettings();
    ImGui::Checkbox("Wappen automatisch aus dem Spiel laden", &auto_load_cape);
}

void GuildWindow::Draw(IDirect3DDevice9* device)
{
    ++frame_counter;
    InstallTextureHook(device);
    ProgressCapeCapture(device);
    if (!*GetVisiblePtr()) {
        was_visible = false;
        return;
    }
    if (!was_visible) {
        select_members_tab = true;
        was_visible = true;
    }
    if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
        return;
    }
    const StyleScope style_scope;
    ImGui::SetNextWindowSize(ImVec2(560.0f, 600.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(Name(), GetVisiblePtr(), GetWinFlags())) {
        ImGui::End();
        return;
    }

    const auto context = GW::GetGuildContext();
    const auto guild = GW::GuildMgr::GetPlayerGuild();
    if (!context || !guild || !context->player_roster.valid()) {
        ImGui::TextDisabled("Keine Gildendaten verf\xC3\xBCgbar.");
        ImGui::End();
        return;
    }

    const auto roster_rows = CollectRows(context->player_roster);
    std::vector<MemberRow> rows;
    std::vector<MemberRow> invited_rows;
    for (const auto& row : roster_rows) {
        (row.invited ? invited_rows : rows).push_back(row);
    }
    const auto online_count = static_cast<size_t>(std::ranges::count_if(rows, [](const MemberRow& row) { return row.online; }));

    const auto name = PluginUtils::WStringToString(guild->name);
    const auto tag = PluginUtils::WStringToString(guild->tag);
    const auto title = name + " [" + tag + "]";
    const auto header_top_y = ImGui::GetCursorPosY();
    const auto header_right_edge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (const auto cape_texture = GetCapeTexture(device, *guild)) {
        DrawCapeTexture(cape_texture);
    }
    else {
        DrawCape(guild->cape, ImVec2(46.0f, 58.0f));
    }
    if (ImGui::BeginPopupContextItem("cape_menu")) {
        if (ImGui::MenuItem("Wappen neu laden")) {
            ReloadCape(*guild);
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::BeginGroup();
    ScaledText(title.c_str(), ImVec4(0.92f, 0.93f, 0.94f, 1.0f), 1.5f);
    Chip(guild->faction == 0 ? "Kurzick" : "Luxon", guild->faction == 0 ? online_color : ImVec4(0.55f, 0.70f, 0.90f, 1.0f));
    ImGui::SameLine();
    char rank_text[64];
    std::snprintf(rank_text, sizeof(rank_text), "Rang %u \xC2\xB7 Wertung %s", guild->rank, FormatPoints(guild->rating).c_str());
    Chip(rank_text, chip_neutral_color);
    ImGui::EndGroup();
    const auto header_bottom_y = ImGui::GetCursorPosY();
    DrawHeaderControls(header_top_y, header_right_edge);
    ImGui::SetCursorPosY(std::max(header_bottom_y, ImGui::GetCursorPosY()));
    ImGui::Separator();

    if (ImGui::BeginTable("guild_stats", 4)) {
        char online_text[16];
        char members_text[16];
        std::snprintf(online_text, sizeof(online_text), "%zu", online_count);
        std::snprintf(members_text, sizeof(members_text), "%zu", rows.size());
        char invited_text[16];
        std::snprintf(invited_text, sizeof(invited_text), "%zu", invited_rows.size());
        const auto points_text = FormatPoints(guild->faction_point);
        ImGui::TableNextColumn();
        DrawStat(online_text, "ONLINE", online_color);
        ImGui::TableNextColumn();
        DrawStat(members_text, "MITGLIEDER", ImVec4(0.92f, 0.93f, 0.94f, 1.0f));
        ImGui::TableNextColumn();
        DrawStat(invited_text, "EINLADUNGEN", ImVec4(0.92f, 0.93f, 0.94f, 1.0f));
        ImGui::TableNextColumn();
        DrawStat(points_text.c_str(), "B\xC3\x9CNDNISPUNKTE", ImVec4(0.92f, 0.93f, 0.94f, 1.0f));
        ImGui::EndTable();
    }
    ImGui::Separator();

    if (ImGui::BeginTabBar("guild_tabs")) {
        const auto members_flags = select_members_tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        select_members_tab = false;
        members_tab_active = false;
        if (ImGui::BeginTabItem("Mitglieder", nullptr, members_flags)) {
            members_tab_active = true;
            DrawMembersTab(rows);
            ImGui::EndTabItem();
        }
        char invited_label[32];
        std::snprintf(invited_label, sizeof(invited_label), "Einladungen (%zu)###invited_tab", invited_rows.size());
        if (ImGui::BeginTabItem(invited_label)) {
            DrawInvitedTab(invited_rows);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Gildeninfos")) {
            DrawInfoTab(*guild, *context);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("B\xC3\xBCndnis")) {
            DrawAllianceTab(*guild, *context);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    const auto native_label = "Originalfenster \xC3\xB6" "ffnen";
    const auto button_width = ImGui::CalcTextSize(native_label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - button_width);
    if (ImGui::Button(native_label)) {
        *GetVisiblePtr() = false;
        OpenNativeGuildWindow();
    }
    ImGui::End();
}
