#pragma once

#include <ToolboxUIPlugin.h>

class GuildWindow final : public ToolboxUIPlugin {
public:
    GuildWindow();
    ~GuildWindow() override = default;

    const char* Name() const override { return "Guild Window"; }

    void Initialize(ImGuiContext* ctx, ImGuiAllocFns allocator_fns, HMODULE toolbox_dll) override;
    void SignalTerminate() override;
    bool CanTerminate() override { return true; }
    void Draw(IDirect3DDevice9* device) override;
    void DrawSettings() override;
    void LoadSettings(const wchar_t* folder) override;
    void SaveSettings(const wchar_t* folder) override;
};
