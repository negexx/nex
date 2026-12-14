#include "nex/stdio_mode.hpp"

#include <fcntl.h>
// NOLINTNEXTLINE(misc-include-cleaner): UCRT has _setmode in corecrt_io.h; MinGW io.h only
#include <io.h>

#include <cstdio>

namespace nex {

// _setmode takes a file descriptor. The C runtime keeps one text-or-binary flag per descriptor, so
// this covers every stdio write to the stream. The MSVC freopen with a null name is not used: the
// runtime marks freopen and fopen as insecure, which the warning set makes an error.
bool use_binary_mode(StandardStream stream) noexcept {
    // NOLINTNEXTLINE(misc-include-cleaner): UCRT: _setmode in corecrt_io.h, _fileno in stdio.h
    return _setmode(_fileno(stream == StandardStream::output ? stdout : stderr), _O_BINARY) != -1;
}

}  // namespace nex
