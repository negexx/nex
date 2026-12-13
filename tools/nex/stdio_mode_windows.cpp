#include "nex/stdio_mode.hpp"

#include <fcntl.h>
// The UCRT declares _setmode in corecrt_io.h and _fileno in stdio.h, while MinGW declares both in
// io.h, so no single header is the one include-cleaner can require on both toolchains.
// NOLINTBEGIN(misc-include-cleaner): the UCRT and MinGW declare these names in different headers.
#include <io.h>

#include <cstdio>

namespace nex {

// _setmode takes a file descriptor. The C runtime keeps one text-or-binary flag per descriptor, so
// this covers every stdio write to stdout and stderr. The MSVC freopen with a null name is not
// used: the runtime marks freopen and fopen as insecure, which the warning set makes an error.
bool use_binary_standard_streams() noexcept {
    return _setmode(_fileno(stdout), _O_BINARY) != -1 && _setmode(_fileno(stderr), _O_BINARY) != -1;
}

// NOLINTEND(misc-include-cleaner)

}  // namespace nex
