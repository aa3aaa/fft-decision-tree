// The direct DFT plan (fcp/planner/direct.hpp): Stockham's single-pass case with the generic op.
#include "fcp/planner/direct.hpp"

#include "builder.hpp"
#include "fcp/planner.hpp"

#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::planner {

format::plan direct(std::uint64_t n, bool inverse, bool in_place)
{
    if (n < 1 || n > kRadixMax) {
        throw std::invalid_argument("fcp::planner::direct: n must be in [1, 64], not " +
                                    std::to_string(n));
    }
    stockham_options opt;
    opt.inverse = inverse;
    opt.in_place = in_place;
    opt.generic_pass = true; // the generic op even for a fixed radix (one pass, no twiddles)
    std::vector<unsigned> radices;
    if (n > 1) {
        radices.push_back(static_cast<unsigned>(n));
    }
    return stockham(n, radices, opt);
}

} // namespace fcp::planner
