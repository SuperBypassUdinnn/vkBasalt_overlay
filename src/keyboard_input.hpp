#pragma once

#include <cstdint>
#include <string>

namespace vkBasalt
{
    struct KeyboardState
    {
        std::string typedChars;     // Characters typed since last call
        std::string lastKeyName;    // X11 name of last key pressed (for keybind capture)
        bool backspace = false;
        bool del = false;
        bool enter = false;
        bool left = false;
        bool right = false;
        bool up = false;
        bool down = false;
        bool home = false;
        bool end = false;
        bool esc = false;
        bool f1 = false;
        bool f2 = false;
        bool f3 = false;
        bool f4 = false;
    };

    uint32_t convertToKeySym(std::string key);
    bool     isKeyPressed(uint32_t ks);
    KeyboardState getKeyboardState();

    void grabInput();
    void ungrabInput();
} // namespace vkBasalt
