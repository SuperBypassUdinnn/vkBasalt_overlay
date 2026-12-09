#include "config_serializer.hpp"
#include "logger.hpp"

#include <fstream>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <sys/stat.h>
#include <dirent.h>
#include <algorithm>
#include <unistd.h>
#include <limits.h>

namespace vkBasalt
{
    std::string ConfigSerializer::getBaseConfigDir()
    {
        const char* xdgConfig = std::getenv("XDG_CONFIG_HOME");
        if (xdgConfig)
            return std::string(xdgConfig) + "/vkBasalt-overlay";

        const char* home = std::getenv("HOME");
        if (home)
            return std::string(home) + "/.config/vkBasalt-overlay";

        return "";
    }

    std::string ConfigSerializer::getConfigsDir()
    {
        std::string baseDir = getBaseConfigDir();
        if (baseDir.empty())
            return "";
        return baseDir + "/configs";
    }

    std::vector<std::string> ConfigSerializer::listConfigs()
    {
        std::vector<std::string> configs;
        std::string dir = getConfigsDir();

        DIR* d = opendir(dir.c_str());
        if (!d)
            return configs;

        struct dirent* entry;
        while ((entry = readdir(d)) != nullptr)
        {
            std::string name = entry->d_name;
            if (name.size() > 5 && name.substr(name.size() - 5) == ".conf")
                configs.push_back(name.substr(0, name.size() - 5));
        }
        closedir(d);

        std::sort(configs.begin(), configs.end());
        return configs;
    }

    static std::string joinEffects(const std::vector<std::string>& effects)
    {
        std::string result;
        for (size_t i = 0; i < effects.size(); i++)
        {
            if (i > 0)
                result += ":";
            result += effects[i];
        }
        return result;
    }

    bool ConfigSerializer::saveConfig(
        const std::string& configName,
        const std::vector<std::string>& effects,
        const std::vector<std::string>& disabledEffects,
        const std::vector<ConfigParam>& params,
        const std::map<std::string, std::string>& effectPaths,
        const std::vector<PreprocessorDefinition>& preprocessorDefs)
    {
        std::string configsDir = getConfigsDir();
        if (configsDir.empty())
        {
            Logger::err("Could not determine configs directory");
            return false;
        }

        mkdir(configsDir.c_str(), 0755);

        std::string filePath = configsDir + "/" + configName + ".conf";
        std::ofstream file(filePath);
        if (!file.is_open())
        {
            Logger::err("Could not open config file for writing: " + filePath);
            return false;
        }

        // Group params by effect
        std::map<std::string, std::vector<const ConfigParam*>> paramsByEffect;
        for (const auto& param : params)
            paramsByEffect[param.effectName].push_back(&param);

        // Group preprocessor defs by effect
        std::map<std::string, std::vector<const PreprocessorDefinition*>> defsByEffect;
        for (const auto& def : preprocessorDefs)
            defsByEffect[def.effectName].push_back(&def);

        // Write params grouped by effect (always prefix with effectName.paramName)
        // Also write effect path before params for each effect
        for (const auto& [effectName, effectParams] : paramsByEffect)
        {
            file << "# " << effectName << "\n";
            // Write effect path if available (for ReShade effects)
            auto pathIt = effectPaths.find(effectName);
            if (pathIt != effectPaths.end() && !pathIt->second.empty())
                file << effectName << " = " << pathIt->second << "\n";
            for (const auto* param : effectParams)
                file << param->effectName << "." << param->paramName << " = " << param->value << "\n";
            // Write preprocessor definitions for this effect (format: effectName@MACRO = value)
            auto defsIt = defsByEffect.find(effectName);
            if (defsIt != defsByEffect.end())
            {
                for (const auto* def : defsIt->second)
                    file << def->effectName << "@" << def->name << " = " << def->value << "\n";
            }
            file << "\n";
        }

        // Write preprocessor defs for effects that have defs but no params
        for (const auto& [effectName, effectDefs] : defsByEffect)
        {
            if (paramsByEffect.find(effectName) != paramsByEffect.end())
                continue;  // Already written with params
            file << "# " << effectName << "\n";
            auto pathIt = effectPaths.find(effectName);
            if (pathIt != effectPaths.end() && !pathIt->second.empty())
                file << effectName << " = " << pathIt->second << "\n";
            for (const auto* def : effectDefs)
                file << def->effectName << "@" << def->name << " = " << def->value << "\n";
            file << "\n";
        }

        // Write paths for effects that have no params or defs but do have paths
        for (const auto& [effectName, path] : effectPaths)
        {
            if (!path.empty() &&
                paramsByEffect.find(effectName) == paramsByEffect.end() &&
                defsByEffect.find(effectName) == defsByEffect.end())
            {
                file << "# " << effectName << "\n";
                file << effectName << " = " << path << "\n\n";
            }
        }

        // Write effects list (all effects, enabled + disabled)
        file << "effects = " << joinEffects(effects) << "\n";

        // Write disabled effects if any
        if (!disabledEffects.empty())
            file << "disabledEffects = " << joinEffects(disabledEffects) << "\n";

        file.close();
        Logger::info("Saved config to: " + filePath);
        return true;
    }

    bool ConfigSerializer::deleteConfig(const std::string& configName)
    {
        std::string configsDir = getConfigsDir();
        if (configsDir.empty())
            return false;

        std::string filePath = configsDir + "/" + configName + ".conf";
        if (std::remove(filePath.c_str()) == 0)
        {
            Logger::info("Deleted config: " + filePath);
            return true;
        }
        Logger::err("Failed to delete config: " + filePath);
        return false;
    }

    std::string ConfigSerializer::getDefaultConfigPath()
    {
        const char* home = std::getenv("HOME");
        if (home)
            return std::string(home) + "/.config/vkBasalt-overlay/default_config";
        return "";
    }

    bool ConfigSerializer::setDefaultConfig(const std::string& configName)
    {
        std::string path = getDefaultConfigPath();
        if (path.empty())
            return false;

        std::ofstream file(path);
        if (!file.is_open())
        {
            Logger::err("Could not write default config file: " + path);
            return false;
        }

        file << configName;
        file.close();
        Logger::info("Set default config: " + configName);
        return true;
    }

    std::string ConfigSerializer::getDefaultConfig()
    {
        std::string path = getDefaultConfigPath();
        if (path.empty())
            return "";

        std::ifstream file(path);
        if (!file.is_open())
            return "";

        std::string configName;
        std::getline(file, configName);
        return configName;
    }

    VkBasaltSettings ConfigSerializer::loadSettings()
    {
        VkBasaltSettings settings;
        std::string configPath = getBaseConfigDir() + "/vkBasalt.conf";

        std::ifstream file(configPath);
        if (!file.is_open())
            return settings;

        std::string line;
        while (std::getline(file, line))
        {
            // Skip comments and empty lines
            size_t start = line.find_first_not_of(" \t");
            if (start == std::string::npos || line[start] == '#')
                continue;

            size_t eq = line.find('=');
            if (eq == std::string::npos)
                continue;

            std::string key = line.substr(0, eq);
            std::string value = line.substr(eq + 1);

            // Trim whitespace
            auto trimWs = [](std::string& s) {
                size_t start = s.find_first_not_of(" \t");
                size_t end = s.find_last_not_of(" \t");
                s = (start == std::string::npos) ? "" : s.substr(start, end - start + 1);
            };
            trimWs(key);
            trimWs(value);

            if (key == "maxEffects")
                settings.maxEffects = std::stoi(value);
            else if (key == "overlayBlockInput")
                settings.overlayBlockInput = (value == "true" || value == "1");
            else if (key == "cursorAccel")
                settings.cursorAccel = std::stof(value);
            else if (key == "toggleKey")
                settings.toggleKey = value;
            else if (key == "reloadKey")
                settings.reloadKey = value;
            else if (key == "overlayKey")
                settings.overlayKey = value;
            else if (key == "enableOnLaunch")
                settings.enableOnLaunch = (value == "true" || value == "1");
            else if (key == "depthCapture")
                settings.depthCapture = (value == "on");
            else if (key == "autoApply")
                settings.autoApply = (value == "true" || value == "1");
            else if (key == "autoApplyDelay")
                settings.autoApplyDelay = std::stoi(value);
            else if (key == "showDebugWindow")
                settings.showDebugWindow = (value == "true" || value == "1");
        }

        return settings;
    }

    bool ConfigSerializer::saveSettings(const VkBasaltSettings& settings)
    {
        std::string baseDir = getBaseConfigDir();
        if (baseDir.empty())
        {
            Logger::err("Could not determine config directory");
            return false;
        }

        mkdir(baseDir.c_str(), 0755);

        std::string configPath = baseDir + "/vkBasalt.conf";
        std::ofstream file(configPath);
        if (!file.is_open())
        {
            Logger::err("Could not open vkBasalt.conf for writing: " + configPath);
            return false;
        }

        // Write settings with comments
        file << "# vkBasalt configuration\n\n";

        file << "# Overlay settings\n";
        file << "overlayBlockInput = " << (settings.overlayBlockInput ? "true" : "false") << "\n";
        file << "# Overlay cursor acceleration strength (F-007): 0 = 1:1, 1.0 = up to 2x at high speed\n";
        file << "cursorAccel = " << settings.cursorAccel << "\n";
        file << "maxEffects = " << settings.maxEffects << "\n";
        file << "autoApply = " << (settings.autoApply ? "true" : "false") << "\n";
        file << "autoApplyDelay = " << settings.autoApplyDelay << "\n";

        file << "\n# Key bindings\n";
        file << "toggleKey = " << settings.toggleKey << "\n";
        file << "reloadKey = " << settings.reloadKey << "\n";
        file << "overlayKey = " << settings.overlayKey << "\n";

        file << "\n# Startup behavior\n";
        file << "enableOnLaunch = " << (settings.enableOnLaunch ? "true" : "false") << "\n";
        file << "depthCapture = " << (settings.depthCapture ? "on" : "off") << "\n";

        file << "\n# Debug\n";
        file << "showDebugWindow = " << (settings.showDebugWindow ? "true" : "false") << "\n";

        file.close();
        Logger::info("Saved settings to: " + configPath);
        return true;
    }

    void ConfigSerializer::ensureConfigExists()
    {
        std::string baseDir = getBaseConfigDir();
        if (baseDir.empty())
            return;

        // Create directory if needed
        mkdir(baseDir.c_str(), 0755);

        std::string configPath = baseDir + "/vkBasalt.conf";

        // Check if file exists
        struct stat st;
        if (stat(configPath.c_str(), &st) == 0)
            return;  // File exists

        // Create with defaults
        VkBasaltSettings defaults;
        saveSettings(defaults);
        Logger::info("Created default vkBasalt.conf");
    }

    std::string ConfigSerializer::ensureDefaultConfig()
    {
        std::string configsDir = getConfigsDir();
        if (configsDir.empty())
            return "";

        // Pastikan direktori configs/ ada
        mkdir(configsDir.c_str(), 0755);

        std::string defaultPath = configsDir + "/default.conf";

        // Jika sudah ada, langsung return
        struct stat st;
        if (stat(defaultPath.c_str(), &st) == 0)
            return defaultPath;

        // Buat default.conf baru dengan effects kosong (no active filters)
        std::ofstream file(defaultPath);
        if (!file.is_open())
        {
            Logger::err("Could not create default.conf: " + defaultPath);
            return "";
        }

        file << "# Default config - no active filters\n";
        file << "# This config is used automatically for any game without a specific association.\n";
        file << "# Add effects by loading this config in the overlay and selecting shaders.\n";
        file << "\n";
        file << "effects = \n";
        file.close();

        Logger::info("Created default config: " + defaultPath);
        return defaultPath;
    }

    // Case-insensitive string comparison helper
    static bool equalsIgnoreCaseLocal(const std::string& a, const std::string& b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); i++)
        {
            if (std::tolower(static_cast<unsigned char>(a[i])) !=
                std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        }
        return true;
    }

    // Scan a directory recursively for Shaders/ and Textures/ subdirectories
    static void scanDirectoryForShaders(
        const std::string& dir,
        std::vector<std::string>& shaderPaths,
        std::vector<std::string>& texturePaths)
    {
        try
        {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(
                dir, std::filesystem::directory_options::skip_permission_denied))
            {
                if (!entry.is_directory())
                    continue;

                std::string dirName = entry.path().filename().string();
                if (equalsIgnoreCaseLocal(dirName, "Shaders"))
                    shaderPaths.push_back(entry.path().string());
                else if (equalsIgnoreCaseLocal(dirName, "Textures"))
                    texturePaths.push_back(entry.path().string());
            }
        }
        catch (const std::filesystem::filesystem_error& e)
        {
            Logger::err("Error scanning directory " + dir + ": " + e.what());
        }
    }

    ShaderManagerConfig ConfigSerializer::loadShaderManagerConfig()
    {
        ShaderManagerConfig config;
        std::string configPath = getBaseConfigDir() + "/shader_manager.conf";

        std::ifstream file(configPath);
        if (!file.is_open())
        {
            // Config file doesn't exist - set up defaults
            std::string defaultReshadeDir = getBaseConfigDir() + "/reshade";

            // Create directories if they don't exist
            mkdir(defaultReshadeDir.c_str(), 0755);
            mkdir((defaultReshadeDir + "/Shaders").c_str(), 0755);
            mkdir((defaultReshadeDir + "/Textures").c_str(), 0755);

            config.parentDirectories.push_back(defaultReshadeDir);

            // Auto-scan to discover paths
            scanDirectoryForShaders(defaultReshadeDir,
                config.discoveredShaderPaths, config.discoveredTexturePaths);

            // Save the config so it persists
            saveShaderManagerConfig(config);
            Logger::info("Created default shader manager config with reshade directory");
            return config;
        }

        // File exists - parse it (respect user's choices, even if empty)
        std::string line;
        while (std::getline(file, line))
        {
            // Skip comments and empty lines
            size_t start = line.find_first_not_of(" \t");
            if (start == std::string::npos || line[start] == '#')
                continue;

            size_t eq = line.find('=');
            if (eq == std::string::npos)
                continue;

            std::string key = line.substr(0, eq);
            std::string value = line.substr(eq + 1);

            // Trim whitespace
            auto trimWs = [](std::string& s) {
                size_t start = s.find_first_not_of(" \t");
                size_t end = s.find_last_not_of(" \t");
                s = (start == std::string::npos) ? "" : s.substr(start, end - start + 1);
            };
            trimWs(key);
            trimWs(value);

            if (key == "parentDir" && !value.empty())
                config.parentDirectories.push_back(value);
            else if (key == "shaderPath" && !value.empty())
                config.discoveredShaderPaths.push_back(value);
            else if (key == "texturePath" && !value.empty())
                config.discoveredTexturePaths.push_back(value);
        }

        return config;
    }

    bool ConfigSerializer::saveShaderManagerConfig(const ShaderManagerConfig& config)
    {
        std::string baseDir = getBaseConfigDir();
        if (baseDir.empty())
        {
            Logger::err("Could not determine config directory");
            return false;
        }

        mkdir(baseDir.c_str(), 0755);

        std::string configPath = baseDir + "/shader_manager.conf";
        std::ofstream file(configPath);
        if (!file.is_open())
        {
            Logger::err("Could not open shader_manager.conf for writing: " + configPath);
            return false;
        }

        file << "# Shader Manager configuration\n";
        file << "# Parent directories are scanned recursively for Shaders/ and Textures/ subdirs\n\n";

        file << "# Parent directories (user-added)\n";
        for (const auto& dir : config.parentDirectories)
            file << "parentDir = " << dir << "\n";

        file << "\n# Discovered shader paths (auto-generated on scan)\n";
        for (const auto& path : config.discoveredShaderPaths)
            file << "shaderPath = " << path << "\n";

        file << "\n# Discovered texture paths (auto-generated on scan)\n";
        for (const auto& path : config.discoveredTexturePaths)
            file << "texturePath = " << path << "\n";

        file.close();
        Logger::info("Saved shader manager config to: " + configPath);
        return true;
    }


    // ─── Per-App Config Implementation ────────────────────────────────────────

    std::string ConfigSerializer::getAppConfigPath()
    {
        return getBaseConfigDir() + "/app_configs.json";
    }

    std::string ConfigSerializer::detectCurrentApp()
    {
        // ── Strategi 1: SteamAppId (paling reliable untuk game Steam/Proton) ─────
        // Setiap game Steam punya App ID unik, bahkan saat dijalankan via Proton yang sama
        const char* steamAppId = std::getenv("SteamAppId");
        if (!steamAppId || !*steamAppId)
            steamAppId = std::getenv("STEAM_COMPAT_APP_ID");  // Fallback env var

        if (steamAppId && *steamAppId && std::string(steamAppId) != "0")
        {
            std::string result = "steam_" + std::string(steamAppId);
            Logger::debug("detectCurrentApp: Steam AppId = " + result);
            return result;
        }

        // ── Strategi 2: Parse /proc/self/cmdline untuk menemukan .exe game ────────
        // Wine/Proton dipanggil sebagai: wine64-preloader /path/to/game.exe [args...]
        // Kita ambil argumen pertama yang diakhiri .exe atau .EXE
        {
            std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
            if (cmdline.is_open())
            {
                std::string content((std::istreambuf_iterator<char>(cmdline)),
                                     std::istreambuf_iterator<char>());

                // Argumen di-delimit oleh null byte (\0)
                std::string exeArg;
                std::string token;
                for (size_t i = 0; i <= content.size(); ++i)
                {
                    char c = (i < content.size()) ? content[i] : '\0';
                    if (c == '\0')
                    {
                        // Cek apakah token ini berakhir dengan .exe / .EXE
                        if (token.size() > 4)
                        {
                            std::string ext = token.substr(token.size() - 4);
                            // Lowercase ext untuk case-insensitive check
                            for (char& ch : ext) ch = (char)std::tolower((unsigned char)ch);
                            if (ext == ".exe")
                            {
                                // Ambil basename saja
                                size_t sep = token.rfind('/');
                                if (sep == std::string::npos) sep = token.rfind('\\');
                                exeArg = (sep != std::string::npos) ? token.substr(sep + 1) : token;

                                // Lowercase nama exe agar konsisten
                                for (char& ch : exeArg)
                                    ch = (char)std::tolower((unsigned char)ch);
                                break;
                            }
                        }
                        token.clear();
                    }
                    else
                    {
                        token += c;
                    }
                }

                if (!exeArg.empty())
                {
                    Logger::debug("detectCurrentApp: Wine exe from cmdline = " + exeArg);
                    return exeArg;
                }
            }
        }

        // ── Strategi 3: /proc/self/exe basename (fallback untuk native games) ─────
        char exePath[PATH_MAX] = {0};
        ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
        if (len > 0)
        {
            std::string fullPath(exePath, len);
            size_t sep = fullPath.rfind('/');
            std::string result = (sep != std::string::npos) ? fullPath.substr(sep + 1) : fullPath;
            Logger::debug("detectCurrentApp: exe basename = " + result);
            return result;
        }

        return "";
    }

    // Helper: escape JSON string (escaping backslash & doublequote)
    static std::string jsonEscape(const std::string& s)
    {
        std::string out;
        for (char c : s)
        {
            if (c == '"')  out += "\\\"";
            else if (c == '\\') out += "\\\\";
            else out += c;
        }
        return out;
    }

    // Helper: unescape JSON string
    static std::string jsonUnescape(const std::string& s)
    {
        std::string out;
        for (size_t i = 0; i < s.size(); ++i)
        {
            if (s[i] == '\\' && i + 1 < s.size())
            {
                ++i;
                if (s[i] == '"')  out += '"';
                else if (s[i] == '\\') out += '\\';
                else { out += '\\'; out += s[i]; }
            }
            else out += s[i];
        }
        return out;
    }

    std::vector<AppConfigEntry> ConfigSerializer::loadAppConfigs()
    {
        std::vector<AppConfigEntry> entries;
        std::string path = getAppConfigPath();
        std::ifstream file(path);
        if (!file.is_open())
            return entries;  // File belum ada, return kosong

        // Simple JSON parser: expect format { "appExe": "configName", ... }
        std::string content((std::istreambuf_iterator<char>(file)),
                             std::istreambuf_iterator<char>());
        file.close();

        // Parse string pairs dengan simple state machine
        auto skipWs = [&](size_t pos) {
            while (pos < content.size() && std::isspace((unsigned char)content[pos]))
                ++pos;
            return pos;
        };

        auto parseString = [&](size_t pos, std::string& out) -> size_t {
            pos = skipWs(pos);
            if (pos >= content.size() || content[pos] != '"')
                return std::string::npos;
            ++pos; // skip opening quote
            out.clear();
            while (pos < content.size() && content[pos] != '"')
            {
                if (content[pos] == '\\' && pos + 1 < content.size())
                {
                    ++pos;
                    if (content[pos] == '"') out += '"';
                    else if (content[pos] == '\\') out += '\\';
                    else { out += '\\'; out += content[pos]; }
                }
                else out += content[pos];
                ++pos;
            }
            if (pos < content.size()) ++pos; // skip closing quote
            return pos;
        };

        size_t i = skipWs(0);
        if (i >= content.size() || content[i] != '{')
            return entries;
        ++i; // skip {

        while (true)
        {
            i = skipWs(i);
            if (i >= content.size() || content[i] == '}')
                break;
            if (content[i] == ',') { ++i; continue; }

            AppConfigEntry entry;
            i = parseString(i, entry.appExe);
            if (i == std::string::npos) break;

            i = skipWs(i);
            if (i >= content.size() || content[i] != ':') break;
            ++i; // skip :

            i = parseString(i, entry.configName);
            if (i == std::string::npos) break;

            if (!entry.appExe.empty())
                entries.push_back(entry);
        }

        return entries;
    }

    bool ConfigSerializer::saveAppConfigs(const std::vector<AppConfigEntry>& entries)
    {
        std::string baseDir = getBaseConfigDir();
        if (baseDir.empty()) return false;
        mkdir(baseDir.c_str(), 0755);

        std::string path = getAppConfigPath();
        std::ofstream file(path);
        if (!file.is_open())
        {
            Logger::err("Could not write app_configs.json: " + path);
            return false;
        }

        file << "{\n";
        for (size_t i = 0; i < entries.size(); ++i)
        {
            file << "  \"" << jsonEscape(entries[i].appExe) << "\": \""
                 << jsonEscape(entries[i].configName) << "\"";
            if (i + 1 < entries.size()) file << ",";
            file << "\n";
        }
        file << "}\n";
        file.close();

        Logger::info("Saved app_configs.json: " + path);
        return true;
    }

    std::string ConfigSerializer::getConfigForApp(const std::string& appExe)
    {
        if (appExe.empty()) return "";
        auto entries = loadAppConfigs();
        for (const auto& e : entries)
        {
            if (e.appExe == appExe)
                return e.configName;
        }
        return "";
    }

    bool ConfigSerializer::setConfigForApp(const std::string& appExe, const std::string& configName)
    {
        if (appExe.empty()) return false;
        auto entries = loadAppConfigs();

        // Update jika sudah ada, insert jika belum
        bool found = false;
        for (auto& e : entries)
        {
            if (e.appExe == appExe)
            {
                e.configName = configName;
                found = true;
                break;
            }
        }
        if (!found)
            entries.push_back({appExe, configName});

        Logger::info("Set per-app config: " + appExe + " -> " + configName);
        return saveAppConfigs(entries);
    }

    bool ConfigSerializer::removeConfigForApp(const std::string& appExe)
    {
        if (appExe.empty()) return false;
        auto entries = loadAppConfigs();
        auto before = entries.size();

        entries.erase(
            std::remove_if(entries.begin(), entries.end(),
                [&](const AppConfigEntry& e) { return e.appExe == appExe; }),
            entries.end());

        if (entries.size() == before)
            return false;  // Tidak ada yang dihapus

        Logger::info("Removed per-app config for: " + appExe);
        return saveAppConfigs(entries);
    }

} // namespace vkBasalt
