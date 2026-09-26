/********************************************************************************
 * Copyright (c) 2025 Contributors to the Eclipse Foundation
 *
 * See the NOTICE file(s) distributed with this work for additional
 * information regarding copyright ownership.
 *
 * This program and the accompanying materials are made available under the
 * terms of the Apache License Version 2.0 which is available at
 * https://www.apache.org/licenses/LICENSE-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ********************************************************************************/

#ifndef SCORE_MW_LOG_COMMON_H
#define SCORE_MW_LOG_COMMON_H

#include <array>
#include <cstdint>
#include <ratio>
#include <string_view>

namespace score
{
namespace mw
{
namespace log
{

namespace detail
{
struct PeriodSuffix
{
    std::intmax_t num;
    std::intmax_t den;
    std::string_view suffix;
};

// Keyed by the reduced ratio instead of std::type_index, so that it also works with -fno-rtti.
inline constexpr std::array<PeriodSuffix, 19> kPeriodToSuffix{{{std::atto::num, std::atto::den, "as"},
                                                               {std::femto::num, std::femto::den, "fs"},
                                                               {std::pico::num, std::pico::den, "ps"},
                                                               {std::nano::num, std::nano::den, "ns"},
                                                               {std::micro::num, std::micro::den, "μs"},
                                                               {std::milli::num, std::milli::den, "ms"},
                                                               {std::centi::num, std::centi::den, "cs"},
                                                               {std::deci::num, std::deci::den, "ds"},
                                                               {1, 1, "s"},
                                                               {std::deca::num, std::deca::den, "das"},
                                                               {std::hecto::num, std::hecto::den, "hs"},
                                                               {std::kilo::num, std::kilo::den, "ks"},
                                                               {std::mega::num, std::mega::den, "Ms"},
                                                               {std::giga::num, std::giga::den, "Gs"},
                                                               {std::tera::num, std::tera::den, "Ts"},
                                                               {std::peta::num, std::peta::den, "Ps"},
                                                               {std::exa::num, std::exa::den, "Es"},
                                                               {60, 1, "min"},
                                                               {3600, 1, "h"}}};
}  // namespace detail

template <typename Period>
std::string_view DurationUnitSuffix() noexcept
{
    using Reduced = typename Period::type;
    for (const auto& entry : detail::kPeriodToSuffix)
    {
        if ((entry.num == Reduced::num) && (entry.den == Reduced::den))
        {
            return entry.suffix;
        }
    }
    // should never reach here
    return std::string_view{"not support unit"};  // LCOV_EXCL_LINE : unreachable
}

}  // namespace log
}  // namespace mw
}  // namespace score

#endif  // SCORE_MW_LOG_COMMON_H
