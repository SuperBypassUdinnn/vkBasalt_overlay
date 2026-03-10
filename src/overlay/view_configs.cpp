#include "imgui_overlay.hpp"
#include "config_serializer.hpp"

#include <cstring>
#include <string>

#include "imgui/imgui.h"

namespace vkBasalt
{
    // Forward declaration from basalt.cpp
    const std::string& getCurrentApp();

    void ImGuiOverlay::renderConfigManagerView()
    {
        const std::string& currentApp = getCurrentApp();

        // ── Header: tampilkan app yang terdeteksi ─────────────────────────────
        ImGui::Text("Manage Configs");
        ImGui::Separator();

        if (!currentApp.empty())
        {
            ImGui::Text("App: ");
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", currentApp.c_str());

            std::string appDefault = ConfigSerializer::getConfigForApp(currentApp);
            if (!appDefault.empty())
            {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.5f, 0.5f, 0.5f, 1.0f), " (default: %s)", appDefault.c_str());
            }
        }
        else
        {
            ImGui::TextColored(ImVec4(0.6f, 0.6f, 0.6f, 1.0f), "App: (not detected)");
        }

        ImGui::Separator();
        ImGui::Spacing();

        // ── Daftar configs ────────────────────────────────────────────────────
        configList = ConfigSerializer::listConfigs();
        std::string appDefault = currentApp.empty() ? "" : ConfigSerializer::getConfigForApp(currentApp);

        // Kalkulasi lebar tombol sekali
        float setDefaultW = ImGui::CalcTextSize("Set Default").x + ImGui::GetStyle().FramePadding.x * 2;
        float removeDefaultW = ImGui::CalcTextSize("Remove Default").x + ImGui::GetStyle().FramePadding.x * 2;
        float deleteW = ImGui::CalcTextSize("Delete").x + ImGui::GetStyle().FramePadding.x * 2;
        // Gunakan lebar max antara "Set Default" dan "Remove Default" agar layout stabil
        float defaultBtnW = std::max(setDefaultW, removeDefaultW);
        float buttonGroupWidth = defaultBtnW + deleteW + ImGui::GetStyle().ItemSpacing.x;

        ImGui::BeginChild("ConfigList", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()), false);
        float avail = ImGui::GetContentRegionAvail().x;
        float buttonGroupX = avail - buttonGroupWidth;

        for (size_t i = 0; i < configList.size(); i++)
        {
            ImGui::PushID(static_cast<int>(i));
            const std::string& cfg = configList[i];

            bool isAppDefault = (!appDefault.empty() && cfg == appDefault);

            // Highlight jika ini adalah default untuk app saat ini
            if (isAppDefault)
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 1.0f, 0.5f, 1.0f));

            // Selectable config name - klik untuk load
            float nameWidth = buttonGroupX - ImGui::GetStyle().ItemSpacing.x;
            if (ImGui::Selectable(cfg.c_str(), isAppDefault, 0, ImVec2(nameWidth, 0)))
            {
                pendingConfigPath = ConfigSerializer::getConfigsDir() + "/" + cfg + ".conf";
                strncpy(saveConfigName, cfg.c_str(), sizeof(saveConfigName) - 1);
                applyRequested = true;
                inConfigManageMode = false;
            }

            if (isAppDefault)
            {
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Default config for %s", currentApp.c_str());
            }

            ImGui::SameLine(buttonGroupX);

            // Tombol default: toggle behavior (Set / Remove)
            if (!currentApp.empty())
            {
                if (isAppDefault)
                {
                    // Sudah jadi default → tawarkan opsi remove
                    if (ImGui::SmallButton("Remove Default"))
                        ConfigSerializer::removeConfigForApp(currentApp);
                }
                else
                {
                    if (ImGui::SmallButton("Set Default"))
                        ConfigSerializer::setConfigForApp(currentApp, cfg);
                }
            }
            else
            {
                // Tidak ada app terdeteksi → fallback ke global default (perilaku lama)
                bool isGlobalDefault = (cfg == ConfigSerializer::getDefaultConfig());
                if (isGlobalDefault) ImGui::BeginDisabled();
                if (ImGui::SmallButton("Set Default"))
                    ConfigSerializer::setDefaultConfig(cfg);
                if (isGlobalDefault) ImGui::EndDisabled();
            }

            ImGui::SameLine();
            if (ImGui::SmallButton("Delete"))
            {
                // Jika config yang didelete adalah default app, hapus asosiasi juga
                if (isAppDefault)
                    ConfigSerializer::removeConfigForApp(currentApp);
                ConfigSerializer::deleteConfig(cfg);
            }

            ImGui::PopID();
        }

        if (configList.empty())
            ImGui::TextColored(ImVec4(0.5f, 0.5f, 0.5f, 1.0f), "No saved configs.");

        ImGui::EndChild();

        if (ImGui::Button("Back"))
            inConfigManageMode = false;
    }

} // namespace vkBasalt
