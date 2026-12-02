// How far two double-double transforms are apart.
#pragma once

#include "dd.hpp"
#include "reference.hpp"

#include <cmath>
#include <cstddef>

namespace fcp::test {

// docs/prereg.md section 4's norm between two double-double results: ||a - b||_2 / ||b||_2 over the
// real and imaginary parts together, each difference taken in double-double. NaN when b is zero or
// the lengths differ, so a check that it is small cannot pass on a vacuous comparison.
inline double rel_diff(const ref::vec_dd &a, const ref::vec_dd &b)
{
    const std::size_t n = b.re.size();
    if (a.re.size() != n || a.im.size() != n || b.im.size() != n) {
        return std::nan("");
    }
    double num = 0.0;
    double den = 0.0;
    for (std::size_t k = 0; k < n; ++k) {
        const double dr = ref::sub(a.re[k], b.re[k]).hi;
        const double di = ref::sub(a.im[k], b.im[k]).hi;
        num += dr * dr + di * di;
        den += b.re[k].hi * b.re[k].hi + b.im[k].hi * b.im[k].hi;
    }
    return den > 0.0 ? std::sqrt(num / den) : std::nan("");
}

} // namespace fcp::test
