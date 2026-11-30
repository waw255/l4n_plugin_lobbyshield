#pragma once

namespace lobbyscreening {
// Row-major grid: 0..8, custom game-client coordinates: 9.
struct CompactPlacement {
    int preset = 8;
    int x = 0, y = 0;
};
}
