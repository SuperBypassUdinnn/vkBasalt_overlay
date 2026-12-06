#ifndef EFFECT_CAS_HPP_INCLUDED
#define EFFECT_CAS_HPP_INCLUDED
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
    class CasEffect : public SimpleEffect
    {
    public:
        CasEffect(LogicalDevice*       pLogicalDevice,
                  VkFormat             format,
                  VkExtent2D           imageExtent,
                  std::vector<VkImage> inputImages,
                  std::vector<VkImage> outputImages,
                  Config*              pConfig);
        ~CasEffect();

    private:
        // Specialization data must outlive the constructor: the base class
        // keeps pFragmentSpecInfo for pipeline creation (cppcheck
        // danglingLifetime, F-005 scaffolding).
        float                    casSharpnessValue = 0.4f;
        VkSpecializationMapEntry sharpnessMapEntry{};
        VkSpecializationInfo     fragmentSpecializationInfo{};
    };
} // namespace vkBasalt

#endif // EFFECT_CAS_HPP_INCLUDED
