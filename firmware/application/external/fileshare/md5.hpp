#pragma once

#include <cstddef>
#include <cstdint>

namespace ui::external_app::fileshare {

struct Md5 {
    uint32_t state[4];
    uint64_t bytes;
    uint8_t buffer[64];
    size_t buffered;

    void reset();
    void update(const void* data, size_t length);
    void finish(uint8_t digest[16]);

   private:
    void block(const uint8_t* data);
};

}  // namespace ui::external_app::fileshare
