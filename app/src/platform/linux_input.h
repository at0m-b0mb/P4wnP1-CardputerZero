#pragma once

#include "lvgl.h"

#include "keymap.h"

#include <cstddef>
#include <cstdint>

namespace platform {

constexpr size_t kNavKeyCount = 5;
constexpr uint32_t kSpecialKeyBase = keymap::kSpecialKeyBase;
constexpr uint32_t kKeyPrintScreen = keymap::kPrintScreen;
constexpr uint32_t kKeyHelp = keymap::kHelp;

using KeyReleaseListener = void (*)(uint32_t key, const char* key_name, void* user_data);
using GlobalKeyListener = bool (*)(uint32_t key,
                                   const char* key_name,
                                   bool long_pressed,
                                   void* user_data);

void init_key_input(lv_display_t* display);
void attach_key_router(lv_indev_t* indev);
void set_nav_shortcut_mode(bool enabled);
// While on, the board's keys arrive as text (every printable character, Shift
// applied) instead of commands -- for the setup screen's password field.
void set_text_entry(bool enabled);

// A whole key press and release from somewhere other than a keyboard (the
// web console's remote panel, the P4WNP1_KEYS replay), through exactly the
// path a physical key takes: the global listener, the nav-button fallback
// when nothing consumed it, and the release listener. A remote key that
// skipped the release left "Hold ESC to exit" on screen and the exit armed.
void inject_key_tap(uint32_t key);
void register_nav_button(size_t index, lv_obj_t* button);
void unregister_nav_button(size_t index, lv_obj_t* button);
void set_key_release_listener(KeyReleaseListener listener, void* user_data);
void clear_key_release_listener(KeyReleaseListener listener, void* user_data);
void set_global_key_listener(GlobalKeyListener listener, void* user_data);
void clear_global_key_listener(GlobalKeyListener listener, void* user_data);
const char* describe_key(uint32_t key);

} // namespace platform
