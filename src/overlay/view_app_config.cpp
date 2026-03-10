#include "imgui_overlay.hpp"
#include "config_serializer.hpp"
#include "imgui/imgui.h"

#include <string>
#include <vector>

namespace vkBasalt
{
    // Forward declaration from basalt.cpp
    const std::string& getCurrentApp();

    void ImGuiOverlay::renderAppConfigView()
    {
        // App info header
        const std::string& appExe = getCurrentApp();

        ImGui::Text("App Config Associations");
        ImGui::Separator();
        ImGui::Spacing();

        // Current app section
        if (!appExe.empty())
        {
            ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "Current App:");
            ImGui::SameLine();
            ImGui::TextUnformatted(appExe.c_str());

            // Show current config
            std::string configName = ConfigSerializer::getConfigForApp(appExe);
            ImGui::Text("Current Association: %s",
                configName.empty() ? "(none - using global default)" : configName.c_str());

            ImGui::Spacing();

            // "Set as default for this app" button
            // Uses the currently loaded config (saveConfigName tracks the loaded config name)
            bool hasCurrentConfig = (saveConfigName[0] != '\0');
            if (!hasCurrentConfig) ImGui::BeginDisabled();
            if (ImGui::Button("Set Current Config as Default for This App"))
            {
                ConfigSerializer::setConfigForApp(appExe, std::string(saveConfigName));
                // Show confirmation (small text that fades via timer)
                appConfigFeedbackTimer = 2.5f;
                appConfigFeedbackMsg = "Saved: " + appExe + " \xe2\x86\x92 " + saveConfigName;
            }
            if (!hasCurrentConfig) ImGui::EndDisabled();

            if (!hasCurrentConfig)
            {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.6f, 0.6f, 0.6f, 1.0f), "(No config loaded)");
            }

            // Remove association button
            if (!configName.empty())
            {
                ImGui::SameLine();
                if (ImGui::Button("Remove Association"))
                {
                    ConfigSerializer::removeConfigForApp(appExe);
                    appConfigFeedbackTimer = 2.5f;
                    appConfigFeedbackMsg = "Removed association for " + appExe;
                }
            }

            // Feedback message
            if (appConfigFeedbackTimer > 0.0f)
            {
                float alpha = std::min(1.0f, appConfigFeedbackTimer);
                ImGui::TextColored(ImVec4(0.0f, 1.0f, 0.3f, alpha),
                    "%s", appConfigFeedbackMsg.c_str());
            }
        }
        else
        {
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                "Could not detect current app name.");
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // All associations list
        ImGui::Text("All App Associations:");
        ImGui::Spacing();

        auto entries = ConfigSerializer::loadAppConfigs();
        if (entries.empty())
        {
            ImGui::TextColored(ImVec4(0.5f, 0.5f, 0.5f, 1.0f), "No associations configured yet.");
        }
        else
        {
            // Header row
            float availWidth = ImGui::GetContentRegionAvail().x;
            float removeW = ImGui::CalcTextSize("Remove").x + ImGui::GetStyle().FramePadding.x * 2;
            float arrowW = ImGui::CalcTextSize("->").x + 8.0f;
            float nameColW = (availWidth - removeW - arrowW) / 2.0f;

            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.6f, 0.6f, 0.6f, 1.0f));
            ImGui::Text("%-*s  %-*s", 30, "Application", 30, "Config");
            ImGui::PopStyleColor();
            ImGui::Separator();

            ImGui::BeginChild("AppConfigList", ImVec2(0, 0), false);
            for (size_t i = 0; i < entries.size(); i++)
            {
                ImGui::PushID(static_cast<int>(i));
                const auto& e = entries[i];

                // App name column
                bool isCurrent = (e.appExe == appExe);
                if (isCurrent)
                    ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", e.appExe.c_str());
                else
                    ImGui::TextUnformatted(e.appExe.c_str());

                ImGui::SameLine(nameColW);
                ImGui::Text("->");
                ImGui::SameLine(nameColW + arrowW);

                // Config name - click to load
                if (ImGui::Selectable(e.configName.c_str(), false, 0, ImVec2(nameColW, 0)))
                {
                    pendingConfigPath = ConfigSerializer::getConfigsDir() + "/" + e.configName + ".conf";
                    strncpy(saveConfigName, e.configName.c_str(), sizeof(saveConfigName) - 1);
                    applyRequested = true;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Click to load this config");

                ImGui::SameLine(availWidth - removeW);
                if (ImGui::SmallButton("Remove"))
                {
                    ConfigSerializer::removeConfigForApp(e.appExe);
                    appConfigFeedbackTimer = 2.0f;
                    appConfigFeedbackMsg = "Removed: " + e.appExe;
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
        }
    }

} // namespace vkBasalt
