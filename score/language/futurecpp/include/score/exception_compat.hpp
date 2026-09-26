/********************************************************************************
 * Copyright (c) 2026 Contributors to the Eclipse Foundation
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

///
/// \file
/// \brief Exception keywords that degrade gracefully when compiling with -fno-exceptions.
///
/// EB corbos Linux for Safety Applications builds high-integrity (HI) applications with
/// -fno-exceptions (lisa-libcxx has no exception support). With exceptions enabled the macros
/// expand to the normal keywords; without, a throw becomes std::abort() and a catch-all handler
/// becomes dead code, which matches what an uncaught exception would do anyway.
///

#ifndef SCORE_LANGUAGE_FUTURECPP_EXCEPTION_COMPAT_HPP
#define SCORE_LANGUAGE_FUTURECPP_EXCEPTION_COMPAT_HPP

#include <cstdlib>
#include <exception>

// Usage (handlers may be chained; SCORE_CPP_CATCH_ALL must come last):
//   SCORE_CPP_TRY { ... }
//   SCORE_CPP_CATCH(std::exception, e) { use(e.what()); }
//   SCORE_CPP_CATCH_ALL { ... }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
#define SCORE_CPP_HAS_EXCEPTIONS 1
#define SCORE_CPP_TRY try
#define SCORE_CPP_CATCH(Exception, name) catch (const Exception& name)
#define SCORE_CPP_CATCH_ALL catch (...)
#define SCORE_CPP_RETHROW throw
#define SCORE_CPP_THROW(...) throw __VA_ARGS__
#else
namespace score::cpp::detail
{
/// \brief Empty range: lets SCORE_CPP_CATCH declare the handler variable although the handler never runs.
template <typename Exception>
struct no_caught_exception
{
    const Exception* begin() const noexcept { return nullptr; }
    const Exception* end() const noexcept { return nullptr; }
};
} // namespace score::cpp::detail

#define SCORE_CPP_HAS_EXCEPTIONS 0
#define SCORE_CPP_TRY if (true)
#define SCORE_CPP_CATCH(Exception, name)                                                                            \
    else if (false) for (const Exception& name : ::score::cpp::detail::no_caught_exception<Exception>{})
#define SCORE_CPP_CATCH_ALL else
#define SCORE_CPP_RETHROW std::abort()
#define SCORE_CPP_THROW(...) std::abort()
#endif

#endif // SCORE_LANGUAGE_FUTURECPP_EXCEPTION_COMPAT_HPP
