#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace nso {
enum class Format { gamecube, common };
struct RawState {
    std::uint32_t buttons{}; // Canonical GameCube layout, bytes 2..4 of report 0x0A.
    std::array<int, 4> sticks{2048, 2048, 2048, 2048};
    std::uint8_t left{}, right{}, battery{};
};
// GATT values do NOT include a report ID. Dispatch by characteristic, never counter byte.
std::optional<RawState> decode(std::span<const std::uint8_t> value, Format format);
bool is_gamecube_advertisement(std::uint16_t company, std::span<const std::uint8_t> data);

struct AxisCalibration { int low=0, center=2048, high=4095; };
struct Calibration {
    std::array<AxisCalibration, 4> axes{};
    int left_min=32, left_max=230, right_min=32, right_max=230;
    float deadzone=0.04f;
    // Observed NSO GC layout: bit 4 = L/R click; bit 5 = ZL/Z.
    // Calibration still supports the alternate bit-5 click ordering.
    std::uint8_t left_click=0x10, right_click=0x10;
};
struct XboxState {
    std::uint16_t buttons{};
    std::uint8_t left{}, right{};
    std::int16_t lx{}, ly{}, rx{}, ry{};
    bool operator==(const XboxState&) const = default;
};
XboxState map(const RawState& raw, const Calibration& calibration);
std::array<std::uint8_t, 12> rumble_command(bool on);
std::array<std::uint8_t, 21> direct_rumble(std::uint8_t sequence, bool on);
}
