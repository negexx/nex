// What the scripted runtime has beside the functions of runtime/nex_rt.hpp: the providers of the
// harness and the blocks of the Vecs that a run is given (ADR 0050, rows 25 and 26). The program
// exports these for the runner, which finds them by name.
#pragma once

#include "runtime/nex_rt.hpp"

#include <cstdint>

extern "C" {

// Provider 0 is nex_rt_heap; 1 and 2 are two more. Every provider records its blocks, fails the
// requests that the script names, and checks the header before each block that it gets back.
const RtProvider* nex_test_provider(std::uint32_t number) noexcept;

// A block with that number for a Vec that exists before the run, which is no event. Blocks that are
// asked for later have higher numbers.
void* nex_test_adopt(std::uint32_t number, std::uint32_t provider, std::uint64_t size,
                     std::uint64_t align) noexcept;

// The block at that place among those that are not released; 0 where there is none.
std::uint32_t nex_test_live(std::uint64_t at, const void** block, std::uint64_t* size) noexcept;

}  // extern "C"
