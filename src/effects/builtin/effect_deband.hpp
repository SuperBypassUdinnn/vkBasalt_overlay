#ifndef EFFECT_DEBAND_HPP_INCLUDED
#define EFFECT_DEBAND_HPP_INCLUDED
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
    class DebandEffect : public SimpleEffect
    {
    public:
        DebandEffect(LogicalDevice*       pLogicalDevice,
                     VkFormat             format,
                     VkExtent2D           imageExtent,
                     std::vector<VkImage> inputImages,
                     std::vector<VkImage> outputImages,
                     Config*              pConfig);
        ~DebandEffect();

    private:
        struct DebandOptions
        {
            float   screenWidth;
            float   screenHeight;
            float   reverseScreenWidth;
            float   reverseScreenHeight;
            float   debandAvgdiff;
            float   debandMaxdiff;
            float   debandMiddiff;
            float   range;
            int32_t iterations;
        };

        // Specialization data must outlive the constructor: the base class
        // keeps pFragmentSpecInfo for pipeline creation (cppcheck
        // danglingLifetime, F-005 scaffolding).
        std::vector<VkSpecializationMapEntry> specMapEntrys;
        DebandOptions                         debandOptions{};
        VkSpecializationInfo                  specializationInfo{};
    };
} // namespace vkBasalt

#endif // EFFECT_DEBAND_HPP_INCLUDED
