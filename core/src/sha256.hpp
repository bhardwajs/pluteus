#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace pluteus {

class Sha256 {
public:
    Sha256();
    void update(const void* data, std::size_t size);
    // Lowercase hex. The object must not be reused afterwards.
    std::string hex_digest();

private:
    void transform(const std::uint8_t* block);

    std::array<std::uint32_t, 8> state_;
    std::array<std::uint8_t, 64> buffer_{};
    std::size_t buffered_ = 0;
    std::uint64_t length_ = 0;
};

} // namespace pluteus
