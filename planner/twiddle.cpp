// Twiddle factors for the planner's tables.
//
// theta = 2*pi*m/n is never formed. With k = 8*(m mod n), octant o = k / n and remainder
// q = k mod n, theta = o*pi/4 + (pi/4)*(q/n). Inside an octant the angle from its nearer
// edge is phi = (pi/4)*(a/n) with a = q (even o) or a = n - q (odd o), so phi is in [0, pi/4]
// and cos/sin are well conditioned. The octant then maps (cos phi, sin phi) to (cos theta,
// sin theta) by sign changes and swaps, which are exact. q == 0 is an exact multiple of pi/4.
#include "fcp/planner.hpp"

#include <cmath>
#include <stdexcept>

namespace fcp::planner {

std::complex<double> omega(std::uint64_t n, std::uint64_t m, bool inverse)
{
    if (n == 0) {
        throw std::invalid_argument("fcp::planner::omega: n must be >= 1");
    }
    if (n > (std::uint64_t{1} << 60)) {
        throw std::invalid_argument("fcp::planner::omega: n above 2^60");
    }
    constexpr double kQuarterPi = 0.78539816339744830962; // pi/4, rounded once
    constexpr double kSqrtHalf = 0.70710678118654752440;  // sqrt(1/2), rounded once
    const std::uint64_t k = 8 * (m % n);
    const unsigned o = static_cast<unsigned>(k / n);
    const std::uint64_t q = k % n;
    double c;
    double s;
    if (q == 0) {
        // theta = o*pi/4 exactly.
        if (o % 2 == 0) {
            c = 1.0;
            s = 0.0;
        } else {
            c = kSqrtHalf;
            s = kSqrtHalf;
        }
        // Even o: (c, s) is phi = 0 from the octant's lower edge; odd o: phi = pi/4 from the
        // upper edge. Both are mapped below like any other phi.
    } else {
        const std::uint64_t a = o % 2 == 0 ? q : n - q;
        const double phi = (kQuarterPi * static_cast<double>(a)) / static_cast<double>(n);
        c = std::cos(phi);
        s = std::sin(phi);
    }
    // (x, y) = (cos theta, sin theta). Even o: theta = o*pi/4 + phi. Odd o: theta =
    // (o+1)*pi/4 - phi. For q == 0 and odd o, phi = pi/4 from the upper edge (o+1)*pi/4.
    double x;
    double y;
    switch (o) {
    case 0:
        x = c, y = s;
        break; // phi
    case 1:
        x = s, y = c;
        break; // pi/2 - phi
    case 2:
        x = -s, y = c;
        break; // pi/2 + phi
    case 3:
        x = -c, y = s;
        break; // pi - phi
    case 4:
        x = -c, y = -s;
        break; // pi + phi
    case 5:
        x = -s, y = -c;
        break; // 3pi/2 - phi
    case 6:
        x = s, y = -c;
        break; // 3pi/2 + phi
    default:
        x = c, y = -s;
        break; // 7: 2pi - phi
    }
    if (!inverse) {
        y = -y;
    }
    // A zero component is +0 whatever the octant and direction: exp(i*theta) has no sign of zero
    // to keep, and -0 would make otherwise equal tables differ in their bytes.
    if (x == 0.0) {
        x = 0.0;
    }
    if (y == 0.0) {
        y = 0.0;
    }
    return {x, y};
}

} // namespace fcp::planner
