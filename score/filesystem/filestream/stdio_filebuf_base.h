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
#ifndef SCORE_LIB_FILESYSTEM_FILESTREAM_STDIO_FILEBUF_BASE_H
#define SCORE_LIB_FILESYSTEM_FILESTREAM_STDIO_FILEBUF_BASE_H

#include <iosfwd>
#include <iostream>

// The usage of the pre-processor here is imperative to differentiate between
// GCC's libstdc++ and LLVM's libstdcxx.
// coverity[autosar_cpp14_a16_0_1_violation]
#if defined(__GLIBCXX__)  // We're using GCC's libstdc++

#include <ext/stdio_filebuf.h>
// coverity[autosar_cpp14_a16_0_1_violation] See rationale at beginning of this file
#define FILE_FACTORY_GLIBCXX

// coverity[autosar_cpp14_a16_0_1_violation] See rationale at beginning of this file
#elif defined(_LIBCPP_VERSION)  // We're using libstdcxx from LLVM
#include <version>
#if (defined(_LIBCPP_HAS_FILESYSTEM) && !_LIBCPP_HAS_FILESYSTEM) || defined(_LIBCPP_HAS_NO_FILESYSTEM)
// libc++ without <fstream> (LIBCXX_ENABLE_FILESYSTEM=OFF), e.g. lisa-libcxx for EB corbos Linux for Safety Apps.
#include <sys/types.h>
#include <unistd.h>
#include <cerrno>
#include <cstddef>
#include <memory>
#include <streambuf>
#define FILE_FACTORY_FD_STREAMBUF
#else
#include <fstream>
// coverity[autosar_cpp14_a16_0_1_violation] See rationale at beginning of this file
#define FILE_FACTORY_LLVMLIBCXX
#endif
// coverity[autosar_cpp14_a16_0_1_violation] See rationale at beginning of this file
#else
// coverity[autosar_cpp14_a16_0_1_violation] See rationale at beginning of this file
#error Unknown standard C++ library variant
// coverity[autosar_cpp14_a16_0_1_violation] See rationale at beginning of this file
#endif

namespace score::filesystem::details
{

// coverity[autosar_cpp14_a16_0_1_violation] See rationale at beginning of this file
#ifdef FILE_FACTORY_GLIBCXX

using StdioFilebufBase = __gnu_cxx::stdio_filebuf<char>;

#elif defined(FILE_FACTORY_FD_STREAMBUF)

/// \brief Buffered std::streambuf on a file descriptor, providing the std::filebuf subset used by FileFactory
/// (is_open(), close(), sync()). Owns the descriptor and closes it on destruction, like std::filebuf.
/// Only read(), write(), lseek() and close() are used.
class StdioFilebufBase : public std::streambuf
{
  public:
    StdioFilebufBase(int fd, std::ios::openmode mode)
        : std::streambuf{}, file_handle_{fd}, mode_{mode}, buffer_{std::make_unique<char[]>(2U * kBufferSize)}
    {
        ResetAreas();
    }
    ~StdioFilebufBase() override
    {
        static_cast<void>(close());
    }
    StdioFilebufBase(const StdioFilebufBase&) = delete;
    StdioFilebufBase& operator=(const StdioFilebufBase&) = delete;
    StdioFilebufBase(StdioFilebufBase&& other) noexcept
        : std::streambuf{other}, file_handle_{other.file_handle_}, mode_{other.mode_}, buffer_{std::move(other.buffer_)}
    {
        other.Release();
    }
    StdioFilebufBase& operator=(StdioFilebufBase&& other) noexcept
    {
        if (this != &other)
        {
            static_cast<void>(close());
            std::streambuf::operator=(other);
            file_handle_ = other.file_handle_;
            mode_ = other.mode_;
            buffer_ = std::move(other.buffer_);
            other.Release();
        }
        return *this;
    }

    bool is_open() const noexcept
    {
        return file_handle_ >= 0;
    }

    /// \return this on success, nullptr if not open or if flushing/closing failed (like std::filebuf::close()).
    StdioFilebufBase* close() noexcept
    {
        if (!is_open())
        {
            return nullptr;
        }
        const bool flushed{FlushPutArea() == 0};
        const bool closed{::close(file_handle_) == 0};
        file_handle_ = -1;
        ResetAreas();
        return (flushed && closed) ? this : nullptr;
    }

    int fd() const noexcept
    {
        return file_handle_;
    }

  protected:
    int sync() override
    {
        if (FlushPutArea() != 0)
        {
            return -1;
        }
        // Give back read-ahead so that the descriptor offset matches the stream position.
        const std::ptrdiff_t unread{egptr() - gptr()};
        if ((unread > 0) && (::lseek(file_handle_, -static_cast<off_t>(unread), SEEK_CUR) < 0))
        {
            return -1;
        }
        setg(eback(), eback(), eback());
        return 0;
    }

    int_type overflow(int_type ch) override
    {
        if ((!is_open()) || ((mode_ & (std::ios::out | std::ios::app)) == 0) || (sync() != 0))
        {
            return traits_type::eof();
        }
        if (!traits_type::eq_int_type(ch, traits_type::eof()))
        {
            *pptr() = traits_type::to_char_type(ch);
            pbump(1);
        }
        return traits_type::not_eof(ch);
    }

    int_type underflow() override
    {
        if (gptr() < egptr())
        {
            return traits_type::to_int_type(*gptr());
        }
        if ((!is_open()) || ((mode_ & std::ios::in) == 0) || (FlushPutArea() != 0))
        {
            return traits_type::eof();
        }
        char* const input = buffer_.get();
        ssize_t count{};
        do
        {
            count = ::read(file_handle_, input, kBufferSize);
        } while ((count < 0) && (errno == EINTR));
        if (count <= 0)
        {
            setg(input, input, input);
            return traits_type::eof();
        }
        setg(input, input, input + count);
        return traits_type::to_int_type(*gptr());
    }

    pos_type seekoff(off_type off, std::ios::seekdir dir, std::ios::openmode /*which*/) override
    {
        if ((!is_open()) || (sync() != 0))
        {
            return pos_type(off_type(-1));
        }
        const int whence{(dir == std::ios::beg) ? SEEK_SET : ((dir == std::ios::cur) ? SEEK_CUR : SEEK_END)};
        const off_t result{::lseek(file_handle_, static_cast<off_t>(off), whence)};
        return (result < 0) ? pos_type(off_type(-1)) : pos_type(static_cast<off_type>(result));
    }

    pos_type seekpos(pos_type pos, std::ios::openmode which) override
    {
        return seekoff(off_type(pos), std::ios::beg, which);
    }

  private:
    static constexpr std::size_t kBufferSize{4096U};

    /// First half of buffer_ is the get area, second half the put area.
    void ResetAreas() noexcept
    {
        char* const base{buffer_ ? buffer_.get() : nullptr};
        setg(base, base, base);
        if (base != nullptr)
        {
            setp(base + kBufferSize, base + (2U * kBufferSize));
        }
        else
        {
            setp(nullptr, nullptr);
        }
    }

    void Release() noexcept
    {
        file_handle_ = -1;
        setg(nullptr, nullptr, nullptr);
        setp(nullptr, nullptr);
    }

    int FlushPutArea() noexcept
    {
        const char* data{pbase()};
        while (data < pptr())
        {
            const ssize_t written{::write(file_handle_, data, static_cast<std::size_t>(pptr() - data))};
            if (written < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                return -1;
            }
            data += written;
        }
        setp(pbase(), epptr());
        return 0;
    }

    int file_handle_;
    std::ios::openmode mode_;
    std::unique_ptr<char[]> buffer_;
};

// coverity[autosar_cpp14_a16_0_1_violation] See rationale at beginning of this file
#elif defined(FILE_FACTORY_LLVMLIBCXX)

// False positive, the ifdef guards guarantee that only one version is defined.
// coverity[autosar_cpp14_m3_2_3_violation]
class StdioFilebufBase : public std::filebuf
{
  public:
    StdioFilebufBase(int fd, std::ios::openmode mode) : std::filebuf{}, file_handle_{fd}
    {
        // Use a non-standard extension to associate the file descriptor with the filebuf
        // coverity[autosar_cpp14_a0_1_2_violation]
        __open(fd, mode);  // NOLINT(score-qnx-banned-builtin): This is not a builtin but an extension we need to use
    }
    ~StdioFilebufBase() override = default;
    StdioFilebufBase(const StdioFilebufBase&) = delete;
    StdioFilebufBase& operator=(const StdioFilebufBase&) = delete;
    // Move constructor/operator of the base class are not marked noexcept.
    // Adding noexcept here would violate LSP and base class compatibility.
    // Need to be compatible with the GCC counterpart.
    // coverity[autosar_cpp14_a12_8_6_violation]
    StdioFilebufBase(StdioFilebufBase&&) = default;  // NOLINT(performance-noexcept-move-constructor): see above
    // Need to be compatible with the GCC counterpart.
    // coverity[autosar_cpp14_a12_8_6_violation]
    StdioFilebufBase& operator=(StdioFilebufBase&&) =  // NOLINT(performance-noexcept-move-constructor): see above
        default;

    int fd() const noexcept
    {
        return file_handle_;
    }

  private:
    int file_handle_;
};

// coverity[autosar_cpp14_a16_0_1_violation] See rationale at beginning of this file
#endif  // FILE_FACTORY_LLVMLIBCXX

}  // namespace score::filesystem::details

#endif  // SCORE_LIB_FILESYSTEM_FILESTREAM_STDIO_FILEBUF_BASE_H
