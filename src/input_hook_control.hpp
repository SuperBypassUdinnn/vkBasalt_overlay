#ifndef INPUT_HOOK_CONTROL_HPP_INCLUDED
#define INPUT_HOOK_CONTROL_HPP_INCLUDED

namespace vkBasalt
{
    // Functions to signal when the overlay is polling input
    // This allow us to bypass the input blocking hooks for our own code
    void beginOverlayPolling();
    void endOverlayPolling();

} // namespace vkBasalt

#endif // INPUT_HOOK_CONTROL_HPP_INCLUDED
