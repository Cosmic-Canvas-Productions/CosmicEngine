#pragma once
#include <Renderer/Solar.hpp>

#include <cmath>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace sponza {

// Explicit UTC avoids dependence on the OS clock, locale or time zone.
inline cosmic::SolarTime parseUTC(std::string_view text) {
    using namespace std::chrono;
    auto invalid = [] { throw std::invalid_argument("Expected a valid UTC time YYYY-MM-DDTHH:MM:SS[.fraction]Z"); };
    if (text.size() < 20 || text.size() > 30 || text[4] != '-' || text[7] != '-' ||
        text[10] != 'T' || text[13] != ':' || text[16] != ':' || text.back() != 'Z') invalid();
    auto digits = [&](size_t i, size_t count) {
        unsigned result{};
        for (char c : text.substr(i,count)) {
            if (c < '0' || c > '9') invalid();
            result = 10*result + unsigned(c-'0');
        }
        return result;
    };
    const year_month_day date{year{int(digits(0,4))},month{digits(5,2)},day{digits(8,2)}};
    const unsigned h = digits(11,2), m = digits(14,2), s = digits(17,2);
    if (!date.ok() || date.year() == year{0} || h >= 24 || m >= 60 || s >= 60) invalid();
    double fraction = 0;
    if (text.size() != 20) {
        if (text[19] != '.' || text.size() == 21) invalid();
        const auto count = text.size()-21;
        fraction = digits(20,count)/std::pow(10.,double(count));
    }
    return sys_days{date} + hours{h} + minutes{m} + seconds{s} + duration<double>{fraction};
}

struct SunClock {
    std::optional<cosmic::SolarTime> start;
    cosmic::SolarSite site{42.641,18.109,180};
    double rate{}; // solar seconds per simulation second
    bool configured{};

    cosmic::SolarPosition sample(double sceneTime) const {
        return cosmic::solarPosition(start.value() + std::chrono::duration<double>{sceneTime * rate},site);
    }
};
} // namespace sponza
