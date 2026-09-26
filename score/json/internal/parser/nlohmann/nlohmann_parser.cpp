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

#include "score/json/internal/parser/nlohmann/nlohmann_parser.h"
#include "score/json/internal/parser/nlohmann/json_builder.h"

#include "nlohmann/json.hpp"
#include "score/json/internal/model/any.h"
#include "score/json/internal/model/error.h"
#include "score/json/internal/model/object.h"
#include "score/result/result.h"

#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <string>
#include <type_traits>

#include "score/json/json_parser.h"

namespace
{
/// Reads the whole file with open()/read(): lisa-libcxx (EB corbos Linux for Safety Apps) has no std::ifstream.
bool ReadFile(const std::string& file_name, std::string& content)
{
    const int fd{::open(file_name.c_str(), O_RDONLY | O_CLOEXEC)};
    if (fd < 0)
    {
        return false;
    }
    constexpr std::size_t kChunkSize{4096U};
    char chunk[kChunkSize];
    bool success{true};
    while (true)
    {
        const ssize_t count{::read(fd, chunk, kChunkSize)};
        if (count > 0)
        {
            content.append(chunk, static_cast<std::size_t>(count));
        }
        else if ((count < 0) && (errno == EINTR))
        {
            continue;
        }
        else
        {
            success = (count == 0);
            break;
        }
    }
    static_cast<void>(::close(fd));
    return success;
}
}  // namespace

auto score::json::NlohmannParser::FromFile(const std::string_view file_path) -> score::Result<score::json::Any>
{
    score::Result<score::json::Any> result = MakeUnexpected(Error::kParsingError);
    // read from file
    std::string file_name{std::string{file_path.data(), file_path.size()}};
    std::string file;

    if (!ReadFile(file_name, file))
    {
        return MakeUnexpected(Error::kParsingError, "Failed to open file");
    }

    score::json::JsonBuilder json_builder{};
    auto JsonParserCallBack = [&json_builder](
                                  int, nlohmann::json::parse_event_t event, nlohmann::json& parsed) -> bool {
        return json_builder.HandleEvent(event, parsed);
    };

    bool throw_exception{false};
    auto json_data = nlohmann::json::parse(file, JsonParserCallBack, throw_exception);
    if (json_data.is_discarded())
    {
        return MakeUnexpected(Error::kParsingError, "Invalid json encountered");
    }

    return json_builder.GetData();
}

auto score::json::NlohmannParser::FromBuffer(const std::string_view buffer) -> score::Result<score::json::Any>
{
    score::json::JsonBuilder json_builder{};
    auto JsonParserCallBack = [&json_builder](
                                  int, nlohmann::json::parse_event_t event, nlohmann::json& parsed) -> bool {
        return json_builder.HandleEvent(event, parsed);
    };

    auto json_data = nlohmann::json::parse(buffer, JsonParserCallBack, false);
    if (json_data.is_discarded())
    {
        return MakeUnexpected(Error::kParsingError, "Invalid json encountered");
    }

    return json_builder.GetData();
}

// Suppress "AUTOSAR C++14 A15-5-3" rule findings: "The std::terminate() function shall not be called implicitly".
// Calling std::terminate() if any exceptions are thrown is expected as per safety requirements
// coverity[autosar_cpp14_a15_5_3_violation]
auto score::json::JsonParser::FromFile(const std::string_view file_path) const noexcept -> score::Result<Any>
{
    return NlohmannParser::FromFile(file_path);
}

auto score::json::JsonParser::FromBuffer(const std::string_view buffer) const noexcept -> score::Result<Any>
{
    return NlohmannParser::FromBuffer(buffer);
}
