// Optional independent arithmetic-oracle driver; not part of the application.
#include "acgv/core/time.hpp"

#include <cstdint>
#include <iostream>
#include <variant>

int main() {
    std::int64_t lhs{};
    std::int64_t rhs{};
    std::int32_t lhsNum{}, lhsDen{}, rhsNum{}, rhsDen{}, destinationNum{}, destinationDen{};
    int rounding{};
    while (std::cin >> lhs) {
        if (!(std::cin >> lhsNum >> lhsDen >> rhs >> rhsNum >> rhsDen
                >> destinationNum >> destinationDen >> rounding)) return 2;
        const auto result = acgv::subtractTimestamps({lhs, {lhsNum, lhsDen}}, {rhs, {rhsNum, rhsDen}},
            {destinationNum, destinationDen}, static_cast<acgv::Rounding>(rounding));
        if (const auto* value = std::get_if<acgv::Timestamp>(&result)) {
            std::cout << "V " << value->ticks << ' ' << value->timeBase.num << ' ' << value->timeBase.den << '\n';
        } else {
            const auto& error = std::get<acgv::Error>(result);
            std::cout << (error.code == acgv::ErrorCode::InvalidArgument && !error.message.empty() ? "E\n" : "BAD_ERROR\n");
        }
    }
    return std::cin.eof() ? 0 : 2;
}
