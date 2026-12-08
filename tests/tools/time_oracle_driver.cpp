// Optional independent arithmetic-oracle driver; not part of the application.
#include "acgv/core/time.hpp"
#include <cstdint>
#include <iostream>
#include <variant>
int main() {
  char op;
  std::int64_t a, b;
  std::int32_t an, ad, bn, bd;
  int rounding;
  while (std::cin >> op) {
    if (op == 'C') {
      if (!(std::cin >> a >> an >> ad >> b >> bn >> bd)) return 2;
      const auto r = acgv::compareTimestamps({a,{an,ad}},{b,{bn,bd}});
      if (const auto* v = std::get_if<std::strong_ordering>(&r))
        std::cout << (*v < 0 ? -1 : *v > 0 ? 1 : 0) << '\n';
      else std::cout << "E\n";
    } else if (op == 'R') {
      if (!(std::cin >> a >> an >> ad >> bn >> bd >> rounding)) return 2;
      const auto r = acgv::rescaleTimestamp({a,{an,ad}}, {bn,bd},static_cast<acgv::Rounding>(rounding));
      if (const auto* v = std::get_if<acgv::Timestamp>(&r)) std::cout << v->ticks << '\n';
      else std::cout << "E\n";
    } else return 2;
  }
  return std::cin.eof() ? 0 : 2;
}
