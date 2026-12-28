#pragma once
// The battery and the charger, read from the kernel itself. The light of the device stays green until it goes out,
// so the player has to tell.
#include <filesystem>
#include <fstream>
#include <string>

constexpr int BatteryLow = 15, BatteryCharge = 5, BatteryEmpty = 2;  // Per cent.

struct Battery {
    int percent = -1;      // Unknown.
    bool powered = false;  // A charger is there.
    std::string words;     // For the log.
};

// The gauge calls a battery "Discharging" too when a charger is there and little flows, so the charger is asked itself.
inline Battery readBattery(const std::filesystem::path& folder = "/sys/class/power_supply") {
    const auto read = [](const std::filesystem::path& file) {
        std::string value;
        std::getline(std::ifstream(file), value);
        return value;
    };
    Battery battery;
    std::error_code error;
    for (std::filesystem::directory_iterator at(folder, error), end; !error && at != end; at.increment(error)) {
        const auto& path = at->path();
        if (read(path / "type") == "Battery") {
            // That of a wireless keyboard, for example.
            if (read(path / "scope") == "Device") continue;
            const auto capacity = read(path / "capacity"), status = read(path / "status");
            if (capacity.empty() || capacity.find_first_not_of("0123456789") != std::string::npos || capacity.size() > 3) continue;
            battery.percent = std::stoi(capacity);
            if (status == "Charging" || status == "Full") battery.powered = true;
            battery.words += " " + status + " " + read(path / "voltage_now") + " uV";
        } else if (const auto online = read(path / "online"); !online.empty() && online != "0") {
            battery.powered = true;
            battery.words += " " + path.filename().string();
        }
    }
    return battery;
}
