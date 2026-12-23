#pragma once

namespace lobbyscreening::debug_window {
// open/close/draw run on the render thread; input routing may read visible().
bool open();
void close();
bool visible();
void draw(float scale);
} // namespace lobbyscreening::debug_window
