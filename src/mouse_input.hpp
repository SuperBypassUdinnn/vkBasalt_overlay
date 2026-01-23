#ifndef MOUSE_INPUT_HPP_INCLUDED
#define MOUSE_INPUT_HPP_INCLUDED

#include <cstdint>

namespace vkBasalt
{
    struct MouseState
    {
        int x = 0;
        int y = 0;
        bool leftButton = false;
        bool rightButton = false;
        bool middleButton = false;
        float scrollDelta = 0.0f;  // Positive = up, negative = down
    };

    MouseState getMouseState();
    
    // Cursor control for overlay - hide game cursor when overlay opens
    void hideGameCursor();
    void showGameCursor();

} // namespace vkBasalt

#endif // MOUSE_INPUT_HPP_INCLUDED
