#pragma once
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>
#include <memory>

#include "vulkan_include.hpp"

#include "../effect_simple.hpp"
#include "config.hpp"

namespace vkBasalt
{
    class DlsEffect : public SimpleEffect
    {
    public:
        DlsEffect(LogicalDevice*       pLogicalDevice,
                  VkFormat             format,
                  VkExtent2D           imageExtent,
                  std::vector<VkImage> inputImages,
                  std::vector<VkImage> outputImages,
                  Config*              pConfig);
        ~DlsEffect();

    private:
        // Specialization data must outlive the constructor: the base class
        // keeps pFragmentSpecInfo for pipeline creation (cppcheck
        // danglingLifetime, F-005 scaffolding).
        float                    specData[2]     = {0.5f, 0.17f};
        VkSpecializationMapEntry mapEntries[2]   = {};
        VkSpecializationInfo     fragmentSpecializationInfo{};
    };
} // namespace vkBasalt
